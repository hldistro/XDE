#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE

#include "desktop_widgets.h"
#include "../asset_path.h"
#include "../fonts.h"
#include "clay_renderer_SDL3.c"
#include <libgen.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

typedef struct {
    char id[64];
    int col;
    int row;
} WidgetSavedPos;

static void DW_GetPosFilePath(char* out, size_t outSize) {
    const char* xdgCfg = getenv("XDG_CONFIG_HOME");
    const char* home = getenv("HOME");
    if (xdgCfg && xdgCfg[0]) {
        snprintf(out, outSize, "%s/xde/desktop-widget-positions.txt", xdgCfg);
    } else if (home && home[0]) {
        snprintf(out, outSize, "%s/.config/xde/desktop-widget-positions.txt", home);
    } else {
        snprintf(out, outSize, "/tmp/xde-desktop-widget-positions.txt");
    }
}

static void DW_EnsureDir(const char* filePath) {
    char tmp[1024];
    snprintf(tmp, sizeof(tmp), "%s", filePath);
    char* dir = dirname(tmp);
    char cur[1024];
    snprintf(cur, sizeof(cur), "%s", dir);
    for (char* p = cur + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            mkdir(cur, 0755);
            *p = '/';
        }
    }
    mkdir(cur, 0755);
}

static int DW_LoadPositions(const char* posFile, WidgetSavedPos* out, int maxOut) {
    FILE* fp = fopen(posFile, "r");
    if (!fp) {
        return 0;
    }
    int count = 0;
    char line[256];
    while (fgets(line, sizeof(line), fp) && count < maxOut) {
        char* tab = strchr(line, '\t');
        if (!tab) {
            continue;
        }
        *tab = '\0';
        int c = 0, r = 0;
        if (sscanf(tab + 1, "%d,%d", &c, &r) == 2 && line[0]) {
            snprintf(out[count].id, sizeof(out[count].id), "%s", line);
            out[count].col = c < 0 ? 0 : c;
            out[count].row = r < 0 ? 0 : r;
            count++;
        }
    }
    fclose(fp);
    return count;
}

static void DW_SavePositions(const DesktopWidgetHost* host) {
    if (!host || !host->posFile[0]) {
        return;
    }
    DW_EnsureDir(host->posFile);
    char tmp[1040];
    snprintf(tmp, sizeof(tmp), "%s.tmp", host->posFile);
    FILE* fp = fopen(tmp, "w");
    if (!fp) {
        return;
    }
    for (int i = 0; i < DESKTOP_MAX_WIDGETS; i++) {
        const DesktopWidget* w = &host->widgets[i];
        if (w->active && w->hasCustomPos) {
            fprintf(fp, "%s\t%d,%d\n", w->id, w->gridCol, w->gridRow);
        }
    }
    fclose(fp);
    if (rename(tmp, host->posFile) != 0) {
        remove(tmp);
    }
}

static int DW_ClampInt(int v, int lo, int hi) {
    if (v < lo)
        return lo;
    if (v > hi)
        return hi;
    return v;
}

static Clay_Dimensions DW_MeasureText(Clay_StringSlice text, Clay_TextElementConfig* config, void* userData) {
    TTF_Font** fonts = userData;
    TTF_Font* font = (fonts && config->fontId < XDE_WIDGET_MAX_FONTS) ? fonts[config->fontId] : NULL;
    if (!font && fonts) {
        font = fonts[FONT_ID_GOOGLE_SANS];
    }
    int w = 0, h = 0;
    if (!font) {
        return (Clay_Dimensions){0, 0};
    }
    TTF_SetFontSize(font, config->fontSize);
    TTF_GetStringSize(font, text.chars, text.length, &w, &h);
    return (Clay_Dimensions){(float)w, (float)h};
}

static void DW_HandleClayError(Clay_ErrorData errorData) {
    SDL_LogError(SDL_LOG_CATEGORY_ERROR, "DesktopWidget Clay error: %s", errorData.errorText.chars);
}

static bool DW_BlockFits(const DesktopWidgetHost* host, const DesktopFsState* fs, int col, int row, int cols, int rows,
                         int skipWidgetIdx) {
    if (col < 0 || row < 0 || col + cols > host->gridCols || row + rows > host->gridRows) {
        return false;
    }
    for (int dc = 0; dc < cols; dc++) {
        for (int dr = 0; dr < rows; dr++) {
            int cc = col + dc;
            int rr = row + dr;
            if (fs && DesktopFs_FindItemAtCell(fs, cc, rr, -1) >= 0) {
                return false;
            }
            for (int i = 0; i < DESKTOP_MAX_WIDGETS; i++) {
                if (i == skipWidgetIdx || !host->widgets[i].active) {
                    continue;
                }
                const DesktopWidget* o = &host->widgets[i];
                if (cc >= o->gridCol && cc < o->gridCol + o->cols && rr >= o->gridRow && rr < o->gridRow + o->rows) {
                    return false;
                }
            }
        }
    }
    return true;
}

static void DW_PlaceWidget(DesktopWidgetHost* host, const DesktopFsState* fs, int idx, int reqCol, int reqRow) {
    DesktopWidget* w = &host->widgets[idx];
    int cols = DW_ClampInt(w->cols, 1, host->gridCols);
    int rows = DW_ClampInt(w->rows, 1, host->gridRows);

    if (reqCol >= 0 && reqRow >= 0) {
        int cc = DW_ClampInt(reqCol, 0, host->gridCols - cols);
        int rr = DW_ClampInt(reqRow, 0, host->gridRows - rows);
        if (DW_BlockFits(host, fs, cc, rr, cols, rows, idx)) {
            w->gridCol = cc;
            w->gridRow = rr;
            return;
        }
    }

    if (w->hasCustomPos) {
        int cc = DW_ClampInt(w->gridCol, 0, host->gridCols - cols);
        int rr = DW_ClampInt(w->gridRow, 0, host->gridRows - rows);
        if (DW_BlockFits(host, fs, cc, rr, cols, rows, idx)) {
            w->gridCol = cc;
            w->gridRow = rr;
            return;
        }
    }

    for (int c = host->gridCols - cols; c >= 0; c--) {
        for (int r = 0; r <= host->gridRows - rows; r++) {
            if (DW_BlockFits(host, fs, c, r, cols, rows, idx)) {
                w->gridCol = c;
                w->gridRow = r;
                return;
            }
        }
    }

    for (int c = host->gridCols - cols; c >= 0; c--) {
        for (int r = 0; r <= host->gridRows - rows; r++) {
            bool overlapWidget = false;
            for (int dc = 0; dc < cols && !overlapWidget; dc++) {
                for (int dr = 0; dr < rows && !overlapWidget; dr++) {
                    for (int i = 0; i < DESKTOP_MAX_WIDGETS; i++) {
                        if (i == idx || !host->widgets[i].active) {
                            continue;
                        }
                        const DesktopWidget* o = &host->widgets[i];
                        if (c + dc >= o->gridCol && c + dc < o->gridCol + o->cols && r + dr >= o->gridRow &&
                            r + dr < o->gridRow + o->rows) {
                            overlapWidget = true;
                        }
                    }
                }
            }
            if (!overlapWidget) {
                w->gridCol = c;
                w->gridRow = r;
                return;
            }
        }
    }

    w->gridCol = 0;
    w->gridRow = 0;
}

bool DesktopWidgets_Init(DesktopWidgetHost* host, SDL_Renderer* renderer, TTF_TextEngine* textEngine, TTF_Font* font,
                         int winW, int winH) {
    if (!host) {
        return false;
    }
    memset(host, 0, sizeof(*host));
    host->draggingIdx = -1;
    host->winW = winW > 0 ? winW : 1280;
    host->winH = winH > 0 ? winH : 720;
    host->marginX = 16;
    host->padTop = 16;
    host->cellW = 94;
    host->cellH = 106;
    host->gridCols = 8;
    host->gridRows = 6;

    DW_GetPosFilePath(host->posFile, sizeof(host->posFile));
    XdeWidgetLink_Init(&host->link, "desktop");
    host->uiCtx = XdeWidgetUi_CreateContext(renderer);
    XdeWidgetUi_InitFonts(host->uiCtx, font, NULL);

    host->renderer = renderer;
    host->textEngine = textEngine;
    host->fonts = XdeWidgetUi_GetFonts(host->uiCtx);

    Clay_Context* prevCtx = Clay_GetCurrentContext();
    uint64_t memSize = Clay_MinMemorySize();
    host->clayMem = malloc(memSize);
    if (host->clayMem) {
        Clay_Arena arena = Clay_CreateArenaWithCapacityAndMemory(memSize, host->clayMem);
        host->clayCtx = Clay_Initialize(arena, (Clay_Dimensions){(float)host->winW, (float)host->winH},
                                        (Clay_ErrorHandler){DW_HandleClayError});
        Clay_SetMeasureTextFunction(DW_MeasureText, host->fonts);
    }
    Clay_SetCurrentContext(prevCtx);
    return true;
}

void DesktopWidgets_Cleanup(DesktopWidgetHost* host) {
    if (!host) {
        return;
    }
    XdeWidgetLink_Destroy(&host->link);
    XdeWidgetUi_DestroyContext(host->uiCtx);
    host->uiCtx = NULL;
    free(host->clayMem);
    host->clayMem = NULL;
    host->clayCtx = NULL;
    host->fonts = NULL;
}

void DesktopWidgets_SetMetrics(DesktopWidgetHost* host, int winW, int winH, int marginX, int padTop, int cellW,
                               int cellH, int gridCols, int gridRows, const DesktopFsState* fs) {
    if (!host) {
        return;
    }
    bool sizeChanged = (host->winW != winW || host->winH != winH);
    host->winW = winW;
    host->winH = winH;
    host->marginX = marginX;
    host->padTop = padTop;
    host->cellW = cellW;
    host->cellH = cellH;
    host->gridCols = gridCols > 0 ? gridCols : 1;
    host->gridRows = gridRows > 0 ? gridRows : 1;

    if (sizeChanged && host->clayCtx) {
        Clay_Context* prevCtx = Clay_GetCurrentContext();
        Clay_SetCurrentContext(host->clayCtx);
        Clay_SetLayoutDimensions((Clay_Dimensions){(float)winW, (float)winH});
        Clay_SetCurrentContext(prevCtx);
    }

    for (int i = 0; i < DESKTOP_MAX_WIDGETS; i++) {
        if (host->widgets[i].active) {
            DW_PlaceWidget(host, fs, i, host->widgets[i].gridCol, host->widgets[i].gridRow);
        }
    }
    host->dirty = true;
}

bool DesktopWidgets_IsCellOccupied(int col, int row, void* userdata) {
    const DesktopWidgetHost* host = (const DesktopWidgetHost*)userdata;
    if (!host) {
        return false;
    }
    for (int i = 0; i < DESKTOP_MAX_WIDGETS; i++) {
        if (!host->widgets[i].active) {
            continue;
        }
        const DesktopWidget* w = &host->widgets[i];
        if (col >= w->gridCol && col < w->gridCol + w->cols && row >= w->gridRow && row < w->gridRow + w->rows) {
            return true;
        }
    }
    return false;
}

SDL_FRect DesktopWidgets_GetRect(const DesktopWidgetHost* host, int idx) {
    if (!host || idx < 0 || idx >= DESKTOP_MAX_WIDGETS || !host->widgets[idx].active) {
        return (SDL_FRect){0, 0, 0, 0};
    }
    const DesktopWidget* w = &host->widgets[idx];
    return (SDL_FRect){(float)(host->marginX + w->gridCol * host->cellW),
                       (float)(host->padTop + w->gridRow * host->cellH), (float)(w->cols * host->cellW - 6),
                       (float)(w->rows * host->cellH - 6)};
}

int DesktopWidgets_HitTest(const DesktopWidgetHost* host, float x, float y) {
    if (!host) {
        return -1;
    }
    for (int i = DESKTOP_MAX_WIDGETS - 1; i >= 0; i--) {
        if (!host->widgets[i].active) {
            continue;
        }
        SDL_FRect r = DesktopWidgets_GetRect(host, i);
        if (x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h) {
            return i;
        }
    }
    return -1;
}

typedef struct {
    DesktopWidgetHost* host;
    DesktopFsState* fs;
    bool* outNeedFileReflow;
} DW_PollCtx;

static int DW_FindById(const DesktopWidgetHost* host, const char* id) {
    for (int i = 0; i < DESKTOP_MAX_WIDGETS; i++) {
        if (host->widgets[i].active && strcmp(host->widgets[i].id, id) == 0) {
            return i;
        }
    }
    return -1;
}

static void DW_OnBrokerMsg(const char* jsonLine, cJSON* obj, void* userdata) {
    (void)jsonLine;
    DW_PollCtx* ctx = (DW_PollCtx*)userdata;
    DesktopWidgetHost* host = ctx->host;
    const cJSON* opItem = cJSON_GetObjectItemCaseSensitive(obj, "op");
    const cJSON* idItem = cJSON_GetObjectItemCaseSensitive(obj, "id");
    const char* op = cJSON_IsString(opItem) ? opItem->valuestring : "";
    const char* id = cJSON_IsString(idItem) ? idItem->valuestring : "";
    if (!id[0]) {
        return;
    }

    if (strcmp(op, "create") == 0) {
        int idx = DW_FindById(host, id);
        if (idx < 0) {
            for (int i = 0; i < DESKTOP_MAX_WIDGETS; i++) {
                if (!host->widgets[i].active) {
                    idx = i;
                    break;
                }
            }
        }
        if (idx < 0) {
            return;
        }
        DesktopWidget* w = &host->widgets[idx];
        memset(w, 0, sizeof(*w));
        XdeWidgetTree_Init(&w->tree);
        w->active = true;
        snprintf(w->id, sizeof(w->id), "%s", id);

        const cJSON* colsItem = cJSON_GetObjectItemCaseSensitive(obj, "cols");
        const cJSON* rowsItem = cJSON_GetObjectItemCaseSensitive(obj, "rows");
        const cJSON* colItem = cJSON_GetObjectItemCaseSensitive(obj, "col");
        const cJSON* rowItem = cJSON_GetObjectItemCaseSensitive(obj, "row");
        const cJSON* dragItem = cJSON_GetObjectItemCaseSensitive(obj, "draggable");

        w->cols = cJSON_IsNumber(colsItem) ? DW_ClampInt((int)colsItem->valuedouble, 1, 6) : 2;
        w->rows = cJSON_IsNumber(rowsItem) ? DW_ClampInt((int)rowsItem->valuedouble, 1, 4) : 1;
        w->draggable = cJSON_IsBool(dragItem) ? cJSON_IsTrue(dragItem) : true;

        int reqCol = cJSON_IsNumber(colItem) ? (int)colItem->valuedouble : -1;
        int reqRow = cJSON_IsNumber(rowItem) ? (int)rowItem->valuedouble : -1;
        if (reqCol < 0 || reqRow < 0) {
            WidgetSavedPos saved[DESKTOP_MAX_WIDGETS];
            int sc = DW_LoadPositions(host->posFile, saved, DESKTOP_MAX_WIDGETS);
            for (int s = 0; s < sc; s++) {
                if (strcmp(saved[s].id, id) == 0) {
                    w->gridCol = saved[s].col;
                    w->gridRow = saved[s].row;
                    w->hasCustomPos = true;
                    break;
                }
            }
        } else {
            w->hasCustomPos = true;
        }

        const cJSON* rootItem = cJSON_GetObjectItemCaseSensitive(obj, "root");
        XdeWidgetTree_LoadFromJson(&w->tree, rootItem, true);
        DW_PlaceWidget(host, ctx->fs, idx, reqCol, reqRow);
        if (ctx->outNeedFileReflow) {
            *ctx->outNeedFileReflow = true;
        }
        host->dirty = true;
    } else if (strcmp(op, "update") == 0) {
        int idx = DW_FindById(host, id);
        if (idx < 0) {
            return;
        }
        DesktopWidget* w = &host->widgets[idx];
        const cJSON* rootItem = cJSON_GetObjectItemCaseSensitive(obj, "root");
        const cJSON* patchItem = cJSON_GetObjectItemCaseSensitive(obj, "patch");
        if (rootItem) {
            XdeWidgetTree_LoadFromJson(&w->tree, rootItem, true);
        }
        if (patchItem) {
            XdeWidgetTree_ApplyPatch(&w->tree, patchItem);
        }
        const cJSON* colsItem = cJSON_GetObjectItemCaseSensitive(obj, "cols");
        const cJSON* rowsItem = cJSON_GetObjectItemCaseSensitive(obj, "rows");
        if (cJSON_IsNumber(colsItem)) {
            w->cols = DW_ClampInt((int)colsItem->valuedouble, 1, 6);
        }
        if (cJSON_IsNumber(rowsItem)) {
            w->rows = DW_ClampInt((int)rowsItem->valuedouble, 1, 4);
        }
        if (cJSON_IsNumber(colsItem) || cJSON_IsNumber(rowsItem)) {
            DW_PlaceWidget(host, ctx->fs, idx, w->gridCol, w->gridRow);
            if (ctx->outNeedFileReflow) {
                *ctx->outNeedFileReflow = true;
            }
        }
        host->dirty = true;
    } else if (strcmp(op, "remove") == 0) {
        int idx = DW_FindById(host, id);
        if (idx >= 0) {
            host->widgets[idx].active = false;
            if (host->draggingIdx == idx) {
                host->draggingIdx = -1;
            }
            host->dirty = true;
        }
    }
}

bool DesktopWidgets_Poll(DesktopWidgetHost* host, DesktopFsState* fs, bool* outNeedFileReflow) {
    if (!host) {
        return false;
    }
    if (outNeedFileReflow) {
        *outNeedFileReflow = false;
    }
    DW_PollCtx ctx = {.host = host, .fs = fs, .outNeedFileReflow = outNeedFileReflow};
    return XdeWidgetLink_Poll(&host->link, DW_OnBrokerMsg, &ctx);
}

void DesktopWidgets_MoveToCell(DesktopWidgetHost* host, DesktopFsState* fs, int idx, int targetCol, int targetRow) {
    if (!host || idx < 0 || idx >= DESKTOP_MAX_WIDGETS || !host->widgets[idx].active) {
        return;
    }
    DesktopWidget* w = &host->widgets[idx];
    int cc = DW_ClampInt(targetCol, 0, host->gridCols - w->cols);
    int rr = DW_ClampInt(targetRow, 0, host->gridRows - w->rows);
    if (DW_BlockFits(host, fs, cc, rr, w->cols, w->rows, idx)) {
        w->gridCol = cc;
        w->gridRow = rr;
        w->hasCustomPos = true;
        DW_SavePositions(host);
        host->dirty = true;
    }
}

void DesktopWidgets_ResetPosition(DesktopWidgetHost* host, DesktopFsState* fs, const char* widgetId) {
    if (!host || !widgetId) {
        return;
    }
    int idx = DW_FindById(host, widgetId);
    if (idx < 0) {
        return;
    }
    host->widgets[idx].hasCustomPos = false;
    DW_PlaceWidget(host, fs, idx, -1, -1);
    DW_SavePositions(host);
    host->dirty = true;
}

void DesktopWidgets_RemoveById(DesktopWidgetHost* host, const char* widgetId, bool notifyOwner) {
    if (!host || !widgetId) {
        return;
    }
    int idx = DW_FindById(host, widgetId);
    if (idx < 0) {
        return;
    }
    host->widgets[idx].active = false;
    if (host->draggingIdx == idx) {
        host->draggingIdx = -1;
    }
    if (notifyOwner) {
        XdeWidgetLink_SendEvent(&host->link, widgetId, "removed", NULL, NULL);
    }
    host->dirty = true;
}

bool DesktopWidgets_IsAnimating(const DesktopWidgetHost* host) {
    if (!host) {
        return false;
    }
    if (host->dirty || host->draggingIdx >= 0) {
        return true;
    }
    for (int i = 0; i < DESKTOP_MAX_WIDGETS; i++) {
        if (host->widgets[i].active && XdeWidgetUi_IsAnimating(&host->widgets[i].tree)) {
            return true;
        }
    }
    return false;
}

static void DW_OnUiEvent(const char* widgetId, const char* eventName, const char* controlId, bool hasValue,
                         double value, bool isBool, void* userdata) {
    DesktopWidgetHost* host = (DesktopWidgetHost*)userdata;
    if (!host) {
        return;
    }
    cJSON* valJson = NULL;
    if (hasValue) {
        valJson = isBool ? cJSON_CreateBool(value != 0.0) : cJSON_CreateNumber(value);
    }
    XdeWidgetLink_SendEvent(&host->link, widgetId, eventName, controlId, valJson);
    if (valJson) {
        cJSON_Delete(valJson);
    }
}

void DesktopWidgets_Render(DesktopWidgetHost* host, UiMouseState mouse) {
    if (!host || !host->clayCtx) {
        return;
    }
    bool anyActive = false;
    for (int i = 0; i < DESKTOP_MAX_WIDGETS; i++) {
        if (host->widgets[i].active) {
            anyActive = true;
            break;
        }
    }
    if (!anyActive) {
        host->lastInteracted = false;
        host->dirty = false;
        return;
    }

    host->dirty = false;
    Clay_Context* prevCtx = Clay_GetCurrentContext();
    Clay_SetCurrentContext(host->clayCtx);
    Clay_SetPointerState((Clay_Vector2){mouse.x, mouse.y}, mouse.down || mouse.pressed);

    bool anyInteracted = false;
    Clay_BeginLayout();

    CLAY(CLAY_ID("DesktopWidgetsRoot"),
         {.layout = {.sizing = {.width = CLAY_SIZING_FIXED((float)host->winW),
                                .height = CLAY_SIZING_FIXED((float)host->winH)}}}) {
        if (host->draggingIdx >= 0 && host->draggingIdx < DESKTOP_MAX_WIDGETS &&
            host->widgets[host->draggingIdx].active) {
            const DesktopWidget* dw = &host->widgets[host->draggingIdx];
            int tCol = (int)floorf((mouse.x - (float)host->marginX) / (float)host->cellW);
            int tRow = (int)floorf((mouse.y - (float)host->padTop) / (float)host->cellH);
            tCol = DW_ClampInt(tCol, 0, host->gridCols - dw->cols);
            tRow = DW_ClampInt(tRow, 0, host->gridRows - dw->rows);
            float gx = (float)(host->marginX + tCol * host->cellW);
            float gy = (float)(host->padTop + tRow * host->cellH);
            float gw = (float)(dw->cols * host->cellW - 6);
            float gh = (float)(dw->rows * host->cellH - 6);
            CLAY(CLAY_ID("DesktopWidgetDropGuide"),
                 {.layout = {.sizing = {.width = CLAY_SIZING_FIXED(gw), .height = CLAY_SIZING_FIXED(gh)}},
                  .floating = {.attachTo = CLAY_ATTACH_TO_ROOT, .offset = {gx, gy}, .zIndex = 1},
                  .cornerRadius = CLAY_CORNER_RADIUS(12),
                  .backgroundColor = Ui_LerpColor((Clay_Color){255, 255, 255, 28}, UI_DARK_ALPHA(TEXT, 28), mouse.theme),
                  .border = {.width = {1, 1, 1, 1}, .color = Ui_LerpColor((Clay_Color){140, 214, 228, 130}, UI_DARK_ALPHA(ACCENT, 130), mouse.theme)}}) {
            }
        }

        for (int i = 0; i < DESKTOP_MAX_WIDGETS; i++) {
            DesktopWidget* w = &host->widgets[i];
            if (!w->active) {
                continue;
            }
            SDL_FRect r = DesktopWidgets_GetRect(host, i);
            float ox = r.x;
            float oy = r.y;
            if (host->draggingIdx == i) {
                ox += host->dragOffsetX;
                oy += host->dragOffsetY;
            }

            bool childInteracted = false;
            Clay_Color cardBg = Ui_LerpColor((Clay_Color){242, 243, 247, 232}, UI_DARK_ALPHA(RAISED, 224),
                                             mouse.theme);
            Clay_Color borderCol = Ui_LerpColor((Clay_Color){188, 192, 204, 210}, UI_DARK_ALPHA(BORDER, 210),
                                                mouse.theme);

            bool rootHasOwnBg = (w->tree.rootIdx >= 0 && w->tree.nodes[w->tree.rootIdx].hasBg);
            Clay_ElementDeclaration cardDecl = {
                .layout = {.sizing = {.width = CLAY_SIZING_FIXED(r.w), .height = CLAY_SIZING_FIXED(r.h)},
                           .padding = rootHasOwnBg ? (Clay_Padding){0, 0, 0, 0} : (Clay_Padding){10, 10, 10, 10},
                           .layoutDirection = CLAY_TOP_TO_BOTTOM},
                .floating = {.attachTo = CLAY_ATTACH_TO_ROOT,
                             .offset = {ox, oy},
                             .zIndex = (host->draggingIdx == i) ? 10 : 2},
                .cornerRadius = CLAY_CORNER_RADIUS(12),
                .backgroundColor = rootHasOwnBg ? (Clay_Color){0, 0, 0, 0} : cardBg};
            if (!rootHasOwnBg) {
                cardDecl.border = (Clay_BorderElementConfig){.width = {1, 1, 1, 1}, .color = borderCol};
            }

            CLAY(CLAY_IDI("DesktopWidgetCard", (uint32_t)i), cardDecl) {
                float availW = r.w - (rootHasOwnBg ? 0.0f : 20.0f);
                XdeWidgetUi_RenderTree(host->uiCtx, &w->tree, w->id, (uint32_t)(i + 1) * 256u, availW, mouse, false,
                                       &childInteracted, DW_OnUiEvent, host);
            }
            if (childInteracted) {
                anyInteracted = true;
            }
        }
    }

    if (host->uiCtx && host->uiCtx->needsRelayout) {
        host->uiCtx->needsRelayout = false;
        host->dirty = true;
    }

    Clay_RenderCommandArray cmds = Clay_EndLayout(mouse.deltaTime);
    Clay_SDL3RendererData rdata = {.renderer = host->renderer, .textEngine = host->textEngine, .fonts = host->fonts};
    SDL_Clay_RenderClayCommands(&rdata, &cmds);
    Clay_SetCurrentContext(prevCtx);
    host->lastInteracted = anyInteracted;
}
