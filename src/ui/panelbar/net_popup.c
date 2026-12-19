#include "net_popup.h"
#include "../asset_path.h"
#include "../fonts.h"
#include "../svg_icon.h"
#include "../widgets/switch/switch.h"
#include "../widgets/ui_common.h"
#include "clay.h"
#include "clay_renderer_SDL3.c"
#include "net_backend.h"
#include "panel_layer.h"
#include "panelbar.h"

#include <SDL3_ttf/SDL_ttf.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NET_POPUP_W 352
#define NET_POPUP_H 420
#define NET_POPUP_PAD 14
#define NET_POPUP_GAP 10
#define NET_HEADER_H 44
#define NET_CONNECTED_H 58
#define NET_LIST_HEADER_H 28
#define NET_WIFI_ROW_H 42
#define NET_PASSWORD_H 79
#define NET_OPEN_CONFIRM_H 44
#define NET_ETHERNET_H 50
#define NET_ERROR_H 38
#define NET_OPEN_SECONDS 0.19f
#define NET_CLOSE_SECONDS 0.14f
#define NET_PANEL_GAP 8

typedef struct {
    int height;
    int listHeight;
    int availableCount;
    int selectedRow;
    int selectedOffset;
    int formHeight;
    bool showNetworks;
} NetPopupLayout;

typedef struct {
    SDL_Window* panelWindow;
    SDL_Window* window;
    Clay_SDL3RendererData rendererData;
    Clay_Context* clayCtx;
    void* clayMemory;
    SDL_Texture* ethOn;
    SDL_Texture* ethOff;
    SDL_Texture* wifiOff;
    SDL_Texture* wifiLevels[4];
    bool visible;
    bool mousePressed;
    bool mouseReleased;
    bool dirty;
    int lastWidth;
    int lastHeight;
    float prevTheme;
    float openProgress;
    float scrollDelta;
    Uint64 lastFocusHideMs;
    SwitchState wifiSwitch;
    bool refreshPressed;
    float refreshHover;
    bool disconnectPressed;
    float disconnectHover;
    bool ethBtnPressed;
    float ethBtnHover;
    bool rowPressed[NET_MAX_WIFI_NETWORKS];
    float rowHover[NET_MAX_WIFI_NETWORKS];
    bool pwConnectPressed;
    float pwConnectHover;
    bool pwCancelPressed;
    float pwCancelHover;
    bool selectedSecured;
    bool revealSelection;
    char selectedSsid[96];
    char passwordBuf[128];
    NetSnapshot snap;
} NetPopupState;

static NetPopupState netPopup;

static Clay_Dimensions NetPopup_MeasureText(Clay_StringSlice text, Clay_TextElementConfig* config, void* userData) {
    TTF_Font** fonts = userData;
    TTF_Font* font = fonts ? fonts[config->fontId] : NULL;
    int w = 0, h = 0;
    if (!font)
        return (Clay_Dimensions){0, 0};
    TTF_SetFontSize(font, config->fontSize);
    TTF_GetStringSize(font, text.chars, text.length, &w, &h);
    return (Clay_Dimensions){(float)w, (float)h};
}

static Clay_String NetPopup_DynStr(const char* s) {
    return (Clay_String){.isStaticallyAllocated = false, .length = (int32_t)SDL_strlen(s), .chars = s};
}

static void NetPopup_HandleClayError(Clay_ErrorData err) {
    SDL_LogError(SDL_LOG_CATEGORY_ERROR, "NetPopup Clay error: %s", err.errorText.chars);
}

static SDL_Rect NetPopup_DisplayBounds(void) {
    SDL_Rect bounds;
    SDL_DisplayID display = SDL_GetDisplayForWindow(netPopup.panelWindow);
    return display && SDL_GetDisplayUsableBounds(display, &bounds) ? bounds : (SDL_Rect){0, 0, 800, 600};
}

static void NetPopup_PositionAtPanel(SDL_FRect anchorRect) {
    SDL_Rect panel;
    if (!SDL_GetWindowPosition(netPopup.panelWindow, &panel.x, &panel.y) ||
        !SDL_GetWindowSize(netPopup.panelWindow, &panel.w, &panel.h))
        return;

    SDL_Rect bounds = NetPopup_DisplayBounds();
    bool atTop = Panelbar_IsAtTop();
    int edge = atTop ? SDL_max(panel.y + panel.h, bounds.y) : SDL_min(panel.y, bounds.y + bounds.h);
    int room = atTop ? bounds.y + bounds.h - edge : edge - bounds.y;
    int h = SDL_clamp(room - NET_PANEL_GAP, 1, NET_POPUP_H);
    int w = SDL_clamp(bounds.w, 1, NET_POPUP_W);
    if (w != netPopup.lastWidth || h != netPopup.lastHeight) {
        SDL_SetWindowSize(netPopup.window, w, h);
        netPopup.lastWidth = w;
        netPopup.lastHeight = h;
        if (netPopup.clayCtx) {
            Clay_Context* prev = Clay_GetCurrentContext();
            Clay_SetCurrentContext(netPopup.clayCtx);
            Clay_SetLayoutDimensions((Clay_Dimensions){(float)w, (float)h});
            Clay_SetCurrentContext(prev);
        }
        netPopup.dirty = true;
    }

    int x = panel.x + (int)SDL_roundf(anchorRect.x + anchorRect.w * 0.5f) - w / 2;
    if (panel.w >= w)
        x = SDL_clamp(x, panel.x, panel.x + panel.w - w);
    x = SDL_clamp(x, bounds.x, bounds.x + bounds.w - w);
    int gap = (int)SDL_roundf(NET_PANEL_GAP * Ui_Smoothstep(netPopup.openProgress));
    int y = atTop ? edge + gap : edge - gap - h;
    y = SDL_clamp(y, bounds.y, bounds.y + bounds.h - h);
    int currentX, currentY;
    if (!SDL_GetWindowPosition(netPopup.window, &currentX, &currentY) || x != currentX || y != currentY)
        SDL_SetWindowPosition(netPopup.window, x, y);
}

static NetPopupLayout NetPopup_ComputeLayout(const NetSnapshot* s) {
    NetPopupLayout layout = {.height = NET_POPUP_PAD * 2 + NET_HEADER_H,
                             .selectedRow = -1,
                             .showNetworks = s->hasWifiAdapter && s->wifiRadioOn};
    if (s->wifiUp) {
        layout.height += NET_POPUP_GAP + NET_CONNECTED_H;
    }
    if (s->hasEthAdapter) {
        layout.height += NET_POPUP_GAP + NET_ETHERNET_H;
    }
    if (s->statusError[0]) {
        layout.height += NET_POPUP_GAP + NET_ERROR_H;
    }
    if (layout.showNetworks) {
        for (int i = 0; i < s->wifiCount; i++) {
            const NetWifiNetwork* network = &s->wifiList[i];
            if (network->inUse) {
                continue;
            }
            if (SDL_strcmp(netPopup.selectedSsid, network->ssid) == 0) {
                layout.selectedRow = i;
                layout.selectedOffset = layout.availableCount * NET_WIFI_ROW_H;
                layout.formHeight = netPopup.selectedSecured ? NET_PASSWORD_H : NET_OPEN_CONFIRM_H;
            }
            layout.availableCount++;
        }
        layout.height += NET_POPUP_GAP + NET_LIST_HEADER_H + 4;
        layout.listHeight = SDL_max(0, netPopup.lastHeight - layout.height);
    }
    return layout;
}

static void NetPopup_SyncTextInput(void) {
    if (!netPopup.window)
        return;
    if (netPopup.visible && netPopup.selectedSsid[0] && netPopup.selectedSecured) {
        SDL_StartTextInput(netPopup.window);
    } else {
        SDL_StopTextInput(netPopup.window);
    }
}

static void NetPopup_ResetJoinForm(void) {
    SDL_zeroa(netPopup.passwordBuf);
    netPopup.pwConnectPressed = false;
    netPopup.pwCancelPressed = false;
    netPopup.pwConnectHover = 0.0f;
    netPopup.pwCancelHover = 0.0f;
    NetPopup_SyncTextInput();
    netPopup.dirty = true;
}

static void NetPopup_ClearSelection(void) {
    netPopup.selectedSsid[0] = '\0';
    netPopup.selectedSecured = false;
    netPopup.revealSelection = false;
    NetPopup_ResetJoinForm();
}

static void NetPopup_SelectNetwork(const NetWifiNetwork* network) {
    if (SDL_strcmp(netPopup.selectedSsid, network->ssid) == 0) {
        return;
    }
    NetBackend_ClearPasswordPrompt();
    SDL_strlcpy(netPopup.selectedSsid, network->ssid, sizeof(netPopup.selectedSsid));
    netPopup.selectedSecured = network->secured;
    netPopup.revealSelection = true;
    NetPopup_ResetJoinForm();
}

static void NetPopup_UpdateSelection(const NetSnapshot* snap) {
    if (!netPopup.selectedSsid[0] || snap->busy) {
        return;
    }
    if (snap->wifiUp && SDL_strcmp(snap->activeSsid, netPopup.selectedSsid) == 0) {
        NetPopup_ClearSelection();
        return;
    }
    for (int i = 0; snap->wifiRadioOn && i < snap->wifiCount; i++) {
        const NetWifiNetwork* network = &snap->wifiList[i];
        if (!network->inUse && SDL_strcmp(network->ssid, netPopup.selectedSsid) == 0) {
            bool needsPassword = snap->needPassword && SDL_strcmp(snap->passwordSsid, netPopup.selectedSsid) == 0;
            if (!netPopup.selectedSecured && (network->secured || needsPassword)) {
                netPopup.selectedSecured = true;
                netPopup.revealSelection = true;
                NetPopup_ResetJoinForm();
            }
            return;
        }
    }
    NetPopup_ClearSelection();
}

static void NetPopup_SubmitSelection(void) {
    if (!netPopup.snap.busy && netPopup.selectedSsid[0] &&
        (!netPopup.selectedSecured || netPopup.passwordBuf[0])) {
        NetBackend_RequestWifiConnect(netPopup.selectedSsid, netPopup.selectedSecured ? netPopup.passwordBuf : NULL);
        SDL_zeroa(netPopup.passwordBuf);
        netPopup.dirty = true;
    }
}

void NetPopup_Init(SDL_Window* panelWindow) {
    memset(&netPopup, 0, sizeof(netPopup));
    netPopup.panelWindow = panelWindow;
    netPopup.prevTheme = -1.0f;
    NetBackend_Init();

    int initH = NET_POPUP_H;
    netPopup.lastWidth = NET_POPUP_W;
    netPopup.lastHeight = initH;
    SDL_WindowFlags flags = SDL_WINDOW_BORDERLESS | SDL_WINDOW_ALWAYS_ON_TOP | SDL_WINDOW_UTILITY | SDL_WINDOW_HIDDEN;
    if (!SDL_CreateWindowAndRenderer("Network", NET_POPUP_W, initH, flags, &netPopup.window,
                                     &netPopup.rendererData.renderer)) {
        return;
    }
    PanelLayer_SetupWindow(netPopup.window);

    netPopup.rendererData.textEngine = TTF_CreateRendererTextEngine(netPopup.rendererData.renderer);
    netPopup.rendererData.fonts = SDL_calloc(FONT_COUNT, sizeof(TTF_Font*));
    if (netPopup.rendererData.fonts) {
        char fontPath[768];
        Ui_ResolveAssetPath("assets/fonts/GoogleSans-Regular.ttf", fontPath, sizeof(fontPath));
        netPopup.rendererData.fonts[FONT_ID_GOOGLE_SANS] = TTF_OpenFont(fontPath, 16.0f);
        if (netPopup.rendererData.fonts[FONT_ID_GOOGLE_SANS]) {
            TTF_SetFontHinting(netPopup.rendererData.fonts[FONT_ID_GOOGLE_SANS], TTF_HINTING_LIGHT);
        }
    }

    Clay_Context* prevCtx = Clay_GetCurrentContext();
    uint64_t memSz = Clay_MinMemorySize();
    netPopup.clayMemory = malloc(memSz);
    if (netPopup.clayMemory) {
        Clay_Arena arena = Clay_CreateArenaWithCapacityAndMemory(memSz, netPopup.clayMemory);
        netPopup.clayCtx = Clay_Initialize(arena, (Clay_Dimensions){(float)NET_POPUP_W, (float)initH},
                                           (Clay_ErrorHandler){NetPopup_HandleClayError});
        Clay_SetMeasureTextFunction(NetPopup_MeasureText, netPopup.rendererData.fonts);
    }
    Clay_SetCurrentContext(prevCtx);

    SDL_Renderer* r = netPopup.rendererData.renderer;
    netPopup.ethOff = Ui_LoadWhiteSvgTexture(r, "assets/svg/panelbar/ethernet/ethernet-off.svg", 16, 16);
    netPopup.ethOn = Ui_LoadWhiteSvgTexture(r, "assets/svg/panelbar/ethernet/ethernet-on.svg", 16, 16);
    netPopup.wifiOff = Ui_LoadWhiteSvgTexture(r, "assets/svg/panelbar/wifi/wifi-off.svg", 18, 16);
    netPopup.wifiLevels[0] = Ui_LoadWhiteSvgTexture(r, "assets/svg/panelbar/wifi/wifi-0.svg", 18, 16);
    netPopup.wifiLevels[1] = Ui_LoadWhiteSvgTexture(r, "assets/svg/panelbar/wifi/wifi-1.svg", 18, 16);
    netPopup.wifiLevels[2] = Ui_LoadWhiteSvgTexture(r, "assets/svg/panelbar/wifi/wifi-2.svg", 18, 16);
    netPopup.wifiLevels[3] = Ui_LoadWhiteSvgTexture(r, "assets/svg/panelbar/wifi/wifi-3.svg", 18, 16);
}

void NetPopup_Cleanup(void) {
    NetBackend_Cleanup();
    SDL_Texture** texs[] = {&netPopup.ethOff,        &netPopup.ethOn,         &netPopup.wifiOff,
                            &netPopup.wifiLevels[0], &netPopup.wifiLevels[1], &netPopup.wifiLevels[2],
                            &netPopup.wifiLevels[3]};
    for (size_t i = 0; i < SDL_arraysize(texs); i++) {
        if (*texs[i]) {
            SDL_DestroyTexture(*texs[i]);
            *texs[i] = NULL;
        }
    }
    if (netPopup.rendererData.fonts) {
        for (int i = 0; i < FONT_COUNT; i++) {
            if (netPopup.rendererData.fonts[i])
                TTF_CloseFont(netPopup.rendererData.fonts[i]);
        }
        SDL_free(netPopup.rendererData.fonts);
        netPopup.rendererData.fonts = NULL;
    }
    free(netPopup.clayMemory);
    netPopup.clayMemory = NULL;
    netPopup.clayCtx = NULL;
    if (netPopup.rendererData.textEngine) {
        TTF_DestroyRendererTextEngine(netPopup.rendererData.textEngine);
        netPopup.rendererData.textEngine = NULL;
    }
    if (netPopup.rendererData.renderer) {
        SDL_DestroyRenderer(netPopup.rendererData.renderer);
        netPopup.rendererData.renderer = NULL;
    }
    if (netPopup.window) {
        SDL_DestroyWindow(netPopup.window);
        netPopup.window = NULL;
    }
}

SDL_Window* NetPopup_GetWindow(void) {
    return netPopup.window;
}

bool NetPopup_IsVisible(void) {
    return netPopup.visible;
}

bool NetPopup_WasRecentlyHidden(Uint64 nowMs) {
    return (nowMs - netPopup.lastFocusHideMs) <= 250;
}

void NetPopup_SetVisible(bool visible, SDL_FRect anchorRect) {
    if (!netPopup.window || visible == netPopup.visible)
        return;
    netPopup.visible = visible;
    if (visible) {
        NetBackend_GetSnapshot(&netPopup.snap);
        netPopup.wifiSwitch.checked = netPopup.snap.wifiRadioOn;
        netPopup.wifiSwitch.toggleProgress = netPopup.snap.wifiRadioOn ? 1.0f : 0.0f;
        netPopup.wifiSwitch.initialized = true;
        netPopup.dirty = true;
        NetPopup_PositionAtPanel(anchorRect);
        if (netPopup.clayCtx) {
            Clay_Context* prev = Clay_GetCurrentContext();
            Clay_SetCurrentContext(netPopup.clayCtx);
            Clay_ScrollContainerData list = Clay_GetScrollContainerData(CLAY_ID("NetWifiList"));
            if (list.found) {
                *list.scrollPosition = (Clay_Vector2){0};
            }
            Clay_SetCurrentContext(prev);
        }
        SDL_SetWindowOpacity(netPopup.window, Ui_Smoothstep(netPopup.openProgress));
        SDL_ShowWindow(netPopup.window);
        SDL_RaiseWindow(netPopup.window);
        NetBackend_RequestRefresh(netPopup.snap.hasWifiAdapter && netPopup.snap.wifiRadioOn &&
                                  netPopup.snap.wifiCount == 0 && !netPopup.snap.needPassword);
        NetPopup_SyncTextInput();
    } else {
        netPopup.refreshPressed = false;
        netPopup.disconnectPressed = false;
        netPopup.ethBtnPressed = false;
        netPopup.pwConnectPressed = false;
        netPopup.pwCancelPressed = false;
        netPopup.mousePressed = false;
        netPopup.mouseReleased = false;
        netPopup.wifiSwitch.active = false;
        SDL_memset(netPopup.rowPressed, 0, sizeof(netPopup.rowPressed));
        netPopup.scrollDelta = 0.0f;
        NetPopup_ClearSelection();
        if (netPopup.openProgress <= 0.0f) {
            SDL_HideWindow(netPopup.window);
        }
    }
}

void NetPopup_OnOutsideClick(float gx, float gy, SDL_FRect toggleRect) {
    if (!netPopup.visible || !netPopup.window)
        return;
    int px = 0, py = 0, pw = 0, ph = 0;
    SDL_GetWindowPosition(netPopup.window, &px, &py);
    SDL_GetWindowSize(netPopup.window, &pw, &ph);
    if (gx >= (float)px && gx < (float)(px + pw) && gy >= (float)py && gy < (float)(py + ph)) {
        return;
    }
    if (netPopup.panelWindow) {
        int bx = 0, by = 0;
        SDL_GetWindowPosition(netPopup.panelWindow, &bx, &by);
        float rx = (float)bx + toggleRect.x;
        float ry = (float)by + toggleRect.y;
        if (gx >= rx && gx < rx + toggleRect.w && gy >= ry && gy < ry + toggleRect.h) {
            return;
        }
    }
    netPopup.lastFocusHideMs = SDL_GetTicks();
    NetPopup_SetVisible(false, toggleRect);
}

static void NetPopup_AppendPasswordUtf8(const char* txt) {
    if (!txt)
        return;
    size_t cur = SDL_strlen(netPopup.passwordBuf);
    size_t add = SDL_strlen(txt);
    if (cur + add < sizeof(netPopup.passwordBuf)) {
        SDL_strlcat(netPopup.passwordBuf, txt, sizeof(netPopup.passwordBuf));
        netPopup.dirty = true;
    }
}

void NetPopup_HandleEvent(const SDL_Event* event) {
    if (!event || !netPopup.window || !netPopup.visible)
        return;
    SDL_WindowID id = SDL_GetWindowID(netPopup.window);
    if (id == 0)
        return;

    if (event->type == SDL_EVENT_WINDOW_EXPOSED && event->window.windowID == id) {
        netPopup.dirty = true;
    } else if (event->type == SDL_EVENT_WINDOW_CLOSE_REQUESTED && event->window.windowID == id) {
        NetPopup_SetVisible(false, (SDL_FRect){0});
    } else if (event->type == SDL_EVENT_WINDOW_FOCUS_LOST && event->window.windowID == id) {
        if (netPopup.visible) {
            netPopup.lastFocusHideMs = SDL_GetTicks();
            NetPopup_SetVisible(false, (SDL_FRect){0});
        }
    } else if (event->type == SDL_EVENT_WINDOW_MOUSE_ENTER && event->window.windowID == id) {
        netPopup.dirty = true;
    } else if (event->type == SDL_EVENT_MOUSE_MOTION && event->motion.windowID == id) {
        netPopup.dirty = true;
    } else if (event->type == SDL_EVENT_WINDOW_MOUSE_LEAVE && event->window.windowID == id) {
        netPopup.dirty = true;
    } else if (event->type == SDL_EVENT_MOUSE_WHEEL && event->wheel.windowID == id) {
        netPopup.scrollDelta += event->wheel.y * 30.0f;
        netPopup.dirty = true;
    } else if (event->type == SDL_EVENT_MOUSE_BUTTON_DOWN && event->button.windowID == id &&
               event->button.button == SDL_BUTTON_LEFT) {
        netPopup.mousePressed = true;
        netPopup.dirty = true;
    } else if (event->type == SDL_EVENT_MOUSE_BUTTON_UP && event->button.windowID == id &&
               event->button.button == SDL_BUTTON_LEFT) {
        netPopup.mouseReleased = true;
        netPopup.dirty = true;
    } else if (event->type == SDL_EVENT_TEXT_INPUT && event->text.windowID == id) {
        if (netPopup.selectedSecured && !netPopup.snap.busy) {
            NetPopup_AppendPasswordUtf8(event->text.text);
        }
    } else if (event->type == SDL_EVENT_KEY_DOWN && event->key.windowID == id) {
        if (event->key.key == SDLK_ESCAPE) {
            if (netPopup.selectedSsid[0] && !netPopup.snap.busy) {
                NetBackend_ClearPasswordPrompt();
                NetPopup_ClearSelection();
            } else {
                NetPopup_SetVisible(false, (SDL_FRect){0});
            }
        } else if (netPopup.selectedSsid[0] && !netPopup.snap.busy) {
            if (event->key.key == SDLK_RETURN || event->key.key == SDLK_KP_ENTER) {
                NetPopup_SubmitSelection();
            } else if (netPopup.selectedSecured && event->key.key == SDLK_BACKSPACE) {
                size_t len = SDL_strlen(netPopup.passwordBuf);
                if (len > 0) {
                    len--;
                    while (len > 0 && ((unsigned char)netPopup.passwordBuf[len] & 0xC0) == 0x80) {
                        len--;
                    }
                }
                netPopup.passwordBuf[len] = '\0';
                netPopup.dirty = true;
            } else if (netPopup.selectedSecured && event->key.key == SDLK_V && (event->key.mod & SDL_KMOD_CTRL)) {
                char* clip = SDL_GetClipboardText();
                if (clip) {
                    NetPopup_AppendPasswordUtf8(clip);
                    SDL_free(clip);
                }
            }
        }
    }
}

bool NetPopup_IsAnimating(void) {
    if (!netPopup.visible)
        return netPopup.openProgress > 0.0f;
    if (netPopup.dirty || netPopup.openProgress < 1.0f || netPopup.snap.busy)
        return true;
    if ((netPopup.refreshHover > 0.001f && netPopup.refreshHover < 0.999f) ||
        (netPopup.disconnectHover > 0.001f && netPopup.disconnectHover < 0.999f) ||
        (netPopup.ethBtnHover > 0.001f && netPopup.ethBtnHover < 0.999f) ||
        (netPopup.pwCancelHover > 0.001f && netPopup.pwCancelHover < 0.999f) ||
        (netPopup.pwConnectHover > 0.001f && netPopup.pwConnectHover < 0.999f))
        return true;
    if (netPopup.wifiSwitch.hoverProgress > 0.001f && netPopup.wifiSwitch.hoverProgress < 0.999f)
        return true;
    if (netPopup.wifiSwitch.toggleProgress > 0.001f && netPopup.wifiSwitch.toggleProgress < 0.999f)
        return true;
    if (netPopup.wifiSwitch.pressProgress > 0.001f && netPopup.wifiSwitch.pressProgress < 0.999f)
        return true;
    for (int i = 0; i < netPopup.snap.wifiCount; i++) {
        if (!netPopup.snap.wifiList[i].inUse && netPopup.rowHover[i] > 0.001f && netPopup.rowHover[i] < 0.999f)
            return true;
    }
    return false;
}

static void NetPopup_Label(Clay_String label, uint16_t size, Clay_Color color) {
    CLAY_TEXT(label, CLAY_TEXT_CONFIG({.fontId = FONT_ID_GOOGLE_SANS, .fontSize = size, .textColor = color,
                                      .wrapMode = CLAY_TEXT_WRAP_NONE}));
}

static void NetPopup_Icon(Clay_ElementId id, SDL_Texture* texture, int width, int height) {
    if (texture) {
        CLAY(id, {.layout = {.sizing = {CLAY_SIZING_FIXED(width), CLAY_SIZING_FIXED(height)}},
                  .image = {.imageData = texture}}) {}
    }
}

static bool NetPopup_Action(Clay_ElementId id, Clay_String label, bool enabled, bool* pressed, float* hover,
                            UiMouseState mouse, Clay_Color color, Clay_Color rest, Clay_Color highlight) {
    bool hovered = enabled && Clay_PointerOver(id);
    bool clicked = Ui_UpdateClickState(hovered, pressed, mouse);
    *hover = Ui_Damp(*hover, hovered ? 1.0f : 0.0f, 18.0f, Ui_ClampDt(mouse.deltaTime));
    if (!enabled) {
        color.a *= 0.55f;
    }
    CLAY(id, {.layout = {.sizing = {.height = CLAY_SIZING_FIXED(28)}, .padding = {.left = 10, .right = 10},
                         .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}},
              .cornerRadius = CLAY_CORNER_RADIUS(7),
              .backgroundColor = Ui_LerpColor(rest, highlight, *hover)}) {
        NetPopup_Label(label, 12, color);
    }
    return clicked;
}

static void NetPopup_RenderSpinner(SDL_Renderer* renderer, Clay_Color color) {
    Clay_ElementData indicator = Clay_GetElementData(CLAY_ID("NetWorkIndicator"));
    if (!indicator.found) {
        return;
    }
    Clay_BoundingBox box = indicator.boundingBox;
    float centerX = box.x + box.width * 0.5f;
    float centerY = box.y + box.height * 0.5f;
    float phase = (float)(SDL_GetTicks() % 850) * (2.0f * SDL_PI_F / 850.0f);
    SDL_FPoint points[13];
    for (size_t i = 0; i < SDL_arraysize(points); i++) {
        float angle = phase + (float)i * (SDL_PI_F / 8.0f);
        points[i] = (SDL_FPoint){centerX + 6.0f * SDL_cosf(angle), centerY + 6.0f * SDL_sinf(angle)};
    }
    SDL_SetRenderDrawColor(renderer, (Uint8)color.r, (Uint8)color.g, (Uint8)color.b, 255);
    SDL_RenderLines(renderer, points, SDL_arraysize(points));
}

void NetPopup_Render(float theme, float deltaTime, SDL_FRect anchorRect) {
    if ((!netPopup.visible && netPopup.openProgress <= 0.0f) || !netPopup.window || !netPopup.clayCtx)
        return;

    float dt = Ui_ClampDt(deltaTime);
    float oldProgress = netPopup.openProgress;
    float duration = netPopup.visible ? NET_OPEN_SECONDS : NET_CLOSE_SECONDS;
    netPopup.openProgress = Ui_StepTowards(oldProgress, netPopup.visible ? 1.0f : 0.0f, dt / duration);
    if (oldProgress != netPopup.openProgress) {
        SDL_SetWindowOpacity(netPopup.window, Ui_Smoothstep(netPopup.openProgress));
        netPopup.dirty = true;
    }
    if (!netPopup.visible) {
        if (netPopup.openProgress <= 0.0f) {
            SDL_HideWindow(netPopup.window);
        } else {
            NetPopup_PositionAtPanel(anchorRect);
        }
        return;
    }

    NetSnapshot nextSnap;
    NetBackend_GetSnapshot(&nextSnap);
    if (SDL_memcmp(&nextSnap, &netPopup.snap, sizeof(NetSnapshot)) != 0) {
        int previousCount = netPopup.snap.wifiCount;
        for (int i = 0; i < SDL_max(previousCount, nextSnap.wifiCount); i++) {
            if (i >= previousCount || i >= nextSnap.wifiCount ||
                nextSnap.wifiList[i].inUse != netPopup.snap.wifiList[i].inUse ||
                SDL_strcmp(nextSnap.wifiList[i].ssid, netPopup.snap.wifiList[i].ssid) != 0) {
                netPopup.rowPressed[i] = false;
                netPopup.rowHover[i] = 0.0f;
            }
        }
        if (!nextSnap.wifiUp) {
            netPopup.disconnectPressed = false;
            netPopup.disconnectHover = 0.0f;
        }
        if (!nextSnap.wifiRadioOn) {
            netPopup.refreshPressed = false;
            netPopup.refreshHover = 0.0f;
            netPopup.pwConnectHover = 0.0f;
            netPopup.pwCancelHover = 0.0f;
        }
        if (!nextSnap.hasEthAdapter) {
            netPopup.ethBtnPressed = false;
            netPopup.ethBtnHover = 0.0f;
        }
        netPopup.snap = nextSnap;
        NetPopup_UpdateSelection(&netPopup.snap);
        if (!netPopup.wifiSwitch.active) {
            netPopup.wifiSwitch.checked = nextSnap.wifiRadioOn;
        }
        netPopup.dirty = true;
    }

    if (SDL_fabsf(theme - netPopup.prevTheme) > 0.001f) {
        netPopup.prevTheme = theme;
        netPopup.dirty = true;
    }

    NetPopup_PositionAtPanel(anchorRect);
    if (!NetPopup_IsAnimating()) {
        return;
    }
    const NetSnapshot* s = &netPopup.snap;
    NetPopupLayout layout = NetPopup_ComputeLayout(s);

    netPopup.dirty = false;

    Clay_Context* prevCtx = Clay_GetCurrentContext();
    Clay_SetCurrentContext(netPopup.clayCtx);

    float mx = 0.0f, my = 0.0f;
    SDL_MouseButtonFlags buttons = SDL_GetMouseState(&mx, &my);
    bool hasFocus = SDL_GetMouseFocus() == netPopup.window;
    UiMouseState mouse = {.x = hasFocus ? mx : -1.0f,
                          .y = hasFocus ? my : -1.0f,
                          .down = hasFocus && (buttons & SDL_BUTTON_LMASK) != 0,
                          .pressed = netPopup.mousePressed,
                          .released = netPopup.mouseReleased,
                          .deltaTime = dt,
                          .theme = theme};
    netPopup.mousePressed = false;
    netPopup.mouseReleased = false;
    Clay_SetPointerState((Clay_Vector2){mouse.x, mouse.y}, mouse.down || mouse.pressed);
    Clay_UpdateScrollContainers(false, (Clay_Vector2){0}, dt);
    Clay_ElementId listId = CLAY_ID("NetWifiList");
    bool revealForm = netPopup.revealSelection && layout.selectedRow >= 0;
    if (revealForm || (netPopup.scrollDelta && Clay_PointerOver(listId))) {
        /* Text clipping inside each row must not capture the list's wheel scroll. */
        Clay_ScrollContainerData list = Clay_GetScrollContainerData(listId);
        if (list.found) {
            float overflow = SDL_max(0, layout.availableCount * NET_WIFI_ROW_H + layout.formHeight - layout.listHeight);
            float offset = list.scrollPosition->y + netPopup.scrollDelta;
            if (revealForm) {
                float formBottom = layout.selectedOffset + NET_WIFI_ROW_H + layout.formHeight;
                offset = SDL_min(offset, layout.listHeight - formBottom);
                if (layout.listHeight >= NET_WIFI_ROW_H + layout.formHeight) {
                    offset = SDL_max(offset, -layout.selectedOffset);
                }
                netPopup.revealSelection = false;
            }
            list.scrollPosition->y = SDL_clamp(offset, -overflow, 0.0f);
        }
    }
    netPopup.scrollDelta = 0.0f;
    float opacity = 0.55f + 0.45f * Ui_Smoothstep(netPopup.openProgress);

    Clay_Color cardBg = Ui_LerpColor((Clay_Color){251, 252, 253, 255}, UI_DARK(SURFACE), theme);
    Clay_Color sectionBg = Ui_LerpColor((Clay_Color){239, 242, 245, 255}, UI_DARK(RAISED), theme);
    Clay_Color border = Ui_LerpColor((Clay_Color){215, 222, 230, 255}, UI_DARK(BORDER), theme);
    Clay_Color text = Ui_LerpColor((Clay_Color){24, 34, 47, 255}, UI_DARK(TEXT), theme);
    Clay_Color muted = Ui_LerpColor((Clay_Color){82, 98, 117, 255}, UI_DARK(MUTED), theme);
    Clay_Color hoverBg = Ui_LerpColor((Clay_Color){225, 233, 239, 255}, UI_DARK(SELECTION), theme);
    Clay_Color connectedBg = Ui_LerpColor((Clay_Color){221, 241, 236, 255}, Ui_LerpColor(UI_DARK(RAISED), UI_DARK(ACCENT), .25f), theme);
    Clay_Color connectedInk = Ui_LerpColor((Clay_Color){16, 106, 92, 255}, Ui_DarkInk(UI_DARK(ACCENT)), theme);
    Clay_Color errorInk = Ui_LerpColor((Clay_Color){169, 40, 40, 255}, UI_DARK(ON_ACCENT), theme);
    Clay_Color errorBg = Ui_LerpColor((Clay_Color){253, 235, 235, 255}, UI_DARK(DANGER), theme);
    text.a *= opacity;
    muted.a *= opacity;
    connectedInk.a *= opacity;

    for (size_t i = 0; i < SDL_arraysize(netPopup.wifiLevels); i++) {
        if (netPopup.wifiLevels[i]) {
            SDL_SetTextureColorMod(netPopup.wifiLevels[i], (Uint8)text.r, (Uint8)text.g, (Uint8)text.b);
        }
    }
    SDL_Texture* secondaryIcons[] = {netPopup.wifiOff, netPopup.ethOff, netPopup.ethOn};
    for (size_t i = 0; i < SDL_arraysize(secondaryIcons); i++) {
        if (secondaryIcons[i]) {
            SDL_SetTextureColorMod(secondaryIcons[i], (Uint8)muted.r, (Uint8)muted.g, (Uint8)muted.b);
        }
    }

    Clay_String wifiStatus = s->hasWifiAdapter ? (s->wifiRadioOn ? CLAY_STRING("Not connected") : CLAY_STRING("Off"))
                                              : CLAY_STRING("Unavailable");
    char connectingStatus[128];
    if (s->connectingSsid[0]) {
        snprintf(connectingStatus, sizeof(connectingStatus), "Connecting to %s…", s->connectingSsid);
        wifiStatus = NetPopup_DynStr(connectingStatus);
    } else if (s->scanning) {
        wifiStatus = CLAY_STRING("Scanning…");
    }
    int level = (s->wifiLevel >= 0 && s->wifiLevel <= 3) ? s->wifiLevel : 3;
    SDL_Texture* wifiIcon = s->wifiRadioOn ? netPopup.wifiLevels[s->wifiUp ? level : 0] : netPopup.wifiOff;
    char connectedDetails[64];
    snprintf(connectedDetails, sizeof(connectedDetails), "Connected%s%s", s->wifiIpv4[0] ? " · " : "", s->wifiIpv4);
    char ethernetDetails[96];
    if (s->ethUp && s->ethIpv4[0] && s->ethSpeedMbps > 0) {
        snprintf(ethernetDetails, sizeof(ethernetDetails), "%s · %d Mbps", s->ethIpv4, s->ethSpeedMbps);
    } else if (s->ethUp) {
        SDL_strlcpy(ethernetDetails, s->ethIpv4[0] ? s->ethIpv4 : "Connected", sizeof(ethernetDetails));
    } else {
        SDL_strlcpy(ethernetDetails, s->ethCarrier ? "Disconnected" : "No cable", sizeof(ethernetDetails));
    }
    bool doWifiSwitch = false;
    bool doDisconnect = false;
    bool doRescan = false;
    bool doEthToggle = false;
    bool doPwSubmit = false;
    bool doPwCancel = false;
    int clickedWifiRow = -1;
    char passwordMasked[26];
    size_t dots = SDL_min(SDL_strlen(netPopup.passwordBuf), sizeof(passwordMasked) - 2);
    SDL_memset(passwordMasked, '*', dots);
    passwordMasked[dots] = '|';
    passwordMasked[dots + 1] = '\0';

    Clay_BeginLayout();
    CLAY(CLAY_ID("NetPopupRoot"),
         {.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}, .padding = CLAY_PADDING_ALL(NET_POPUP_PAD),
                     .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = NET_POPUP_GAP},
          .cornerRadius = CLAY_CORNER_RADIUS(14), .backgroundColor = cardBg,
          .border = {.width = {1, 1, 1, 1}, .color = border}}) {
        CLAY(CLAY_ID("NetWifiHdr"),
             {.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(NET_HEADER_H)},
                         .childGap = 11, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
            CLAY(CLAY_ID("NetWifiIconTile"),
                 {.layout = {.sizing = {CLAY_SIZING_FIXED(42), CLAY_SIZING_FIXED(42)},
                             .childAlignment = {.x = CLAY_ALIGN_X_CENTER, .y = CLAY_ALIGN_Y_CENTER}},
                  .cornerRadius = CLAY_CORNER_RADIUS(11), .backgroundColor = s->wifiRadioOn ? connectedBg : sectionBg}) {
                NetPopup_Icon(CLAY_ID("NetWifiHdrIcon"), wifiIcon, 23, 20);
            }
            CLAY(CLAY_ID("NetWifiInfo"), {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                                                     .layoutDirection = CLAY_TOP_TO_BOTTOM},
                                       .clip = {.horizontal = true}}) {
                NetPopup_Label(CLAY_STRING("Wi-Fi"), 22, text);
                if (!s->wifiUp || s->connectingSsid[0] || s->scanning) {
                    NetPopup_Label(wifiStatus, 12, muted);
                }
            }
            if (s->busy) {
                CLAY(CLAY_ID("NetWorkIndicator"),
                     {.layout = {.sizing = {CLAY_SIZING_FIXED(16), CLAY_SIZING_FIXED(16)}}}) {}
            }
            if (s->hasWifiAdapter && s->nmcliAvailable) {
                UiMouseState switchMouse = s->busy ? (UiMouseState){.deltaTime = dt, .theme = theme} : mouse;
                doWifiSwitch = Switch(CLAY_ID("NetWifiSwitch"), &netPopup.wifiSwitch, switchMouse);
            }
        }

        if (s->wifiUp) {
            CLAY(CLAY_ID("NetWifiConnected"),
                 {.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(NET_CONNECTED_H)},
                             .padding = {.left = 12, .right = 10}, .childGap = 10,
                             .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}},
                  .cornerRadius = CLAY_CORNER_RADIUS(10), .backgroundColor = connectedBg}) {
                CLAY(CLAY_ID("NetActiveDetails"), {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                                                              .childGap = 2, .layoutDirection = CLAY_TOP_TO_BOTTOM},
                                                   .clip = {.horizontal = true}}) {
                    NetPopup_Label(s->activeSsid[0] ? NetPopup_DynStr(s->activeSsid) : CLAY_STRING("Current network"),
                                   15, text);
                    NetPopup_Label(NetPopup_DynStr(connectedDetails), 12, connectedInk);
                }
                if (s->nmcliAvailable) {
                    doDisconnect = NetPopup_Action(CLAY_ID("NetWifiDisconnect"), CLAY_STRING("Disconnect"), !s->busy,
                                                   &netPopup.disconnectPressed, &netPopup.disconnectHover,
                                                   mouse, connectedInk, cardBg, hoverBg);
                }
            }
        }

        if (layout.showNetworks) {
            CLAY(CLAY_ID("NetAvailable"), {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                                                       .childGap = 4, .layoutDirection = CLAY_TOP_TO_BOTTOM}}) {
                CLAY(CLAY_ID("NetAvailableHeader"),
                     {.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(NET_LIST_HEADER_H)},
                                 .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
                    NetPopup_Label(CLAY_STRING("Available networks"), 14, text);
                    CLAY_AUTO_ID({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}}}) {}
                    if (s->nmcliAvailable) {
                        doRescan = NetPopup_Action(CLAY_ID("NetRefreshBtn"),
                                                   CLAY_STRING("Refresh"), !s->busy,
                                                   &netPopup.refreshPressed, &netPopup.refreshHover,
                                                   mouse, muted, sectionBg, hoverBg);
                    }
                }

                CLAY(listId,
                     {.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(layout.listHeight)},
                                 .padding = {.left = 4, .right = 4}, .layoutDirection = CLAY_TOP_TO_BOTTOM},
                      .clip = {.vertical = true, .childOffset = Clay_GetScrollOffset()},
                      .cornerRadius = CLAY_CORNER_RADIUS(10), .backgroundColor = sectionBg}) {
                    if (!layout.availableCount) {
                        CLAY_AUTO_ID({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)},
                                                 .padding = {.left = 8}, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
                            Clay_String emptyMessage = s->wifiUp ? CLAY_STRING("No other networks found")
                                                                : CLAY_STRING("No networks found");
                            NetPopup_Label(s->nmcliAvailable ? emptyMessage : CLAY_STRING("NetworkManager unavailable"),
                                           12, muted);
                        }
                    }
                    for (int i = 0; i < s->wifiCount; i++) {
                        const NetWifiNetwork* net = &s->wifiList[i];
                        if (net->inUse) {
                            continue;
                        }
                        Clay_ElementId id = CLAY_IDI("NetWifiRow", i);
                        bool selected = i == layout.selectedRow;
                        bool joining = SDL_strcmp(net->ssid, s->connectingSsid) == 0;
                        bool hovered = Clay_PointerOver(id) && Clay_PointerOver(listId) && !s->busy;
                        if (Ui_UpdateClickState(hovered, &netPopup.rowPressed[i], mouse)) {
                            clickedWifiRow = i;
                        }
                        netPopup.rowHover[i] = Ui_Damp(netPopup.rowHover[i], hovered ? 1.0f : 0.0f, 18.0f, dt);
                        Clay_Color rowBg = {hoverBg.r, hoverBg.g, hoverBg.b, 255.0f * netPopup.rowHover[i]};
                        CLAY(id, {.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(NET_WIFI_ROW_H)},
                                             .padding = {.left = 8, .right = 9}, .childGap = 12,
                                             .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}},
                                  .cornerRadius = CLAY_CORNER_RADIUS(7), .backgroundColor = selected ? connectedBg : rowBg}) {
                            CLAY(CLAY_IDI("NetRowDetails", i),
                                 {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                                             .layoutDirection = CLAY_TOP_TO_BOTTOM}, .clip = {.horizontal = true}}) {
                                NetPopup_Label(NetPopup_DynStr(net->ssid), 14, text);
                                NetPopup_Label(net->secured ? CLAY_STRING("Secured") : CLAY_STRING("Open"), 11, muted);
                            }
                            if (joining || !selected) {
                                NetPopup_Label(joining ? CLAY_STRING("Connecting…") : CLAY_STRING("Connect"), 12,
                                               joining || hovered ? connectedInk : muted);
                            }
                            NetPopup_Icon(CLAY_IDI("NetRowIco", i), netPopup.wifiLevels[SDL_clamp(net->level, 0, 3)],
                                          18, 16);
                        }
                        if (selected) {
                            CLAY(CLAY_ID("NetPwBox"),
                                 {.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(layout.formHeight)},
                                             .padding = CLAY_PADDING_ALL(8), .childGap = 5,
                                             .layoutDirection = CLAY_TOP_TO_BOTTOM},
                                  .cornerRadius = CLAY_CORNER_RADIUS(7), .backgroundColor = connectedBg}) {
                                if (netPopup.selectedSecured) {
                                    CLAY(CLAY_ID("NetPwField"),
                                         {.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(30)},
                                                     .padding = {.left = 8, .right = 8},
                                                     .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}},
                                          .cornerRadius = CLAY_CORNER_RADIUS(6), .backgroundColor = cardBg,
                                          .border = {.width = {1, 1, 1, 1}, .color = border}}) {
                                        Clay_String password = dots ? NetPopup_DynStr(passwordMasked)
                                                                     : CLAY_STRING("Wi-Fi password");
                                        NetPopup_Label(password, 14, dots ? text : muted);
                                    }
                                }
                                CLAY(CLAY_ID("NetPwActions"),
                                     {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .childGap = 6,
                                                 .childAlignment = {.x = CLAY_ALIGN_X_RIGHT}}}) {
                                    doPwCancel = NetPopup_Action(CLAY_ID("NetPwCancel"), CLAY_STRING("Cancel"), !s->busy,
                                                                 &netPopup.pwCancelPressed, &netPopup.pwCancelHover,
                                                                 mouse, muted, cardBg, hoverBg);
                                    bool canJoin = !s->busy && (!netPopup.selectedSecured || dots > 0);
                                    doPwSubmit = NetPopup_Action(CLAY_ID("NetPwOk"),
                                                                 joining ? CLAY_STRING("Connecting…") : CLAY_STRING("Connect"),
                                                                 canJoin, &netPopup.pwConnectPressed, &netPopup.pwConnectHover,
                                                                 mouse, connectedInk, cardBg, hoverBg);
                                }
                            }
                        }
                    }
                }
            }
        }

        if (s->hasEthAdapter) {
            CLAY(CLAY_ID("NetEthCard"),
                 {.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(NET_ETHERNET_H)},
                             .padding = {.left = 12, .right = 10}, .childGap = 10,
                             .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}},
                  .cornerRadius = CLAY_CORNER_RADIUS(10), .backgroundColor = sectionBg}) {
                NetPopup_Icon(CLAY_ID("NetEthIcon"), s->ethUp ? netPopup.ethOn : netPopup.ethOff, 16, 16);
                CLAY(CLAY_ID("NetEthInfo"), {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                                                        .layoutDirection = CLAY_TOP_TO_BOTTOM},
                                             .clip = {.horizontal = true}}) {
                    NetPopup_Label(CLAY_STRING("Ethernet"), 13, text);
                    NetPopup_Label(NetPopup_DynStr(ethernetDetails), 11, muted);
                }
                if (s->nmcliAvailable && (s->ethUp || s->ethCarrier)) {
                    doEthToggle = NetPopup_Action(CLAY_ID("NetEthBtn"),
                                                  s->ethUp ? CLAY_STRING("Disconnect") : CLAY_STRING("Connect"), !s->busy,
                                                  &netPopup.ethBtnPressed, &netPopup.ethBtnHover,
                                                  mouse, text, cardBg, hoverBg);
                }
            }
        }

        if (s->statusError[0]) {
            CLAY(CLAY_ID("NetError"), {.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(NET_ERROR_H)},
                                                  .padding = {.left = 10, .right = 10},
                                                  .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}},
                                       .cornerRadius = CLAY_CORNER_RADIUS(8), .backgroundColor = errorBg}) {
                CLAY_TEXT(NetPopup_DynStr(s->statusError), CLAY_TEXT_CONFIG({.fontId = FONT_ID_GOOGLE_SANS,
                                                                            .fontSize = 12, .textColor = errorInk}));
            }
        }
    }

    Clay_RenderCommandArray cmds = Clay_EndLayout(deltaTime);
    SDL_SetRenderDrawColor(netPopup.rendererData.renderer, (Uint8)cardBg.r, (Uint8)cardBg.g, (Uint8)cardBg.b, 255);
    SDL_RenderClear(netPopup.rendererData.renderer);
    SDL_Clay_RenderClayCommands(&netPopup.rendererData, &cmds);
    if (s->busy) {
        NetPopup_RenderSpinner(netPopup.rendererData.renderer, connectedInk);
    }
    SDL_RenderPresent(netPopup.rendererData.renderer);
    Clay_SetCurrentContext(prevCtx);

    if (doRescan)
        NetBackend_RequestRefresh(true);
    if (doEthToggle)
        NetBackend_RequestEthConnect(!s->ethUp);
    if (doWifiSwitch)
        NetBackend_RequestWifiRadio(netPopup.wifiSwitch.checked);
    if (doDisconnect)
        NetBackend_RequestWifiDisconnect();
    if (clickedWifiRow >= 0) {
        NetPopup_SelectNetwork(&s->wifiList[clickedWifiRow]);
    } else if (doPwCancel) {
        NetBackend_ClearPasswordPrompt();
        NetPopup_ClearSelection();
    } else if (doPwSubmit) {
        NetPopup_SubmitSelection();
    }
}
