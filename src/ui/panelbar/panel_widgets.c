#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE

#include "panel_widgets.h"
#include "../../common/xde_widget_ipc.h"
#include "../asset_path.h"
#include "../fonts.h"
#include "../widgets/ui_common.h"
#include "../widgets/xde_widget_ui.h"
#include "clay.h"
#include "clay_renderer_SDL3.c"
#include "taskbar.h"
#include "panel_layer.h"
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <cjson/cJSON.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PANEL_MAX_WIDGETS 16

typedef enum { PW_SLOT_LEFT = 0, PW_SLOT_CENTER = 1, PW_SLOT_RIGHT = 2 } PanelWidgetSlot;

typedef struct {
    bool active;
    char id[64];
    PanelWidgetSlot slot;
    int order;
    float maxWidth;
    XdeWidgetTree tree;
    XdeWidgetTree popupTree;
    bool hasPopup;
    SDL_FRect pillRect;
    float hoverAnim;
    bool pressed;
} PanelWidgetEntry;

typedef struct {
    SDL_Window* panelWindow;
    SDL_Renderer* panelRenderer;
    XdeWidgetLink link;
    XdeWidgetUiContext* barUiCtx;
    Clay_SDL3RendererData barClayRenderer;
    Clay_Context* barClayCtx;
    void* barClayMem;
    int lastBarW;
    int lastBarH;

    PanelWidgetEntry widgets[PANEL_MAX_WIDGETS];
    float lastLeftW;
    float lastCenterW;
    float lastRightW;
    bool barDirty;
    bool barMouseDown;
    bool barMousePressed;
    bool barMouseReleased;
    bool barChildInteracted;

    SDL_Window* popupWin;
    Clay_SDL3RendererData popupClayRenderer;
    Clay_Context* popupClayCtx;
    void* popupClayMem;
    XdeWidgetUiContext* popupUiCtx;
    TTF_Font* barBaseFont;
    TTF_Font* popupBaseFont;
    int popupActiveIdx;
    int popupW;
    int popupH;
    bool popupVisible;
    bool popupDirty;
    bool popupMouseInside;
    bool popupMouseDown;
    bool popupMousePressed;
    bool popupMouseReleased;
    float popupMouseX;
    float popupMouseY;
    float popupOpenAnim;
    float prevPopupTheme;
    Uint64 popupLastHideMs;
    Uint64 popupOpenedAtMs;
} PanelWidgetHost;

static PanelWidgetHost g_pw = {.popupActiveIdx = -1, .popupOpenAnim = 1.0f, .prevPopupTheme = -1.0f};

static Clay_Dimensions PW_MeasureText(Clay_StringSlice text, Clay_TextElementConfig* config, void* userData) {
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

static void PW_HandleClayError(Clay_ErrorData errorData) {
    SDL_LogError(SDL_LOG_CATEGORY_ERROR, "PanelWidget Clay error: %s", errorData.errorText.chars);
}

static TTF_Font* PW_OpenRegularFont(void) {
    char fontPath[768];
    Ui_ResolveAssetPath("assets/fonts/GoogleSans-Regular.ttf", fontPath, sizeof(fontPath));
    TTF_Font* font = TTF_OpenFont(fontPath, 14.0f);
    if (font) {
        TTF_SetFontHinting(font, TTF_HINTING_LIGHT);
    }
    return font;
}

void PanelWidgets_Init(SDL_Window* panelWindow, SDL_Renderer* renderer, TTF_TextEngine* textEngine) {
    g_pw.panelWindow = panelWindow;
    g_pw.panelRenderer = renderer;
    g_pw.popupActiveIdx = -1;
    g_pw.popupW = 240;
    g_pw.popupH = 140;
    g_pw.popupOpenAnim = 1.0f;
    g_pw.prevPopupTheme = -1.0f;

    XdeWidgetLink_Init(&g_pw.link, "panelbar");
    g_pw.barBaseFont = PW_OpenRegularFont();
    g_pw.barUiCtx = XdeWidgetUi_CreateContext(renderer);
    XdeWidgetUi_InitFonts(g_pw.barUiCtx, g_pw.barBaseFont, NULL);

    int w = 1280, h = 40;
    if (panelWindow) {
        SDL_GetWindowSize(panelWindow, &w, &h);
    }
    g_pw.lastBarW = w;
    g_pw.lastBarH = h;

    g_pw.barClayRenderer.renderer = renderer;
    g_pw.barClayRenderer.textEngine = textEngine;
    g_pw.barClayRenderer.fonts = XdeWidgetUi_GetFonts(g_pw.barUiCtx);

    Clay_Context* prevCtx = Clay_GetCurrentContext();
    uint64_t memSize = Clay_MinMemorySize();
    g_pw.barClayMem = malloc(memSize);
    if (g_pw.barClayMem) {
        Clay_Arena arena = Clay_CreateArenaWithCapacityAndMemory(memSize, g_pw.barClayMem);
        g_pw.barClayCtx = Clay_Initialize(arena, (Clay_Dimensions){(float)w, (float)h},
                                          (Clay_ErrorHandler){PW_HandleClayError});
        Clay_SetMeasureTextFunction(PW_MeasureText, g_pw.barClayRenderer.fonts);
    }

    SDL_WindowFlags flags = SDL_WINDOW_BORDERLESS | SDL_WINDOW_ALWAYS_ON_TOP | SDL_WINDOW_UTILITY |
                              SDL_WINDOW_TRANSPARENT | SDL_WINDOW_HIDDEN;
    if (SDL_CreateWindowAndRenderer("WidgetPopup", g_pw.popupW, g_pw.popupH, flags, &g_pw.popupWin,
                                    &g_pw.popupClayRenderer.renderer)) {
        PanelLayer_SetupWindow(g_pw.popupWin);
        Taskbar_AddIgnoredWindow(g_pw.popupWin);
        g_pw.popupClayRenderer.textEngine = TTF_CreateRendererTextEngine(g_pw.popupClayRenderer.renderer);
        g_pw.popupBaseFont = PW_OpenRegularFont();
        g_pw.popupUiCtx = XdeWidgetUi_CreateContext(g_pw.popupClayRenderer.renderer);
        XdeWidgetUi_InitFonts(g_pw.popupUiCtx, g_pw.popupBaseFont, NULL);
        g_pw.popupClayRenderer.fonts = XdeWidgetUi_GetFonts(g_pw.popupUiCtx);

        g_pw.popupClayMem = malloc(memSize);
        if (g_pw.popupClayMem) {
            Clay_Arena arena = Clay_CreateArenaWithCapacityAndMemory(memSize, g_pw.popupClayMem);
            g_pw.popupClayCtx = Clay_Initialize(arena, (Clay_Dimensions){(float)g_pw.popupW, (float)g_pw.popupH},
                                                (Clay_ErrorHandler){PW_HandleClayError});
            Clay_SetMeasureTextFunction(PW_MeasureText, g_pw.popupClayRenderer.fonts);
        }
    }
    Clay_SetCurrentContext(prevCtx);
}

void PanelWidgets_Cleanup(void) {
    PanelWidgets_ClosePopup();
    XdeWidgetLink_Destroy(&g_pw.link);
    XdeWidgetUi_DestroyContext(g_pw.barUiCtx);
    g_pw.barUiCtx = NULL;
    free(g_pw.barClayMem);
    g_pw.barClayMem = NULL;
    g_pw.barClayCtx = NULL;
    g_pw.barClayRenderer.fonts = NULL;
    if (g_pw.barBaseFont) {
        TTF_CloseFont(g_pw.barBaseFont);
        g_pw.barBaseFont = NULL;
    }

    XdeWidgetUi_DestroyContext(g_pw.popupUiCtx);
    g_pw.popupUiCtx = NULL;
    free(g_pw.popupClayMem);
    g_pw.popupClayMem = NULL;
    g_pw.popupClayCtx = NULL;
    g_pw.popupClayRenderer.fonts = NULL;
    if (g_pw.popupBaseFont) {
        TTF_CloseFont(g_pw.popupBaseFont);
        g_pw.popupBaseFont = NULL;
    }
    if (g_pw.popupClayRenderer.textEngine) {
        TTF_DestroyRendererTextEngine(g_pw.popupClayRenderer.textEngine);
        g_pw.popupClayRenderer.textEngine = NULL;
    }
    if (g_pw.popupClayRenderer.renderer) {
        SDL_DestroyRenderer(g_pw.popupClayRenderer.renderer);
        g_pw.popupClayRenderer.renderer = NULL;
    }
    if (g_pw.popupWin) {
        SDL_DestroyWindow(g_pw.popupWin);
        g_pw.popupWin = NULL;
    }
}

static int PW_FindById(const char* id) {
    for (int i = 0; i < PANEL_MAX_WIDGETS; i++) {
        if (g_pw.widgets[i].active && strcmp(g_pw.widgets[i].id, id) == 0) {
            return i;
        }
    }
    return -1;
}

static PanelWidgetSlot PW_ParseSlot(const char* s) {
    if (!s)
        return PW_SLOT_RIGHT;
    if (strcmp(s, "left") == 0)
        return PW_SLOT_LEFT;
    if (strcmp(s, "center") == 0)
        return PW_SLOT_CENTER;
    return PW_SLOT_RIGHT;
}

static void PW_OnBrokerMsg(const char* jsonLine, cJSON* obj, void* userdata) {
    (void)jsonLine;
    (void)userdata;
    const cJSON* opItem = cJSON_GetObjectItemCaseSensitive(obj, "op");
    const cJSON* idItem = cJSON_GetObjectItemCaseSensitive(obj, "id");
    const char* op = cJSON_IsString(opItem) ? opItem->valuestring : "";
    const char* id = cJSON_IsString(idItem) ? idItem->valuestring : "";
    if (!id[0]) {
        return;
    }

    if (strcmp(op, "create") == 0) {
        int idx = PW_FindById(id);
        if (idx < 0) {
            for (int i = 0; i < PANEL_MAX_WIDGETS; i++) {
                if (!g_pw.widgets[i].active) {
                    idx = i;
                    break;
                }
            }
        }
        if (idx < 0) {
            return;
        }
        PanelWidgetEntry* w = &g_pw.widgets[idx];
        memset(w, 0, sizeof(*w));
        XdeWidgetTree_Init(&w->tree);
        XdeWidgetTree_Init(&w->popupTree);
        w->active = true;
        snprintf(w->id, sizeof(w->id), "%s", id);

        const cJSON* slotItem = cJSON_GetObjectItemCaseSensitive(obj, "slot");
        const cJSON* orderItem = cJSON_GetObjectItemCaseSensitive(obj, "order");
        const cJSON* maxWItem = cJSON_GetObjectItemCaseSensitive(obj, "maxWidth");
        w->slot = PW_ParseSlot(cJSON_IsString(slotItem) ? slotItem->valuestring : NULL);
        w->order = cJSON_IsNumber(orderItem) ? (int)orderItem->valuedouble : 0;
        w->maxWidth = cJSON_IsNumber(maxWItem) ? (float)maxWItem->valuedouble : 0.0f;

        const cJSON* rootItem = cJSON_GetObjectItemCaseSensitive(obj, "root");
        XdeWidgetTree_LoadFromJson(&w->tree, rootItem, false);

        const cJSON* popupItem = cJSON_GetObjectItemCaseSensitive(obj, "popup");
        w->hasPopup = cJSON_IsObject(popupItem) && XdeWidgetTree_LoadFromJson(&w->popupTree, popupItem, true);
        g_pw.barDirty = true;
        if (g_pw.popupVisible && g_pw.popupActiveIdx == idx) {
            g_pw.popupDirty = true;
        }
    } else if (strcmp(op, "update") == 0) {
        int idx = PW_FindById(id);
        if (idx < 0) {
            return;
        }
        PanelWidgetEntry* w = &g_pw.widgets[idx];
        const cJSON* rootItem = cJSON_GetObjectItemCaseSensitive(obj, "root");
        const cJSON* popupItem = cJSON_GetObjectItemCaseSensitive(obj, "popup");
        const cJSON* patchItem = cJSON_GetObjectItemCaseSensitive(obj, "patch");
        if (rootItem) {
            XdeWidgetTree_LoadFromJson(&w->tree, rootItem, false);
        }
        if (popupItem) {
            w->hasPopup = cJSON_IsObject(popupItem) && XdeWidgetTree_LoadFromJson(&w->popupTree, popupItem, true);
        }
        if (patchItem) {
            XdeWidgetTree_ApplyPatch(&w->tree, patchItem);
            if (w->hasPopup) {
                XdeWidgetTree_ApplyPatch(&w->popupTree, patchItem);
            }
        }
        g_pw.barDirty = true;
        if (g_pw.popupVisible && g_pw.popupActiveIdx == idx) {
            g_pw.popupDirty = true;
        }
    } else if (strcmp(op, "remove") == 0) {
        int idx = PW_FindById(id);
        if (idx >= 0) {
            if (g_pw.popupVisible && g_pw.popupActiveIdx == idx) {
                PanelWidgets_ClosePopup();
            }
            g_pw.widgets[idx].active = false;
            g_pw.barDirty = true;
        }
    }
}

bool PanelWidgets_PollIpc(void) {
    return XdeWidgetLink_Poll(&g_pw.link, PW_OnBrokerMsg, NULL);
}

static void PW_OnUiEvent(const char* widgetId, const char* eventName, const char* controlId, bool hasValue, double value,
                         bool isBool, void* userdata) {
    (void)userdata;
    cJSON* valJson = NULL;
    if (hasValue) {
        valJson = isBool ? cJSON_CreateBool(value != 0.0) : cJSON_CreateNumber(value);
    }
    XdeWidgetLink_SendEvent(&g_pw.link, widgetId, eventName, controlId, valJson);
    if (valJson) {
        cJSON_Delete(valJson);
    }
}

static void PW_MeasureAndShowPopup(int idx, float theme) {
    if (idx < 0 || idx >= PANEL_MAX_WIDGETS || !g_pw.widgets[idx].active || !g_pw.widgets[idx].hasPopup ||
        !g_pw.popupWin || !g_pw.popupClayCtx) {
        return;
    }

    PanelWidgetEntry* w = &g_pw.widgets[idx];
    Clay_Context* prevCtx = Clay_GetCurrentContext();
    Clay_SetCurrentContext(g_pw.popupClayCtx);
    Clay_SetLayoutDimensions((Clay_Dimensions){480.0f, 480.0f});
    Clay_SetPointerState((Clay_Vector2){-1000.0f, -1000.0f}, false);

    UiMouseState dummyMouse = {.x = -1000.0f, .y = -1000.0f, .theme = theme};
    Clay_BeginLayout();
    CLAY(CLAY_ID("PanelWidgetPopupMeasure"),
         {.layout = {.sizing = {.width = CLAY_SIZING_FIT(0), .height = CLAY_SIZING_FIT(0)},
                     .padding = {12, 12, 12, 12},
                     .layoutDirection = CLAY_TOP_TO_BOTTOM}}) {
        XdeWidgetUi_RenderTree(g_pw.popupUiCtx, &w->popupTree, w->id, 10000u, 440.0f, dummyMouse, false, NULL, NULL,
                               NULL);
    }
    Clay_EndLayout(0.0f);

    Clay_ElementData mdata = Clay_GetElementData(CLAY_ID("PanelWidgetPopupMeasure"));
    int pw = mdata.found ? (int)ceilf(mdata.boundingBox.width) : 240;
    int ph = mdata.found ? (int)ceilf(mdata.boundingBox.height) : 140;
    if (pw < 140)
        pw = 140;
    if (pw > 440)
        pw = 440;
    if (ph < 52)
        ph = 52;
    if (ph > 460)
        ph = 460;

    g_pw.popupW = pw;
    g_pw.popupH = ph;
    Clay_SetLayoutDimensions((Clay_Dimensions){(float)pw, (float)ph});
    Clay_SetCurrentContext(prevCtx);

    int panelX = 0, panelY = 0, panelW = 0, panelH = 0;
    SDL_GetWindowPosition(g_pw.panelWindow, &panelX, &panelY);
    SDL_GetWindowSize(g_pw.panelWindow, &panelW, &panelH);

    int px = panelX + (int)SDL_roundf(w->pillRect.x + w->pillRect.w * 0.5f) - pw / 2;
    if (px + pw > panelX + panelW) {
        px = panelX + panelW - pw;
    }
    if (px < panelX) {
        px = panelX;
    }
    int py = (panelY - ph - 8 < 0) ? (panelY + panelH + 8) : (panelY - ph - 8);

    SDL_SetWindowSize(g_pw.popupWin, pw, ph);
    SDL_SetWindowPosition(g_pw.popupWin, px, py);
    g_pw.popupActiveIdx = idx;
    g_pw.popupVisible = true;
    g_pw.popupOpenAnim = 0.0f;
    g_pw.popupDirty = true;
    g_pw.popupMouseInside = false;
    g_pw.popupMouseDown = false;
    g_pw.popupMousePressed = false;
    g_pw.popupMouseReleased = false;
    g_pw.popupOpenedAtMs = SDL_GetTicks();

    SDL_ShowWindow(g_pw.popupWin);
    SDL_RaiseWindow(g_pw.popupWin);
    XdeWidgetLink_SendEvent(&g_pw.link, w->id, "popup_open", NULL, NULL);
}

void PanelWidgets_ClosePopup(void) {
    if (!g_pw.popupVisible) {
        return;
    }
    if (g_pw.popupActiveIdx >= 0 && g_pw.popupActiveIdx < PANEL_MAX_WIDGETS &&
        g_pw.widgets[g_pw.popupActiveIdx].active) {
        XdeWidgetLink_SendEvent(&g_pw.link, g_pw.widgets[g_pw.popupActiveIdx].id, "popup_close", NULL, NULL);
    }
    g_pw.popupVisible = false;
    g_pw.popupActiveIdx = -1;
    g_pw.popupLastHideMs = SDL_GetTicks();
    if (g_pw.popupWin) {
        SDL_HideWindow(g_pw.popupWin);
    }
}

bool PanelWidgets_HasVisiblePopup(void) {
    return g_pw.popupVisible;
}

void PanelWidgets_OnOutsideClick(float globalX, float globalY) {
    if (!g_pw.popupVisible || !g_pw.popupWin) {
        return;
    }
    int wx = 0, wy = 0, ww = 0, wh = 0;
    SDL_GetWindowPosition(g_pw.popupWin, &wx, &wy);
    SDL_GetWindowSize(g_pw.popupWin, &ww, &wh);
    if (globalX >= (float)wx && globalX < (float)(wx + ww) && globalY >= (float)wy && globalY < (float)(wy + wh)) {
        return;
    }
    if (g_pw.popupActiveIdx >= 0 && g_pw.popupActiveIdx < PANEL_MAX_WIDGETS && g_pw.panelWindow) {
        int px = 0, py = 0;
        SDL_GetWindowPosition(g_pw.panelWindow, &px, &py);
        SDL_FRect r = g_pw.widgets[g_pw.popupActiveIdx].pillRect;
        if (globalX >= (float)px + r.x && globalX < (float)px + r.x + r.w && globalY >= (float)py + r.y &&
            globalY < (float)py + r.y + r.h) {
            return;
        }
    }
    PanelWidgets_ClosePopup();
}

void PanelWidgets_HandleEvent(const SDL_Event* ev) {
    if (!ev) {
        return;
    }
    SDL_WindowID barId = g_pw.panelWindow ? SDL_GetWindowID(g_pw.panelWindow) : 0;
    SDL_WindowID popId = g_pw.popupWin ? SDL_GetWindowID(g_pw.popupWin) : 0;

    if (barId != 0 && ev->window.windowID == barId) {
        if (ev->type == SDL_EVENT_MOUSE_BUTTON_DOWN && ev->button.button == SDL_BUTTON_LEFT) {
            g_pw.barMouseDown = true;
            g_pw.barMousePressed = true;
            g_pw.barDirty = true;
            if (g_pw.popupVisible && g_pw.popupActiveIdx >= 0) {
                SDL_FRect r = g_pw.widgets[g_pw.popupActiveIdx].pillRect;
                if (!(ev->button.x >= r.x && ev->button.x < r.x + r.w && ev->button.y >= r.y &&
                      ev->button.y < r.y + r.h)) {
                    PanelWidgets_ClosePopup();
                }
            }
        } else if (ev->type == SDL_EVENT_MOUSE_BUTTON_UP && ev->button.button == SDL_BUTTON_LEFT) {
            g_pw.barMouseDown = false;
            g_pw.barMouseReleased = true;
            g_pw.barDirty = true;
        } else if (ev->type == SDL_EVENT_MOUSE_MOTION || ev->type == SDL_EVENT_WINDOW_MOUSE_ENTER ||
                   ev->type == SDL_EVENT_WINDOW_MOUSE_LEAVE) {
            g_pw.barDirty = true;
        }
    }

    if (popId != 0 && ev->window.windowID == popId) {
        if (ev->type == SDL_EVENT_WINDOW_EXPOSED) {
            g_pw.popupDirty = true;
        } else if (ev->type == SDL_EVENT_WINDOW_FOCUS_LOST) {
            if (g_pw.popupVisible && (SDL_GetTicks() - g_pw.popupOpenedAtMs > 120)) {
                PanelWidgets_ClosePopup();
            }
        } else if (ev->type == SDL_EVENT_KEY_DOWN && ev->key.key == SDLK_ESCAPE) {
            PanelWidgets_ClosePopup();
        } else if (ev->type == SDL_EVENT_WINDOW_MOUSE_ENTER) {
            g_pw.popupMouseInside = true;
            g_pw.popupDirty = true;
        } else if (ev->type == SDL_EVENT_WINDOW_MOUSE_LEAVE) {
            g_pw.popupMouseInside = false;
            g_pw.popupDirty = true;
        } else if (ev->type == SDL_EVENT_MOUSE_MOTION) {
            g_pw.popupMouseInside = true;
            g_pw.popupMouseX = ev->motion.x;
            g_pw.popupMouseY = ev->motion.y;
            g_pw.popupDirty = true;
        } else if (ev->type == SDL_EVENT_MOUSE_BUTTON_DOWN && ev->button.button == SDL_BUTTON_LEFT) {
            g_pw.popupMouseDown = true;
            g_pw.popupMousePressed = true;
            g_pw.popupMouseX = ev->button.x;
            g_pw.popupMouseY = ev->button.y;
            g_pw.popupDirty = true;
        } else if (ev->type == SDL_EVENT_MOUSE_BUTTON_UP && ev->button.button == SDL_BUTTON_LEFT) {
            g_pw.popupMouseDown = false;
            g_pw.popupMouseReleased = true;
            g_pw.popupMouseX = ev->button.x;
            g_pw.popupMouseY = ev->button.y;
            g_pw.popupDirty = true;
        }
    }
}

static int PW_CollectSlot(PanelWidgetSlot slot, int* outIndices) {
    int count = 0;
    for (int i = 0; i < PANEL_MAX_WIDGETS; i++) {
        if (g_pw.widgets[i].active && g_pw.widgets[i].slot == slot) {
            outIndices[count++] = i;
        }
    }
    for (int i = 1; i < count; i++) {
        int key = outIndices[i];
        int j = i - 1;
        while (j >= 0 && g_pw.widgets[outIndices[j]].order > g_pw.widgets[key].order) {
            outIndices[j + 1] = outIndices[j];
            j--;
        }
        outIndices[j + 1] = key;
    }
    return count;
}

void PanelWidgets_GetReservedEdges(float rightTrayLeftX, float* outLeftStartX, float* outTaskbarMaxRightX) {
    float leftStart = 10.0f;
    if (g_pw.lastLeftW > 1.0f) {
        leftStart += g_pw.lastLeftW + 8.0f;
    }
    float maxRight = rightTrayLeftX;
    if (g_pw.lastRightW > 1.0f) {
        maxRight -= (g_pw.lastRightW + 8.0f);
    }
    if (g_pw.lastCenterW > 1.0f && g_pw.lastBarW > 0) {
        float centerLeft = ((float)g_pw.lastBarW - g_pw.lastCenterW) * 0.5f - 8.0f;
        if (centerLeft < maxRight) {
            maxRight = centerLeft;
        }
    }
    if (outLeftStartX) {
        *outLeftStartX = leftStart;
    }
    if (outTaskbarMaxRightX) {
        *outTaskbarMaxRightX = maxRight;
    }
}

bool PanelWidgets_IsBarDirty(void) {
    if (g_pw.barDirty) {
        return true;
    }
    for (int i = 0; i < PANEL_MAX_WIDGETS; i++) {
        if (!g_pw.widgets[i].active) {
            continue;
        }
        if (g_pw.widgets[i].hoverAnim > 0.001f && g_pw.widgets[i].hoverAnim < 0.999f) {
            return true;
        }
        if (XdeWidgetUi_IsAnimating(&g_pw.widgets[i].tree)) {
            return true;
        }
    }
    return false;
}

bool PanelWidgets_IsAnimating(void) {
    if (g_pw.barDirty || g_pw.popupDirty || (g_pw.popupVisible && g_pw.popupOpenAnim < 0.999f)) {
        return true;
    }
    for (int i = 0; i < PANEL_MAX_WIDGETS; i++) {
        if (!g_pw.widgets[i].active) {
            continue;
        }
        if (g_pw.widgets[i].hoverAnim > 0.001f && g_pw.widgets[i].hoverAnim < 0.999f) {
            return true;
        }
        if (XdeWidgetUi_IsAnimating(&g_pw.widgets[i].tree) ||
            (g_pw.widgets[i].hasPopup && XdeWidgetUi_IsAnimating(&g_pw.widgets[i].popupTree))) {
            return true;
        }
    }
    return false;
}

static void PW_RenderSlotGroup(const int* indices, int count, Clay_ElementId groupId, float x, float barH,
                               UiMouseState mouse, float theme, int* outClickedIdx, bool* outChildClicked) {
    if (count <= 0) {
        return;
    }
    float dt = Ui_ClampDt(mouse.deltaTime);
    Clay_Color pillRest = Ui_LerpColor((Clay_Color){226, 226, 234, 210}, UI_DARK_ALPHA(RAISED, 220), theme);
    Clay_Color pillHover = Ui_LerpColor((Clay_Color){212, 214, 224, 245}, UI_DARK_ALPHA(SELECTION, 245), theme);
    Clay_Color pillBorder = Ui_LerpColor((Clay_Color){192, 194, 206, 200}, UI_DARK_ALPHA(BORDER, 200), theme);

    CLAY(groupId,
         {.layout = {.sizing = {.width = CLAY_SIZING_FIT(0), .height = CLAY_SIZING_FIXED(barH)},
                     .childGap = 6,
                     .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}},
          .floating = {.attachTo = CLAY_ATTACH_TO_ROOT, .offset = {x, 0.0f}, .zIndex = 2}}) {
        for (int k = 0; k < count; k++) {
            int idx = indices[k];
            PanelWidgetEntry* w = &g_pw.widgets[idx];
            Clay_ElementId pillId = CLAY_IDI("PW_Pill", (uint32_t)idx);

            Clay_ElementData pdata = Clay_GetElementData(pillId);
            if (pdata.found) {
                w->pillRect = (SDL_FRect){pdata.boundingBox.x, pdata.boundingBox.y, pdata.boundingBox.width,
                                          pdata.boundingBox.height};
            }

            bool hovered = Clay_PointerOver(pillId) || (g_pw.popupVisible && g_pw.popupActiveIdx == idx);
            w->hoverAnim = Ui_Damp(w->hoverAnim, hovered ? 1.0f : 0.0f, 18.0f, dt);

            bool childHit = false;
            Clay_Color bg = Ui_LerpColor(pillRest, pillHover, w->hoverAnim);
            bool ownBg = (w->tree.rootIdx >= 0 && w->tree.nodes[w->tree.rootIdx].hasBg);

            float pillH = SDL_max(24.0f, barH - 10.0f);
            Clay_SizingAxis wAxis = (w->maxWidth > 20.0f) ? CLAY_SIZING_FIT(0, w->maxWidth) : CLAY_SIZING_FIT(0);
            CLAY(pillId, {.layout = {.sizing = {.width = wAxis, .height = CLAY_SIZING_FIXED(pillH)},
                                     .padding = ownBg ? (Clay_Padding){0, 0, 0, 0} : (Clay_Padding){10, 10, 0, 0},
                                     .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}},
                          .cornerRadius = CLAY_CORNER_RADIUS(8),
                          .backgroundColor = ownBg ? (Clay_Color){0, 0, 0, 0} : bg,
                          .border = ownBg ? (Clay_BorderElementConfig){0}
                                          : (Clay_BorderElementConfig){.width = {1, 1, 1, 1}, .color = pillBorder}}) {
                float pillAvailW = (w->maxWidth > 20.0f) ? (w->maxWidth - (ownBg ? 0.0f : 20.0f)) : 260.0f;
                XdeWidgetUi_RenderTree(g_pw.barUiCtx, &w->tree, w->id, (uint32_t)(idx + 1) * 256u, pillAvailW, mouse,
                                       true, &childHit, PW_OnUiEvent, NULL);
            }

            if (childHit && outChildClicked) {
                *outChildClicked = true;
            }
            if (!childHit && Ui_UpdateClickState(hovered, &w->pressed, mouse)) {
                if (outClickedIdx) {
                    *outClickedIdx = idx;
                }
            }
        }
    }
}

void PanelWidgets_RenderBar(float theme, float deltaTime, float rightTrayLeftX, bool mouseInside, float mouseX,
                            float mouseY) {
    if (!g_pw.panelWindow || !g_pw.barClayCtx) {
        return;
    }

    int leftIdx[PANEL_MAX_WIDGETS], centerIdx[PANEL_MAX_WIDGETS], rightIdx[PANEL_MAX_WIDGETS];
    int leftCnt = PW_CollectSlot(PW_SLOT_LEFT, leftIdx);
    int centerCnt = PW_CollectSlot(PW_SLOT_CENTER, centerIdx);
    int rightCnt = PW_CollectSlot(PW_SLOT_RIGHT, rightIdx);

    if (leftCnt == 0 && centerCnt == 0 && rightCnt == 0) {
        g_pw.lastLeftW = 0.0f;
        g_pw.lastCenterW = 0.0f;
        g_pw.lastRightW = 0.0f;
        g_pw.barMousePressed = false;
        g_pw.barMouseReleased = false;
        g_pw.barDirty = false;
        return;
    }

    int w = 0, h = 0;
    SDL_GetWindowSize(g_pw.panelWindow, &w, &h);
    if (w < 1 || h < 1) {
        return;
    }

    Clay_Context* prevCtx = Clay_GetCurrentContext();
    Clay_SetCurrentContext(g_pw.barClayCtx);
    if (w != g_pw.lastBarW || h != g_pw.lastBarH) {
        g_pw.lastBarW = w;
        g_pw.lastBarH = h;
        Clay_SetLayoutDimensions((Clay_Dimensions){(float)w, (float)h});
    }

    UiMouseState mouse = {.x = mouseInside ? mouseX : -1000.0f,
                          .y = mouseInside ? mouseY : -1000.0f,
                          .down = g_pw.barMouseDown,
                          .pressed = g_pw.barMousePressed,
                          .released = g_pw.barMouseReleased,
                          .deltaTime = deltaTime,
                          .theme = theme};
    g_pw.barMousePressed = false;
    g_pw.barMouseReleased = false;
    g_pw.barDirty = false;

    Clay_SetPointerState((Clay_Vector2){mouse.x, mouse.y}, mouse.down || mouse.pressed);

    int clickedIdx = -1;
    bool childInteracted = false;
    Clay_RenderCommandArray cmds = {0};

    for (int pass = 0; pass < 2; pass++) {
        float prevLeftW = g_pw.lastLeftW;
        float prevCenterW = g_pw.lastCenterW;
        float prevRightW = g_pw.lastRightW;

        float centerX = ((float)w - g_pw.lastCenterW) * 0.5f;
        if (centerX < 10.0f) {
            centerX = 10.0f;
        }
        float rightX = rightTrayLeftX - g_pw.lastRightW;
        if (rightX < 10.0f) {
            rightX = 10.0f;
        }

        Clay_BeginLayout();
        CLAY(CLAY_ID("PanelWidgetsRoot"),
             {.layout = {.sizing = {.width = CLAY_SIZING_FIXED((float)w), .height = CLAY_SIZING_FIXED((float)h)}}}) {
            PW_RenderSlotGroup(leftIdx, leftCnt, CLAY_ID("PW_GroupLeft"), 10.0f, (float)h, mouse, theme, &clickedIdx,
                               &childInteracted);
            PW_RenderSlotGroup(centerIdx, centerCnt, CLAY_ID("PW_GroupCenter"), centerX, (float)h, mouse, theme,
                               &clickedIdx, &childInteracted);
            PW_RenderSlotGroup(rightIdx, rightCnt, CLAY_ID("PW_GroupRight"), rightX, (float)h, mouse, theme,
                               &clickedIdx, &childInteracted);
        }
        cmds = Clay_EndLayout(deltaTime);

        if (g_pw.barUiCtx && g_pw.barUiCtx->needsRelayout) {
            g_pw.barUiCtx->needsRelayout = false;
            g_pw.barDirty = true;
        }

        Clay_ElementData ld = Clay_GetElementData(CLAY_ID("PW_GroupLeft"));
        g_pw.lastLeftW = (leftCnt > 0 && ld.found) ? ld.boundingBox.width : 0.0f;
        Clay_ElementData cd = Clay_GetElementData(CLAY_ID("PW_GroupCenter"));
        g_pw.lastCenterW = (centerCnt > 0 && cd.found) ? cd.boundingBox.width : 0.0f;
        Clay_ElementData rd = Clay_GetElementData(CLAY_ID("PW_GroupRight"));
        g_pw.lastRightW = (rightCnt > 0 && rd.found) ? rd.boundingBox.width : 0.0f;

        mouse.pressed = false;
        mouse.released = false;
        if (SDL_fabsf(prevLeftW - g_pw.lastLeftW) <= 0.5f && SDL_fabsf(prevCenterW - g_pw.lastCenterW) <= 0.5f &&
            SDL_fabsf(prevRightW - g_pw.lastRightW) <= 0.5f) {
            break;
        }
        g_pw.barDirty = true;
    }

    SDL_Clay_RenderClayCommands(&g_pw.barClayRenderer, &cmds);
    Clay_SetCurrentContext(prevCtx);

    g_pw.barChildInteracted = childInteracted;
    if (clickedIdx >= 0 && clickedIdx < PANEL_MAX_WIDGETS && g_pw.widgets[clickedIdx].active) {
        PanelWidgetEntry* cw = &g_pw.widgets[clickedIdx];
        if (cw->hasPopup) {
            if (g_pw.popupVisible && g_pw.popupActiveIdx == clickedIdx) {
                PanelWidgets_ClosePopup();
            } else if (SDL_GetTicks() - g_pw.popupLastHideMs > 180) {
                PW_MeasureAndShowPopup(clickedIdx, theme);
            }
        } else {
            XdeWidgetLink_SendEvent(&g_pw.link, cw->id, "click", "root", NULL);
        }
    }
}

void PanelWidgets_RenderPopup(float theme, float deltaTime) {
    if (!g_pw.popupVisible || g_pw.popupActiveIdx < 0 || g_pw.popupActiveIdx >= PANEL_MAX_WIDGETS ||
        !g_pw.widgets[g_pw.popupActiveIdx].active || !g_pw.popupClayCtx || !g_pw.popupClayRenderer.renderer) {
        return;
    }

    PanelWidgetEntry* w = &g_pw.widgets[g_pw.popupActiveIdx];
    if (SDL_fabsf(theme - g_pw.prevPopupTheme) > 0.001f) {
        g_pw.prevPopupTheme = theme;
        g_pw.popupDirty = true;
    }

    UiMouseState mouse = {.x = g_pw.popupMouseInside ? g_pw.popupMouseX : -1000.0f,
                          .y = g_pw.popupMouseInside ? g_pw.popupMouseY : -1000.0f,
                          .down = g_pw.popupMouseDown,
                          .pressed = g_pw.popupMousePressed,
                          .released = g_pw.popupMouseReleased,
                          .deltaTime = deltaTime,
                          .theme = theme};
    g_pw.popupMousePressed = false;
    g_pw.popupMouseReleased = false;

    bool anim = g_pw.popupOpenAnim < 0.999f || XdeWidgetUi_IsAnimating(&w->popupTree);
    if (!g_pw.popupDirty && !anim && !mouse.pressed && !mouse.released && !mouse.down) {
        return;
    }
    g_pw.popupDirty = false;

    float dt = Ui_ClampDt(deltaTime);
    g_pw.popupOpenAnim = Ui_Damp(g_pw.popupOpenAnim, 1.0f, 18.0f, dt);

    Clay_Color cardBg = Ui_LerpColor((Clay_Color){222, 224, 230, 250}, UI_DARK_ALPHA(SURFACE, 250), theme);
    Clay_Color cardBorder = Ui_LerpColor((Clay_Color){184, 186, 196, 240}, UI_DARK_ALPHA(BORDER, 240), theme);

    Clay_Context* prevCtx = Clay_GetCurrentContext();
    Clay_SetCurrentContext(g_pw.popupClayCtx);
    Clay_SetPointerState((Clay_Vector2){mouse.x, mouse.y}, mouse.down || mouse.pressed);

    Clay_BeginLayout();
    CLAY(CLAY_ID("PanelWidgetPopupCard"),
         {.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)},
                     .padding = {12, 12, 12, 12},
                     .layoutDirection = CLAY_TOP_TO_BOTTOM},
          .cornerRadius = CLAY_CORNER_RADIUS(12),
          .backgroundColor = cardBg,
          .border = {.width = {1, 1, 1, 1}, .color = cardBorder}}) {
        XdeWidgetUi_RenderTree(g_pw.popupUiCtx, &w->popupTree, w->id, 10000u, (float)g_pw.popupW - 24.0f, mouse, false,
                               NULL, PW_OnUiEvent, NULL);
    }
    if (g_pw.popupUiCtx && g_pw.popupUiCtx->needsRelayout) {
        g_pw.popupUiCtx->needsRelayout = false;
        g_pw.popupDirty = true;
    }
    Clay_RenderCommandArray cmds = Clay_EndLayout(deltaTime);

    SDL_SetRenderDrawColor(g_pw.popupClayRenderer.renderer, 0, 0, 0, 0);
    SDL_RenderClear(g_pw.popupClayRenderer.renderer);
    SDL_Clay_RenderClayCommands(&g_pw.popupClayRenderer, &cmds);
    SDL_RenderPresent(g_pw.popupClayRenderer.renderer);

    Clay_SetCurrentContext(prevCtx);
}
