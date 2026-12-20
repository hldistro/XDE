#define _POSIX_C_SOURCE 200809L
#define CLAY_IMPLEMENTATION
#include "clay.h"
#include "common/xde_ipc.h"
#include "common/xde_palette.h"
#include "history.h"
#include "ui/asset_path.h"
#include "ui/fonts.h"
#include "ui/widgets/ui_common.h"
#include "x11_clip.h"

#include <SDL3/SDL.h>
#include <SDL3_image/SDL_image.h>
#include <SDL3_ttf/SDL_ttf.h>
#include <X11/Xlib.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include "clay_renderer_SDL3.c"

/* Scaled x1.7 from the 200x300 mockup in .d */
#define CLIP_WIN_W 340
#define CLIP_WIN_H 510
#define CLIP_HEADER_H 46
#define CLIP_OUTER_PAD 10
#define CLIP_CARD_GAP 8
#define CLIP_CARD_PAD_X 14
#define CLIP_CARD_PAD_Y 9
#define CLIP_CARD_RADIUS 12
#define CLIP_IMG_MAX_W 296
#define CLIP_IMG_MAX_H 152

typedef struct {
    XdeClipCtx* x11;
    ClipboardHistory history;
    XdeSettingsState settings;
    XdeIpcClient ipc;

    SDL_Window* window;
    Clay_SDL3RendererData rendererData;
    void* clayMem;

    int ctrlSockFd;
    char ctrlSockPath[256];
    int lockFd;

    bool visible;
    bool everFocused;
    bool running;
    bool dirty;
    bool pastePending;
    uint64_t pasteAtMs;
    Window prevActiveWin;
    uint64_t shownAtMs;
    uint64_t lastRenderedRev;

    int selectedIdx;
    int hoveredIdx;
    float cardHover[CLIPBOARD_MAX_ITEMS];
    float currentTheme;
    float targetTheme;
} ClipboardApp;

static volatile sig_atomic_t g_quitSignal = 0;

static void HandleSignal(int sig) {
    (void)sig;
    g_quitSignal = 1;
}

static void GetControlSocketPath(char* out, size_t outSize) {
    const char* envSock = getenv("XDE_CLIPBOARD_SOCKET");
    if (envSock && envSock[0]) {
        snprintf(out, outSize, "%s", envSock);
        return;
    }
    const char* runtimeDir = getenv("XDG_RUNTIME_DIR");
    if (runtimeDir && runtimeDir[0]) {
        snprintf(out, outSize, "%s/xde-clipboard.sock", runtimeDir);
        return;
    }
    snprintf(out, outSize, "/tmp/xde-clipboard-%lu.sock", (unsigned long)getuid());
}

static int AcquireDaemonLock(void) {
    char path[256];
    const char* runtimeDir = getenv("XDG_RUNTIME_DIR");
    if (runtimeDir && runtimeDir[0]) {
        snprintf(path, sizeof(path), "%s/xde-clipboardd.lock", runtimeDir);
    } else {
        snprintf(path, sizeof(path), "/tmp/xde-clipboardd-%lu.lock", (unsigned long)getuid());
    }

    int fd = open(path, O_CREAT | O_RDWR | O_CLOEXEC, 0600);
    if (fd < 0) {
        return -2;
    }
    if (flock(fd, LOCK_EX | LOCK_NB) != 0) {
        int err = errno;
        close(fd);
        return (err == EWOULDBLOCK || err == EAGAIN) ? -1 : -2;
    }
    return fd;
}

static bool SendToggleCommand(const char* cmd) {
    char path[256];
    GetControlSocketPath(path, sizeof(path));

    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        return false;
    }
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    if (strlen(path) >= sizeof(addr.sun_path)) {
        close(fd);
        return false;
    }
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", path);
    if (connect(fd, (const struct sockaddr*)&addr, sizeof(addr)) != 0) {
        close(fd);
        return false;
    }
    size_t len = strlen(cmd);
    ssize_t written = write(fd, cmd, len);
    close(fd);
    return written == (ssize_t)len;
}

static int InitControlSocket(char* outPath, size_t outSize) {
    GetControlSocketPath(outPath, outSize);
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        return -1;
    }
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    if (strlen(outPath) >= sizeof(addr.sun_path)) {
        close(fd);
        return -1;
    }
    unlink(outPath);
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", outPath);
    if (bind(fd, (const struct sockaddr*)&addr, sizeof(addr)) != 0) {
        close(fd);
        return -1;
    }
    chmod(outPath, 0600);
    if (listen(fd, 8) != 0) {
        close(fd);
        unlink(outPath);
        return -1;
    }
    return fd;
}

static void HandleClayErrors(Clay_ErrorData errorData) {
    fprintf(stderr, "xde-clipboardd Clay error: %s\n", errorData.errorText.chars);
}

static inline Clay_Dimensions Clipboard_MeasureText(Clay_StringSlice text, Clay_TextElementConfig* config,
                                                    void* userData) {
    TTF_Font** fonts = (TTF_Font**)userData;
    TTF_Font* font = fonts ? fonts[config->fontId] : NULL;
    if (!font) {
        return (Clay_Dimensions){0, 0};
    }
    int width = 0, height = 0;
    TTF_SetFontSize(font, config->fontSize);
    TTF_GetStringSize(font, text.chars, text.length, &width, &height);
    return (Clay_Dimensions){(float)width, (float)height};
}

static Clay_String DynStr(const char* s) {
    return (Clay_String){.isStaticallyAllocated = false, .length = (int32_t)strlen(s), .chars = s};
}

static void FocusX11Window(SDL_Window* win) {
    if (!win) {
        return;
    }
    SDL_PropertiesID props = SDL_GetWindowProperties(win);
    Display* dpy = (Display*)SDL_GetPointerProperty(props, SDL_PROP_WINDOW_X11_DISPLAY_POINTER, NULL);
    Window xwin = (Window)SDL_GetNumberProperty(props, SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0);
    if (dpy && xwin) {
        XSetInputFocus(dpy, xwin, RevertToParent, CurrentTime);
        XRaiseWindow(dpy, xwin);
        XFlush(dpy);
    }
}

static void OnHistoryEvict(void* uiHandle, void* userData) {
    (void)userData;
    if (uiHandle) {
        SDL_DestroyTexture((SDL_Texture*)uiHandle);
    }
}

static void OnCapturedText(const char* utf8, size_t len, void* userData) {
    ClipboardApp* app = (ClipboardApp*)userData;
    if (ClipboardHistory_PushText(&app->history, utf8, len)) {
        app->dirty = true;
    }
}

static void OnCapturedImage(const uint8_t* png, size_t len, void* userData) {
    ClipboardApp* app = (ClipboardApp*)userData;
    if (ClipboardHistory_PushImage(&app->history, png, len)) {
        app->dirty = true;
    }
}

static void OnOwnerLost(void* userData) {
    ClipboardApp* app = (ClipboardApp*)userData;
    if (app->history.count > 0) {
        XdeClip_ClaimItem(app->x11, &app->history.items[0]);
    }
}

static void OnSettingsUpdate(const XdeSettingsState* state, void* userData) {
    ClipboardApp* app = (ClipboardApp*)userData;
    if (!app || !state) {
        return;
    }
    app->settings = *state;
    app->targetTheme = state->darkTheme ? 1.0f : 0.0f;
    app->dirty = true;
}

static SDL_Texture* EnsureItemTexture(ClipboardApp* app, ClipboardItem* item, int width, int height) {
    if (!item || item->kind != CLIP_ITEM_IMAGE || !item->data || item->size == 0) {
        return NULL;
    }
    if (item->uiHandle) {
        return (SDL_Texture*)item->uiHandle;
    }
    SDL_IOStream* io = SDL_IOFromConstMem(item->data, item->size);
    if (!io) {
        return NULL;
    }
    SDL_Surface* surf = IMG_Load_IO(io, true);
    if (!surf) {
        return NULL;
    }
    if (surf->w > width || surf->h > height) {
        SDL_Surface* thumbnail = SDL_ScaleSurface(surf, width, height, SDL_SCALEMODE_LINEAR);
        SDL_DestroySurface(surf);
        if (!thumbnail) {
            return NULL;
        }
        surf = thumbnail;
    }
    SDL_Texture* tex = SDL_CreateTextureFromSurface(app->rendererData.renderer, surf);
    SDL_DestroySurface(surf);
    if (tex) {
        SDL_SetTextureScaleMode(tex, SDL_SCALEMODE_LINEAR);
        item->uiHandle = tex;
    }
    return tex;
}

static void PositionWindowNearPanelbar(ClipboardApp* app) {
    if (!app->window) {
        return;
    }
    SDL_DisplayID primary = SDL_GetPrimaryDisplay();
    SDL_Rect bounds = {0, 0, 1920, 1080};
    if (primary) {
        SDL_GetDisplayBounds(primary, &bounds);
    }

    int panelH = app->settings.panelbarHeight;
    if (panelH < 32) {
        panelH = 32;
    }
    if (panelH > 56) {
        panelH = 56;
    }

    int sideMargin = app->settings.panelbarFullWidth ? 12 : XdePanelbar_SideMargin(bounds.w);
    if (sideMargin < 0) {
        sideMargin = 12;
    }
    int posX = bounds.x + bounds.w - sideMargin - CLIP_WIN_W;
    if (posX < bounds.x + 8) {
        posX = bounds.x + 8;
    }

    int posY;
    if (app->settings.panelbarVisible && app->settings.panelbarPosition != XDE_PANELBAR_POS_TOP) {
        int panelY = bounds.y + bounds.h - panelH;
        posY = panelY - CLIP_WIN_H - 8;
    } else if (app->settings.panelbarVisible && app->settings.panelbarPosition == XDE_PANELBAR_POS_TOP) {
        posY = bounds.y + panelH + 8;
    } else {
        posY = bounds.y + bounds.h - CLIP_WIN_H - 12;
    }
    if (posY < bounds.y + 8) {
        posY = bounds.y + 8;
    }

    SDL_SetWindowPosition(app->window, posX, posY);
}

static void RenderPopup(ClipboardApp* app, float dt, UiMouseState mouse, int* outClickedIdx);

static Window GetSdlX11Window(SDL_Window* win) {
    if (!win) {
        return None;
    }
    SDL_PropertiesID props = SDL_GetWindowProperties(win);
    return (Window)SDL_GetNumberProperty(props, SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0);
}

static void SetPopupVisible(ClipboardApp* app, bool visible) {
    if (!app->window || app->visible == visible) {
        return;
    }
    app->visible = visible;
    if (visible) {
        app->pastePending = false;
        app->prevActiveWin = XdeClip_GetActiveWindow(app->x11, GetSdlX11Window(app->window));
        app->selectedIdx = 0;
        app->hoveredIdx = -1;
        app->everFocused = false;
        memset(app->cardHover, 0, sizeof(app->cardHover));
        app->shownAtMs = SDL_GetTicks();
        app->currentTheme = app->targetTheme;
        Clay_ScrollContainerData sc = Clay_GetScrollContainerData(CLAY_ID("ClipScroll"));
        if (sc.found && sc.scrollPosition) {
            sc.scrollPosition->y = 0.0f;
        }
        PositionWindowNearPanelbar(app);
        app->dirty = true;
        UiMouseState idleMouse = {.deltaTime = 0.0f, .theme = app->currentTheme};
        RenderPopup(app, 0.0f, idleMouse, NULL);
        SDL_ShowWindow(app->window);
        SDL_RaiseWindow(app->window);
        FocusX11Window(app->window);
    } else {
        SDL_HideWindow(app->window);
    }
}

static void SelectItemAndClose(ClipboardApp* app, int idx) {
    bool claimed = false;
    if (idx >= 0 && idx < app->history.count) {
        claimed = XdeClip_ClaimItem(app->x11, &app->history.items[idx]);
        ClipboardHistory_Promote(&app->history, idx);
    }
    SetPopupVisible(app, false);
    if (claimed && app->prevActiveWin != None) {
        XdeClip_RestoreFocus(app->x11, app->prevActiveWin);
        app->pastePending = true;
        app->pasteAtMs = SDL_GetTicks() + 70;
    }
}

static void PollControlSocket(ClipboardApp* app) {
    if (app->ctrlSockFd < 0) {
        return;
    }
    for (;;) {
        int client = accept(app->ctrlSockFd, NULL, NULL);
        if (client < 0) {
            break;
        }
        char buf[64] = {0};
        ssize_t n = read(client, buf, sizeof(buf) - 1);
        close(client);
        if (n <= 0) {
            continue;
        }
        while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r' || buf[n - 1] == ' ')) {
            buf[--n] = '\0';
        }
        if (strcmp(buf, "TOGGLE") == 0) {
            SetPopupVisible(app, !app->visible);
        } else if (strcmp(buf, "SHOW") == 0) {
            SetPopupVisible(app, true);
        } else if (strcmp(buf, "HIDE") == 0) {
            SetPopupVisible(app, false);
        } else if (strcmp(buf, "QUIT") == 0) {
            app->running = false;
        }
    }
}

static void CalcThumbSize(int srcW, int srcH, float* outW, float* outH) {
    if (srcW <= 0 || srcH <= 0) {
        *outW = (float)CLIP_IMG_MAX_W;
        *outH = 120.0f;
        return;
    }
    float scaleX = (float)CLIP_IMG_MAX_W / (float)srcW;
    float scaleY = (float)CLIP_IMG_MAX_H / (float)srcH;
    float scale = scaleX < scaleY ? scaleX : scaleY;
    if (scale > 1.0f) {
        scale = 1.0f;
    }
    *outW = SDL_roundf((float)srcW * scale);
    *outH = SDL_roundf((float)srcH * scale);
    if (*outW < 32.0f) {
        *outW = 32.0f;
    }
    if (*outH < 24.0f) {
        *outH = 24.0f;
    }
}

static size_t NextUtf8CodepointLen(const char* s) {
    unsigned char c = (unsigned char)s[0];
    if (c == 0) {
        return 0;
    }
    if ((c & 0x80U) == 0) {
        return 1;
    }
    if ((c & 0xE0U) == 0xC0U && s[1] != '\0') {
        return 2;
    }
    if ((c & 0xF0U) == 0xE0U && s[1] != '\0' && s[2] != '\0') {
        return 3;
    }
    if ((c & 0xF8U) == 0xF0U && s[1] != '\0' && s[2] != '\0' && s[3] != '\0') {
        return 4;
    }
    return 1;
}

static int MeasureTextWidth(TTF_Font* font, float fontSize, const char* s, size_t len) {
    if (!font || !s || len == 0) {
        return 0;
    }
    int w = 0, h = 0;
    TTF_SetFontSize(font, fontSize);
    TTF_GetStringSize(font, s, len, &w, &h);
    return w;
}

/* Wrap UTF-8 text (including unbroken URLs/tokens) to maxWidthPx and clamp to maxLines with "...". */
static void WrapPreviewToLines(TTF_Font* font, float fontSize, const char* src, int maxWidthPx, int maxLines,
                               char* out, size_t outSize) {
    if (!out || outSize == 0) {
        return;
    }
    out[0] = '\0';
    if (!src || !src[0] || outSize < 5 || maxLines < 1) {
        return;
    }
    if (!font || maxWidthPx <= 0) {
        snprintf(out, outSize, "%s", src);
        return;
    }

    size_t maxOut = outSize - 4;
    size_t outLen = 0;
    int line = 1;
    const char* p = src;
    bool truncated = false;

    while (*p && outLen < maxOut) {
        if (*p == '\n') {
            if (line >= maxLines) {
                truncated = (p[1] != '\0');
                break;
            }
            out[outLen++] = '\n';
            line++;
            p++;
            continue;
        }

        const char* lineStart = p;
        const char* lastSpace = NULL;
        const char* fitEnd = p;

        while (*p && *p != '\n') {
            size_t cp = NextUtf8CodepointLen(p);
            const char* next = p + cp;
            int w = MeasureTextWidth(font, fontSize, lineStart, (size_t)(next - lineStart));
            if (w > maxWidthPx && p > lineStart) {
                break;
            }
            if (*p == ' ' || *p == '\t') {
                lastSpace = p;
            }
            fitEnd = next;
            p = next;
        }

        const char* emitEnd = fitEnd;
        const char* nextPos = p;
        if (*p && *p != '\n') {
            if (lastSpace && lastSpace > lineStart) {
                emitEnd = lastSpace;
                nextPos = lastSpace + 1;
                while (*nextPos == ' ' || *nextPos == '\t') {
                    nextPos++;
                }
            } else {
                emitEnd = fitEnd;
                nextPos = p;
            }
        } else if (*p == '\n') {
            nextPos = p + 1;
        }

        /* Trim trailing spaces from emitted line. */
        while (emitEnd > lineStart && (emitEnd[-1] == ' ' || emitEnd[-1] == '\t')) {
            emitEnd--;
        }

        bool hasMore = (*nextPos != '\0');
        size_t chunkLen = (size_t)(emitEnd - lineStart);
        if (chunkLen > maxOut - outLen) {
            chunkLen = maxOut - outLen;
            hasMore = true;
        }
        memcpy(out + outLen, lineStart, chunkLen);
        outLen += chunkLen;

        if (!hasMore) {
            break;
        }
        if (line >= maxLines) {
            truncated = true;
            break;
        }
        if (outLen >= maxOut) {
            truncated = true;
            break;
        }
        out[outLen++] = '\n';
        line++;
        p = nextPos;
    }

    if (truncated) {
        /* Trim back cleanly off UTF-8 continuation bytes so "..." fits inside maxWidthPx. */
        const char* lastNl = NULL;
        for (size_t i = outLen; i > 0; i--) {
            if (out[i - 1] == '\n') {
                lastNl = &out[i - 1];
                break;
            }
        }
        size_t lineOff = lastNl ? (size_t)(lastNl - out + 1) : 0;
        while (outLen > lineOff) {
            char cand[CLIPBOARD_PREVIEW_MAX_BYTES + 16];
            size_t tailLen = outLen - lineOff;
            if (tailLen + 4 < sizeof(cand)) {
                memcpy(cand, out + lineOff, tailLen);
                memcpy(cand + tailLen, "...", 4);
                if (MeasureTextWidth(font, fontSize, cand, tailLen + 3) <= maxWidthPx) {
                    break;
                }
            }
            outLen--;
            while (outLen > lineOff && ((unsigned char)out[outLen] & 0xC0U) == 0x80U) {
                outLen--;
            }
        }
        while (outLen > lineOff && (out[outLen - 1] == ' ' || out[outLen - 1] == '\t')) {
            outLen--;
        }
        if (outLen + 3 < outSize) {
            memcpy(out + outLen, "...", 3);
            outLen += 3;
        }
    }
    out[outLen] = '\0';
}

static void RenderPopup(ClipboardApp* app, float dt, UiMouseState mouse, int* outClickedIdx) {
    if (outClickedIdx) {
        *outClickedIdx = -1;
    }
    float theme = app->currentTheme;
    const float innerW = (float)(CLIP_WIN_W - CLIP_OUTER_PAD * 2);
    const int textMaxW = (int)innerW - CLIP_CARD_PAD_X * 2 - 4;
    static char wrappedBufs[CLIPBOARD_MAX_ITEMS][CLIPBOARD_PREVIEW_MAX_BYTES + 16];
    static char metaBufs[CLIPBOARD_MAX_ITEMS][64];

    /* Light palette matches mockup .d (#FFFFFF bg, #D9D9D9 card, #000000 text). */
    Clay_Color bgCol = Ui_LerpColor((Clay_Color){255, 255, 255, 255}, UI_DARK(SURFACE), theme);
    Clay_Color cardCol = Ui_LerpColor((Clay_Color){217, 217, 217, 255}, UI_DARK(RAISED), theme);
    Clay_Color cardHoverCol = Ui_LerpColor((Clay_Color){202, 202, 208, 255}, UI_DARK(SELECTION), theme);
    Clay_Color textCol = Ui_LerpColor((Clay_Color){0, 0, 0, 255}, UI_DARK(TEXT), theme);
    Clay_Color mutedCol = Ui_LerpColor((Clay_Color){112, 112, 120, 255}, UI_DARK(MUTED), theme);

    unsigned char ar = XDE_RED(XDE_DARK_ACCENT);
    unsigned char ag = XDE_GREEN(XDE_DARK_ACCENT);
    unsigned char ab = XDE_BLUE(XDE_DARK_ACCENT);
    XdeIpc_GetAccentRgb(app->settings.accentColor, &ar, &ag, &ab);
    Clay_Color accentBorder = {ar, ag, ab, 235};

    app->hoveredIdx = -1;
    Clay_BeginLayout();

    CLAY(CLAY_ID("ClipRoot"),
         {.layout = {.sizing = {CLAY_SIZING_FIXED(CLIP_WIN_W), CLAY_SIZING_FIXED(CLIP_WIN_H)},
                     .layoutDirection = CLAY_TOP_TO_BOTTOM,
                     .padding = {.left = CLIP_OUTER_PAD, .right = CLIP_OUTER_PAD, .bottom = CLIP_OUTER_PAD}},
          .backgroundColor = bgCol}) {
        /* Centered header "Clipboard" matching .d */
        CLAY(CLAY_ID("ClipHeader"),
             {.layout = {.sizing = {CLAY_SIZING_FIXED(innerW), CLAY_SIZING_FIXED(CLIP_HEADER_H)},
                         .childAlignment = {.x = CLAY_ALIGN_X_CENTER, .y = CLAY_ALIGN_Y_CENTER}}}) {
            CLAY_TEXT(CLAY_STRING("Clipboard"),
                      CLAY_TEXT_CONFIG({.fontId = FONT_ID_GOOGLE_SANS, .fontSize = 20, .textColor = textCol}));
        }

        CLAY(CLAY_ID("ClipScroll"),
             {.layout = {.sizing = {CLAY_SIZING_FIXED(innerW), CLAY_SIZING_GROW(0)},
                         .layoutDirection = CLAY_TOP_TO_BOTTOM,
                         .childGap = CLIP_CARD_GAP},
              .clip = {.horizontal = true, .vertical = true, .childOffset = Clay_GetScrollOffset()}}) {
            if (app->history.count == 0) {
                CLAY(CLAY_ID("ClipEmpty"),
                     {.layout = {.sizing = {CLAY_SIZING_FIXED(innerW), CLAY_SIZING_GROW(0)},
                                 .childAlignment = {.x = CLAY_ALIGN_X_CENTER, .y = CLAY_ALIGN_Y_CENTER}}}) {
                    CLAY_TEXT(CLAY_STRING("Clipboard is empty"),
                              CLAY_TEXT_CONFIG(
                                  {.fontId = FONT_ID_GOOGLE_SANS, .fontSize = 14, .textColor = mutedCol}));
                }
            } else {
                for (int i = 0; i < app->history.count; i++) {
                    ClipboardItem* item = &app->history.items[i];
                    Clay_ElementId cardId = CLAY_IDI("ClipCard", i);
                    bool hovered = Clay_PointerOver(cardId);
                    if (hovered) {
                        app->hoveredIdx = i;
                        if (mouse.released && outClickedIdx) {
                            *outClickedIdx = i;
                        }
                    }

                    bool selected = (i == app->selectedIdx);
                    float hoverTarget = hovered ? 1.0f : 0.0f;
                    app->cardHover[i] = Ui_Damp(app->cardHover[i], hoverTarget, 18.0f, dt);
                    Clay_Color fill = Ui_LerpColor(cardCol, cardHoverCol, app->cardHover[i]);
                    Clay_Color borderCol = selected ? accentBorder : (Clay_Color){0, 0, 0, 0};
                    uint16_t borderW = selected ? 2 : 0;

                    if (item->kind == CLIP_ITEM_IMAGE) {
                        float tw = 0.0f, th = 0.0f;
                        CalcThumbSize(item->imgWidth, item->imgHeight, &tw, &th);
                        SDL_Texture* tex = EnsureItemTexture(app, item, (int)tw, (int)th);

                        CLAY(cardId,
                             {.layout = {.sizing = {CLAY_SIZING_FIXED(innerW), CLAY_SIZING_FIT(0)},
                                         .padding = {.left = 12, .right = 12, .top = 7, .bottom = 7},
                                         .childAlignment = {.x = CLAY_ALIGN_X_CENTER, .y = CLAY_ALIGN_Y_CENTER}},
                              .cornerRadius = CLAY_CORNER_RADIUS(CLIP_CARD_RADIUS),
                              .backgroundColor = fill,
                              .border = {.width = {.left = borderW, .right = borderW, .top = borderW, .bottom = borderW},
                                         .color = borderCol}}) {
                            if (tex) {
                                CLAY(CLAY_IDI("ClipImg", i),
                                     {.layout = {.sizing = {CLAY_SIZING_FIXED(tw), CLAY_SIZING_FIXED(th)}},
                                      .image = {.imageData = tex}});
                            } else {
                                snprintf(metaBufs[i], sizeof(metaBufs[i]), "Image %d\xC3\x97%d", item->imgWidth,
                                         item->imgHeight);
                                CLAY_TEXT(DynStr(metaBufs[i]), CLAY_TEXT_CONFIG({.fontId = FONT_ID_GOOGLE_SANS,
                                                                                 .fontSize = 14,
                                                                                 .textColor = mutedCol}));
                            }
                        }
                    } else {
                        WrapPreviewToLines(app->rendererData.fonts[FONT_ID_GOOGLE_SANS], 14.0f, item->preview,
                                           textMaxW, 3, wrappedBufs[i], sizeof(wrappedBufs[i]));
                        CLAY(cardId,
                             {.layout = {.sizing = {CLAY_SIZING_FIXED(innerW), CLAY_SIZING_FIT(0)},
                                         .padding = {.left = CLIP_CARD_PAD_X,
                                                     .right = CLIP_CARD_PAD_X,
                                                     .top = CLIP_CARD_PAD_Y,
                                                     .bottom = CLIP_CARD_PAD_Y},
                                         .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}},
                              .cornerRadius = CLAY_CORNER_RADIUS(CLIP_CARD_RADIUS),
                              .backgroundColor = fill,
                              .border = {.width = {.left = borderW, .right = borderW, .top = borderW, .bottom = borderW},
                                         .color = borderCol}}) {
                            CLAY_TEXT(DynStr(wrappedBufs[i]),
                                      CLAY_TEXT_CONFIG({.fontId = FONT_ID_GOOGLE_SANS,
                                                        .fontSize = 14,
                                                        .textColor = textCol,
                                                        .wrapMode = CLAY_TEXT_WRAP_NONE}));
                        }
                    }
                }
            }
        }
    }

    Clay_RenderCommandArray cmds = Clay_EndLayout(Ui_ClampDt(dt));
    SDL_SetRenderDrawColor(app->rendererData.renderer, (Uint8)bgCol.r, (Uint8)bgCol.g, (Uint8)bgCol.b, 255);
    SDL_RenderClear(app->rendererData.renderer);
    SDL_Clay_RenderClayCommands(&app->rendererData, &cmds);
    SDL_RenderPresent(app->rendererData.renderer);
    app->lastRenderedRev = app->history.revision;
}

static bool AnyCardAnimating(const ClipboardApp* app) {
    if (SDL_fabsf(app->currentTheme - app->targetTheme) > 0.001f) {
        return true;
    }
    for (int i = 0; i < app->history.count; i++) {
        if (app->cardHover[i] > 0.001f && app->cardHover[i] < 0.999f) {
            return true;
        }
    }
    return false;
}

static void PrintUsage(const char* prog) {
    fprintf(stderr, "Usage: %s [--toggle | --help]\n", prog ? prog : "xde-clipboardd");
}

int main(int argc, char** argv) {
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--toggle") == 0) {
            return SendToggleCommand("TOGGLE\n") ? 0 : 1;
        } else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            PrintUsage(argv[0]);
            return 0;
        } else {
            fprintf(stderr, "xde-clipboardd: unknown option: %s\n", argv[i]);
            PrintUsage(argv[0]);
            return 1;
        }
    }

    signal(SIGTERM, HandleSignal);
    signal(SIGINT, HandleSignal);
    signal(SIGPIPE, SIG_IGN);

    ClipboardApp app;
    memset(&app, 0, sizeof(app));
    app.ctrlSockFd = -1;
    app.lockFd = AcquireDaemonLock();
    if (app.lockFd == -1) {
        /* Daemon is already running. */
        return 0;
    }

    app.ctrlSockFd = InitControlSocket(app.ctrlSockPath, sizeof(app.ctrlSockPath));
    ClipboardHistory_Init(&app.history, OnHistoryEvict, NULL);

    app.x11 = XdeClip_Create(OnCapturedText, OnCapturedImage, OnOwnerLost, &app);
    if (!app.x11) {
        ClipboardHistory_Free(&app.history);
        if (app.ctrlSockFd >= 0) {
            close(app.ctrlSockFd);
            unlink(app.ctrlSockPath);
        }
        if (app.lockFd >= 0) {
            close(app.lockFd);
        }
        return 1;
    }

    if (!SDL_Init(SDL_INIT_VIDEO) || !TTF_Init()) {
        fprintf(stderr, "xde-clipboardd: SDL/TTF init failed: %s\n", SDL_GetError());
        XdeClip_Destroy(app.x11);
        ClipboardHistory_Free(&app.history);
        if (app.ctrlSockFd >= 0) {
            close(app.ctrlSockFd);
            unlink(app.ctrlSockPath);
        }
        if (app.lockFd >= 0) {
            close(app.lockFd);
        }
        return 1;
    }

    SDL_WindowFlags flags = SDL_WINDOW_BORDERLESS | SDL_WINDOW_ALWAYS_ON_TOP | SDL_WINDOW_UTILITY | SDL_WINDOW_HIDDEN;
    if (!SDL_CreateWindowAndRenderer("Clipboard", CLIP_WIN_W, CLIP_WIN_H, flags, &app.window,
                                     &app.rendererData.renderer)) {
        fprintf(stderr, "xde-clipboardd: window creation failed: %s\n", SDL_GetError());
        TTF_Quit();
        SDL_Quit();
        XdeClip_Destroy(app.x11);
        ClipboardHistory_Free(&app.history);
        if (app.ctrlSockFd >= 0) {
            close(app.ctrlSockFd);
            unlink(app.ctrlSockPath);
        }
        if (app.lockFd >= 0) {
            close(app.lockFd);
        }
        return 1;
    }
    SDL_SetRenderVSync(app.rendererData.renderer, 1);

    app.rendererData.textEngine = TTF_CreateRendererTextEngine(app.rendererData.renderer);
    app.rendererData.fonts = SDL_calloc(FONT_COUNT, sizeof(TTF_Font*));
    char fontPath[768];
    Ui_ResolveAssetPath("assets/fonts/GoogleSans-Regular.ttf", fontPath, sizeof(fontPath));
    app.rendererData.fonts[FONT_ID_GOOGLE_SANS] = TTF_OpenFont(fontPath, 16.0f);
    if (app.rendererData.fonts[FONT_ID_GOOGLE_SANS]) {
        TTF_SetFontHinting(app.rendererData.fonts[FONT_ID_GOOGLE_SANS], TTF_HINTING_LIGHT);
    }

    uint64_t clayMemSize = Clay_MinMemorySize();
    app.clayMem = malloc(clayMemSize);
    Clay_Arena arena = Clay_CreateArenaWithCapacityAndMemory(clayMemSize, app.clayMem);
    Clay_Initialize(arena, (Clay_Dimensions){(float)CLIP_WIN_W, (float)CLIP_WIN_H},
                    (Clay_ErrorHandler){HandleClayErrors});
    Clay_SetMeasureTextFunction(Clipboard_MeasureText, app.rendererData.fonts);

    XdeIpc_DefaultState(&app.settings);
    XdeIpc_LoadState(&app.settings);
    app.targetTheme = app.settings.darkTheme ? 1.0f : 0.0f;
    app.currentTheme = app.targetTheme;
    XdeIpcClient_Init(&app.ipc);
    XdeIpcClient_EnsureConnected(&app.ipc);

    XdeClip_RequestCurrent(app.x11);

    app.running = true;
    uint64_t lastTicks = SDL_GetTicksNS();

    while (app.running && !g_quitSignal) {
        XdeClip_ProcessEvents(app.x11);
        PollControlSocket(&app);
        XdeIpcClient_Poll(&app.ipc, OnSettingsUpdate, NULL, &app);

        if (!app.running || g_quitSignal) {
            break;
        }

        if (app.pastePending && !app.visible && SDL_GetTicks() >= app.pasteAtMs) {
            app.pastePending = false;
            Window target = app.prevActiveWin;
            app.prevActiveWin = None;
            if (target != None) {
                XdeClip_SendPaste(app.x11, target);
            }
        }

        if (!app.visible) {
            struct pollfd pfds[3];
            nfds_t nfds = 0;
            int x11Fd = XdeClip_GetFd(app.x11);
            if (x11Fd >= 0) {
                pfds[nfds++] = (struct pollfd){.fd = x11Fd, .events = POLLIN, .revents = 0};
            }
            if (app.ctrlSockFd >= 0) {
                pfds[nfds++] = (struct pollfd){.fd = app.ctrlSockFd, .events = POLLIN, .revents = 0};
            }
            if (app.ipc.fd >= 0) {
                pfds[nfds++] = (struct pollfd){.fd = app.ipc.fd, .events = POLLIN, .revents = 0};
            }
            int timeoutMs = XdeClip_HasActiveTransfer(app.x11) ? 100 : -1;
            if (app.pastePending) {
                Uint64 nowMs = SDL_GetTicks();
                int waitMs = (nowMs >= app.pasteAtMs) ? 1 : (int)(app.pasteAtMs - nowMs);
                if (timeoutMs < 0 || waitMs < timeoutMs) {
                    timeoutMs = waitMs;
                }
            }
            poll(pfds, nfds, timeoutMs);
            lastTicks = SDL_GetTicksNS();
            continue;
        }

        uint64_t now = SDL_GetTicksNS();
        float dt = (float)(now - lastTicks) / 1e9f;
        lastTicks = now;
        if (dt > 0.05f) {
            dt = 0.05f;
        }

        app.currentTheme = Ui_Damp(app.currentTheme, app.targetTheme, 12.0f, dt);

        UiMouseState mouse = {.deltaTime = dt, .theme = app.currentTheme};
        Clay_Vector2 scrollDelta = {0, 0};
        bool hadEvent = false;
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            hadEvent = true;
            if (ev.type == SDL_EVENT_QUIT) {
                app.running = false;
            } else if (ev.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) {
                SetPopupVisible(&app, false);
            } else if (ev.type == SDL_EVENT_WINDOW_EXPOSED && !app.everFocused) {
                FocusX11Window(app.window);
                app.dirty = true;
            } else if (ev.type == SDL_EVENT_WINDOW_FOCUS_GAINED) {
                app.everFocused = true;
            } else if (ev.type == SDL_EVENT_WINDOW_FOCUS_LOST && app.everFocused &&
                       (SDL_GetTicks() - app.shownAtMs) > 120) {
                SetPopupVisible(&app, false);
            } else if (ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN && ev.button.button == SDL_BUTTON_LEFT) {
                mouse.pressed = true;
                app.dirty = true;
            } else if (ev.type == SDL_EVENT_MOUSE_BUTTON_UP && ev.button.button == SDL_BUTTON_LEFT) {
                mouse.released = true;
                app.dirty = true;
            } else if (ev.type == SDL_EVENT_MOUSE_MOTION) {
                app.dirty = true;
            } else if (ev.type == SDL_EVENT_MOUSE_WHEEL) {
                scrollDelta.y += ev.wheel.y * 3.0f;
                app.dirty = true;
            } else if (ev.type == SDL_EVENT_KEY_DOWN) {
                SDL_Keycode key = ev.key.key;
                if (key == SDLK_ESCAPE) {
                    SetPopupVisible(&app, false);
                } else if (key == SDLK_DOWN) {
                    if (app.history.count > 0 && app.selectedIdx + 1 < app.history.count) {
                        app.selectedIdx++;
                        app.dirty = true;
                    }
                } else if (key == SDLK_UP) {
                    if (app.selectedIdx > 0) {
                        app.selectedIdx--;
                        app.dirty = true;
                    }
                } else if (key == SDLK_RETURN || key == SDLK_KP_ENTER) {
                    SelectItemAndClose(&app, app.selectedIdx);
                } else if (key == SDLK_DELETE || key == SDLK_BACKSPACE) {
                    if (ClipboardHistory_Remove(&app.history, app.selectedIdx)) {
                        if (app.selectedIdx >= app.history.count && app.history.count > 0) {
                            app.selectedIdx = app.history.count - 1;
                        } else if (app.history.count == 0) {
                            app.selectedIdx = 0;
                        }
                        app.dirty = true;
                    }
                }
            }
        }

        if (app.visible && (app.dirty || hadEvent || AnyCardAnimating(&app) ||
                            app.lastRenderedRev != app.history.revision)) {
            float mx = 0.0f, my = 0.0f;
            SDL_MouseButtonFlags mbtn = SDL_GetMouseState(&mx, &my);
            mouse.x = mx;
            mouse.y = my;
            mouse.down = (mbtn & SDL_BUTTON_LMASK) != 0;
            Clay_SetPointerState((Clay_Vector2){mx, my}, mouse.down);
            Clay_UpdateScrollContainers(true, scrollDelta, Ui_ClampDt(dt));

            int clickedIdx = -1;
            RenderPopup(&app, dt, mouse, &clickedIdx);
            app.dirty = false;
            if (clickedIdx >= 0) {
                SelectItemAndClose(&app, clickedIdx);
            }
        }

        if (app.visible) {
            struct pollfd pfds[3];
            nfds_t nfds = 0;
            int x11Fd = XdeClip_GetFd(app.x11);
            if (x11Fd >= 0) {
                pfds[nfds++] = (struct pollfd){.fd = x11Fd, .events = POLLIN, .revents = 0};
            }
            if (app.ctrlSockFd >= 0) {
                pfds[nfds++] = (struct pollfd){.fd = app.ctrlSockFd, .events = POLLIN, .revents = 0};
            }
            if (app.ipc.fd >= 0) {
                pfds[nfds++] = (struct pollfd){.fd = app.ipc.fd, .events = POLLIN, .revents = 0};
            }
            poll(pfds, nfds, AnyCardAnimating(&app) ? 12 : 16);
        }
    }

    ClipboardHistory_Free(&app.history);
    XdeIpcClient_Destroy(&app.ipc);
    if (app.rendererData.fonts) {
        for (int i = 0; i < FONT_COUNT; i++) {
            if (app.rendererData.fonts[i]) {
                TTF_CloseFont(app.rendererData.fonts[i]);
            }
        }
        SDL_free(app.rendererData.fonts);
    }
    if (app.rendererData.textEngine) {
        TTF_DestroyRendererTextEngine(app.rendererData.textEngine);
    }
    if (app.rendererData.renderer) {
        SDL_DestroyRenderer(app.rendererData.renderer);
    }
    if (app.window) {
        SDL_DestroyWindow(app.window);
    }
    free(app.clayMem);
    TTF_Quit();
    SDL_Quit();

    XdeClip_Destroy(app.x11);
    if (app.ctrlSockFd >= 0) {
        close(app.ctrlSockFd);
        unlink(app.ctrlSockPath);
    }
    if (app.lockFd >= 0) {
        close(app.lockFd);
    }
    return 0;
}
