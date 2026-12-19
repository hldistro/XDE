#define _POSIX_C_SOURCE 200809L
#define CLAY_IMPLEMENTATION
#include "clay.h"
#include "common/xde_icon_lookup.h"
#include "common/xde_ipc.h"
#include "notify_dbus.h"
#include "ui/asset_path.h"
#include "ui/fonts.h"
#include "ui/notification_card.h"
#include "ui/svg_icon.h"
#include "ui/widgets/ui_common.h"

#include <SDL3/SDL.h>
#include <SDL3_image/SDL_image.h>
#include <SDL3_ttf/SDL_ttf.h>
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <math.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include "clay_renderer_SDL3.c"

#define NOTIFY_WIN_W CARD_WIDTH
#define NOTIFY_MAX_VISIBLE 2
#define NOTIFY_CARD_GAP 20
#define NOTIFY_EDGE_MARGIN 16
#define NOTIFY_ICON_SIZE 52
#define NOTIFY_BODY_MAX_BYTES 220

typedef struct {
    uint32_t id;
    SDL_Texture *tex;
    SDL_Texture *avatar;
    uint32_t revision;
    bool loaded;
} NotifyIconCacheEntry;

typedef struct {
    XdeIpcClient ipc;
    XdeSettingsState settings;
    NotifyDaemon *daemon;
    float targetTheme;
    float currentTheme;
    bool geometryDirty;
} NotifyIpcContext;

typedef struct {
    bool closePressed[NOTIFY_MAX_VISIBLE];
    bool cardPressed[NOTIFY_MAX_VISIBLE];
    bool actionPressed[NOTIFY_MAX_VISIBLE][NOTIFY_MAX_ACTIONS];
    float cardHoverAnim[NOTIFY_MAX_VISIBLE];
    float closeHoverAnim[NOTIFY_MAX_VISIBLE];
    float actionHoverAnim[NOTIFY_MAX_VISIBLE][NOTIFY_MAX_ACTIONS];
} NotifyUiAnimState;

static volatile sig_atomic_t g_quit = 0;

static void HandleQuitSignal(int sig) {
    (void)sig;
    g_quit = 1;
}

static void HandleClayErrors(Clay_ErrorData errorData) {
    fprintf(stderr, "xde-notifyd Clay error: %s\n", errorData.errorText.chars);
}

static inline Clay_Dimensions Notify_MeasureText(Clay_StringSlice text, Clay_TextElementConfig *config,
                                                 void *userData) {
    TTF_Font **fonts = userData;
    TTF_Font *font = fonts ? fonts[config->fontId] : NULL;
    int width = 0, height = 0;
    if (!font) {
        return (Clay_Dimensions){0, 0};
    }
    TTF_SetFontSize(font, config->fontSize);
    TTF_GetStringSize(font, text.chars, text.length, &width, &height);
    return (Clay_Dimensions){(float)width, (float)height};
}

static Clay_String DynStr(const char *s) {
    return (Clay_String){.isStaticallyAllocated = false, .length = (int32_t)strlen(s), .chars = s};
}

static void SetupX11NotificationWindow(SDL_Window *win) {
    if (!win) {
        return;
    }
    SDL_PropertiesID props = SDL_GetWindowProperties(win);
    Display *dpy = (Display *)SDL_GetPointerProperty(props, SDL_PROP_WINDOW_X11_DISPLAY_POINTER, NULL);
    Window xwin = (Window)SDL_GetNumberProperty(props, SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0);
    if (!dpy || !xwin) {
        return;
    }

    Atom wmType = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE", False);
    Atom typeNotif = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_NOTIFICATION", False);
    XChangeProperty(dpy, xwin, wmType, XA_ATOM, 32, PropModeReplace, (unsigned char *)&typeNotif, 1);

    Atom wmState = XInternAtom(dpy, "_NET_WM_STATE", False);
    Atom states[4] = {
        XInternAtom(dpy, "_NET_WM_STATE_ABOVE", False),
        XInternAtom(dpy, "_NET_WM_STATE_STICKY", False),
        XInternAtom(dpy, "_NET_WM_STATE_SKIP_TASKBAR", False),
        XInternAtom(dpy, "_NET_WM_STATE_SKIP_PAGER", False),
    };
    XChangeProperty(dpy, xwin, wmState, XA_ATOM, 32, PropModeReplace, (unsigned char *)states, 4);

    XClassHint hint = {.res_name = "xde-notifyd", .res_class = "xde-notifyd"};
    XSetClassHint(dpy, xwin, &hint);
    XFlush(dpy);
}

static void Notify_OnIpcState(const XdeSettingsState *state, void *userdata) {
    NotifyIpcContext *ctx = (NotifyIpcContext *)userdata;
    if (!ctx || !state) {
        return;
    }
    if (ctx->settings.panelbarVisible != state->panelbarVisible ||
        ctx->settings.panelbarPosition != state->panelbarPosition ||
        ctx->settings.panelbarHeight != state->panelbarHeight) {
        ctx->geometryDirty = true;
    }
    ctx->settings = *state;
    ctx->targetTheme = state->darkTheme ? 1.0f : 0.0f;
    if (ctx->daemon) {
        ctx->daemon->dndEnabled = state->notificationsDnd;
        ctx->daemon->defaultTimeoutMs = state->notifTimeoutMs;
    }
}

static void Notify_OnIpcLine(const char *line, void *userdata) {
    NotifyIpcContext *ctx = (NotifyIpcContext *)userdata;
    if (!ctx || !ctx->daemon || !line) {
        return;
    }
    if (strcmp(line, "NOTIFY_TEST") == 0) {
        NotifyDbus_PushLocal(ctx->daemon, "xde-settings", "XDE Notifications",
                             "Notification banners follow your active theme.", NOTIFY_URGENCY_NORMAL,
                             NOTIFY_DEFAULT_TIMEOUT_MS);
    } else if (strcmp(line, "NOTIF_CLEAR") == 0) {
        while (ctx->daemon->count > 0) {
            NotifyDbus_CloseItem(ctx->daemon, 0, NOTIFY_CLOSE_DISMISSED);
        }
    }
}

static SDL_Texture *LoadIconTexture(SDL_Renderer *r, const char *path, int size) {
    if (!r || !path || path[0] == '\0') {
        return NULL;
    }
    SDL_Surface *surf = NULL;
    size_t len = strlen(path);
    if (len >= 4 && strcasecmp(path + len - 4, ".svg") == 0) {
        SDL_IOStream *io = SDL_IOFromFile(path, "rb");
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
    SDL_Texture *tex = SDL_CreateTextureFromSurface(r, surf);
    SDL_DestroySurface(surf);
    if (tex) {
        SDL_SetTextureScaleMode(tex, SDL_SCALEMODE_LINEAR);
    }
    return tex;
}

static SDL_Texture *ResolveItemIcon(SDL_Renderer *r, XdeDesktopIconIndex *iconIndex, NotifyIconCacheEntry *cache,
                                    int cacheCount, const NotifyItem *item) {
    for (int i = 0; i < cacheCount; i++) {
        if (cache[i].id == item->id && cache[i].loaded && cache[i].revision == item->revision) {
            return cache[i].tex;
        }
    }

    char path[512] = {0};
    if (item->appIcon[0] != '\0' && item->appIcon[0] == '/' && access(item->appIcon, R_OK) == 0) {
        snprintf(path, sizeof(path), "%s", item->appIcon);
    } else if (iconIndex) {
        const char *nameA = item->desktopEntry[0] ? item->desktopEntry : item->appName;
        const char *nameB = item->appIcon[0] ? item->appIcon : item->appName;
        XdeIconLookup_FindFile(iconIndex, nameA, nameB, item->desktopEntry, false, path, sizeof(path));
    }

    SDL_Texture *tex = LoadIconTexture(r, path, NOTIFY_ICON_SIZE);

    int slot = 0;
    for (int i = 0; i < cacheCount; i++) {
        if (cache[i].id == 0 || cache[i].id == item->id) {
            slot = i;
            break;
        }
        slot = (slot + 1) % cacheCount;
    }
    if (cache[slot].tex) {
        SDL_DestroyTexture(cache[slot].tex);
    }
    if (cache[slot].avatar)
        SDL_DestroyTexture(cache[slot].avatar);
    cache[slot].avatar = Card_Avatar(r, item->imagePath, item->avatar, item->hasAvatar ? NOTIFY_AVATAR_BYTES : 0);
    cache[slot].revision = item->revision;
    cache[slot].id = item->id;
    cache[slot].tex = tex;
    cache[slot].loaded = true;
    return tex;
}

static void PruneIconCache(NotifyIconCacheEntry *cache, int cacheCount, const NotifyDaemon *d) {
    for (int i = 0; i < cacheCount; i++) {
        if (cache[i].id == 0) {
            continue;
        }
        bool found = false;
        for (int j = 0; j < d->count; j++) {
            if (d->items[j].id == cache[i].id) {
                found = true;
                break;
            }
        }
        if (!found) {
            if (cache[i].tex) {
                SDL_DestroyTexture(cache[i].tex);
                cache[i].tex = NULL;
            }
            if (cache[i].avatar)
                SDL_DestroyTexture(cache[i].avatar);
            cache[i].avatar = NULL;
            cache[i].id = 0;
            cache[i].loaded = false;
        }
    }
}

static void TruncateUtf8Ellipsis(const char *src, char *dst, size_t dstSize, size_t maxBytes) {
    if (!dst || dstSize == 0) {
        return;
    }
    if (!src) {
        dst[0] = '\0';
        return;
    }
    size_t len = strlen(src);
    if (len <= maxBytes && len < dstSize) {
        memcpy(dst, src, len + 1);
        return;
    }
    size_t limit = maxBytes < dstSize - 4 ? maxBytes : dstSize - 4;
    while (limit > 0 && ((unsigned char)src[limit] & 0xC0u) == 0x80u) {
        limit--;
    }
    memcpy(dst, src, limit);
    memcpy(dst + limit, "...", 4);
}

static void UpdateWindowGeometry(SDL_Window *win, const XdeSettingsState *st, int targetH) {
    if (!win || !st) {
        return;
    }
    int clampedH = targetH < 48 ? 48 : (targetH > 820 ? 820 : targetH);
    int curW = 0, curH = 0;
    SDL_GetWindowSize(win, &curW, &curH);
    if (curW != NOTIFY_WIN_W || curH != clampedH) {
        SDL_SetWindowSize(win, NOTIFY_WIN_W, clampedH);
    }

    SDL_DisplayID primary = SDL_GetPrimaryDisplay();
    SDL_Rect bounds = {0, 0, 1920, 1080};
    if (primary) {
        SDL_GetDisplayBounds(primary, &bounds);
    }
    int posX = bounds.x + bounds.w - NOTIFY_WIN_W - 20;
    int panelReserve = st->panelbarVisible ? (st->panelbarHeight + 1) : 0;
    int posY = bounds.y + NOTIFY_EDGE_MARGIN;
    if (st->panelbarPosition == XDE_PANELBAR_POS_TOP) {
        posY = bounds.y + panelReserve + NOTIFY_EDGE_MARGIN;
    } else {
        posY = bounds.y + bounds.h - panelReserve - NOTIFY_EDGE_MARGIN - clampedH;
        if (posY < bounds.y + NOTIFY_EDGE_MARGIN) {
            posY = bounds.y + NOTIFY_EDGE_MARGIN;
        }
    }
    SDL_SetWindowPosition(win, posX, posY);
}

typedef struct {
    int pendingCloseIdx;
    NotifyCloseReason pendingCloseReason;
    int pendingActionIdx;
    char pendingActionKey[64];
} NotifyLayoutActions;

static Clay_RenderCommandArray BuildNotificationsLayout(NotifyDaemon *daemon, const NotifyIpcContext *ipcCtx,
                                                        NotifyUiAnimState *uiAnim, UiMouseState mouse,
                                                        SDL_Renderer *renderer, XdeDesktopIconIndex *iconIndex,
                                                        NotifyIconCacheEntry *iconCache, SDL_Texture *closeTex,
                                                        SDL_Texture *fallbackBellTex, bool updateTimersAndInput,
                                                        NotifyLayoutActions *outActions) {
    memset(outActions, 0, sizeof(*outActions));
    outActions->pendingCloseIdx = -1;
    outActions->pendingActionIdx = -1;

    float dt = Ui_ClampDt(mouse.deltaTime);
    int visibleCount = SDL_min(daemon->count, NOTIFY_MAX_VISIBLE);
    bool bottomAnchored = ipcCtx->settings.panelbarPosition != XDE_PANELBAR_POS_TOP;
    static char stamp[NOTIFY_MAX_VISIBLE][32], body[NOTIFY_MAX_VISIBLE][NOTIFY_BODY_MAX_BYTES + 8];
    float theme = ipcCtx->currentTheme;
    Clay_Color btnBg = Card_Color(theme, 201, UI_DARK(RAISED)), btnHover = Card_Color(theme, 183, UI_DARK(BORDER)),
               textCol = Card_Ink(theme);
    Card_TintIcons(theme, closeTex, fallbackBellTex);
    Clay_BeginLayout();
    CLAY(CLAY_ID("NotifyStack"), {.layout = {.sizing = {.width = CLAY_SIZING_FIXED(CARD_WIDTH)},
                                             .layoutDirection = CLAY_TOP_TO_BOTTOM,
                                             .childGap = NOTIFY_CARD_GAP}}) {
        for (int v = 0; v < visibleCount; v++) {
            int idx = bottomAnchored ? (daemon->count - visibleCount + v) : (daemon->count - 1 - v);
            if (idx < 0 || idx >= daemon->count) {
                continue;
            }
            NotifyItem *item = &daemon->items[idx];
            Clay_ElementId cardId = CLAY_IDI("NotifyCard", v);
            bool cardHovered = !item->closing && Clay_PointerOver(cardId);

            if (updateTimersAndInput) {
                if (item->closing) {
                    item->animProgress = SDL_max(0.f, item->animProgress - dt / 0.110f);
                    if (item->animProgress <= 0 && outActions->pendingCloseIdx < 0) {
                        outActions->pendingCloseIdx = idx;
                        outActions->pendingCloseReason = item->closeReason;
                    }
                } else
                    item->animProgress = SDL_min(1.f, item->animProgress + dt / 0.155f);
                if (!item->closing && !cardHovered && item->timeoutMs > 0) {
                    item->elapsedMs += (uint64_t)(dt * 1000.0f);
                    if (item->elapsedMs >= (uint64_t)item->timeoutMs && outActions->pendingCloseIdx < 0) {
                        item->closing = true;
                        item->closeReason = NOTIFY_CLOSE_EXPIRED;
                    }
                }
                uiAnim->cardHoverAnim[v] = Ui_Damp(uiAnim->cardHoverAnim[v], cardHovered ? 1.0f : 0.0f, 18.0f, dt);
            }

            SDL_Texture *icon = ResolveItemIcon(renderer, iconIndex, iconCache, NOTIFY_MAX_ITEMS, item);
            SDL_Texture *avatar = NULL;
            for (int k = 0; k < NOTIFY_MAX_ITEMS; k++)
                if (iconCache[k].id == item->id)
                    avatar = iconCache[k].avatar;
            TruncateUtf8Ellipsis(item->body, body[v], sizeof body[v], NOTIFY_BODY_MAX_BYTES);
            Clay_BoundingBox cardBox = Clay_GetElementData(cardId).boundingBox;
            SDL_FPoint local = {mouse.x - cardBox.x, mouse.y - cardBox.y};
            bool closeHover = cardHovered && SDL_PointInRectFloat(&local, &Card_CloseButton);
            if (updateTimersAndInput && Ui_UpdateClickState(closeHover, &uiAnim->closePressed[v], mouse)) {
                item->closing = true;
                item->closeReason = NOTIFY_CLOSE_DISMISSED;
            }
            float slide = SDL_roundf(CARD_WIDTH * (1.f - Card_Ease(item->animProgress)));
            CLAY_AUTO_ID({.layout = {.sizing = CARD_SIZE(CARD_WIDTH, item->actionCount ? 114 : CARD_HEIGHT)}}) {
                CLAY(cardId, {.floating = {.attachTo = CLAY_ATTACH_TO_PARENT, .offset = {slide, 0}, .zIndex = 1},
                              .layout = {.sizing = CARD_SIZE(CARD_WIDTH, item->actionCount ? 114 : CARD_HEIGHT),
                                         .padding = {.left = 12, .top = 76}},
                              .cornerRadius = CLAY_CORNER_RADIUS(16.43),
                              .backgroundColor = Card_Background(theme)}) {
                    Card_Content(theme, item->appName, item->summary, body[v], item->timestamp, stamp[v],
                                 icon ? icon : fallbackBellTex, avatar, closeTex, false, 0);
                    /* Action buttons */
                    if (item->actionCount > 0) {
                        CLAY_AUTO_ID({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                                                 .padding = {.top = 5},
                                                 .childGap = 8}}) {
                            for (int a = 0; a < item->actionCount; a++) {
                                Clay_ElementId actId = CLAY_IDI("NotifyAction", v * NOTIFY_MAX_ACTIONS + a);
                                bool actHover = Clay_PointerOver(actId);
                                if (updateTimersAndInput) {
                                    if (Ui_UpdateClickState(actHover, &uiAnim->actionPressed[v][a], mouse) &&
                                        outActions->pendingActionIdx < 0) {
                                        outActions->pendingActionIdx = idx;
                                        snprintf(outActions->pendingActionKey, sizeof(outActions->pendingActionKey),
                                                 "%s", item->actions[a].key);
                                    }
                                    uiAnim->actionHoverAnim[v][a] =
                                        Ui_Damp(uiAnim->actionHoverAnim[v][a], actHover ? 1.0f : 0.0f, 18.0f, dt);
                                }
                                Clay_Color actBg = Ui_LerpColor(btnBg, btnHover, uiAnim->actionHoverAnim[v][a]);
                                CLAY(actId, {.layout = {.padding = {.left = 11, .right = 11, .top = 5, .bottom = 5},
                                                        .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}},
                                             .cornerRadius = CLAY_CORNER_RADIUS(7),
                                             .backgroundColor = actBg}) {
                                    CLAY_TEXT(
                                        DynStr(item->actions[a].label),
                                        CLAY_TEXT_CONFIG(
                                            {.fontId = FONT_ID_GOOGLE_SANS, .fontSize = 12, .textColor = textCol}));
                                }
                            }
                        }
                    }
                }
            }
            if (updateTimersAndInput) {
                bool anyActionHover = false;
                for (int a = 0; a < item->actionCount; a++) {
                    if (Clay_PointerOver(CLAY_IDI("NotifyAction", v * NOTIFY_MAX_ACTIONS + a))) {
                        anyActionHover = true;
                    }
                }
                bool bodyHover = cardHovered && !closeHover && !anyActionHover;
                if (Ui_UpdateClickState(bodyHover, &uiAnim->cardPressed[v], mouse)) {
                    if (!item->transient) {
                        NotifyDbus_OpenCenter(daemon);
                    } else if (item->hasDefaultAction) {
                        outActions->pendingActionIdx = idx;
                        snprintf(outActions->pendingActionKey, sizeof(outActions->pendingActionKey), "default");
                    } else {
                        outActions->pendingCloseIdx = idx;
                        outActions->pendingCloseReason = NOTIFY_CLOSE_DISMISSED;
                    }
                }
            }
        }
    }

    return Clay_EndLayout(dt);
}

int main(void) {
    signal(SIGTERM, HandleQuitSignal);
    signal(SIGINT, HandleQuitSignal);

    if (!SDL_Init(SDL_INIT_VIDEO)) {
        fprintf(stderr, "xde-notifyd: SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }
    if (!TTF_Init()) {
        fprintf(stderr, "xde-notifyd: TTF_Init failed: %s\n", SDL_GetError());
        SDL_Quit();
        return 1;
    }

    static NotifyDaemon daemon;
    if (!NotifyDbus_Init(&daemon)) {
        fprintf(stderr, "xde-notifyd: D-Bus init failed, exiting\n");
        TTF_Quit();
        SDL_Quit();
        return 1;
    }

    XdeSettingsState initState;
    XdeIpc_LoadState(&initState);
    daemon.dndEnabled = initState.notificationsDnd;
    daemon.defaultTimeoutMs = initState.notifTimeoutMs;

    NotifyIpcContext ipcCtx = {
        .settings = initState,
        .daemon = &daemon,
        .targetTheme = initState.darkTheme ? 1.0f : 0.0f,
        .currentTheme = initState.darkTheme ? 1.0f : 0.0f,
    };
    XdeIpcClient_Init(&ipcCtx.ipc);
    if (XdeIpcClient_EnsureConnected(&ipcCtx.ipc)) {
        XdeIpcClient_SendLine(&ipcCtx.ipc, "HELLO notifyd\n");
    }

    SDL_WindowFlags flags = SDL_WINDOW_BORDERLESS | SDL_WINDOW_ALWAYS_ON_TOP | SDL_WINDOW_UTILITY |
                            SDL_WINDOW_TRANSPARENT | SDL_WINDOW_HIDDEN;
    SDL_Window *window = NULL;
    Clay_SDL3RendererData rendererData = {0};
    if (!SDL_CreateWindowAndRenderer("Notifications", NOTIFY_WIN_W, 120, flags, &window, &rendererData.renderer)) {
        fprintf(stderr, "xde-notifyd: failed to create window: %s\n", SDL_GetError());
        XdeIpcClient_Destroy(&ipcCtx.ipc);
        NotifyDbus_Destroy(&daemon);
        TTF_Quit();
        SDL_Quit();
        return 1;
    }
    SDL_SetRenderVSync(rendererData.renderer, 1);

    SetupX11NotificationWindow(window);

    rendererData.textEngine = TTF_CreateRendererTextEngine(rendererData.renderer);
    rendererData.fonts = SDL_calloc(FONT_COUNT, sizeof(TTF_Font *));
    if (rendererData.fonts) {
        char fontPath[768];
        Ui_ResolveAssetPath("assets/fonts/GoogleSans-Regular.ttf", fontPath, sizeof(fontPath));
        rendererData.fonts[FONT_ID_GOOGLE_SANS] = TTF_OpenFont(fontPath, 16.0f);
        if (rendererData.fonts[FONT_ID_GOOGLE_SANS]) {
            TTF_SetFontHinting(rendererData.fonts[FONT_ID_GOOGLE_SANS], TTF_HINTING_LIGHT);
        }
    }

    SDL_Texture *closeTex = Ui_LoadWhiteSvgTexture(rendererData.renderer, "assets/svg/titlebar/close.svg", 9, 9);
    SDL_Texture *fallbackBellTex =
        Ui_LoadWhiteSvgTexture(rendererData.renderer, "assets/svg/settings/desktop/notifications.svg", 18, 18);

    uint64_t clayMemSize = Clay_MinMemorySize();
    void *clayMem = malloc(clayMemSize);
    Clay_Arena clayArena = Clay_CreateArenaWithCapacityAndMemory(clayMemSize, clayMem);
    Clay_Initialize(clayArena, (Clay_Dimensions){(float)NOTIFY_WIN_W, 120.0f}, (Clay_ErrorHandler){HandleClayErrors});
    Clay_SetMeasureTextFunction(Notify_MeasureText, rendererData.fonts);

    XdeDesktopIconIndex *iconIndex = XdeIconLookup_CreateIndex();
    NotifyIconCacheEntry iconCache[NOTIFY_MAX_ITEMS];
    memset(iconCache, 0, sizeof(iconCache));
    NotifyUiAnimState uiAnim;
    memset(&uiAnim, 0, sizeof(uiAnim));

    bool windowVisible = false;
    uint64_t frameIntervalNS = Ui_GetFrameIntervalNS();
    uint64_t lastTicksNS = SDL_GetTicksNS();
    int lastWinH = 120;

    while (!g_quit) {
        uint64_t nowNS = SDL_GetTicksNS();
        float dt = (float)(nowNS - lastTicksNS) / 1e9f;
        lastTicksNS = nowNS;
        if (dt < 0.0f) {
            dt = 0.0f;
        }
        if (dt > 0.1f) {
            dt = 0.1f;
        }

        if (XdeIpcClient_EnsureConnected(&ipcCtx.ipc)) {
            XdeIpcClient_PollEx(&ipcCtx.ipc, Notify_OnIpcState, NULL, Notify_OnIpcLine, &ipcCtx);
        }
        NotifyDbus_Poll(&daemon);
        PruneIconCache(iconCache, NOTIFY_MAX_ITEMS, &daemon);

        ipcCtx.currentTheme = Ui_Damp(ipcCtx.currentTheme, ipcCtx.targetTheme, 12.0f, dt);

        bool mousePressed = false;
        bool mouseReleased = false;
        float mx = 0.0f, my = 0.0f;

        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_EVENT_QUIT) {
                g_quit = 1;
            } else if (ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN && ev.button.button == SDL_BUTTON_LEFT) {
                mousePressed = true;
            } else if (ev.type == SDL_EVENT_MOUSE_BUTTON_UP && ev.button.button == SDL_BUTTON_LEFT) {
                mouseReleased = true;
            }
        }

        Uint32 btnMask = SDL_GetMouseState(&mx, &my);
        if (SDL_GetMouseFocus() != window)
            mx = my = -1.0f;
        bool mouseDown = (btnMask & SDL_BUTTON_LMASK) != 0;
        UiMouseState mouse = {
            .x = mx,
            .y = my,
            .down = mouseDown,
            .pressed = mousePressed,
            .released = mouseReleased,
            .deltaTime = dt,
            .theme = ipcCtx.currentTheme,
        };

        if (daemon.count == 0 || NotifyDbus_CenterVisible(&daemon)) {
            if (windowVisible) {
                SDL_HideWindow(window);
                windowVisible = false;
                memset(&uiAnim, 0, sizeof(uiAnim));
            }
            SDL_Delay(25);
            continue;
        }

        int winW = NOTIFY_WIN_W, winH = lastWinH;
        SDL_GetWindowSize(window, &winW, &winH);
        Clay_SetLayoutDimensions((Clay_Dimensions){(float)winW, (float)winH});
        Clay_SetPointerState((Clay_Vector2){mx, my}, mouseDown);

        NotifyLayoutActions actions;
        Clay_RenderCommandArray renderCommands =
            BuildNotificationsLayout(&daemon, &ipcCtx, &uiAnim, mouse, rendererData.renderer, iconIndex, iconCache,
                                     closeTex, fallbackBellTex, true, &actions);

        Clay_ElementData stackData = Clay_GetElementData(CLAY_ID("NotifyStack"));
        if (stackData.found) {
            int measuredH = (int)ceilf(stackData.boundingBox.height);
            if ((measuredH > 0 && measuredH != lastWinH) || ipcCtx.geometryDirty || !windowVisible) {
                if (measuredH > 0) {
                    lastWinH = measuredH;
                }
                ipcCtx.geometryDirty = false;
                UpdateWindowGeometry(window, &ipcCtx.settings, lastWinH);
                Clay_SetLayoutDimensions((Clay_Dimensions){(float)NOTIFY_WIN_W, (float)lastWinH});
                NotifyLayoutActions discardActions;
                renderCommands =
                    BuildNotificationsLayout(&daemon, &ipcCtx, &uiAnim, mouse, rendererData.renderer, iconIndex,
                                             iconCache, closeTex, fallbackBellTex, false, &discardActions);
            }
        }

        if (!windowVisible) {
            SetupX11NotificationWindow(window);
            SDL_ShowWindow(window);
            windowVisible = true;
        }

        SDL_SetRenderDrawColor(rendererData.renderer, 0, 0, 0, 0);
        SDL_RenderClear(rendererData.renderer);
        SDL_Clay_RenderClayCommands(&rendererData, &renderCommands);
        SDL_RenderPresent(rendererData.renderer);

        if (actions.pendingActionIdx >= 0) {
            NotifyDbus_InvokeAction(&daemon, actions.pendingActionIdx, actions.pendingActionKey);
        } else if (actions.pendingCloseIdx >= 0) {
            NotifyDbus_CloseItem(&daemon, actions.pendingCloseIdx, actions.pendingCloseReason);
        }

        uint64_t frameElapsedNS = SDL_GetTicksNS() - nowNS;
        if (frameElapsedNS < frameIntervalNS / 2ULL) {
            SDL_DelayNS(frameIntervalNS - frameElapsedNS);
        }
    }

    for (int i = 0; i < NOTIFY_MAX_ITEMS; i++) {
        if (iconCache[i].avatar)
            SDL_DestroyTexture(iconCache[i].avatar);
        if (iconCache[i].tex) {
            SDL_DestroyTexture(iconCache[i].tex);
        }
    }
    if (closeTex) {
        SDL_DestroyTexture(closeTex);
    }
    if (fallbackBellTex) {
        SDL_DestroyTexture(fallbackBellTex);
    }
    XdeIconLookup_DestroyIndex(iconIndex);
    free(clayMem);
    if (rendererData.fonts) {
        for (int i = 0; i < FONT_COUNT; i++) {
            if (rendererData.fonts[i]) {
                TTF_CloseFont(rendererData.fonts[i]);
            }
        }
        SDL_free(rendererData.fonts);
    }
    if (rendererData.textEngine) {
        TTF_DestroyRendererTextEngine(rendererData.textEngine);
    }
    if (rendererData.renderer) {
        SDL_DestroyRenderer(rendererData.renderer);
    }
    if (window) {
        SDL_DestroyWindow(window);
    }
    XdeIpcClient_Destroy(&ipcCtx.ipc);
    NotifyDbus_Destroy(&daemon);
    TTF_Quit();
    SDL_Quit();
    return 0;
}
