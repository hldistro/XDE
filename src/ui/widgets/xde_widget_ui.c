#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE

#include "xde_widget_ui.h"
#include "../asset_path.h"
#include "../fonts.h"
#include <SDL3_image/SDL_image.h>
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

static void WUi_CopyStr(char* dst, size_t dstSize, const char* src) {
    if (!dst || dstSize == 0) {
        return;
    }
    if (!src) {
        dst[0] = '\0';
        return;
    }
    snprintf(dst, dstSize, "%s", src);
}

static Clay_String WUi_DynStr(const char* s) {
    return (Clay_String){.isStaticallyAllocated = false, .length = (int32_t)SDL_strlen(s), .chars = s};
}

static bool WUi_HasExt(const char* path, const char* ext) {
    size_t n = strlen(path);
    size_t e = strlen(ext);
    return n > e && strcasecmp(path + n - e, ext) == 0;
}

static size_t WUi_Utf8PrevOffset(const char* s, size_t len) {
    if (len == 0) {
        return 0;
    }
    size_t i = len - 1;
    while (i > 0 && ((unsigned char)s[i] & 0xC0) == 0x80) {
        i--;
    }
    return i;
}

static bool WUi_ParseHexColor(const char* hex, Clay_Color* out) {
    if (!hex || hex[0] != '#') {
        return false;
    }
    const char* h = hex + 1;
    size_t len = strlen(h);
    unsigned int r = 0, g = 0, b = 0, a = 255;
    if (len == 6) {
        if (sscanf(h, "%02x%02x%02x", &r, &g, &b) != 3) {
            return false;
        }
    } else if (len == 8) {
        if (sscanf(h, "%02x%02x%02x%02x", &r, &g, &b, &a) != 4) {
            return false;
        }
    } else {
        return false;
    }
    *out = (Clay_Color){(float)r, (float)g, (float)b, (float)a};
    return true;
}

static Clay_Color WUi_ResolveColor(const char* spec, bool hasSpec, float theme, Clay_Color fallback) {
    if (!hasSpec || !spec || !spec[0]) {
        return fallback;
    }
    if (strcmp(spec, "transparent") == 0 || strcmp(spec, "none") == 0) {
        return (Clay_Color){0, 0, 0, 0};
    }
    if (strcmp(spec, "theme:card") == 0) {
        return Ui_LerpColor((Clay_Color){242, 243, 247, 232}, UI_DARK_ALPHA(RAISED, 224), theme);
    }
    if (strcmp(spec, "theme:pill") == 0) {
        return Ui_LerpColor((Clay_Color){218, 220, 228, 220}, UI_DARK_ALPHA(SELECTION, 220), theme);
    }
    if (strcmp(spec, "theme:text") == 0) {
        return Ui_LerpColor((Clay_Color){24, 26, 32, 255}, UI_DARK(TEXT), theme);
    }
    if (strcmp(spec, "theme:muted") == 0) {
        return Ui_LerpColor((Clay_Color){100, 104, 116, 255}, UI_DARK(MUTED), theme);
    }
    if (strcmp(spec, "theme:accent") == 0) {
        return Ui_LerpColor((Clay_Color){0, 128, 128, 255}, UI_DARK(ACCENT), theme);
    }
    if (strcmp(spec, "theme:border") == 0) {
        return Ui_LerpColor((Clay_Color){188, 192, 204, 210}, UI_DARK_ALPHA(BORDER, 210), theme);
    }
    Clay_Color parsed;
    if (WUi_ParseHexColor(spec, &parsed)) {
        return parsed;
    }
    return fallback;
}

static Clay_Color WUi_DampColor(Clay_Color cur, Clay_Color target, float speed, float dt) {
    return (Clay_Color){
        Ui_DampValue(cur.r, target.r, speed, dt, 0.2f),
        Ui_DampValue(cur.g, target.g, speed, dt, 0.2f),
        Ui_DampValue(cur.b, target.b, speed, dt, 0.2f),
        Ui_DampValue(cur.a, target.a, speed, dt, 0.2f),
    };
}

static bool WUi_ColorsClose(Clay_Color a, Clay_Color b) {
    return SDL_fabsf(a.r - b.r) < 0.5f && SDL_fabsf(a.g - b.g) < 0.5f && SDL_fabsf(a.b - b.b) < 0.5f &&
           SDL_fabsf(a.a - b.a) < 0.5f;
}

static TTF_Font* WUi_OpenFontFace(const char* filePath, int faceIdx) {
    if (!filePath || !filePath[0] || access(filePath, R_OK) != 0) {
        return NULL;
    }
    if (faceIdx < 0 || faceIdx >= 65536) {
        faceIdx = 0;
    }
    SDL_PropertiesID props = SDL_CreateProperties();
    if (!props) {
        return NULL;
    }
    SDL_SetStringProperty(props, TTF_PROP_FONT_CREATE_FILENAME_STRING, filePath);
    SDL_SetNumberProperty(props, TTF_PROP_FONT_CREATE_FACE_NUMBER, (Sint64)faceIdx);
    SDL_SetFloatProperty(props, TTF_PROP_FONT_CREATE_SIZE_FLOAT, 14.0f);
    TTF_Font* font = TTF_OpenFontWithProperties(props);
    SDL_DestroyProperties(props);
    if (font) {
        TTF_SetFontHinting(font, TTF_HINTING_LIGHT);
    }
    return font;
}

static void WUi_SanitizeFontToken(const char* src, char* out, size_t outSize) {
    size_t j = 0;
    for (size_t i = 0; src && src[i] && j + 1 < outSize; i++) {
        unsigned char c = (unsigned char)src[i];
        if (isalnum(c) || c == ' ' || c == '-' || c == '_' || c == '.' || c == '/') {
            out[j++] = (char)c;
        }
    }
    out[j] = '\0';
}

static uint16_t WUi_ResolveFontId(XdeWidgetUiContext* ctx, const char* family, const char* weight, bool bold) {
    if (!ctx) {
        return bold ? FONT_ID_GOOGLE_SANS_BOLD : FONT_ID_GOOGLE_SANS;
    }
    if ((!family || !family[0]) && (!weight || !weight[0])) {
        return bold ? FONT_ID_GOOGLE_SANS_BOLD : FONT_ID_GOOGLE_SANS;
    }

    const char* effFam = (family && family[0]) ? family : "Google Sans";
    const char* effWeight = (weight && weight[0]) ? weight : (bold ? "bold" : "regular");

    char key[128];
    snprintf(key, sizeof(key), "%s|%s", effFam, effWeight);
    for (int i = 2; i < XDE_WIDGET_MAX_FONTS; i++) {
        if (ctx->fontMeta[i].used && strcmp(ctx->fontMeta[i].key, key) == 0 && ctx->fonts[i]) {
            return (uint16_t)i;
        }
    }

    int freeSlot = -1;
    for (int i = 2; i < XDE_WIDGET_MAX_FONTS; i++) {
        if (!ctx->fontMeta[i].used) {
            freeSlot = i;
            break;
        }
    }
    if (freeSlot < 0) {
        return bold ? FONT_ID_GOOGLE_SANS_BOLD : FONT_ID_GOOGLE_SANS;
    }

    TTF_Font* opened = NULL;
    if (effFam[0] == '/') {
        opened = WUi_OpenFontFace(effFam, 0);
    } else {
        char safeFam[64], safeWt[24];
        WUi_SanitizeFontToken(effFam, safeFam, sizeof(safeFam));
        WUi_SanitizeFontToken(effWeight, safeWt, sizeof(safeWt));
        if (safeFam[0]) {
            char cmd[256];
            snprintf(cmd, sizeof(cmd), "fc-match -f '%%{file}\\t%%{index}\\n' '%s:weight=%s' 2>/dev/null", safeFam,
                     safeWt[0] ? safeWt : "regular");
            FILE* fp = popen(cmd, "r");
            if (fp) {
                char line[1024] = {0};
                if (fgets(line, sizeof(line), fp)) {
                    line[strcspn(line, "\r\n")] = '\0';
                    char* tab = strchr(line, '\t');
                    int idx = 0;
                    if (tab) {
                        *tab = '\0';
                        idx = atoi(tab + 1);
                    }
                    opened = WUi_OpenFontFace(line, idx);
                }
                pclose(fp);
            }
        }
    }

    if (!opened) {
        return bold ? FONT_ID_GOOGLE_SANS_BOLD : FONT_ID_GOOGLE_SANS;
    }

    ctx->fonts[freeSlot] = opened;
    ctx->fontMeta[freeSlot].used = true;
    ctx->fontMeta[freeSlot].owned = true;
    WUi_CopyStr(ctx->fontMeta[freeSlot].key, sizeof(ctx->fontMeta[freeSlot].key), key);
    return (uint16_t)freeSlot;
}

void XdeWidgetUi_InitFonts(XdeWidgetUiContext* ctx, TTF_Font* regularFont, TTF_Font* boldFont) {
    if (!ctx) {
        return;
    }
    ctx->fonts[FONT_ID_GOOGLE_SANS] = regularFont;
    ctx->fontMeta[FONT_ID_GOOGLE_SANS].used = true;
    ctx->fontMeta[FONT_ID_GOOGLE_SANS].owned = false;

    if (boldFont && boldFont != regularFont) {
        ctx->fonts[FONT_ID_GOOGLE_SANS_BOLD] = boldFont;
        ctx->fontMeta[FONT_ID_GOOGLE_SANS_BOLD].used = true;
        ctx->fontMeta[FONT_ID_GOOGLE_SANS_BOLD].owned = false;
    } else {
        TTF_Font* trueBold = WUi_OpenFontFace("/usr/share/fonts/TTF/GoogleSans-Bold.ttf", 0);
        if (!trueBold) {
            trueBold = WUi_OpenFontFace("/usr/share/fonts/inter/Inter.ttc", 14);
        }
        if (trueBold) {
            ctx->fonts[FONT_ID_GOOGLE_SANS_BOLD] = trueBold;
            ctx->fontMeta[FONT_ID_GOOGLE_SANS_BOLD].used = true;
            ctx->fontMeta[FONT_ID_GOOGLE_SANS_BOLD].owned = true;
        } else {
            ctx->fonts[FONT_ID_GOOGLE_SANS_BOLD] = regularFont;
            ctx->fontMeta[FONT_ID_GOOGLE_SANS_BOLD].used = true;
            ctx->fontMeta[FONT_ID_GOOGLE_SANS_BOLD].owned = false;
        }
    }
}

TTF_Font** XdeWidgetUi_GetFonts(XdeWidgetUiContext* ctx) {
    return ctx ? ctx->fonts : NULL;
}

static bool WUi_ReadableIcon(const char* path) {
    return path && path[0] && access(path, R_OK) == 0 && !WUi_HasExt(path, ".xpm");
}

static bool WUi_FindIconFile(XdeWidgetUiContext* ctx, const char* nameOrPath, char* outPath, size_t outSize) {
    if (!nameOrPath || !nameOrPath[0]) {
        return false;
    }
    if (nameOrPath[0] == '/') {
        if (WUi_ReadableIcon(nameOrPath)) {
            WUi_CopyStr(outPath, outSize, nameOrPath);
            return true;
        }
        return false;
    }
    char assetCand[768];
    Ui_ResolveAssetPath(nameOrPath, assetCand, sizeof(assetCand));
    if (WUi_ReadableIcon(assetCand)) {
        WUi_CopyStr(outPath, outSize, assetCand);
        return true;
    }

    const char* themes[] = {"Papirus", "Adwaita", "breeze", "hicolor"};
    const char* sizes[] = {"48x48", "32x32", "scalable", "symbolic", "64x64", "24x24", "16x16"};
    const char* cats[] = {"status", "apps", "places", "mimetypes", "devices", "actions", "categories"};
    const char* exts[] = {"svg", "png"};
    char path[1024];

    for (size_t t = 0; t < sizeof(themes) / sizeof(themes[0]); t++) {
        for (size_t s = 0; s < sizeof(sizes) / sizeof(sizes[0]); s++) {
            for (size_t c = 0; c < sizeof(cats) / sizeof(cats[0]); c++) {
                for (size_t e = 0; e < 2; e++) {
                    snprintf(path, sizeof(path), "/usr/share/icons/%s/%s/%s/%s.%s", themes[t], sizes[s], cats[c],
                             nameOrPath, exts[e]);
                    if (WUi_ReadableIcon(path)) {
                        WUi_CopyStr(outPath, outSize, path);
                        return true;
                    }
                    if (strcmp(sizes[s], "24x24") == 0) {
                        snprintf(path, sizeof(path), "/usr/share/icons/%s/%s/symbolic/%s/%s.%s", themes[t], sizes[s],
                                 cats[c], nameOrPath, exts[e]);
                        if (WUi_ReadableIcon(path)) {
                            WUi_CopyStr(outPath, outSize, path);
                            return true;
                        }
                    }
                }
            }
        }
    }
    if (ctx && ctx->appIndex) {
        if (XdeIconLookup_FindFile(ctx->appIndex, nameOrPath, nameOrPath, nameOrPath, false, outPath, outSize)) {
            return true;
        }
    }
    return false;
}

static SDL_Texture* WUi_GetIconTexture(XdeWidgetUiContext* ctx, const char* nameOrPath, int size, bool tintWhite) {
    if (!ctx || !ctx->renderer || !nameOrPath || !nameOrPath[0]) {
        return NULL;
    }
    if (size < 8) {
        size = 16;
    }
    char key[320];
    snprintf(key, sizeof(key), "%d:%d:%s", size, tintWhite ? 1 : 0, nameOrPath);
    for (int i = 0; i < ctx->iconCount; i++) {
        if (strcmp(ctx->icons[i].key, key) == 0) {
            return ctx->icons[i].tex;
        }
    }

    char path[1024] = {0};
    if (!WUi_FindIconFile(ctx, nameOrPath, path, sizeof(path))) {
        return NULL;
    }

    SDL_Surface* surf = NULL;
    if (WUi_HasExt(path, ".svg")) {
        SDL_IOStream* io = SDL_IOFromFile(path, "rb");
        if (io) {
            surf = IMG_LoadSizedSVG_IO(io, size * 2, size * 2);
            SDL_CloseIO(io);
        }
    } else {
        surf = IMG_Load(path);
    }
    if (!surf) {
        return NULL;
    }
    if (tintWhite) {
        for (int y = 0; y < surf->h; y++) {
            for (int x = 0; x < surf->w; x++) {
                Uint8 r = 0, g = 0, b = 0, a = 0;
                if (SDL_ReadSurfacePixel(surf, x, y, &r, &g, &b, &a)) {
                    SDL_WriteSurfacePixel(surf, x, y, 255, 255, 255, a);
                }
            }
        }
    }

    SDL_Texture* tex = SDL_CreateTextureFromSurface(ctx->renderer, surf);
    int w = surf->w, h = surf->h;
    SDL_DestroySurface(surf);
    if (!tex) {
        return NULL;
    }
    SDL_SetTextureScaleMode(tex, SDL_SCALEMODE_LINEAR);
    SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);

    if (ctx->iconCount >= XDE_WIDGET_ICON_CACHE_MAX) {
        if (ctx->icons[0].tex) {
            SDL_DestroyTexture(ctx->icons[0].tex);
        }
        memmove(&ctx->icons[0], &ctx->icons[1],
                sizeof(XdeWidgetIconCacheEntry) * (size_t)(XDE_WIDGET_ICON_CACHE_MAX - 1));
        ctx->iconCount = XDE_WIDGET_ICON_CACHE_MAX - 1;
    }
    XdeWidgetIconCacheEntry* ent = &ctx->icons[ctx->iconCount++];
    WUi_CopyStr(ent->key, sizeof(ent->key), key);
    ent->tex = tex;
    ent->w = w;
    ent->h = h;
    return tex;
}

XdeWidgetUiContext* XdeWidgetUi_CreateContext(SDL_Renderer* renderer) {
    XdeWidgetUiContext* ctx = calloc(1, sizeof(XdeWidgetUiContext));
    if (!ctx) {
        return NULL;
    }
    ctx->renderer = renderer;
    ctx->appIndex = XdeIconLookup_CreateIndex();
    return ctx;
}

void XdeWidgetUi_DestroyContext(XdeWidgetUiContext* ctx) {
    if (!ctx) {
        return;
    }
    for (int i = 0; i < ctx->iconCount; i++) {
        if (ctx->icons[i].tex) {
            SDL_DestroyTexture(ctx->icons[i].tex);
        }
    }
    for (int i = 0; i < XDE_WIDGET_MAX_FONTS; i++) {
        if (ctx->fontMeta[i].used && ctx->fontMeta[i].owned && ctx->fonts[i]) {
            TTF_CloseFont(ctx->fonts[i]);
            ctx->fonts[i] = NULL;
        }
    }
    XdeIconLookup_DestroyIndex(ctx->appIndex);
    free(ctx);
}

static XdeWidgetNodeType WUi_ParseType(const char* s) {
    if (!s)
        return XDE_WNODE_NONE;
    if (strcmp(s, "column") == 0)
        return XDE_WNODE_COLUMN;
    if (strcmp(s, "row") == 0)
        return XDE_WNODE_ROW;
    if (strcmp(s, "box") == 0)
        return XDE_WNODE_BOX;
    if (strcmp(s, "text") == 0)
        return XDE_WNODE_TEXT;
    if (strcmp(s, "icon") == 0 || strcmp(s, "image") == 0)
        return XDE_WNODE_ICON;
    if (strcmp(s, "button") == 0)
        return XDE_WNODE_BUTTON;
    if (strcmp(s, "switch") == 0)
        return XDE_WNODE_SWITCH;
    if (strcmp(s, "slider") == 0)
        return XDE_WNODE_SLIDER;
    if (strcmp(s, "progress") == 0)
        return XDE_WNODE_PROGRESS;
    if (strcmp(s, "spacer") == 0)
        return XDE_WNODE_SPACER;
    if (strcmp(s, "lyrics") == 0)
        return XDE_WNODE_LYRICS;
    return XDE_WNODE_NONE;
}

static int WUi_ParseAlign(const char* s, int def) {
    if (!s)
        return def;
    if (strcmp(s, "center") == 0)
        return 1;
    if (strcmp(s, "end") == 0 || strcmp(s, "right") == 0 || strcmp(s, "bottom") == 0)
        return 2;
    if (strcmp(s, "start") == 0 || strcmp(s, "left") == 0 || strcmp(s, "top") == 0)
        return 0;
    return def;
}

static XdeWidgetTransition WUi_ParseTransition(const char* s) {
    if (!s)
        return XDE_WTRANS_NONE;
    if (strcmp(s, "fade") == 0)
        return XDE_WTRANS_FADE;
    if (strcmp(s, "slide") == 0 || strcmp(s, "slide_up") == 0)
        return XDE_WTRANS_SLIDE;
    return XDE_WTRANS_NONE;
}

static void WUi_ParseSizing(const cJSON* item, bool growFlag, XdeWidgetSizeMode* mode, float* val,
                            XdeWidgetSizeMode defMode) {
    if (cJSON_IsNumber(item)) {
        *mode = XDE_WSIZE_FIXED;
        *val = (float)item->valuedouble;
        return;
    }
    if (cJSON_IsString(item)) {
        if (strcmp(item->valuestring, "grow") == 0) {
            *mode = XDE_WSIZE_GROW;
            *val = 0.0f;
            return;
        }
        if (strcmp(item->valuestring, "fit") == 0) {
            *mode = XDE_WSIZE_FIT;
            *val = 0.0f;
            return;
        }
    }
    *mode = growFlag ? XDE_WSIZE_GROW : defMode;
    *val = 0.0f;
}

static XdeWidgetControlState* WUi_FindOrAllocControl(XdeWidgetTree* tree, const char* id, bool create) {
    if (!tree || !id || !id[0]) {
        return NULL;
    }
    for (int i = 0; i < tree->controlCount; i++) {
        if (strcmp(tree->controls[i].id, id) == 0) {
            return &tree->controls[i];
        }
    }
    if (!create || tree->controlCount >= XDE_WIDGET_MAX_CONTROLS) {
        return NULL;
    }
    XdeWidgetControlState* c = &tree->controls[tree->controlCount++];
    memset(c, 0, sizeof(*c));
    c->textAnim = 1.0f;
    WUi_CopyStr(c->id, sizeof(c->id), id);
    return c;
}

static void WUi_SyncControlFromNode(XdeWidgetTree* tree, const XdeWidgetNode* n) {
    if (!n->id[0]) {
        return;
    }
    if (n->type == XDE_WNODE_SWITCH || n->type == XDE_WNODE_SLIDER || n->type == XDE_WNODE_BUTTON ||
        n->type == XDE_WNODE_PROGRESS || n->type == XDE_WNODE_TEXT || n->type == XDE_WNODE_LYRICS || n->clickable ||
        n->animate || n->transition != XDE_WTRANS_NONE) {
        XdeWidgetControlState* c = WUi_FindOrAllocControl(tree, n->id, true);
        if (!c) {
            return;
        }
        if (n->type == XDE_WNODE_SWITCH) {
            c->sw.checked = n->checked;
            if (!c->sw.initialized) {
                c->sw.toggleProgress = n->checked ? 1.0f : 0.0f;
                c->sw.initialized = true;
            }
        } else if (n->type == XDE_WNODE_SLIDER && !c->sl.dragging) {
            double span = n->maxVal - n->minVal;
            double norm = (span > 1e-6) ? ((n->value - n->minVal) / span) : n->value;
            if (norm < 0.0)
                norm = 0.0;
            if (norm > 1.0)
                norm = 1.0;
            c->sl.value = (float)norm;
        } else if (n->type == XDE_WNODE_TEXT) {
            if (!c->textInit) {
                c->textInit = true;
                WUi_CopyStr(c->curText, sizeof(c->curText), n->text);
                c->prevText[0] = '\0';
                c->textAnim = 1.0f;
            } else if (strcmp(c->curText, n->text) != 0) {
                if (n->transition != XDE_WTRANS_NONE) {
                    WUi_CopyStr(c->prevText, sizeof(c->prevText), c->curText);
                    WUi_CopyStr(c->curText, sizeof(c->curText), n->text);
                    c->textAnim = 0.0f;
                } else {
                    WUi_CopyStr(c->curText, sizeof(c->curText), n->text);
                    c->textAnim = 1.0f;
                }
            }
        } else if (n->type == XDE_WNODE_PROGRESS && !c->progInit) {
            double span = n->maxVal - n->minVal;
            double norm = (span > 1e-6) ? ((n->value - n->minVal) / span) : n->value;
            if (norm < 0.0)
                norm = 0.0;
            if (norm > 1.0)
                norm = 1.0;
            c->progInit = true;
            c->curProg = (float)norm;
        }
    }
}

static void WUi_LoadLyricsLines(XdeWidgetTree* tree, const cJSON* linesArray) {
    if (!tree) {
        return;
    }
    tree->lyricsCount = 0;
    if (!cJSON_IsArray(linesArray)) {
        return;
    }
    const cJSON* item = NULL;
    cJSON_ArrayForEach(item, linesArray) {
        if (tree->lyricsCount >= XDE_WIDGET_MAX_LYRICS) {
            break;
        }
        if (cJSON_IsString(item)) {
            WUi_CopyStr(tree->lyricsLines[tree->lyricsCount], sizeof(tree->lyricsLines[0]), item->valuestring);
            tree->lyricsCount++;
        }
    }
}

static bool WUi_ValidSize(const cJSON* value) {
    return cJSON_IsNumber(value) && value->valuedouble >= 0 && value->valuedouble <= UINT16_MAX;
}

static int WUi_ParseNode(XdeWidgetTree* tree, const cJSON* obj, bool defaultWrap) {
    if (!cJSON_IsObject(obj) || tree->nodeCount >= XDE_WIDGET_MAX_NODES) {
        return -1;
    }
    const cJSON* typeItem = cJSON_GetObjectItemCaseSensitive(obj, "type");
    XdeWidgetNodeType type = WUi_ParseType(cJSON_IsString(typeItem) ? typeItem->valuestring : NULL);
    if (type == XDE_WNODE_NONE) {
        return -1;
    }

    int idx = tree->nodeCount++;
    XdeWidgetNode* n = &tree->nodes[idx];
    memset(n, 0, sizeof(*n));
    n->type = type;
    n->visible = true;
    n->gap = (type == XDE_WNODE_LYRICS) ? 10.0f : 6.0f;
    n->fontSize = (type == XDE_WNODE_LYRICS) ? 24.0f : 13.0f;
    n->mutedFontSize = 18.0f;
    n->iconSize = 18.0f;
    n->wrapWords = defaultWrap;
    n->maxLines = (type == XDE_WNODE_LYRICS) ? 2 : 0;
    n->textAlign = (type == XDE_WNODE_LYRICS) ? 1 : 0;
    n->minVal = 0.0;
    n->maxVal = 1.0;

    const cJSON* idItem = cJSON_GetObjectItemCaseSensitive(obj, "id");
    if (cJSON_IsString(idItem)) {
        WUi_CopyStr(n->id, sizeof(n->id), idItem->valuestring);
    }
    const cJSON* visItem = cJSON_GetObjectItemCaseSensitive(obj, "visible");
    if (cJSON_IsBool(visItem)) {
        n->visible = cJSON_IsTrue(visItem);
    }
    const cJSON* clickItem = cJSON_GetObjectItemCaseSensitive(obj, "clickable");
    if (cJSON_IsBool(clickItem)) {
        n->clickable = cJSON_IsTrue(clickItem);
    }
    const cJSON* clipItem = cJSON_GetObjectItemCaseSensitive(obj, "clip");
    if (cJSON_IsBool(clipItem)) {
        n->clip = cJSON_IsTrue(clipItem);
    }
    const cJSON* animItem = cJSON_GetObjectItemCaseSensitive(obj, "animate");
    if (cJSON_IsBool(animItem)) {
        n->animate = cJSON_IsTrue(animItem);
    }

    const cJSON* growItem = cJSON_GetObjectItemCaseSensitive(obj, "grow");
    bool growFlag = cJSON_IsBool(growItem) && cJSON_IsTrue(growItem);
    XdeWidgetSizeMode defW = (type == XDE_WNODE_SPACER) ? XDE_WSIZE_GROW : XDE_WSIZE_FIT;
    WUi_ParseSizing(cJSON_GetObjectItemCaseSensitive(obj, "width"), growFlag, &n->widthMode, &n->widthVal, defW);
    WUi_ParseSizing(cJSON_GetObjectItemCaseSensitive(obj, "height"), false, &n->heightMode, &n->heightVal,
                    XDE_WSIZE_FIT);

    const cJSON* mwItem = cJSON_GetObjectItemCaseSensitive(obj, "maxWidth");
    if (cJSON_IsNumber(mwItem)) {
        n->maxWidth = (float)mwItem->valuedouble;
    }
    const cJSON* mhItem = cJSON_GetObjectItemCaseSensitive(obj, "maxHeight");
    if (cJSON_IsNumber(mhItem)) {
        n->maxHeight = (float)mhItem->valuedouble;
    }
    const cJSON* gapItem = cJSON_GetObjectItemCaseSensitive(obj, "gap");
    if (gapItem) {
        if (!WUi_ValidSize(gapItem)) {
            return -2;
        }
        n->gap = (float)gapItem->valuedouble;
    }

    const cJSON* padItem = cJSON_GetObjectItemCaseSensitive(obj, "padding");
    if (padItem) {
        uint16_t padding[4];
        for (int i = 0; i < 4; ++i) {
            const cJSON* value = cJSON_IsArray(padItem) ? cJSON_GetArrayItem(padItem, i) : padItem;
            if (!WUi_ValidSize(value)) {
                return -2;
            }
            padding[i] = (uint16_t)value->valuedouble;
        }
        n->padL = padding[0];
        n->padR = padding[1];
        n->padT = padding[2];
        n->padB = padding[3];
    } else if (type == XDE_WNODE_BUTTON) {
        n->padL = n->padR = 10;
        n->padT = n->padB = 5;
    }

    const cJSON* alignItem = cJSON_GetObjectItemCaseSensitive(obj, "align");
    if (cJSON_IsString(alignItem)) {
        int a = WUi_ParseAlign(alignItem->valuestring, 0);
        n->alignX = a;
        n->alignY = a;
    }
    const cJSON* axItem = cJSON_GetObjectItemCaseSensitive(obj, "alignX");
    if (cJSON_IsString(axItem)) {
        n->alignX = WUi_ParseAlign(axItem->valuestring, n->alignX);
    }
    const cJSON* ayItem = cJSON_GetObjectItemCaseSensitive(obj, "alignY");
    if (cJSON_IsString(ayItem)) {
        n->alignY = WUi_ParseAlign(ayItem->valuestring, n->alignY);
    }
    if (type == XDE_WNODE_ROW && !ayItem && !alignItem) {
        n->alignY = 1;
    }
    if (type == XDE_WNODE_BUTTON && !axItem && !ayItem && !alignItem) {
        n->alignX = 1;
        n->alignY = 1;
    }

    const cJSON* bgItem = cJSON_GetObjectItemCaseSensitive(obj, "bg");
    if (cJSON_IsString(bgItem)) {
        WUi_CopyStr(n->bgSpec, sizeof(n->bgSpec), bgItem->valuestring);
        n->hasBg = true;
    }
    const cJSON* colItem = cJSON_GetObjectItemCaseSensitive(obj, "color");
    if (cJSON_IsString(colItem)) {
        WUi_CopyStr(n->colorSpec, sizeof(n->colorSpec), colItem->valuestring);
        n->hasColor = true;
    }
    const cJSON* mcolItem = cJSON_GetObjectItemCaseSensitive(obj, "mutedColor");
    if (cJSON_IsString(mcolItem)) {
        WUi_CopyStr(n->mutedColorSpec, sizeof(n->mutedColorSpec), mcolItem->valuestring);
        n->hasMutedColor = true;
    }
    const cJSON* borderItem = cJSON_GetObjectItemCaseSensitive(obj, "border");
    if (cJSON_IsString(borderItem)) {
        WUi_CopyStr(n->borderSpec, sizeof(n->borderSpec), borderItem->valuestring);
        n->hasBorder = true;
    }
    const cJSON* radItem = cJSON_GetObjectItemCaseSensitive(obj, "radius");
    if (cJSON_IsNumber(radItem)) {
        n->radius = (float)radItem->valuedouble;
        n->hasRadius = true;
    }
    const cJSON* mutedItem = cJSON_GetObjectItemCaseSensitive(obj, "muted");
    if (cJSON_IsBool(mutedItem)) {
        n->muted = cJSON_IsTrue(mutedItem);
    }

    const cJSON* textItem = cJSON_GetObjectItemCaseSensitive(obj, "text");
    if (!textItem) {
        textItem = cJSON_GetObjectItemCaseSensitive(obj, "label");
    }
    if (cJSON_IsString(textItem)) {
        WUi_CopyStr(n->text, sizeof(n->text), textItem->valuestring);
    }
    const cJSON* sizeItem = cJSON_GetObjectItemCaseSensitive(obj, "size");
    if (sizeItem && !WUi_ValidSize(sizeItem)) {
        return -2;
    }
    if (cJSON_IsNumber(sizeItem)) {
        n->fontSize = (float)sizeItem->valuedouble;
        n->iconSize = (float)sizeItem->valuedouble;
        if (type == XDE_WNODE_SPACER) {
            n->widthMode = XDE_WSIZE_FIXED;
            n->widthVal = (float)sizeItem->valuedouble;
            n->heightMode = XDE_WSIZE_FIXED;
            n->heightVal = (float)sizeItem->valuedouble;
        }
    }
    const cJSON* wrapItem = cJSON_GetObjectItemCaseSensitive(obj, "wrap");
    if (cJSON_IsString(wrapItem)) {
        n->wrapWords = (strcmp(wrapItem->valuestring, "none") != 0);
    }
    const cJSON* ellItem = cJSON_GetObjectItemCaseSensitive(obj, "ellipsis");
    if (cJSON_IsBool(ellItem)) {
        n->ellipsis = cJSON_IsTrue(ellItem);
    } else if (!n->wrapWords && type == XDE_WNODE_TEXT) {
        n->ellipsis = true;
    }
    const cJSON* mlItem = cJSON_GetObjectItemCaseSensitive(obj, "maxLines");
    if (cJSON_IsNumber(mlItem)) {
        n->maxLines = (int)mlItem->valuedouble;
    }
    const cJSON* boldItem = cJSON_GetObjectItemCaseSensitive(obj, "bold");
    if (cJSON_IsBool(boldItem)) {
        n->bold = cJSON_IsTrue(boldItem);
    }
    const cJSON* taItem = cJSON_GetObjectItemCaseSensitive(obj, "textAlign");
    if (!taItem) {
        taItem = alignItem;
    }
    if (cJSON_IsString(taItem)) {
        n->textAlign = WUi_ParseAlign(taItem->valuestring, 0);
    }
    const cJSON* fontItem = cJSON_GetObjectItemCaseSensitive(obj, "font");
    if (cJSON_IsString(fontItem)) {
        WUi_CopyStr(n->fontFamily, sizeof(n->fontFamily), fontItem->valuestring);
    }
    const cJSON* weightItem = cJSON_GetObjectItemCaseSensitive(obj, "weight");
    if (cJSON_IsString(weightItem)) {
        WUi_CopyStr(n->fontWeight, sizeof(n->fontWeight), weightItem->valuestring);
    }
    const cJSON* transItem = cJSON_GetObjectItemCaseSensitive(obj, "transition");
    if (cJSON_IsString(transItem)) {
        n->transition = WUi_ParseTransition(transItem->valuestring);
    }
    const cJSON* mszItem = cJSON_GetObjectItemCaseSensitive(obj, "mutedSize");
    if (mszItem && !WUi_ValidSize(mszItem)) {
        return -2;
    }
    if (cJSON_IsNumber(mszItem)) {
        n->mutedFontSize = (float)mszItem->valuedouble;
    }
    if (type == XDE_WNODE_LYRICS) {
        const cJSON* linesItem = cJSON_GetObjectItemCaseSensitive(obj, "lines");
        if (cJSON_IsArray(linesItem)) {
            WUi_LoadLyricsLines(tree, linesItem);
        }
        const cJSON* activeItem = cJSON_GetObjectItemCaseSensitive(obj, "active");
        if (cJSON_IsNumber(activeItem)) {
            tree->lyricsActive = (int)activeItem->valuedouble;
        }
    }

    const cJSON* iconItem = cJSON_GetObjectItemCaseSensitive(obj, "icon");
    if (!iconItem) {
        iconItem = cJSON_GetObjectItemCaseSensitive(obj, "name");
    }
    if (!iconItem) {
        iconItem = cJSON_GetObjectItemCaseSensitive(obj, "path");
    }
    if (cJSON_IsString(iconItem)) {
        WUi_CopyStr(n->iconName, sizeof(n->iconName), iconItem->valuestring);
    }
    const cJSON* tintItem = cJSON_GetObjectItemCaseSensitive(obj, "tint");
    if (cJSON_IsBool(tintItem)) {
        n->tintIcon = cJSON_IsTrue(tintItem);
    }

    const cJSON* chkItem = cJSON_GetObjectItemCaseSensitive(obj, "checked");
    if (cJSON_IsBool(chkItem)) {
        n->checked = cJSON_IsTrue(chkItem);
    }
    const cJSON* minItem = cJSON_GetObjectItemCaseSensitive(obj, "min");
    if (cJSON_IsNumber(minItem)) {
        n->minVal = minItem->valuedouble;
    }
    const cJSON* maxItem = cJSON_GetObjectItemCaseSensitive(obj, "max");
    if (cJSON_IsNumber(maxItem)) {
        n->maxVal = maxItem->valuedouble;
    }
    const cJSON* valItem = cJSON_GetObjectItemCaseSensitive(obj, "value");
    if (cJSON_IsNumber(valItem)) {
        n->value = valItem->valuedouble;
    }

    const cJSON* children = cJSON_GetObjectItemCaseSensitive(obj, "children");
    if (cJSON_IsArray(children)) {
        const cJSON* child = NULL;
        cJSON_ArrayForEach(child, children) {
            if (n->childCount >= XDE_WIDGET_MAX_CHILDREN) {
                break;
            }
            int cidx = WUi_ParseNode(tree, child, defaultWrap);
            if (cidx == -2) {
                return -2;
            }
            if (cidx >= 0) {
                n->childIndices[n->childCount++] = cidx;
            }
        }
    }

    return idx;
}

void XdeWidgetTree_Init(XdeWidgetTree* tree) {
    if (!tree) {
        return;
    }
    memset(tree, 0, sizeof(*tree));
    tree->rootIdx = -1;
}

bool XdeWidgetTree_LoadFromJson(XdeWidgetTree* tree, const cJSON* rootJson, bool defaultWrap) {
    if (!tree || !cJSON_IsObject(rootJson)) {
        return false;
    }
    XdeWidgetTree* next = malloc(sizeof(*next));
    if (!next) {
        return false;
    }
    *next = *tree;
    next->nodeCount = 0;
    next->controlCount = 0;
    next->rootIdx = WUi_ParseNode(next, rootJson, defaultWrap);
    if (next->rootIdx < 0) {
        free(next);
        return false;
    }
    for (int i = 0; i < next->nodeCount; ++i) {
        const XdeWidgetNode* node = &next->nodes[i];
        const char* id = node->id;
        if (!*id && node->type == XDE_WNODE_LYRICS) {
            id = "__lyrics";
        }
        XdeWidgetControlState* previous = WUi_FindOrAllocControl(tree, id, false);
        if (previous) {
            XdeWidgetControlState* current = WUi_FindOrAllocControl(next, id, true);
            if (current) {
                *current = *previous;
            }
        }
        WUi_SyncControlFromNode(next, node);
    }
    *tree = *next;
    free(next);
    return true;
}

bool XdeWidgetTree_ApplyPatch(XdeWidgetTree* tree, const cJSON* patchArray) {
    if (!tree || !cJSON_IsArray(patchArray)) {
        return false;
    }
    bool changed = false;
    const cJSON* p = NULL;
    cJSON_ArrayForEach(p, patchArray) {
        const cJSON* idItem = cJSON_GetObjectItemCaseSensitive(p, "id");
        if (!cJSON_IsString(idItem) || !idItem->valuestring[0]) {
            continue;
        }
        const char* tid = idItem->valuestring;
        for (int i = 0; i < tree->nodeCount; i++) {
            XdeWidgetNode* n = &tree->nodes[i];
            if (strcmp(n->id, tid) != 0) {
                continue;
            }
            const cJSON* v = NULL;
            if ((v = cJSON_GetObjectItemCaseSensitive(p, "text")) && cJSON_IsString(v)) {
                WUi_CopyStr(n->text, sizeof(n->text), v->valuestring);
                WUi_SyncControlFromNode(tree, n);
                changed = true;
            }
            if ((v = cJSON_GetObjectItemCaseSensitive(p, "label")) && cJSON_IsString(v)) {
                WUi_CopyStr(n->text, sizeof(n->text), v->valuestring);
                WUi_SyncControlFromNode(tree, n);
                changed = true;
            }
            if ((v = cJSON_GetObjectItemCaseSensitive(p, "value")) && cJSON_IsNumber(v)) {
                n->value = v->valuedouble;
                WUi_SyncControlFromNode(tree, n);
                changed = true;
            }
            if ((v = cJSON_GetObjectItemCaseSensitive(p, "checked")) && cJSON_IsBool(v)) {
                n->checked = cJSON_IsTrue(v);
                WUi_SyncControlFromNode(tree, n);
                changed = true;
            }
            if ((v = cJSON_GetObjectItemCaseSensitive(p, "visible")) && cJSON_IsBool(v)) {
                n->visible = cJSON_IsTrue(v);
                changed = true;
            }
            if ((v = cJSON_GetObjectItemCaseSensitive(p, "color")) && cJSON_IsString(v)) {
                WUi_CopyStr(n->colorSpec, sizeof(n->colorSpec), v->valuestring);
                n->hasColor = true;
                changed = true;
            }
            if ((v = cJSON_GetObjectItemCaseSensitive(p, "mutedColor")) && cJSON_IsString(v)) {
                WUi_CopyStr(n->mutedColorSpec, sizeof(n->mutedColorSpec), v->valuestring);
                n->hasMutedColor = true;
                changed = true;
            }
            if ((v = cJSON_GetObjectItemCaseSensitive(p, "lines")) && cJSON_IsArray(v)) {
                WUi_LoadLyricsLines(tree, v);
                if (n->id[0]) {
                    XdeWidgetControlState* c = WUi_FindOrAllocControl(tree, n->id, false);
                    if (c) {
                        c->lyricsInit = false;
                    }
                }
                changed = true;
            }
            if ((v = cJSON_GetObjectItemCaseSensitive(p, "active")) && cJSON_IsNumber(v)) {
                tree->lyricsActive = (int)v->valuedouble;
                changed = true;
            }
            if ((v = cJSON_GetObjectItemCaseSensitive(p, "bg")) && cJSON_IsString(v)) {
                WUi_CopyStr(n->bgSpec, sizeof(n->bgSpec), v->valuestring);
                n->hasBg = true;
                changed = true;
            }
            if ((v = cJSON_GetObjectItemCaseSensitive(p, "border")) && cJSON_IsString(v)) {
                WUi_CopyStr(n->borderSpec, sizeof(n->borderSpec), v->valuestring);
                n->hasBorder = true;
                changed = true;
            }
            if ((v = cJSON_GetObjectItemCaseSensitive(p, "icon")) && cJSON_IsString(v)) {
                WUi_CopyStr(n->iconName, sizeof(n->iconName), v->valuestring);
                changed = true;
            }
            if ((v = cJSON_GetObjectItemCaseSensitive(p, "path")) && cJSON_IsString(v)) {
                WUi_CopyStr(n->iconName, sizeof(n->iconName), v->valuestring);
                changed = true;
            }
        }
    }
    return changed;
}

static void WUi_FitSingleLineEllipsis(TTF_Font* font, float fontSize, const char* src, float maxW, char* out,
                                      size_t outSize) {
    if (!out || outSize == 0) {
        return;
    }
    out[0] = '\0';
    if (!src || !src[0]) {
        return;
    }
    if (!font || maxW <= 4.0f) {
        WUi_CopyStr(out, outSize, src);
        return;
    }
    TTF_SetFontSize(font, fontSize);
    size_t len = strlen(src);
    int w = 0, h = 0;
    if (TTF_GetStringSize(font, src, len, &w, &h) && (float)w <= maxW) {
        WUi_CopyStr(out, outSize, src);
        return;
    }
    int ellW = 0, ellH = 0;
    TTF_GetStringSize(font, "...", 3, &ellW, &ellH);
    float budget = maxW - (float)ellW;
    if (budget < 1.0f) {
        WUi_CopyStr(out, outSize, "...");
        return;
    }
    size_t fit = len;
    while (fit > 0) {
        fit = WUi_Utf8PrevOffset(src, fit);
        if (fit == 0) {
            break;
        }
        if (TTF_GetStringSize(font, src, fit, &w, &h) && (float)w <= budget) {
            break;
        }
    }
    if (fit >= outSize - 4) {
        fit = outSize - 4;
    }
    memcpy(out, src, fit);
    memcpy(out + fit, "...", 4);
}

static void WUi_FitMaxLines(TTF_Font* font, float fontSize, const char* src, float maxW, int maxLines, char* out,
                            size_t outSize) {
    if (!out || outSize == 0) {
        return;
    }
    out[0] = '\0';
    if (!src || !src[0]) {
        return;
    }
    if (!font || maxW <= 12.0f || maxLines <= 0) {
        WUi_CopyStr(out, outSize, src);
        return;
    }
    if (maxLines == 1) {
        WUi_FitSingleLineEllipsis(font, fontSize, src, maxW, out, outSize);
        return;
    }

    TTF_SetFontSize(font, fontSize);
    size_t len = strlen(src);
    size_t pos = 0;
    size_t outPos = 0;

    for (int lineIdx = 0; lineIdx < maxLines && pos < len; lineIdx++) {
        while (pos < len && src[pos] == ' ') {
            pos++;
        }
        if (pos >= len) {
            break;
        }
        const char* rem = src + pos;
        size_t remLen = len - pos;

        if (lineIdx == maxLines - 1) {
            char tail[512];
            WUi_FitSingleLineEllipsis(font, fontSize, rem, maxW, tail, sizeof(tail));
            size_t tlen = strlen(tail);
            if (outPos + (outPos > 0 ? 1 : 0) + tlen + 1 <= outSize) {
                if (outPos > 0) {
                    out[outPos++] = '\n';
                }
                memcpy(out + outPos, tail, tlen);
                outPos += tlen;
            }
            out[outPos] = '\0';
            return;
        }

        int w = 0, h = 0;
        if (TTF_GetStringSize(font, rem, remLen, &w, &h) && (float)w <= maxW) {
            if (outPos + (outPos > 0 ? 1 : 0) + remLen + 1 <= outSize) {
                if (outPos > 0) {
                    out[outPos++] = '\n';
                }
                memcpy(out + outPos, rem, remLen);
                outPos += remLen;
            }
            out[outPos] = '\0';
            return;
        }

        size_t fit = remLen;
        while (fit > 0) {
            fit = WUi_Utf8PrevOffset(rem, fit);
            if (fit == 0) {
                break;
            }
            if (TTF_GetStringSize(font, rem, fit, &w, &h) && (float)w <= maxW) {
                break;
            }
        }
        if (fit == 0) {
            fit = 1;
        }
        size_t split = fit;
        for (size_t k = fit; k > 0; k--) {
            if (rem[k - 1] == ' ') {
                split = k - 1;
                break;
            }
        }
        if (split == 0) {
            split = fit;
        }
        if (outPos + (outPos > 0 ? 1 : 0) + split + 1 <= outSize) {
            if (outPos > 0) {
                out[outPos++] = '\n';
            }
            memcpy(out + outPos, rem, split);
            outPos += split;
        }
        pos += split;
    }
    out[outPos] = '\0';
}

static Clay_SizingAxis WUi_ToClayAxis(XdeWidgetSizeMode mode, float val, float maxVal) {
    if (mode == XDE_WSIZE_FIXED) {
        return CLAY_SIZING_FIXED(val);
    }
    if (mode == XDE_WSIZE_GROW) {
        if (maxVal > 0.0f) {
            return CLAY_SIZING_GROW(0, maxVal);
        }
        return CLAY_SIZING_GROW(0);
    }
    if (maxVal > 0.0f) {
        return CLAY_SIZING_FIT(0, maxVal);
    }
    return CLAY_SIZING_FIT(0);
}

static Clay_LayoutAlignmentX WUi_AlignX(int a) {
    if (a == 1)
        return CLAY_ALIGN_X_CENTER;
    if (a == 2)
        return CLAY_ALIGN_X_RIGHT;
    return CLAY_ALIGN_X_LEFT;
}

static Clay_LayoutAlignmentY WUi_AlignY(int a) {
    if (a == 1)
        return CLAY_ALIGN_Y_CENTER;
    if (a == 2)
        return CLAY_ALIGN_Y_BOTTOM;
    return CLAY_ALIGN_Y_TOP;
}

static int WUi_CountNewlines(const char* s) {
    int lines = 1;
    for (int i = 0; s && s[i]; i++) {
        if (s[i] == '\n') {
            lines++;
        }
    }
    return lines;
}

static void WUi_RenderNode(XdeWidgetUiContext* ctx, XdeWidgetTree* tree, int nodeIdx, const char* widgetId,
                           uint32_t salt, float availW, UiMouseState mouse, bool compactPanelMode,
                           bool* outInteracted, XdeWidgetEventFn onEvent, void* userdata) {
    if (nodeIdx < 0 || nodeIdx >= tree->nodeCount) {
        return;
    }
    XdeWidgetNode* n = &tree->nodes[nodeIdx];
    if (!n->visible) {
        return;
    }

    uint32_t cid = salt + (uint32_t)nodeIdx;
    Clay_ElementId elemId = CLAY_IDI("XdeWNode", cid);
    float dt = Ui_ClampDt(mouse.deltaTime);

    switch (n->type) {
    case XDE_WNODE_SPACER: {
        CLAY(elemId, {.layout = {.sizing = {WUi_ToClayAxis(n->widthMode, n->widthVal, n->maxWidth),
                                            WUi_ToClayAxis(n->heightMode, n->heightVal, n->maxHeight)}}}) {
        }
        break;
    }
    case XDE_WNODE_TEXT: {
        Clay_Color defCol = n->muted ? WUi_ResolveColor("theme:muted", true, mouse.theme, UI_DARK(MUTED))
                                     : WUi_ResolveColor("theme:text", true, mouse.theme, UI_DARK(TEXT));
        Clay_Color targetCol = WUi_ResolveColor(n->colorSpec, n->hasColor, mouse.theme, defCol);
        XdeWidgetControlState* c = n->id[0] ? WUi_FindOrAllocControl(tree, n->id, n->animate || n->transition != XDE_WTRANS_NONE)
                                            : NULL;

        Clay_Color col = targetCol;
        if (n->animate && c) {
            c->colorAnimating = false;
            if (!c->colorInit) {
                c->colorInit = true;
                c->curColor = targetCol;
            } else if (!WUi_ColorsClose(c->curColor, targetCol)) {
                c->curColor = WUi_DampColor(c->curColor, targetCol, 8.0f, dt);
                if (!WUi_ColorsClose(c->curColor, targetCol)) {
                    c->colorAnimating = true;
                }
            } else {
                c->curColor = targetCol;
            }
            col = c->curColor;
        }

        uint16_t fontId = WUi_ResolveFontId(ctx, n->fontFamily, n->fontWeight, n->bold);
        TTF_Font* font = (ctx && fontId < XDE_WIDGET_MAX_FONTS) ? ctx->fonts[fontId] : NULL;
        float sz = (compactPanelMode && n->fontSize > 14.0f) ? 14.0f : n->fontSize;
        Clay_TextAlignment tAlign = CLAY_TEXT_ALIGN_LEFT;
        if (n->textAlign == 1) {
            tAlign = CLAY_TEXT_ALIGN_CENTER;
        } else if (n->textAlign == 2) {
            tAlign = CLAY_TEXT_ALIGN_RIGHT;
        }

        float textMaxW = availW;
        if (n->maxWidth > 0.0f && (textMaxW <= 0.0f || n->maxWidth < textMaxW)) {
            textMaxW = n->maxWidth;
        }
        if (n->widthMode == XDE_WSIZE_FIXED && n->widthVal > 0.0f) {
            textMaxW = n->widthVal;
        }

        const char* curRaw = (c && c->textInit) ? c->curText : n->text;
        char* outCur = tree->renderTextBuf[nodeIdx];
        if (!n->wrapWords || n->ellipsis) {
            WUi_FitSingleLineEllipsis(font, sz, curRaw, textMaxW, outCur, sizeof(tree->renderTextBuf[nodeIdx]));
        } else if (n->maxLines > 0) {
            WUi_FitMaxLines(font, sz, curRaw, textMaxW, n->maxLines, outCur, sizeof(tree->renderTextBuf[nodeIdx]));
        } else {
            WUi_CopyStr(outCur, sizeof(tree->renderTextBuf[nodeIdx]), curRaw);
        }

        if (c && n->transition != XDE_WTRANS_NONE && c->textAnim < 0.999f) {
            c->textAnim = Ui_StepTowards(c->textAnim, 1.0f, dt / 0.38f);
            float ease = Ui_EaseOutCubic(c->textAnim);
            float slideDist = (n->transition == XDE_WTRANS_SLIDE) ? 20.0f : 0.0f;

            char* outPrev = tree->prevRenderTextBuf[nodeIdx];
            if (!n->wrapWords || n->ellipsis) {
                WUi_FitSingleLineEllipsis(font, sz, c->prevText, textMaxW, outPrev,
                                          sizeof(tree->prevRenderTextBuf[nodeIdx]));
            } else if (n->maxLines > 0) {
                WUi_FitMaxLines(font, sz, c->prevText, textMaxW, n->maxLines, outPrev,
                                sizeof(tree->prevRenderTextBuf[nodeIdx]));
            } else {
                WUi_CopyStr(outPrev, sizeof(tree->prevRenderTextBuf[nodeIdx]), c->prevText);
            }

            int lineH = (int)ceilf(sz * 1.32f);
            if (font) {
                TTF_SetFontSize(font, sz);
                int fh = TTF_GetFontHeight(font);
                if (fh > 0) {
                    lineH = fh;
                }
            }
            int lineCnt = WUi_CountNewlines(outCur);
            float boxH = (float)(lineH * lineCnt);
            Clay_ElementData tdata = Clay_GetElementData(elemId);
            float boxW = (tdata.found && tdata.boundingBox.width > 1.0f) ? tdata.boundingBox.width : textMaxW;
            Clay_SizingAxis wAxis = (n->widthMode == XDE_WSIZE_FIXED)
                                        ? CLAY_SIZING_FIXED(n->widthVal)
                                        : ((n->widthMode == XDE_WSIZE_GROW || n->textAlign != 0) ? CLAY_SIZING_GROW(0)
                                                                                                 : CLAY_SIZING_FIT(0));
            Clay_SizingAxis floatW =
                (n->widthMode == XDE_WSIZE_FIXED)
                    ? CLAY_SIZING_FIXED(n->widthVal)
                    : ((boxW > 1.0f && (n->widthMode == XDE_WSIZE_GROW || n->textAlign != 0)) ? CLAY_SIZING_FIXED(boxW)
                                                                                              : CLAY_SIZING_FIT(0));
            Clay_FloatingAttachPointType ap = CLAY_ATTACH_POINT_LEFT_CENTER;
            if (n->textAlign == 1) {
                ap = CLAY_ATTACH_POINT_CENTER_CENTER;
            } else if (n->textAlign == 2) {
                ap = CLAY_ATTACH_POINT_RIGHT_CENTER;
            }

            Clay_Color prevCol = {col.r, col.g, col.b, col.a * (1.0f - ease)};
            Clay_Color nextCol = {col.r, col.g, col.b, col.a * ease};

            CLAY(elemId, {.layout = {.sizing = {wAxis, CLAY_SIZING_FIXED(boxH)}}}) {
                if (outPrev[0]) {
                    CLAY(CLAY_IDI("XdeWTPrev", cid),
                         {.layout = {.sizing = {floatW, CLAY_SIZING_FIT(0)},
                                     .childAlignment = {.x = WUi_AlignX(n->textAlign), .y = CLAY_ALIGN_Y_CENTER}},
                          .floating = {.attachTo = CLAY_ATTACH_TO_PARENT,
                                       .attachPoints = {.element = ap, .parent = ap},
                                       .offset = {0.0f, -slideDist * ease},
                                       .zIndex = 20,
                                       .pointerCaptureMode = CLAY_POINTER_CAPTURE_MODE_PASSTHROUGH,
                                       .clipTo = CLAY_CLIP_TO_NONE}}) {
                        CLAY_TEXT(WUi_DynStr(outPrev),
                                  CLAY_TEXT_CONFIG({.fontId = fontId,
                                                    .fontSize = (uint16_t)sz,
                                                    .textColor = prevCol,
                                                    .wrapMode = n->wrapWords ? CLAY_TEXT_WRAP_WORDS : CLAY_TEXT_WRAP_NONE,
                                                    .textAlignment = tAlign}));
                    }
                }
                CLAY(CLAY_IDI("XdeWTCur", cid),
                     {.layout = {.sizing = {floatW, CLAY_SIZING_FIT(0)},
                                 .childAlignment = {.x = WUi_AlignX(n->textAlign), .y = CLAY_ALIGN_Y_CENTER}},
                      .floating = {.attachTo = CLAY_ATTACH_TO_PARENT,
                                   .attachPoints = {.element = ap, .parent = ap},
                                   .offset = {0.0f, slideDist * (1.0f - ease)},
                                   .zIndex = 20,
                                   .pointerCaptureMode = CLAY_POINTER_CAPTURE_MODE_PASSTHROUGH,
                                   .clipTo = CLAY_CLIP_TO_NONE}}) {
                    CLAY_TEXT(WUi_DynStr(outCur),
                              CLAY_TEXT_CONFIG({.fontId = fontId,
                                                .fontSize = (uint16_t)sz,
                                                .textColor = nextCol,
                                                .wrapMode = n->wrapWords ? CLAY_TEXT_WRAP_WORDS : CLAY_TEXT_WRAP_NONE,
                                                .textAlignment = tAlign}));
                }
            }
        } else {
            CLAY_TEXT(WUi_DynStr(outCur),
                      CLAY_TEXT_CONFIG({.fontId = fontId,
                                        .fontSize = (uint16_t)sz,
                                        .textColor = col,
                                        .wrapMode = n->wrapWords ? CLAY_TEXT_WRAP_WORDS : CLAY_TEXT_WRAP_NONE,
                                        .textAlignment = tAlign}));
        }
        break;
    }
    case XDE_WNODE_ICON: {
        int isz = (int)SDL_roundf(n->iconSize);
        if (isz < 8) {
            isz = 16;
        }
        SDL_Texture* tex = WUi_GetIconTexture(ctx, n->iconName, isz, n->tintIcon || n->hasColor);
        if (tex) {
            if (n->tintIcon || n->hasColor) {
                Clay_Color tc = WUi_ResolveColor(n->colorSpec, n->hasColor, mouse.theme,
                                                 WUi_ResolveColor("theme:text", true, mouse.theme,
                                                                  UI_DARK(TEXT)));
                SDL_SetTextureColorMod(tex, (Uint8)tc.r, (Uint8)tc.g, (Uint8)tc.b);
                SDL_SetTextureAlphaMod(tex, (Uint8)tc.a);
            } else {
                SDL_SetTextureColorMod(tex, 255, 255, 255);
                SDL_SetTextureAlphaMod(tex, 255);
            }
            CLAY(elemId, {.layout = {.sizing = {.width = CLAY_SIZING_FIXED((float)isz),
                                                .height = CLAY_SIZING_FIXED((float)isz)}},
                          .image = {.imageData = tex}}) {
            }
        }
        break;
    }
    case XDE_WNODE_PROGRESS: {
        double span = n->maxVal - n->minVal;
        double norm = (span > 1e-6) ? ((n->value - n->minVal) / span) : n->value;
        if (norm < 0.0)
            norm = 0.0;
        if (norm > 1.0)
            norm = 1.0;

        XdeWidgetControlState* c = n->id[0] ? WUi_FindOrAllocControl(tree, n->id, true) : NULL;
        float drawNorm = (float)norm;
        if (c) {
            if (!c->progInit) {
                c->progInit = true;
                c->curProg = drawNorm;
            } else {
                c->curProg = Ui_DampValue(c->curProg, drawNorm, 12.0f, dt, 0.001f);
            }
            drawNorm = c->curProg;
        }

        float h = (n->heightMode == XDE_WSIZE_FIXED && n->heightVal > 0.0f) ? n->heightVal : 6.0f;
        float rad = n->hasRadius ? n->radius : (h * 0.5f);
        Clay_Color trackCol = WUi_ResolveColor(
            n->bgSpec, n->hasBg, mouse.theme,
            Ui_LerpColor((Clay_Color){196, 200, 210, 220}, UI_DARK_ALPHA(BORDER, 220), mouse.theme));
        Clay_Color fillCol = WUi_ResolveColor(
            n->colorSpec, n->hasColor, mouse.theme,
            Ui_LerpColor((Clay_Color){0, 128, 128, 255}, UI_DARK(ACCENT), mouse.theme));

        Clay_SizingAxis wAxis = (n->widthMode == XDE_WSIZE_FIXED) ? CLAY_SIZING_FIXED(n->widthVal) : CLAY_SIZING_GROW(0);
        CLAY(elemId, {.layout = {.sizing = {.width = wAxis, .height = CLAY_SIZING_FIXED(h)}},
                      .cornerRadius = CLAY_CORNER_RADIUS(rad),
                      .backgroundColor = trackCol}) {
            if (drawNorm > 0.005f) {
                CLAY(CLAY_IDI("XdeWProgFill", cid),
                     {.layout = {.sizing = {.width = CLAY_SIZING_PERCENT(drawNorm), .height = CLAY_SIZING_FIXED(h)}},
                      .cornerRadius = CLAY_CORNER_RADIUS(rad),
                      .backgroundColor = fillCol}) {
                }
            }
        }
        break;
    }
    case XDE_WNODE_SWITCH: {
        XdeWidgetControlState* c = WUi_FindOrAllocControl(tree, n->id, true);
        SwitchState* sw = c ? &c->sw : NULL;
        bool hovered = Clay_PointerOver(elemId);
        if (hovered && outInteracted) {
            *outInteracted = true;
        }
        if (n->text[0]) {
            CLAY(CLAY_IDI("XdeWSwWrap", cid),
                 {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0), .height = CLAY_SIZING_FIT(0)},
                             .childGap = 8,
                             .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
                Clay_Color txtCol = WUi_ResolveColor(n->colorSpec, n->hasColor, mouse.theme,
                                                     WUi_ResolveColor("theme:text", true, mouse.theme,
                                                                      UI_DARK(TEXT)));
                uint16_t fid = WUi_ResolveFontId(ctx, n->fontFamily, n->fontWeight, n->bold);
                CLAY_TEXT(WUi_DynStr(n->text),
                          CLAY_TEXT_CONFIG({.fontId = fid,
                                            .fontSize = (uint16_t)n->fontSize,
                                            .textColor = txtCol,
                                            .wrapMode = CLAY_TEXT_WRAP_NONE}));
                CLAY(CLAY_IDI("XdeWSwSp", cid), {.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(1)}}}) {
                }
                if (Switch(elemId, sw, mouse)) {
                    n->checked = sw ? sw->checked : !n->checked;
                    if (onEvent && n->id[0]) {
                        onEvent(widgetId, "toggle", n->id, true, n->checked ? 1.0 : 0.0, true, userdata);
                    }
                }
            }
        } else if (Switch(elemId, sw, mouse)) {
            n->checked = sw ? sw->checked : !n->checked;
            if (onEvent && n->id[0]) {
                onEvent(widgetId, "toggle", n->id, true, n->checked ? 1.0 : 0.0, true, userdata);
            }
        }
        break;
    }
    case XDE_WNODE_SLIDER: {
        XdeWidgetControlState* c = WUi_FindOrAllocControl(tree, n->id, true);
        SliderState* sl = c ? &c->sl : NULL;
        float w = (n->widthMode == XDE_WSIZE_FIXED && n->widthVal > 20.0f) ? n->widthVal : 140.0f;
        bool hovered = Clay_PointerOver(elemId);
        if ((hovered || (sl && sl->dragging)) && outInteracted) {
            *outInteracted = true;
        }
        if (Slider(elemId, w, sl, mouse) && sl) {
            double span = n->maxVal - n->minVal;
            n->value = n->minVal + (double)sl->value * (span > 1e-6 ? span : 1.0);
            if (onEvent && n->id[0]) {
                onEvent(widgetId, "slide", n->id, true, n->value, false, userdata);
            }
        }
        break;
    }
    case XDE_WNODE_BUTTON: {
        XdeWidgetControlState* c = WUi_FindOrAllocControl(tree, n->id, true);
        bool hovered = Clay_PointerOver(elemId);
        if (hovered && outInteracted) {
            *outInteracted = true;
        }
        bool pressedState = c ? c->pressed : false;
        bool clicked = Ui_UpdateClickState(hovered, &pressedState, mouse);
        if (c) {
            c->pressed = pressedState;
            c->hoverAnim = Ui_Damp(c->hoverAnim, hovered ? 1.0f : 0.0f, 18.0f, dt);
        }
        float hAnim = c ? c->hoverAnim : (hovered ? 1.0f : 0.0f);

        Clay_Color baseBg = WUi_ResolveColor(
            n->bgSpec, n->hasBg, mouse.theme,
            Ui_LerpColor((Clay_Color){214, 216, 224, 230}, UI_DARK_ALPHA(RAISED, 230), mouse.theme));
        Clay_Color hovBg = Ui_LerpColor((Clay_Color){196, 200, 212, 245}, UI_DARK_ALPHA(SELECTION, 245), mouse.theme);
        Clay_Color bg = n->hasBg ? baseBg : Ui_LerpColor(baseBg, hovBg, hAnim);
        if (n->hasBg && hAnim > 0.01f) {
            Clay_Color lightHover = {fminf(255.0f, baseBg.r + 22.0f), fminf(255.0f, baseBg.g + 22.0f),
                                     fminf(255.0f, baseBg.b + 22.0f), fminf(255.0f, baseBg.a + 24.0f)};
            Clay_Color darkHover = Ui_LerpColor(baseBg, UI_DARK(TEXT), 0.1f);
            bg = Ui_LerpColor(baseBg, Ui_LerpColor(lightHover, darkHover, mouse.theme), hAnim);
        }
        Clay_Color txtCol = WUi_ResolveColor(
            n->colorSpec, n->hasColor, mouse.theme,
            WUi_ResolveColor("theme:text", true, mouse.theme, UI_DARK(TEXT)));
        float rad = n->hasRadius ? n->radius : 7.0f;
        uint16_t fid = WUi_ResolveFontId(ctx, n->fontFamily, n->fontWeight, n->bold);

        CLAY(elemId, {.layout = {.sizing = {WUi_ToClayAxis(n->widthMode, n->widthVal, n->maxWidth),
                                            WUi_ToClayAxis(n->heightMode, n->heightVal, n->maxHeight)},
                                 .padding = {.left = n->padL, .right = n->padR, .top = n->padT, .bottom = n->padB},
                                 .childGap = 6,
                                 .childAlignment = {.x = WUi_AlignX(n->alignX), .y = WUi_AlignY(n->alignY)}},
                      .cornerRadius = CLAY_CORNER_RADIUS(rad),
                      .backgroundColor = bg}) {
            if (n->iconName[0]) {
                int isz = (int)SDL_roundf(n->iconSize > 0 ? n->iconSize : 15.0f);
                SDL_Texture* tex = WUi_GetIconTexture(ctx, n->iconName, isz, true);
                if (tex) {
                    SDL_SetTextureColorMod(tex, (Uint8)txtCol.r, (Uint8)txtCol.g, (Uint8)txtCol.b);
                    SDL_SetTextureAlphaMod(tex, (Uint8)txtCol.a);
                    CLAY(CLAY_IDI("XdeWBtnIcon", cid),
                         {.layout = {.sizing = {.width = CLAY_SIZING_FIXED((float)isz),
                                                .height = CLAY_SIZING_FIXED((float)isz)}},
                          .image = {.imageData = tex}}) {
                    }
                }
            }
            if (n->text[0]) {
                CLAY_TEXT(WUi_DynStr(n->text),
                          CLAY_TEXT_CONFIG({.fontId = fid,
                                            .fontSize = (uint16_t)(n->fontSize > 0 ? n->fontSize : 12.0f),
                                            .textColor = txtCol,
                                            .wrapMode = CLAY_TEXT_WRAP_NONE}));
            }
        }
        if (clicked && onEvent && n->id[0]) {
            onEvent(widgetId, "click", n->id, false, 0.0, false, userdata);
        }
        break;
    }
    case XDE_WNODE_COLUMN:
    case XDE_WNODE_ROW:
    case XDE_WNODE_BOX: {
        Clay_Color targetBg = WUi_ResolveColor(n->bgSpec, n->hasBg, mouse.theme, (Clay_Color){0, 0, 0, 0});
        Clay_Color targetBorder = WUi_ResolveColor(n->borderSpec, n->hasBorder, mouse.theme, (Clay_Color){0, 0, 0, 0});
        XdeWidgetControlState* c =
            n->id[0] ? WUi_FindOrAllocControl(tree, n->id, n->clickable || n->animate) : NULL;

        Clay_Color bg = targetBg;
        Clay_Color borderCol = targetBorder;
        if (n->animate && c) {
            c->colorAnimating = false;
            if (n->hasBg) {
                if (!c->bgInit) {
                    c->bgInit = true;
                    c->curBg = targetBg;
                } else if (!WUi_ColorsClose(c->curBg, targetBg)) {
                    c->curBg = WUi_DampColor(c->curBg, targetBg, 7.0f, dt);
                    if (!WUi_ColorsClose(c->curBg, targetBg)) {
                        c->colorAnimating = true;
                    }
                } else {
                    c->curBg = targetBg;
                }
                bg = c->curBg;
            }
            if (n->hasBorder) {
                if (!c->borderInit) {
                    c->borderInit = true;
                    c->curBorder = targetBorder;
                } else if (!WUi_ColorsClose(c->curBorder, targetBorder)) {
                    c->curBorder = WUi_DampColor(c->curBorder, targetBorder, 7.0f, dt);
                    if (!WUi_ColorsClose(c->curBorder, targetBorder)) {
                        c->colorAnimating = true;
                    }
                } else {
                    c->curBorder = targetBorder;
                }
                borderCol = c->curBorder;
            }
        }

        float rad = n->hasRadius ? n->radius : 0.0f;
        Clay_LayoutDirection dir = (n->type == XDE_WNODE_ROW) ? CLAY_LEFT_TO_RIGHT : CLAY_TOP_TO_BOTTOM;

        if (n->clickable && n->id[0]) {
            bool hovered = Clay_PointerOver(elemId);
            if (hovered && outInteracted) {
                *outInteracted = true;
            }
            bool pressedState = c ? c->pressed : false;
            bool clicked = Ui_UpdateClickState(hovered, &pressedState, mouse);
            if (c) {
                c->pressed = pressedState;
            }
            if (clicked && onEvent) {
                onEvent(widgetId, "click", n->id, false, 0.0, false, userdata);
            }
        }

        Clay_ElementData boxData = Clay_GetElementData(elemId);
        float childAvailW = availW;
        if (boxData.found && boxData.boundingBox.width > 0.0f) {
            childAvailW = boxData.boundingBox.width - (float)n->padL - (float)n->padR;
        } else {
            if (n->widthMode == XDE_WSIZE_FIXED && n->widthVal > 0.0f) {
                childAvailW = n->widthVal - (float)n->padL - (float)n->padR;
            } else {
                childAvailW = availW - (float)n->padL - (float)n->padR;
            }
            if (ctx) {
                ctx->needsRelayout = true;
            }
        }
        if (childAvailW < 8.0f) {
            childAvailW = 8.0f;
        }

        Clay_ElementDeclaration decl = {
            .layout = {.sizing = {WUi_ToClayAxis(n->widthMode, n->widthVal, n->maxWidth),
                                  WUi_ToClayAxis(n->heightMode, n->heightVal, n->maxHeight)},
                       .padding = {.left = n->padL, .right = n->padR, .top = n->padT, .bottom = n->padB},
                       .childGap = (uint16_t)SDL_roundf(n->gap),
                       .childAlignment = {.x = WUi_AlignX(n->alignX), .y = WUi_AlignY(n->alignY)},
                       .layoutDirection = dir},
            .cornerRadius = CLAY_CORNER_RADIUS(rad),
            .backgroundColor = bg};
        if (n->hasBorder) {
            decl.border = (Clay_BorderElementConfig){.width = {1, 1, 1, 1}, .color = borderCol};
        }
        if (n->clip) {
            decl.clip = (Clay_ClipElementConfig){.horizontal = true, .vertical = true};
        }

        CLAY(elemId, decl) {
            for (int i = 0; i < n->childCount; i++) {
                float cw = childAvailW;
                if (n->type == XDE_WNODE_ROW && !boxData.found && n->childCount > 1) {
                    cw = childAvailW / (float)n->childCount;
                }
                WUi_RenderNode(ctx, tree, n->childIndices[i], widgetId, salt, cw, mouse, compactPanelMode,
                               outInteracted, onEvent, userdata);
            }
        }
        break;
    }
    case XDE_WNODE_LYRICS: {
        XdeWidgetControlState* c = WUi_FindOrAllocControl(tree, n->id[0] ? n->id : "__lyrics", true);
        float targetIdx = 0.0f;
        if (tree->lyricsCount > 0) {
            int clamped = tree->lyricsActive;
            if (clamped < 0) {
                clamped = 0;
            }
            if (clamped >= tree->lyricsCount) {
                clamped = tree->lyricsCount - 1;
            }
            targetIdx = (float)clamped;
        }
        float scrollIdx = targetIdx;
        if (c) {
            if (!c->lyricsInit) {
                c->lyricsInit = true;
                c->lyricsScrollIdx = targetIdx;
            } else if (SDL_fabsf(c->lyricsScrollIdx - targetIdx) > 0.003f) {
                c->lyricsScrollIdx = Ui_Damp(c->lyricsScrollIdx, targetIdx, 9.0f, dt);
                if (SDL_fabsf(c->lyricsScrollIdx - targetIdx) <= 0.003f) {
                    c->lyricsScrollIdx = targetIdx;
                }
            } else {
                c->lyricsScrollIdx = targetIdx;
            }
            scrollIdx = c->lyricsScrollIdx;
        }

        Clay_ElementData boxData = Clay_GetElementData(elemId);
        CLAY(elemId, {.layout = {.sizing = {WUi_ToClayAxis(n->widthMode, n->widthVal, n->maxWidth),
                                            WUi_ToClayAxis(n->heightMode, n->heightVal, n->maxHeight)}},
                      .clip = {.horizontal = true, .vertical = true}}) {
            if (!boxData.found || boxData.boundingBox.width < 12.0f || boxData.boundingBox.height < 12.0f) {
                if (ctx) {
                    ctx->needsRelayout = true;
                }
            } else if (tree->lyricsCount > 0) {
                float boxW = boxData.boundingBox.width;
                float boxH = boxData.boundingBox.height;
                float activeSz = n->fontSize > 0.0f ? n->fontSize : 24.0f;
                float mutedSz = n->mutedFontSize > 0.0f ? n->mutedFontSize : 18.0f;
                const char* activeWt = n->fontWeight[0] ? n->fontWeight : "bold";
                uint16_t activeFontId = WUi_ResolveFontId(ctx, n->fontFamily, activeWt, true);
                uint16_t mutedFontId = WUi_ResolveFontId(ctx, n->fontFamily, "medium", false);
                TTF_Font* activeFont = (ctx && activeFontId < XDE_WIDGET_MAX_FONTS) ? ctx->fonts[activeFontId] : NULL;
                TTF_Font* mutedFont = (ctx && mutedFontId < XDE_WIDGET_MAX_FONTS) ? ctx->fonts[mutedFontId] : activeFont;

                Clay_Color activeCol = WUi_ResolveColor(
                    n->colorSpec, n->hasColor, mouse.theme,
                    WUi_ResolveColor("theme:text", true, mouse.theme, UI_DARK(TEXT)));
                Clay_Color mutedCol = WUi_ResolveColor(
                    n->mutedColorSpec, n->hasMutedColor, mouse.theme,
                    (Clay_Color){activeCol.r, activeCol.g, activeCol.b, activeCol.a * 0.44f});

                int baseIdx = (int)floorf(scrollIdx);
                if (baseIdx < 0)
                    baseIdx = 0;
                if (baseIdx >= tree->lyricsCount)
                    baseIdx = tree->lyricsCount - 1;
                float frac = scrollIdx - (float)baseIdx;
                if (frac < 0.0f)
                    frac = 0.0f;
                if (frac > 1.0f)
                    frac = 1.0f;

                int lo = baseIdx - 3;
                if (lo < 0)
                    lo = 0;
                int hi = baseIdx + 4;
                if (hi >= tree->lyricsCount)
                    hi = tree->lyricsCount - 1;
                int winCnt = hi - lo + 1;
                if (winCnt > XDE_WIDGET_LYRIC_VISIBLE) {
                    winCnt = XDE_WIDGET_LYRIC_VISIBLE;
                }

                float focusArr[XDE_WIDGET_LYRIC_VISIBLE] = {0};
                float szArr[XDE_WIDGET_LYRIC_VISIBLE] = {0};
                float hArr[XDE_WIDGET_LYRIC_VISIBLE] = {0};
                float yArr[XDE_WIDGET_LYRIC_VISIBLE] = {0};
                uint16_t fArr[XDE_WIDGET_LYRIC_VISIBLE] = {0};

                int maxL = n->maxLines > 0 ? n->maxLines : 2;
                float wrapW = boxW - 12.0f;
                if (wrapW < 40.0f)
                    wrapW = 40.0f;

                for (int s = 0; s < winCnt; s++) {
                    int li = lo + s;
                    WUi_FitMaxLines(activeFont, activeSz, tree->lyricsLines[li], wrapW, maxL,
                                    tree->lyricsRenderBuf[s], sizeof(tree->lyricsRenderBuf[s]));
                    float dist = SDL_fabsf((float)li - scrollIdx);
                    float focus = 1.0f - dist;
                    if (focus < 0.0f)
                        focus = 0.0f;
                    if (tree->lyricsActive < 0)
                        focus *= 0.25f;

                    float sz = SDL_roundf(mutedSz + (activeSz - mutedSz) * focus);
                    uint16_t fid = (focus >= 0.52f) ? activeFontId : mutedFontId;
                    TTF_Font* ff = (focus >= 0.52f) ? activeFont : mutedFont;
                    int lh = (int)ceilf(sz * 1.28f);
                    if (ff) {
                        TTF_SetFontSize(ff, sz);
                        int fh = TTF_GetFontHeight(ff);
                        if (fh > 0)
                            lh = fh;
                    }
                    int lc = WUi_CountNewlines(tree->lyricsRenderBuf[s]);
                    focusArr[s] = focus;
                    szArr[s] = sz;
                    fArr[s] = fid;
                    hArr[s] = (float)(lh * lc);
                }

                int baseSlot = baseIdx - lo;
                float stepDist = (baseSlot + 1 < winCnt) ? ((hArr[baseSlot] + hArr[baseSlot + 1]) * 0.5f + n->gap)
                                                         : (hArr[baseSlot] + n->gap);
                yArr[baseSlot] = -frac * stepDist;
                for (int s = baseSlot + 1; s < winCnt; s++) {
                    yArr[s] = yArr[s - 1] + (hArr[s - 1] + hArr[s]) * 0.5f + n->gap;
                }
                for (int s = baseSlot - 1; s >= 0; s--) {
                    yArr[s] = yArr[s + 1] - (hArr[s] + hArr[s + 1]) * 0.5f - n->gap;
                }

                Clay_TextAlignment tAlign = CLAY_TEXT_ALIGN_CENTER;
                if (n->textAlign == 0)
                    tAlign = CLAY_TEXT_ALIGN_LEFT;
                else if (n->textAlign == 2)
                    tAlign = CLAY_TEXT_ALIGN_RIGHT;

                for (int s = 0; s < winCnt; s++) {
                    if (!tree->lyricsRenderBuf[s][0]) {
                        continue;
                    }
                    if (SDL_fabsf(yArr[s]) > boxH * 0.5f + hArr[s] * 0.65f) {
                        continue;
                    }
                    float edgeDist = boxH * 0.5f - SDL_fabsf(yArr[s]);
                    float edgeFade = (edgeDist - 6.0f) / 34.0f;
                    if (edgeFade < 0.0f)
                        edgeFade = 0.0f;
                    if (edgeFade > 1.0f)
                        edgeFade = 1.0f;

                    Clay_Color lineCol = Ui_LerpColor(mutedCol, activeCol, focusArr[s]);
                    lineCol.a *= edgeFade;
                    if (lineCol.a < 2.0f) {
                        continue;
                    }
                    int li = lo + s;
                    CLAY(CLAY_IDI("XdeWLyr", cid * 32u + (uint32_t)(li % 32)),
                         {.layout = {.sizing = {CLAY_SIZING_FIXED(boxW), CLAY_SIZING_FIT(0)},
                                     .childAlignment = {.x = WUi_AlignX(n->textAlign), .y = CLAY_ALIGN_Y_CENTER}},
                          .floating = {.attachTo = CLAY_ATTACH_TO_PARENT,
                                       .attachPoints = {.element = CLAY_ATTACH_POINT_CENTER_CENTER,
                                                        .parent = CLAY_ATTACH_POINT_CENTER_CENTER},
                                       .offset = {0.0f, yArr[s]},
                                       .zIndex = 20,
                                       .pointerCaptureMode = CLAY_POINTER_CAPTURE_MODE_PASSTHROUGH,
                                       .clipTo = CLAY_CLIP_TO_ATTACHED_PARENT}}) {
                        CLAY_TEXT(WUi_DynStr(tree->lyricsRenderBuf[s]),
                                  CLAY_TEXT_CONFIG({.fontId = fArr[s],
                                                    .fontSize = (uint16_t)szArr[s],
                                                    .textColor = lineCol,
                                                    .wrapMode = CLAY_TEXT_WRAP_WORDS,
                                                    .textAlignment = tAlign}));
                    }
                }
            }
        }
        break;
    }
    default:
        break;
    }
}

bool XdeWidgetUi_RenderTree(XdeWidgetUiContext* ctx, XdeWidgetTree* tree, const char* widgetId, uint32_t salt,
                            float availW, UiMouseState mouse, bool compactPanelMode, bool* outChildInteracted,
                            XdeWidgetEventFn onEvent, void* userdata) {
    if (!tree || tree->rootIdx < 0 || tree->rootIdx >= tree->nodeCount) {
        return false;
    }
    if (outChildInteracted) {
        *outChildInteracted = false;
    }
    WUi_RenderNode(ctx, tree, tree->rootIdx, widgetId, salt, availW, mouse, compactPanelMode, outChildInteracted,
                   onEvent, userdata);
    return true;
}

bool XdeWidgetUi_IsAnimating(const XdeWidgetTree* tree) {
    if (!tree) {
        return false;
    }
    for (int i = 0; i < tree->controlCount; i++) {
        const XdeWidgetControlState* c = &tree->controls[i];
        if (c->hoverAnim > 0.001f && c->hoverAnim < 0.999f) {
            return true;
        }
        if (c->textInit && c->textAnim < 0.999f) {
            return true;
        }
        if (c->colorAnimating) {
            return true;
        }
        if (c->sl.dragging || (c->sl.hoverProgress > 0.001f && c->sl.hoverProgress < 0.999f) ||
            (c->sl.dragProgress > 0.001f && c->sl.dragProgress < 0.999f)) {
            return true;
        }
        if (c->sw.initialized && ((c->sw.hoverProgress > 0.001f && c->sw.hoverProgress < 0.999f) ||
                                  (c->sw.pressProgress > 0.001f && c->sw.pressProgress < 0.999f) ||
                                  (c->sw.toggleProgress > 0.001f && c->sw.toggleProgress < 0.999f))) {
            return true;
        }
    }
    for (int i = 0; i < tree->nodeCount; i++) {
        const XdeWidgetNode* n = &tree->nodes[i];
        if (n->type == XDE_WNODE_LYRICS) {
            const char* lid = n->id[0] ? n->id : "__lyrics";
            int targetActive = tree->lyricsActive;
            if (targetActive < 0)
                targetActive = 0;
            if (tree->lyricsCount > 0 && targetActive >= tree->lyricsCount)
                targetActive = tree->lyricsCount - 1;
            for (int k = 0; k < tree->controlCount; k++) {
                if (strcmp(tree->controls[k].id, lid) == 0 && tree->controls[k].lyricsInit) {
                    if (SDL_fabsf(tree->controls[k].lyricsScrollIdx - (float)targetActive) > 0.003f) {
                        return true;
                    }
                }
            }
        }
        if (n->type == XDE_WNODE_PROGRESS && n->id[0]) {
            for (int k = 0; k < tree->controlCount; k++) {
                if (strcmp(tree->controls[k].id, n->id) == 0 && tree->controls[k].progInit) {
                    double span = n->maxVal - n->minVal;
                    double norm = (span > 1e-6) ? ((n->value - n->minVal) / span) : n->value;
                    if (norm < 0.0)
                        norm = 0.0;
                    if (norm > 1.0)
                        norm = 1.0;
                    if (SDL_fabsf(tree->controls[k].curProg - (float)norm) > 0.002f) {
                        return true;
                    }
                }
            }
        }
    }
    return false;
}
