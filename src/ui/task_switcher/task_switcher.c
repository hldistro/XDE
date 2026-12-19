#include "task_switcher.h"
#include "../asset_path.h"
#include "../fonts.h"
#include "../panelbar/panelbar.h"
#include "../widgets/ui_common.h"
#include "../x11_icon.h"
#include "clay.h"
#include "clay_renderer_SDL3.c"
#include <SDL3_ttf/SDL_ttf.h>
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/Xcomposite.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ALTTAB_MAX_ITEMS 10
#define ALTTAB_CACHE_MAX 64
#define ALTTAB_COLS_MAX 5
#define ALTTAB_PADDING 14
#define ALTTAB_CARD_GAP 10
#define ALTTAB_CARD_W 204
#define ALTTAB_CARD_H 158
#define ALTTAB_PREVIEW_W 184
#define ALTTAB_PREVIEW_H 112
#define ALTTAB_ICON_SIZE 16

typedef struct {
    Window x11Window;
    SDL_Window* sdlWindow;
    SDL_Texture* preview;
    SDL_Texture* icon;
    int previewW;
    int previewH;
    char title[96];
    char appClass[64];
    char resName[64];
    char fallbackChar[2];
} AltTabItem;

typedef struct {
    Window x11Window;
    SDL_Texture* preview;
    int previewW;
    int previewH;
    uint64_t lastCapturedMs;
} AltTabPreviewCacheEntry;

typedef struct {
    SDL_Window* primaryWindow;
    SDL_Window* window;
    Clay_SDL3RendererData rendererData;
    Clay_Context* clayCtx;
    void* clayMemory;
    Display* x11Display;
    bool hasComposite;
    Atom atomClientList;
    Atom atomActiveWindow;
    Atom atomNetWmName;
    Atom atomUtf8String;
    Atom atomWindowType;
    Atom atomTypeDock;
    Atom atomTypeUtility;
    Atom atomTypeDesktop;
    bool visible;
    bool closing;
    float openAnim;
    int posX;
    int startY;
    int targetY;
    int lastSetY;
    int bottomPadding;
    int count;
    int selected;
    int winWidth;
    int winHeight;
    XdeDesktopIconIndex* iconIndex;
    AltTabItem items[ALTTAB_MAX_ITEMS];
    float cardActive[ALTTAB_MAX_ITEMS];
    float cardHover[ALTTAB_MAX_ITEMS];
    bool cardPressed[ALTTAB_MAX_ITEMS];
    bool mouseInside;
    bool mousePressed;
    bool mouseReleased;
    AltTabPreviewCacheEntry previewCache[ALTTAB_CACHE_MAX];
    int previewCacheCount;
    int cacheRoundRobinIdx;
    uint64_t lastCacheTickMs;
    bool cacheDirty;
} AltTabState;

static AltTabState altTab = {0};
static AltTabDoneFn altTabDoneCb = NULL;
static void* altTabDoneUserdata = NULL;
static bool x11ErrorOccurred = false;

static int AltTab_X11ErrorHandler(Display* dpy, XErrorEvent* ev) {
    (void)dpy;
    (void)ev;
    x11ErrorOccurred = true;
    return 0;
}

static inline Clay_Dimensions AltTab_MeasureText(Clay_StringSlice text, Clay_TextElementConfig* config,
                                                 void* userData) {
    TTF_Font** fonts = userData;
    TTF_Font* font = fonts[config->fontId];
    int width = 0, height = 0;
    if (!font) {
        return (Clay_Dimensions){0, 0};
    }
    TTF_SetFontSize(font, config->fontSize);
    TTF_GetStringSize(font, text.chars, text.length, &width, &height);
    return (Clay_Dimensions){(float)width, (float)height};
}

static void AltTab_HandleClayError(Clay_ErrorData errorData) {
    SDL_LogError(SDL_LOG_CATEGORY_ERROR, "AltTab Clay error: %s", errorData.errorText.chars);
}

static Clay_String AltTab_DynStr(const char* s) {
    return (Clay_String){.isStaticallyAllocated = false, .length = (int32_t)SDL_strlen(s), .chars = s};
}

static void AltTab_ClearItems(void) {
    for (int i = 0; i < ALTTAB_MAX_ITEMS; i++) {
        altTab.items[i].preview = NULL;
        if (altTab.items[i].icon) {
            SDL_DestroyTexture(altTab.items[i].icon);
            altTab.items[i].icon = NULL;
        }
    }
    altTab.count = 0;
    memset(altTab.cardActive, 0, sizeof(altTab.cardActive));
    memset(altTab.cardHover, 0, sizeof(altTab.cardHover));
    memset(altTab.cardPressed, 0, sizeof(altTab.cardPressed));
}

static bool AltTab_ShouldSkipX11Window(Display* dpy, Window win) {
    if (altTab.atomWindowType == None) {
        return false;
    }

    Atom actualType = None;
    int actualFormat = 0;
    unsigned long nitems = 0, bytesAfter = 0;
    unsigned char* data = NULL;
    if (XGetWindowProperty(dpy, win, altTab.atomWindowType, 0, 16, False, XA_ATOM, &actualType, &actualFormat, &nitems,
                           &bytesAfter, &data) != Success ||
        !data) {
        return false;
    }

    bool skip = false;
    Atom* atoms = (Atom*)data;
    for (unsigned long i = 0; i < nitems; i++) {
        if (atoms[i] == altTab.atomTypeDock || atoms[i] == altTab.atomTypeUtility ||
            atoms[i] == altTab.atomTypeDesktop) {
            skip = true;
            break;
        }
    }
    XFree(data);
    return skip;
}

static void AltTab_ReadX11Title(Display* dpy, Window win, char* out, size_t outSize) {
    out[0] = '\0';

    if (altTab.atomNetWmName != None && altTab.atomUtf8String != None) {
        Atom actualType = None;
        int actualFormat = 0;
        unsigned long nitems = 0, bytesAfter = 0;
        unsigned char* data = NULL;
        if (XGetWindowProperty(dpy, win, altTab.atomNetWmName, 0, 256, False, altTab.atomUtf8String, &actualType,
                               &actualFormat, &nitems, &bytesAfter, &data) == Success &&
            data) {
            if (nitems > 0) {
                SDL_strlcpy(out, (const char*)data, outSize);
            }
            XFree(data);
        }
    }

    if (out[0] == '\0') {
        char* wmName = NULL;
        if (XFetchName(dpy, win, &wmName) && wmName) {
            SDL_strlcpy(out, wmName, outSize);
            XFree(wmName);
        }
    }

    if (out[0] == '\0') {
        snprintf(out, outSize, "Window 0x%lx", (unsigned long)win);
    }
}

static void AltTab_ReadX11Class(Display* dpy, Window win, char* outClass, size_t classSize, char* outName,
                                size_t nameSize) {
    outClass[0] = '\0';
    outName[0] = '\0';
    XClassHint hint = {0};
    if (XGetClassHint(dpy, win, &hint)) {
        if (hint.res_class && hint.res_class[0]) {
            SDL_strlcpy(outClass, hint.res_class, classSize);
        } else if (hint.res_name && hint.res_name[0]) {
            SDL_strlcpy(outClass, hint.res_name, classSize);
        }
        if (hint.res_name && hint.res_name[0]) {
            SDL_strlcpy(outName, hint.res_name, nameSize);
        }
        if (hint.res_name)
            XFree(hint.res_name);
        if (hint.res_class)
            XFree(hint.res_class);
    }
}

static AltTabPreviewCacheEntry* AltTab_FindCacheEntry(Window win) {
    if (win == None) {
        return NULL;
    }
    for (int i = 0; i < altTab.previewCacheCount; i++) {
        if (altTab.previewCache[i].x11Window == win) {
            return &altTab.previewCache[i];
        }
    }
    return NULL;
}

static void AltTab_StoreCachePreview(Window win, SDL_Texture* tex, int w, int h, uint64_t nowMs) {
    if (win == None || !tex) {
        return;
    }
    AltTabPreviewCacheEntry* entry = AltTab_FindCacheEntry(win);
    if (!entry) {
        if (altTab.previewCacheCount < ALTTAB_CACHE_MAX) {
            entry = &altTab.previewCache[altTab.previewCacheCount++];
            memset(entry, 0, sizeof(*entry));
        } else {
            int oldestIdx = 0;
            for (int i = 1; i < altTab.previewCacheCount; i++) {
                if (altTab.previewCache[i].lastCapturedMs < altTab.previewCache[oldestIdx].lastCapturedMs) {
                    oldestIdx = i;
                }
            }
            entry = &altTab.previewCache[oldestIdx];
            if (entry->preview) {
                SDL_DestroyTexture(entry->preview);
            }
            memset(entry, 0, sizeof(*entry));
        }
    } else if (entry->preview) {
        SDL_DestroyTexture(entry->preview);
    }
    entry->x11Window = win;
    entry->preview = tex;
    entry->previewW = w;
    entry->previewH = h;
    entry->lastCapturedMs = nowMs;
}

static void AltTab_ClearPreviewCache(void) {
    for (int i = 0; i < altTab.previewCacheCount; i++) {
        if (altTab.previewCache[i].preview) {
            SDL_DestroyTexture(altTab.previewCache[i].preview);
            altTab.previewCache[i].preview = NULL;
        }
    }
    altTab.previewCacheCount = 0;
}

static Window AltTab_GetSdlX11Window(SDL_Window* win);

static void AltTab_PrunePreviewCache(const Window* liveWins, unsigned long liveCount) {
    Window primaryXid = AltTab_GetSdlX11Window(altTab.primaryWindow);
    Window panelXid = AltTab_GetSdlX11Window(Panelbar_GetWindow());
    for (int i = 0; i < altTab.previewCacheCount;) {
        Window w = altTab.previewCache[i].x11Window;
        bool alive = (w == primaryXid || w == panelXid);
        for (unsigned long j = 0; !alive && j < liveCount; j++) {
            if (liveWins[j] == w) {
                alive = true;
            }
        }
        if (!alive) {
            if (altTab.previewCache[i].preview) {
                SDL_DestroyTexture(altTab.previewCache[i].preview);
            }
            altTab.previewCache[i] = altTab.previewCache[--altTab.previewCacheCount];
            memset(&altTab.previewCache[altTab.previewCacheCount], 0, sizeof(AltTabPreviewCacheEntry));
        } else {
            i++;
        }
    }
}

static Window AltTab_FindTopLevelParent(Display* dpy, Window win) {
    Window root = DefaultRootWindow(dpy);
    Window cur = win;
    for (int depth = 0; depth < 16 && cur != None && cur != root; depth++) {
        Window rootRet = None, parentRet = None;
        Window* children = NULL;
        unsigned int nchildren = 0;
        x11ErrorOccurred = false;
        Status ok = XQueryTree(dpy, cur, &rootRet, &parentRet, &children, &nchildren);
        if (children) {
            XFree(children);
        }
        if (!ok || x11ErrorOccurred || parentRet == None) {
            return win;
        }
        if (parentRet == rootRet || parentRet == root) {
            return cur;
        }
        cur = parentRet;
    }
    return win;
}

static SDL_Texture* AltTab_CapturePreviewTexture(Window win, int* outW, int* outH) {
    if (!altTab.x11Display || !altTab.rendererData.renderer || win == None) {
        return NULL;
    }

    Display* dpy = altTab.x11Display;
    int (*prevHandler)(Display*, XErrorEvent*) = XSetErrorHandler(AltTab_X11ErrorHandler);

    XWindowAttributes attrs;
    x11ErrorOccurred = false;
    if (!XGetWindowAttributes(dpy, win, &attrs) || x11ErrorOccurred || attrs.map_state != IsViewable ||
        attrs.width <= 0 || attrs.height <= 0) {
        XSetErrorHandler(prevHandler);
        return NULL;
    }

    Drawable srcDrawable = win;
    Pixmap pixmap = None;
    int srcX = 0;
    int srcY = 0;
    unsigned int srcW = (unsigned int)attrs.width;
    unsigned int srcH = (unsigned int)attrs.height;

    if (altTab.hasComposite) {
        Window topWin = AltTab_FindTopLevelParent(dpy, win);
        if (topWin != None && topWin != win) {
            XWindowAttributes topAttrs;
            x11ErrorOccurred = false;
            if (XGetWindowAttributes(dpy, topWin, &topAttrs) && !x11ErrorOccurred &&
                topAttrs.map_state == IsViewable) {
                x11ErrorOccurred = false;
                pixmap = XCompositeNameWindowPixmap(dpy, topWin);
                XSync(dpy, False);
                if (x11ErrorOccurred) {
                    if (pixmap != None) {
                        XFreePixmap(dpy, pixmap);
                    }
                    pixmap = None;
                }
            }
            if (pixmap != None) {
                Window dummyRoot = None, dummyChild = None;
                int gx = 0, gy = 0, relX = 0, relY = 0;
                unsigned int gw = 0, gh = 0, gbw = 0, gdepth = 0;
                x11ErrorOccurred = false;
                if (XGetGeometry(dpy, pixmap, &dummyRoot, &gx, &gy, &gw, &gh, &gbw, &gdepth) && !x11ErrorOccurred &&
                    gw > 0 && gh > 0 && XTranslateCoordinates(dpy, win, topWin, 0, 0, &relX, &relY, &dummyChild) &&
                    !x11ErrorOccurred) {
                    int cw = (int)srcW;
                    int ch = (int)srcH;
                    if (relX < 0) {
                        cw += relX;
                        relX = 0;
                    }
                    if (relY < 0) {
                        ch += relY;
                        relY = 0;
                    }
                    if (relX < (int)gw && relY < (int)gh && cw > 0 && ch > 0) {
                        if (relX + cw > (int)gw) {
                            cw = (int)gw - relX;
                        }
                        if (relY + ch > (int)gh) {
                            ch = (int)gh - relY;
                        }
                        if (cw > 0 && ch > 0) {
                            srcDrawable = pixmap;
                            srcX = relX;
                            srcY = relY;
                            srcW = (unsigned int)cw;
                            srcH = (unsigned int)ch;
                        }
                    }
                }
                if (srcDrawable != pixmap) {
                    XFreePixmap(dpy, pixmap);
                    pixmap = None;
                }
            }
        }

        if (pixmap == None) {
            x11ErrorOccurred = false;
            pixmap = XCompositeNameWindowPixmap(dpy, win);
            XSync(dpy, False);
            if (x11ErrorOccurred || pixmap == None) {
                pixmap = None;
                x11ErrorOccurred = false;
                XCompositeRedirectWindow(dpy, win, CompositeRedirectAutomatic);
                XSync(dpy, False);
                if (!x11ErrorOccurred) {
                    pixmap = XCompositeNameWindowPixmap(dpy, win);
                    XSync(dpy, False);
                    if (x11ErrorOccurred) {
                        pixmap = None;
                    }
                }
            }

            if (pixmap != None) {
                Window dummyRoot = None;
                int gx = 0, gy = 0;
                unsigned int gw = 0, gh = 0, gbw = 0, gdepth = 0;
                x11ErrorOccurred = false;
                if (XGetGeometry(dpy, pixmap, &dummyRoot, &gx, &gy, &gw, &gh, &gbw, &gdepth) && !x11ErrorOccurred &&
                    gw > 0 && gh > 0) {
                    srcDrawable = pixmap;
                    srcX = 0;
                    srcY = 0;
                    srcW = gw;
                    srcH = gh;
                }
            }
        }
    }

    SDL_Texture* result = NULL;
    x11ErrorOccurred = false;
    XImage* ximg = XGetImage(dpy, srcDrawable, srcX, srcY, srcW, srcH, AllPlanes, ZPixmap);
    XSync(dpy, False);

    if (!x11ErrorOccurred && ximg && ximg->data && ximg->bits_per_pixel == 32) {
        SDL_Surface* raw =
            SDL_CreateSurfaceFrom((int)srcW, (int)srcH, SDL_PIXELFORMAT_XRGB8888, ximg->data, ximg->bytes_per_line);
        if (raw) {
            float scaleX = (float)ALTTAB_PREVIEW_W / (float)srcW;
            float scaleY = (float)ALTTAB_PREVIEW_H / (float)srcH;
            float scale = scaleX < scaleY ? scaleX : scaleY;
            int dstW = (int)SDL_roundf((float)srcW * scale);
            int dstH = (int)SDL_roundf((float)srcH * scale);
            if (dstW < 1)
                dstW = 1;
            if (dstH < 1)
                dstH = 1;

            SDL_Surface* scaled = SDL_ScaleSurface(raw, dstW, dstH, SDL_SCALEMODE_LINEAR);
            if (scaled) {
                result = SDL_CreateTextureFromSurface(altTab.rendererData.renderer, scaled);
                if (result) {
                    SDL_SetTextureScaleMode(result, SDL_SCALEMODE_LINEAR);
                    if (outW)
                        *outW = dstW;
                    if (outH)
                        *outH = dstH;
                }
                SDL_DestroySurface(scaled);
            }
            SDL_DestroySurface(raw);
        }
    }

    if (ximg) {
        XDestroyImage(ximg);
    }
    if (pixmap != None) {
        XFreePixmap(dpy, pixmap);
    }
    XSetErrorHandler(prevHandler);
    return result;
}

static void AltTab_CapturePreview(AltTabItem* item) {
    if (!item || item->x11Window == None) {
        return;
    }

    int dstW = 0, dstH = 0;
    SDL_Texture* tex = AltTab_CapturePreviewTexture(item->x11Window, &dstW, &dstH);
    if (tex) {
        AltTab_StoreCachePreview(item->x11Window, tex, dstW, dstH, SDL_GetTicks());
        item->preview = tex;
        item->previewW = dstW;
        item->previewH = dstH;
        return;
    }

    AltTabPreviewCacheEntry* cached = AltTab_FindCacheEntry(item->x11Window);
    if (cached && cached->preview) {
        item->preview = cached->preview;
        item->previewW = cached->previewW;
        item->previewH = cached->previewH;
    }
}

static Window AltTab_GetSdlX11Window(SDL_Window* win) {
    if (!win) {
        return None;
    }
    SDL_PropertiesID props = SDL_GetWindowProperties(win);
    if (props == 0) {
        return None;
    }
    return (Window)SDL_GetNumberProperty(props, SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0);
}

static void AltTab_CaptureAndStore(Window win, uint64_t nowMs) {
    int w = 0, h = 0;
    SDL_Texture* tex = AltTab_CapturePreviewTexture(win, &w, &h);
    if (tex) {
        AltTab_StoreCachePreview(win, tex, w, h, nowMs);
    }
}

static void AltTab_UpdatePreviewCache(void) {
    if (altTab.visible || altTab.closing || !altTab.x11Display || !altTab.rendererData.renderer ||
        altTab.atomClientList == None) {
        return;
    }

    while (XPending(altTab.x11Display) > 0) {
        XEvent ev;
        XNextEvent(altTab.x11Display, &ev);
        if (ev.type == PropertyNotify &&
            (ev.xproperty.atom == altTab.atomClientList || ev.xproperty.atom == altTab.atomActiveWindow)) {
            altTab.cacheDirty = true;
        }
    }

    uint64_t nowMs = SDL_GetTicks();
    if (!altTab.cacheDirty && (nowMs - altTab.lastCacheTickMs) < 400) {
        return;
    }

    Atom actualType = None;
    int actualFormat = 0;
    unsigned long nitems = 0, bytesAfter = 0;
    unsigned char* data = NULL;
    if (XGetWindowProperty(altTab.x11Display, DefaultRootWindow(altTab.x11Display), altTab.atomClientList, 0, 256,
                           False, XA_WINDOW, &actualType, &actualFormat, &nitems, &bytesAfter, &data) != Success ||
        !data) {
        altTab.lastCacheTickMs = nowMs;
        altTab.cacheDirty = false;
        return;
    }

    Window* wins = (Window*)data;
    Window ownPopupXid = AltTab_GetSdlX11Window(altTab.window);
    AltTab_PrunePreviewCache(wins, nitems);

    if (altTab.cacheDirty) {
        Window activeWin = None;
        if (altTab.atomActiveWindow != None) {
            Atom aType = None;
            int aFmt = 0;
            unsigned long aCount = 0, aAfter = 0;
            unsigned char* aData = NULL;
            if (XGetWindowProperty(altTab.x11Display, DefaultRootWindow(altTab.x11Display), altTab.atomActiveWindow, 0,
                                   1, False, XA_WINDOW, &aType, &aFmt, &aCount, &aAfter, &aData) == Success &&
                aData) {
                if (aCount > 0) {
                    activeWin = *(Window*)aData;
                }
                XFree(aData);
            }
        }
        for (unsigned long i = 0; i < nitems; i++) {
            if (wins[i] == ownPopupXid || AltTab_ShouldSkipX11Window(altTab.x11Display, wins[i])) {
                continue;
            }
            if (wins[i] == activeWin || !AltTab_FindCacheEntry(wins[i])) {
                AltTab_CaptureAndStore(wins[i], nowMs);
            }
        }
        altTab.cacheDirty = false;
        altTab.lastCacheTickMs = nowMs;
    } else if (nitems > 0) {
        for (unsigned long step = 0; step < nitems; step++) {
            unsigned long idx = (unsigned long)(altTab.cacheRoundRobinIdx + (int)step) % nitems;
            Window w = wins[idx];
            if (w == ownPopupXid || AltTab_ShouldSkipX11Window(altTab.x11Display, w)) {
                continue;
            }
            AltTab_CaptureAndStore(w, nowMs);
            altTab.cacheRoundRobinIdx = (int)((idx + 1) % nitems);
            break;
        }
        altTab.lastCacheTickMs = nowMs;
    }

    XFree(data);
}

static void AltTab_RefreshItems(void) {
    AltTab_ClearItems();

    Window ownPopupXid = AltTab_GetSdlX11Window(altTab.window);

    if (altTab.x11Display && altTab.atomClientList != None) {
        Atom actualType = None;
        int actualFormat = 0;
        unsigned long nitems = 0, bytesAfter = 0;
        unsigned char* data = NULL;
        if (XGetWindowProperty(altTab.x11Display, DefaultRootWindow(altTab.x11Display), altTab.atomClientList, 0, 256,
                               False, XA_WINDOW, &actualType, &actualFormat, &nitems, &bytesAfter, &data) == Success &&
            data) {
            Window* wins = (Window*)data;
            AltTab_PrunePreviewCache(wins, nitems);
            for (unsigned long i = 0; i < nitems && altTab.count < ALTTAB_MAX_ITEMS; i++) {
                if (wins[i] == ownPopupXid || AltTab_ShouldSkipX11Window(altTab.x11Display, wins[i])) {
                    continue;
                }
                AltTabItem* item = &altTab.items[altTab.count++];
                memset(item, 0, sizeof(*item));
                item->x11Window = wins[i];
                AltTab_ReadX11Title(altTab.x11Display, wins[i], item->title, sizeof(item->title));
                AltTab_ReadX11Class(altTab.x11Display, wins[i], item->appClass, sizeof(item->appClass), item->resName,
                                    sizeof(item->resName));
                item->icon = Ui_LoadX11WindowIcon(altTab.x11Display, wins[i], altTab.rendererData.renderer,
                                                  &altTab.iconIndex, item->appClass, item->resName, ALTTAB_ICON_SIZE);
                const char* src = item->appClass[0] ? item->appClass : item->title;
                item->fallbackChar[0] = src[0] ? (char)toupper((unsigned char)src[0]) : 'A';
                item->fallbackChar[1] = '\0';
                AltTab_CapturePreview(item);
            }
            XFree(data);
        }

        if (altTab.count > 1 && altTab.atomActiveWindow != None) {
            Atom aType = None;
            int aFmt = 0;
            unsigned long aCount = 0, aAfter = 0;
            unsigned char* aData = NULL;
            if (XGetWindowProperty(altTab.x11Display, DefaultRootWindow(altTab.x11Display), altTab.atomActiveWindow, 0,
                                   1, False, XA_WINDOW, &aType, &aFmt, &aCount, &aAfter, &aData) == Success &&
                aData) {
                if (aCount > 0) {
                    Window activeWin = *(Window*)aData;
                    for (int i = 1; i < altTab.count; i++) {
                        if (altTab.items[i].x11Window == activeWin) {
                            AltTabItem tmp = altTab.items[i];
                            memmove(&altTab.items[1], &altTab.items[0], (size_t)i * sizeof(AltTabItem));
                            altTab.items[0] = tmp;
                            break;
                        }
                    }
                }
                XFree(aData);
            }
        }
    }

    if (altTab.count == 0) {
        if (altTab.primaryWindow) {
            AltTabItem* item = &altTab.items[altTab.count++];
            memset(item, 0, sizeof(*item));
            item->sdlWindow = altTab.primaryWindow;
            item->x11Window = AltTab_GetSdlX11Window(altTab.primaryWindow);
            const char* title = SDL_GetWindowTitle(altTab.primaryWindow);
            SDL_strlcpy(item->title, title && title[0] ? title : "Settings", sizeof(item->title));
            SDL_strlcpy(item->appClass, "xde", sizeof(item->appClass));
            item->fallbackChar[0] = 'X';
            AltTab_CapturePreview(item);
        }
        SDL_Window* panel = Panelbar_GetWindow();
        if (panel && !(SDL_GetWindowFlags(panel) & SDL_WINDOW_HIDDEN) && altTab.count < ALTTAB_MAX_ITEMS) {
            AltTabItem* item = &altTab.items[altTab.count++];
            memset(item, 0, sizeof(*item));
            item->sdlWindow = panel;
            item->x11Window = AltTab_GetSdlX11Window(panel);
            SDL_strlcpy(item->title, "Panelbar", sizeof(item->title));
            SDL_strlcpy(item->appClass, "shell", sizeof(item->appClass));
            item->fallbackChar[0] = 'P';
            AltTab_CapturePreview(item);
        }
    }

    if (altTab.selected >= altTab.count) {
        altTab.selected = 0;
    }
    if (altTab.count > 0) {
        altTab.cardActive[altTab.selected] = 1.0f;
    }
}

static int AltTab_ComputeEasedY(float openAnim, bool closing, int startY, int targetY) {
    (void)closing;
    float ease = Ui_Smoothstep(openAnim);
    return (int)SDL_roundf(Ui_LerpFloat((float)startY, (float)targetY, ease));
}

static void AltTab_ResizeAndPosition(void) {
    if (!altTab.window) {
        return;
    }
    SDL_Rect bounds = {0, 0, 800, 600};
    SDL_DisplayID primary = SDL_GetPrimaryDisplay();
    if (primary != 0) {
        SDL_GetDisplayBounds(primary, &bounds);
    }

    SDL_Window* panel = Panelbar_GetWindow();
    bool panelShown = panel && !(SDL_GetWindowFlags(panel) & SDL_WINDOW_HIDDEN);
    altTab.bottomPadding = panelShown ? (PANELBAR_HEIGHT + 8) : ALTTAB_PADDING;

    int visibleCount = altTab.count > 0 ? altTab.count : 1;
    int cols = visibleCount < ALTTAB_COLS_MAX ? visibleCount : ALTTAB_COLS_MAX;
    int rows = (visibleCount + ALTTAB_COLS_MAX - 1) / ALTTAB_COLS_MAX;

    altTab.winWidth = ALTTAB_PADDING * 2 + cols * ALTTAB_CARD_W + (cols - 1) * ALTTAB_CARD_GAP;
    altTab.winHeight = ALTTAB_PADDING + rows * ALTTAB_CARD_H + (rows - 1) * ALTTAB_CARD_GAP + altTab.bottomPadding;

    SDL_SetWindowSize(altTab.window, altTab.winWidth, altTab.winHeight);

    Clay_Context* prevCtx = Clay_GetCurrentContext();
    if (altTab.clayCtx) {
        Clay_SetCurrentContext(altTab.clayCtx);
        Clay_SetLayoutDimensions((Clay_Dimensions){(float)altTab.winWidth, (float)altTab.winHeight});
    }
    Clay_SetCurrentContext(prevCtx);

    altTab.posX = bounds.x + (bounds.w - altTab.winWidth) / 2;

    if (panelShown) {
        int px = 0, py = 0;
        SDL_GetWindowPosition(panel, &px, &py);
        altTab.targetY = bounds.y + bounds.h - altTab.winHeight;
        altTab.startY = py;
    } else {
        altTab.targetY = bounds.y + bounds.h - altTab.winHeight - 14;
        altTab.startY = bounds.y + bounds.h;
    }
    if (altTab.targetY < bounds.y + 8) {
        altTab.targetY = bounds.y + 8;
    }

    int curY = AltTab_ComputeEasedY(altTab.openAnim, false, altTab.startY, altTab.targetY);
    altTab.lastSetY = curY;
    SDL_SetWindowPosition(altTab.window, altTab.posX, curY);
}

static void AltTab_ActivateSelected(void) {
    if (altTab.count <= 0 || altTab.selected < 0 || altTab.selected >= altTab.count) {
        return;
    }
    const AltTabItem* item = &altTab.items[altTab.selected];

    if (item->sdlWindow) {
        SDL_ShowWindow(item->sdlWindow);
        SDL_RaiseWindow(item->sdlWindow);
        return;
    }

    if (item->x11Window != None && altTab.x11Display) {
        if (altTab.atomActiveWindow != None) {
            XEvent ev;
            memset(&ev, 0, sizeof(ev));
            ev.xclient.type = ClientMessage;
            ev.xclient.window = item->x11Window;
            ev.xclient.message_type = altTab.atomActiveWindow;
            ev.xclient.format = 32;
            ev.xclient.data.l[0] = 2;
            ev.xclient.data.l[1] = CurrentTime;
            XSendEvent(altTab.x11Display, DefaultRootWindow(altTab.x11Display), False,
                       SubstructureNotifyMask | SubstructureRedirectMask, &ev);
        }
        XRaiseWindow(altTab.x11Display, item->x11Window);
        XFlush(altTab.x11Display);
    }
}

static void AltTab_OpenOrStep(int direction) {
    if (!altTab.window) {
        return;
    }

    if (!altTab.visible) {
        bool wasClosing = altTab.closing;
        AltTab_RefreshItems();
        if (altTab.count == 0) {
            return;
        }
        altTab.selected = (altTab.count > 1) ? 1 : 0;
        for (int i = 0; i < altTab.count; i++) {
            altTab.cardActive[i] = (i == altTab.selected) ? 1.0f : 0.0f;
        }
        if (!wasClosing) {
            altTab.openAnim = 0.0f;
        }
        altTab.closing = false;
        altTab.visible = true;
        AltTab_ResizeAndPosition();
        SDL_ShowWindow(altTab.window);
        SDL_RaiseWindow(altTab.window);
        SDL_SyncWindow(altTab.window);
        Window popupXid = AltTab_GetSdlX11Window(altTab.window);
        if (popupXid != None && altTab.x11Display) {
            XRaiseWindow(altTab.x11Display, popupXid);
            SDL_Window* panel = Panelbar_GetWindow();
            Window panelXid = AltTab_GetSdlX11Window(panel);
            if (panel && !(SDL_GetWindowFlags(panel) & SDL_WINDOW_HIDDEN) && panelXid != None) {
                XRaiseWindow(altTab.x11Display, panelXid);
            }
            XFlush(altTab.x11Display);
        }
    } else if (altTab.count > 0) {
        altTab.selected = (altTab.selected + direction + altTab.count) % altTab.count;
    }
}

static void AltTab_CloseEx(bool commitSelection, bool notifyWm) {
    if (!altTab.visible) {
        return;
    }
    if (commitSelection) {
        AltTab_ActivateSelected();
    }
    altTab.visible = false;
    altTab.closing = true;
    altTab.mousePressed = false;
    altTab.mouseReleased = false;
    if (notifyWm && altTabDoneCb) {
        altTabDoneCb(altTabDoneUserdata);
    }
}

static void AltTab_Close(bool commitSelection) {
    AltTab_CloseEx(commitSelection, true);
}

void AltTab_Step(int direction) {
    AltTab_OpenOrStep(direction);
}

void AltTab_Commit(bool commit) {
    AltTab_CloseEx(commit, false);
}

void AltTab_SetDoneCallback(AltTabDoneFn cb, void* userdata) {
    altTabDoneCb = cb;
    altTabDoneUserdata = userdata;
}

void AltTab_Init(SDL_Window* primaryWindow) {
    altTab.primaryWindow = primaryWindow;
    altTab.bottomPadding = ALTTAB_PADDING;
    altTab.winWidth = ALTTAB_PADDING * 2 + ALTTAB_CARD_W;
    altTab.winHeight = ALTTAB_PADDING + ALTTAB_CARD_H + ALTTAB_PADDING;

    SDL_WindowFlags flags = SDL_WINDOW_BORDERLESS | SDL_WINDOW_ALWAYS_ON_TOP | SDL_WINDOW_UTILITY | SDL_WINDOW_HIDDEN;
    if (!SDL_CreateWindowAndRenderer("Task Switcher", altTab.winWidth, altTab.winHeight, flags, &altTab.window,
                                     &altTab.rendererData.renderer)) {
        SDL_LogError(SDL_LOG_CATEGORY_ERROR, "Failed to create Task Switcher window: %s", SDL_GetError());
        return;
    }

    altTab.rendererData.textEngine = TTF_CreateRendererTextEngine(altTab.rendererData.renderer);
    altTab.rendererData.fonts = SDL_calloc(FONT_COUNT, sizeof(TTF_Font*));
    if (altTab.rendererData.fonts) {
        char fontPath[768];
        Ui_ResolveAssetPath("assets/fonts/GoogleSans-Regular.ttf", fontPath, sizeof(fontPath));
        altTab.rendererData.fonts[FONT_ID_GOOGLE_SANS] = TTF_OpenFont(fontPath, 16.0f);
    }

    Clay_Context* prevCtx = Clay_GetCurrentContext();
    uint64_t memSize = Clay_MinMemorySize();
    altTab.clayMemory = malloc(memSize);
    if (altTab.clayMemory) {
        Clay_Arena arena = Clay_CreateArenaWithCapacityAndMemory(memSize, altTab.clayMemory);
        altTab.clayCtx = Clay_Initialize(arena, (Clay_Dimensions){(float)altTab.winWidth, (float)altTab.winHeight},
                                         (Clay_ErrorHandler){AltTab_HandleClayError});
        Clay_SetMeasureTextFunction(AltTab_MeasureText, altTab.rendererData.fonts);
    }
    Clay_SetCurrentContext(prevCtx);

    altTab.x11Display = XOpenDisplay(NULL);
    if (altTab.x11Display) {
        int evBase = 0, errBase = 0;
        altTab.hasComposite = XCompositeQueryExtension(altTab.x11Display, &evBase, &errBase) != False;
        altTab.atomClientList = XInternAtom(altTab.x11Display, "_NET_CLIENT_LIST", False);
        altTab.atomActiveWindow = XInternAtom(altTab.x11Display, "_NET_ACTIVE_WINDOW", False);
        altTab.atomNetWmName = XInternAtom(altTab.x11Display, "_NET_WM_NAME", False);
        altTab.atomUtf8String = XInternAtom(altTab.x11Display, "UTF8_STRING", False);
        altTab.atomWindowType = XInternAtom(altTab.x11Display, "_NET_WM_WINDOW_TYPE", False);
        altTab.atomTypeDock = XInternAtom(altTab.x11Display, "_NET_WM_WINDOW_TYPE_DOCK", False);
        altTab.atomTypeUtility = XInternAtom(altTab.x11Display, "_NET_WM_WINDOW_TYPE_UTILITY", False);
        altTab.atomTypeDesktop = XInternAtom(altTab.x11Display, "_NET_WM_WINDOW_TYPE_DESKTOP", False);
        XSelectInput(altTab.x11Display, DefaultRootWindow(altTab.x11Display), PropertyChangeMask);
        altTab.cacheDirty = true;
    }
}

void AltTab_HandleEvent(const SDL_Event* event) {
    if (!event) {
        return;
    }

    if (event->type == SDL_EVENT_KEY_DOWN) {
        if (event->key.key == SDLK_TAB && (event->key.mod & SDL_KMOD_ALT)) {
            int dir = (event->key.mod & SDL_KMOD_SHIFT) ? -1 : 1;
            AltTab_OpenOrStep(dir);
            return;
        }
        if (altTab.visible) {
            if (event->key.key == SDLK_RIGHT) {
                AltTab_OpenOrStep(1);
                return;
            }
            if (event->key.key == SDLK_LEFT) {
                AltTab_OpenOrStep(-1);
                return;
            }
            if (event->key.key == SDLK_ESCAPE) {
                AltTab_Close(false);
                return;
            }
            if (event->key.key == SDLK_RETURN) {
                AltTab_Close(true);
                return;
            }
        }
    } else if (event->type == SDL_EVENT_KEY_UP) {
        if (altTab.visible && (event->key.key == SDLK_LALT || event->key.key == SDLK_RALT)) {
            AltTab_Close(true);
            return;
        }
    }

    SDL_WindowID winId = altTab.window ? SDL_GetWindowID(altTab.window) : 0;
    if (winId == 0) {
        return;
    }

    if (event->type == SDL_EVENT_WINDOW_CLOSE_REQUESTED && event->window.windowID == winId) {
        AltTab_Close(false);
    } else if (event->type == SDL_EVENT_WINDOW_FOCUS_LOST && event->window.windowID == winId) {
        AltTab_Close(false);
    } else if (event->type == SDL_EVENT_WINDOW_MOUSE_ENTER && event->window.windowID == winId) {
        altTab.mouseInside = true;
    } else if (event->type == SDL_EVENT_MOUSE_MOTION && event->motion.windowID == winId) {
        altTab.mouseInside = true;
    } else if (event->type == SDL_EVENT_WINDOW_MOUSE_LEAVE && event->window.windowID == winId) {
        altTab.mouseInside = false;
    } else if (event->type == SDL_EVENT_MOUSE_BUTTON_DOWN && event->button.windowID == winId &&
               event->button.button == SDL_BUTTON_LEFT) {
        altTab.mousePressed = true;
    } else if (event->type == SDL_EVENT_MOUSE_BUTTON_UP && event->button.windowID == winId &&
               event->button.button == SDL_BUTTON_LEFT) {
        altTab.mouseReleased = true;
    }
}

void AltTab_Render(float theme, float deltaTime) {
    AltTab_UpdatePreviewCache();
    if ((!altTab.visible && !altTab.closing) || !altTab.window || !altTab.clayCtx) {
        return;
    }

    float dt = Ui_ClampDt(deltaTime);
    if (altTab.closing) {
        altTab.openAnim = Ui_Damp(altTab.openAnim, 0.0f, 18.0f, dt);
        if (altTab.openAnim <= 0.005f) {
            altTab.closing = false;
            SDL_HideWindow(altTab.window);
            AltTab_ClearItems();
            return;
        }
    } else {
        altTab.openAnim = Ui_Damp(altTab.openAnim, 1.0f, 16.0f, dt);
    }

    int curY = AltTab_ComputeEasedY(altTab.openAnim, altTab.closing, altTab.startY, altTab.targetY);
    if (curY != altTab.lastSetY) {
        altTab.lastSetY = curY;
        SDL_SetWindowPosition(altTab.window, altTab.posX, curY);
    }

    Clay_Context* prevCtx = Clay_GetCurrentContext();
    Clay_SetCurrentContext(altTab.clayCtx);

    float mx = 0.0f, my = 0.0f;
    SDL_MouseButtonFlags buttons = SDL_GetMouseState(&mx, &my);
    bool hasFocus = !altTab.closing && (SDL_GetMouseFocus() == altTab.window);
    UiMouseState mouse = {.x = (altTab.mouseInside && hasFocus) ? mx : -1.0f,
                          .y = (altTab.mouseInside && hasFocus) ? my : -1.0f,
                          .down = hasFocus && (buttons & SDL_BUTTON_LMASK) != 0,
                          .pressed = !altTab.closing && altTab.mousePressed,
                          .released = !altTab.closing && altTab.mouseReleased,
                          .deltaTime = deltaTime,
                          .theme = theme};
    altTab.mousePressed = false;
    altTab.mouseReleased = false;

    Clay_SetPointerState((Clay_Vector2){mouse.x, mouse.y}, mouse.down || mouse.pressed);

    Clay_Color bg = Ui_LerpColor((Clay_Color){242, 242, 246, 255}, UI_DARK(SURFACE), theme);
    Clay_Color border = Ui_LerpColor((Clay_Color){184, 184, 194, 255}, UI_DARK(BORDER), theme);
    Clay_Color previewBg = Ui_LerpColor((Clay_Color){224, 224, 232, 255}, UI_DARK(BACKGROUND), theme);
    Clay_Color previewBorder = Ui_LerpColor((Clay_Color){194, 194, 204, 255}, UI_DARK(BORDER), theme);
    Clay_Color text = Ui_LerpColor((Clay_Color){25, 25, 28, 255}, UI_DARK(TEXT), theme);
    Clay_Color muted = Ui_LerpColor((Clay_Color){104, 104, 116, 255}, UI_DARK(MUTED), theme);
    Clay_Color cardHoverBg = Ui_LerpColor((Clay_Color){230, 230, 238, 255}, UI_DARK(RAISED), theme);
    Clay_Color cardActiveBg = Ui_LerpColor((Clay_Color){255, 255, 255, 255}, UI_DARK(SELECTION), theme);
    Clay_Color cardActiveBorder = Ui_LerpColor((Clay_Color){0, 122, 255, 255}, UI_DARK(ACCENT), theme);

    bool commitClick = false;
    int numRows = (altTab.count + ALTTAB_COLS_MAX - 1) / ALTTAB_COLS_MAX;

    Clay_BeginLayout();

    CLAY(CLAY_ID("AltTabRoot"),
         {.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)},
                     .padding = {.left = ALTTAB_PADDING,
                                 .right = ALTTAB_PADDING,
                                 .top = ALTTAB_PADDING,
                                 .bottom = (uint16_t)altTab.bottomPadding},
                     .layoutDirection = CLAY_TOP_TO_BOTTOM,
                     .childGap = ALTTAB_CARD_GAP},
          .backgroundColor = bg,
          .border = {.width = {.left = 1, .right = 1, .top = 1, .bottom = 1}, .color = border}}) {
        for (int r = 0; r < numRows; r++) {
            CLAY(CLAY_IDI("AltTabRowGroup", r), {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                                                            .layoutDirection = CLAY_LEFT_TO_RIGHT,
                                                            .childGap = ALTTAB_CARD_GAP}}) {
                int start = r * ALTTAB_COLS_MAX;
                int end = start + ALTTAB_COLS_MAX;
                if (end > altTab.count)
                    end = altTab.count;

                for (int i = start; i < end; i++) {
                    Clay_ElementId cardId = CLAY_IDI("AltTabCard", i);
                    bool hovered = Clay_PointerOver(cardId);
                    if (hovered && mouse.pressed) {
                        altTab.selected = i;
                    }
                    if (Ui_UpdateClickState(hovered, &altTab.cardPressed[i], mouse)) {
                        altTab.selected = i;
                        commitClick = true;
                    }

                    bool isSelected = (altTab.selected == i);
                    altTab.cardHover[i] = Ui_Damp(altTab.cardHover[i], hovered ? 1.0f : 0.0f, 18.0f, dt);
                    altTab.cardActive[i] = Ui_Damp(altTab.cardActive[i], isSelected ? 1.0f : 0.0f, 18.0f, dt);

                    float h = altTab.cardHover[i];
                    float a = altTab.cardActive[i];

                    Clay_Color restOrHover =
                        Ui_LerpColor((Clay_Color){cardHoverBg.r, cardHoverBg.g, cardHoverBg.b, 0.0f}, cardHoverBg, h);
                    Clay_Color cardBg = Ui_LerpColor(restOrHover, cardActiveBg, a);
                    Clay_Color cardBorder = {cardActiveBorder.r, cardActiveBorder.g, cardActiveBorder.b, 255.0f * a};
                    Clay_Color titleColor = Ui_LerpColor(muted, text, SDL_max(h, a));

                    CLAY(cardId,
                         {.layout = {.sizing = {.width = CLAY_SIZING_FIXED(ALTTAB_CARD_W),
                                                .height = CLAY_SIZING_FIXED(ALTTAB_CARD_H)},
                                     .padding = {.left = 10, .right = 10, .top = 8, .bottom = 10},
                                     .layoutDirection = CLAY_TOP_TO_BOTTOM,
                                     .childGap = 8,
                                     .childAlignment = {.x = CLAY_ALIGN_X_CENTER}},
                          .cornerRadius = CLAY_CORNER_RADIUS(10),
                          .backgroundColor = cardBg,
                          .border = {.width = {.left = 1, .right = 1, .top = 1, .bottom = 1}, .color = cardBorder}}) {
                        CLAY(CLAY_IDI("AltTabTitleRow", i),
                             {.layout = {.sizing = {.width = CLAY_SIZING_FIXED(ALTTAB_PREVIEW_W),
                                                    .height = CLAY_SIZING_FIXED(20)},
                                         .layoutDirection = CLAY_LEFT_TO_RIGHT,
                                         .childGap = 6,
                                         .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
                            if (altTab.items[i].icon) {
                                CLAY(CLAY_IDI("AltTabItemIcon", i),
                                     {.layout = {.sizing = {.width = CLAY_SIZING_FIXED((float)ALTTAB_ICON_SIZE),
                                                            .height = CLAY_SIZING_FIXED((float)ALTTAB_ICON_SIZE)}},
                                      .image = {.imageData = altTab.items[i].icon}}) {
                                }
                            } else {
                                Clay_Color badgeBg = {titleColor.r, titleColor.g, titleColor.b, 38.0f};
                                CLAY(
                                    CLAY_IDI("AltTabFallbackBadge", i),
                                    {.layout = {.sizing = {.width = CLAY_SIZING_FIXED((float)ALTTAB_ICON_SIZE),
                                                           .height = CLAY_SIZING_FIXED((float)ALTTAB_ICON_SIZE)},
                                                .childAlignment = {.x = CLAY_ALIGN_X_CENTER, .y = CLAY_ALIGN_Y_CENTER}},
                                     .cornerRadius = CLAY_CORNER_RADIUS(4),
                                     .backgroundColor = badgeBg}) {
                                    CLAY_TEXT(
                                        AltTab_DynStr(altTab.items[i].fallbackChar),
                                        CLAY_TEXT_CONFIG(
                                            {.fontId = FONT_ID_GOOGLE_SANS, .fontSize = 10, .textColor = titleColor}));
                                }
                            }

                            CLAY(CLAY_IDI("AltTabTitleWrap", i),
                                 {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                                             .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}},
                                  .clip = {.horizontal = true}}) {
                                CLAY_TEXT(AltTab_DynStr(altTab.items[i].title),
                                          CLAY_TEXT_CONFIG({.fontId = FONT_ID_GOOGLE_SANS,
                                                            .fontSize = 13,
                                                            .textColor = titleColor,
                                                            .wrapMode = CLAY_TEXT_WRAP_NONE}));
                            }
                        }

                        CLAY(CLAY_IDI("AltTabPreviewFrame", i),
                             {.layout = {.sizing = {.width = CLAY_SIZING_FIXED(ALTTAB_PREVIEW_W),
                                                    .height = CLAY_SIZING_FIXED(ALTTAB_PREVIEW_H)},
                                         .childAlignment = {.x = CLAY_ALIGN_X_CENTER, .y = CLAY_ALIGN_Y_CENTER}},
                              .cornerRadius = CLAY_CORNER_RADIUS(6),
                              .backgroundColor = previewBg,
                              .border = {.width = {.left = 1, .right = 1, .top = 1, .bottom = 1},
                                         .color = previewBorder},
                              .clip = {.horizontal = true, .vertical = true}}) {
                            if (altTab.items[i].preview) {
                                CLAY(CLAY_IDI("AltTabPreviewImg", i),
                                     {.layout = {.sizing = {.width = CLAY_SIZING_FIXED((float)altTab.items[i].previewW),
                                                            .height =
                                                                CLAY_SIZING_FIXED((float)altTab.items[i].previewH)}},
                                      .image = {.imageData = altTab.items[i].preview}}) {
                                }
                            } else {
                                const char* placeholder =
                                    altTab.items[i].appClass[0] ? altTab.items[i].appClass : "No preview";
                                CLAY_TEXT(AltTab_DynStr(placeholder),
                                          CLAY_TEXT_CONFIG(
                                              {.fontId = FONT_ID_GOOGLE_SANS, .fontSize = 12, .textColor = muted}));
                            }
                        }
                    }
                }
            }
        }
    }

    Clay_RenderCommandArray cmds = Clay_EndLayout(deltaTime);
    SDL_Clay_RenderClayCommands(&altTab.rendererData, &cmds);
    SDL_RenderPresent(altTab.rendererData.renderer);

    Clay_SetCurrentContext(prevCtx);

    if (commitClick) {
        AltTab_Close(true);
    }
}

void AltTab_Cleanup(void) {
    AltTab_ClearItems();
    AltTab_ClearPreviewCache();
    XdeIconLookup_DestroyIndex(altTab.iconIndex);
    altTab.iconIndex = NULL;

    if (altTab.x11Display) {
        XCloseDisplay(altTab.x11Display);
        altTab.x11Display = NULL;
    }

    if (altTab.rendererData.fonts) {
        for (int i = 0; i < FONT_COUNT; i++) {
            if (altTab.rendererData.fonts[i]) {
                TTF_CloseFont(altTab.rendererData.fonts[i]);
            }
        }
        SDL_free(altTab.rendererData.fonts);
        altTab.rendererData.fonts = NULL;
    }

    free(altTab.clayMemory);
    altTab.clayMemory = NULL;
    altTab.clayCtx = NULL;

    if (altTab.rendererData.textEngine) {
        TTF_DestroyRendererTextEngine(altTab.rendererData.textEngine);
        altTab.rendererData.textEngine = NULL;
    }
    if (altTab.rendererData.renderer) {
        SDL_DestroyRenderer(altTab.rendererData.renderer);
        altTab.rendererData.renderer = NULL;
    }
    if (altTab.window) {
        SDL_DestroyWindow(altTab.window);
        altTab.window = NULL;
    }
}

bool AltTab_IsVisible(void) {
    return altTab.visible || altTab.closing;
}
