#include "panelbar.h"
#include "date_center.h"
#include "../../common/xde_ipc.h"
#include "../asset_path.h"
#include "../fonts.h"
#include "../svg_icon.h"
#include "../system_status.h"
#include "../widgets/slider/slider.h"
#include "../widgets/ui_common.h"
#include "clay.h"
#include "clay_renderer_SDL3.c"
#include "net_backend.h"
#include "net_popup.h"
#include "panel_layer.h"
#include "panel_widgets.h"
#include "taskbar.h"
#include <SDL3_ttf/SDL_ttf.h>
#include <X11/Xlib.h>
#include <X11/extensions/XInput2.h>
#include <gio/gio.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define PANELBAR_ETH_W 16
#define PANELBAR_ETH_H 16
#define PANELBAR_WIFI_W 18
#define PANELBAR_WIFI_H 16
#define PANELBAR_VOL_W 18
#define PANELBAR_VOL_H 18
#define PANELBAR_VOL_BTN_SIZE 28
#define PANELBAR_NET_BTN_SIZE 28
#define PANELBAR_LAYOUT_BTN_H 28

#define VOL_POPUP_W 268
#define VOL_POPUP_H 94

#define LANG_POPUP_W 202
#define LANG_POPUP_PAD 1
#define LANG_ROW_W (LANG_POPUP_W - LANG_POPUP_PAD * 2)
#define LANG_ROW_H 27
#define LANG_ROW_GAP 2

typedef struct {
    TTF_Font* font;
    TTF_Text* text;
    char cached[32];
} PanelTextSlot;

typedef struct {
    SDL_Texture* muted;
    SDL_Texture* low;
    SDL_Texture* medium;
    SDL_Texture* high;
} PanelVolumeIcons;

typedef struct {
    SDL_Texture* ethOff;
    SDL_Texture* ethOn;
    SDL_Texture* wifiOff;
    SDL_Texture* wifiLevels[4];
    PanelVolumeIcons vol;
} PanelTrayIcons;

typedef struct {
    SDL_Window* window;
    Clay_SDL3RendererData rendererData;
    Clay_Context* clayCtx;
    void* clayMemory;
    PanelVolumeIcons icons;
    bool visible;
    bool mouseInside;
    bool mousePressed;
    bool mouseReleased;
    bool muteBtnActive;
    float muteBtnHover;
    SliderState slider;
    Uint64 lastFocusHideMs;
} PanelVolumePopup;

typedef struct {
    SDL_Window* window;
    Clay_SDL3RendererData rendererData;
    Clay_Context* clayCtx;
    void* clayMemory;
    bool visible;
    bool mouseInside;
    bool mousePressed;
    bool mouseReleased;
    Uint64 lastFocusHideMs;
    int layoutCount;
    int lastRenderedHeight;
    int activeIndex;
    float animFromIndex;
    float animToIndex;
    float animProgress;
    float openProgress;
    float rowHover[SYSTEM_MAX_LAYOUTS];
    bool rowPressed[SYSTEM_MAX_LAYOUTS];
    bool autoClosePending;
    Uint64 autoCloseAtMs;
} PanelLangPopup;

typedef struct {
    Display* display;
    int xiOpcode;
    bool xiReady;
    SDL_MouseButtonFlags prevButtons;
} PanelGlobalInput;

static SDL_Window* panelWindow = NULL;
static SDL_Renderer* panelRenderer = NULL;
static bool panelVisible = true;
static bool panelFullWidth = false;
static int panelPosition = 0;
static int panelHeight = PANELBAR_HEIGHT;
static bool panelShowDate = true;
static int panelAccentColor = 0;
static bool panelClock24h = true;
static bool panelHighContrast = false;
static int panelWinX = 0;
static int panelWinY = 0;
static int panelWinW = 0;
static int panelWinH = 0;
static float animMargin = 1.0f;
static float animHeight = (float)PANELBAR_HEIGHT;
static float animHide = 0.0f;
static float animShowDate = 1.0f;
static bool animInitialized = false;
static bool panelWindowShown = true;
static TTF_TextEngine* panelTextEngine = NULL;
static PanelTextSlot timeSlot = {0};
static PanelTextSlot dateSlot = {0};
static PanelTextSlot layoutSlot = {0};
static PanelTextSlot layoutPrevSlot = {0};
static PanelTrayIcons trayIcons = {0};
static PanelVolumePopup volPopup = {.slider = {.value = 0.5f}};
static PanelLangPopup langPopup = {.layoutCount = 2, .animProgress = 1.0f, .openProgress = 1.0f};
static PanelGlobalInput globalInput = {0};

static SDL_FRect volBtnRect = {0};
static SDL_FRect netBtnRect = {0};
static SDL_FRect layoutBtnRect = {0};
static bool panelMouseInside = false;
static float panelMouseX = -1.0f;
static float panelMouseY = -1.0f;
static bool volBtnActive = false;
static float volBtnHover = 0.0f;
static bool netBtnActive = false;
static float netBtnHover = 0.0f;
static bool layoutBtnActive = false;
static float layoutBtnHover = 0.0f;
static float layoutBtnWidthAnim = 0.0f;
static float layoutBtnTargetWidth = 0.0f;
static char activeLayoutCode[8] = "";
static char prevLayoutCode[8] = "";
static float layoutSwitchAnim = 1.0f;
static bool panelDirty = true;
static bool volPopupDirty = true;
static bool langPopupDirty = true;
static int prevClockMinute = -1;
static float prevPanelTheme = -1.0f;
static float prevPopupTheme = -1.0f;
static float prevLangPopupTheme = -1.0f;
static SystemStatusSnapshot prevPanelStatus = {0};
static bool prevPanelStatusValid = false;
static int prevPopupPct = -1;
static bool prevPopupMuted = false;
static PanelbarAudioChangedFn audioChangedCb = NULL;
static void* audioChangedUserdata = NULL;

static void Panelbar_InitTextSlot(PanelTextSlot* slot, float fontSize) {
    char fontPath[768];
    Ui_ResolveAssetPath("assets/fonts/GoogleSans-Regular.ttf", fontPath, sizeof(fontPath));
    slot->font = TTF_OpenFont(fontPath, fontSize);
    if (!slot->font) {
        SDL_LogError(SDL_LOG_CATEGORY_ERROR, "Panelbar failed to load font: %s", SDL_GetError());
        return;
    }
    TTF_SetFontHinting(slot->font, TTF_HINTING_LIGHT);
    slot->text = TTF_CreateText(panelTextEngine, slot->font, "", 0);
    if (!slot->text) {
        SDL_LogError(SDL_LOG_CATEGORY_ERROR, "Panelbar failed to create text: %s", SDL_GetError());
    }
    slot->cached[0] = '\0';
}

static void Panelbar_UpdateTextSlot(PanelTextSlot* slot, const char* str) {
    if (!slot->text || !str) {
        return;
    }
    if (SDL_strcmp(slot->cached, str) != 0) {
        SDL_strlcpy(slot->cached, str, sizeof(slot->cached));
        TTF_SetTextString(slot->text, str, SDL_strlen(str));
    }
}

static bool Panelbar_PointInFRect(float x, float y, SDL_FRect r) {
    return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}

static void Panelbar_LoadVolumeIcons(SDL_Renderer* renderer, PanelVolumeIcons* outIcons) {
    const struct {
        SDL_Texture** slot;
        const char* path;
    } specs[] = {{&outIcons->muted, "assets/svg/panelbar/volume/sound-off.svg"},
                 {&outIcons->low, "assets/svg/panelbar/volume/volume-low.svg"},
                 {&outIcons->medium, "assets/svg/panelbar/volume/volume-medium.svg"},
                 {&outIcons->high, "assets/svg/panelbar/volume/volume-high.svg"}};
    for (size_t i = 0; i < SDL_arraysize(specs); i++) {
        *specs[i].slot = Ui_LoadWhiteSvgTexture(renderer, specs[i].path, PANELBAR_VOL_W, PANELBAR_VOL_H);
    }
}

static void Panelbar_DestroyVolumeIcons(PanelVolumeIcons* icons) {
    SDL_Texture** slots[] = {&icons->muted, &icons->low, &icons->medium, &icons->high};
    for (size_t i = 0; i < SDL_arraysize(slots); i++) {
        if (*slots[i]) {
            SDL_DestroyTexture(*slots[i]);
            *slots[i] = NULL;
        }
    }
}

static SDL_Texture* Panelbar_SelectVolumeIcon(const PanelVolumeIcons* icons, int pct, bool muted) {
    if (muted || pct <= 0)
        return icons->muted;
    if (pct <= 33)
        return icons->low;
    if (pct <= 66)
        return icons->medium;
    return icons->high;
}

static inline Clay_Dimensions Panelbar_PopupMeasureText(Clay_StringSlice text, Clay_TextElementConfig* config,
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

static Clay_String Panelbar_DynString(const char* str) {
    return (Clay_String){.isStaticallyAllocated = false, .length = (int32_t)SDL_strlen(str), .chars = str};
}

static void Panelbar_HandlePopupError(Clay_ErrorData errorData) {
    SDL_LogError(SDL_LOG_CATEGORY_ERROR, "Panelbar popup Clay error: %s", errorData.errorText.chars);
}

static int Panelbar_GetLangPopupHeight(int count) {
    if (count < 1) {
        count = 1;
    }
    return LANG_POPUP_PAD * 2 + count * LANG_ROW_H + (count - 1) * LANG_ROW_GAP;
}

static void Panelbar_PositionPopupAboveRect(SDL_Window* popupWin, SDL_FRect anchorRect, int popupW, int popupH) {
    if (!panelWindow || !popupWin) {
        return;
    }
    int panelX = 0, panelY = 0, panelW = 0, panelH = 0;
    SDL_GetWindowPosition(panelWindow, &panelX, &panelY);
    SDL_GetWindowSize(panelWindow, &panelW, &panelH);

    int popupX = panelX + (int)SDL_roundf(anchorRect.x + anchorRect.w * 0.5f) - popupW / 2;
    if (popupX + popupW > panelX + panelW) {
        popupX = panelX + panelW - popupW;
    }
    if (popupX < panelX) {
        popupX = panelX;
    }
    int popupY = (panelY - popupH - 8 < 0) ? (panelY + panelH + 8) : (panelY - popupH - 8);
    SDL_SetWindowPosition(popupWin, popupX, popupY);
}

bool Panelbar_InitPopupWindow(const char* title, int w, int h, SDL_Window** outWindow,
                                     Clay_SDL3RendererData* outRenderer, Clay_Context** outClayCtx, void** outClayMem, bool transparent) {
    SDL_WindowFlags flags = SDL_WINDOW_BORDERLESS | SDL_WINDOW_ALWAYS_ON_TOP | SDL_WINDOW_UTILITY | SDL_WINDOW_HIDDEN;
    if (transparent) flags |= SDL_WINDOW_TRANSPARENT;
    if (!SDL_CreateWindowAndRenderer(title, w, h, flags, outWindow, &outRenderer->renderer)) {
        SDL_LogError(SDL_LOG_CATEGORY_ERROR, "Failed to create %s popup: %s", title, SDL_GetError());
        return false;
    }
    PanelLayer_ConfigureWindow(*outWindow, !transparent);

    outRenderer->textEngine = TTF_CreateRendererTextEngine(outRenderer->renderer);
    outRenderer->fonts = SDL_calloc(FONT_COUNT, sizeof(TTF_Font*));
    if (outRenderer->fonts) {
        char fontPath[768];
        Ui_ResolveAssetPath("assets/fonts/GoogleSans-Regular.ttf", fontPath, sizeof(fontPath));
        outRenderer->fonts[FONT_ID_GOOGLE_SANS] = TTF_OpenFont(fontPath, 16.0f);
        if (outRenderer->fonts[FONT_ID_GOOGLE_SANS]) {
            TTF_SetFontHinting(outRenderer->fonts[FONT_ID_GOOGLE_SANS], TTF_HINTING_LIGHT);
        }
    }

    Clay_Context* prevCtx = Clay_GetCurrentContext();
    uint64_t memSize = Clay_MinMemorySize();
    *outClayMem = malloc(memSize);
    if (*outClayMem) {
        Clay_Arena arena = Clay_CreateArenaWithCapacityAndMemory(memSize, *outClayMem);
        *outClayCtx = Clay_Initialize(arena, (Clay_Dimensions){(float)w, (float)h},
                                      (Clay_ErrorHandler){Panelbar_HandlePopupError});
        Clay_SetMeasureTextFunction(Panelbar_PopupMeasureText, outRenderer->fonts);
    }
    Clay_SetCurrentContext(prevCtx);
    return true;
}

void Panelbar_DestroyPopupWindow(SDL_Window** window, Clay_SDL3RendererData* renderer, Clay_Context** clayCtx,
                                        void** clayMem) {
    if (renderer->fonts) {
        for (int i = 0; i < FONT_COUNT; i++) {
            if (renderer->fonts[i]) {
                TTF_CloseFont(renderer->fonts[i]);
            }
        }
        SDL_free(renderer->fonts);
        renderer->fonts = NULL;
    }
    free(*clayMem);
    *clayMem = NULL;
    *clayCtx = NULL;
    if (renderer->textEngine) {
        TTF_DestroyRendererTextEngine(renderer->textEngine);
        renderer->textEngine = NULL;
    }
    if (renderer->renderer) {
        SDL_DestroyRenderer(renderer->renderer);
        renderer->renderer = NULL;
    }
    if (*window) {
        SDL_DestroyWindow(*window);
        *window = NULL;
    }
}

static void Panelbar_InitGlobalInput(void) {
    globalInput.display = XOpenDisplay(NULL);
    if (!globalInput.display) {
        return;
    }

    int firstEvent = 0, firstError = 0;
    if (!XQueryExtension(globalInput.display, "XInputExtension", &globalInput.xiOpcode, &firstEvent, &firstError)) {
        return;
    }

    int major = 2, minor = 0;
    if (XIQueryVersion(globalInput.display, &major, &minor) != Success) {
        return;
    }

    unsigned char maskBytes[XIMaskLen(XI_RawButtonPress)] = {0};
    XIEventMask mask = {.deviceid = XIAllMasterDevices, .mask_len = (int)sizeof(maskBytes), .mask = maskBytes};
    XISetMask(maskBytes, XI_RawButtonPress);

    XISelectEvents(globalInput.display, DefaultRootWindow(globalInput.display), &mask, 1);
    XFlush(globalInput.display);
    globalInput.xiReady = true;
}

static void Panelbar_DestroyGlobalInput(void) {
    if (globalInput.display) {
        XCloseDisplay(globalInput.display);
        globalInput.display = NULL;
    }
    globalInput.xiReady = false;
    globalInput.xiOpcode = 0;
    globalInput.prevButtons = 0;
}

static void Panelbar_SyncGlobalInput(void) {
    if (globalInput.display && globalInput.xiReady) {
        XEvent ev;
        while (XPending(globalInput.display) > 0) {
            XNextEvent(globalInput.display, &ev);
            if (ev.type == GenericEvent && ev.xcookie.extension == globalInput.xiOpcode) {
                if (XGetEventData(globalInput.display, &ev.xcookie)) {
                    XFreeEventData(globalInput.display, &ev.xcookie);
                }
            }
        }
    }
    globalInput.prevButtons = SDL_GetGlobalMouseState(NULL, NULL);
}

static bool Panelbar_GlobalPointInPopupOrToggle(float gx, float gy, SDL_Window* popupWin, SDL_FRect toggleRect) {
    if (popupWin) {
        int px = 0, py = 0, pw = 0, ph = 0;
        SDL_GetWindowPosition(popupWin, &px, &py);
        SDL_GetWindowSize(popupWin, &pw, &ph);
        if (gx >= (float)px && gx < (float)(px + pw) && gy >= (float)py && gy < (float)(py + ph)) {
            return true;
        }
    }
    if (panelWindow) {
        int barX = 0, barY = 0;
        SDL_GetWindowPosition(panelWindow, &barX, &barY);
        float rx = (float)barX + toggleRect.x;
        float ry = (float)barY + toggleRect.y;
        if (gx >= rx && gx < rx + toggleRect.w && gy >= ry && gy < ry + toggleRect.h) {
            return true;
        }
    }
    return false;
}

static void Panelbar_SetLangPopupVisible(bool visible);

static void Panelbar_SetVolumePopupVisible(bool visible) {
    if (!volPopup.window) {
        return;
    }
    if (visible) {
        Taskbar_CloseMenu();
        Panelbar_SetLangPopupVisible(false);
        NetPopup_SetVisible(false, netBtnRect);
    }
    if (volPopup.visible != visible) {
        panelDirty = true;
    }
    volPopup.visible = visible;
    if (visible) {
        volPopupDirty = true;
        Panelbar_PositionPopupAboveRect(volPopup.window, volBtnRect, VOL_POPUP_W, VOL_POPUP_H);
        SDL_ShowWindow(volPopup.window);
        SDL_RaiseWindow(volPopup.window);
        Panelbar_SyncGlobalInput();
    } else {
        volPopup.slider.dragging = false;
        volPopup.muteBtnActive = false;
        SDL_HideWindow(volPopup.window);
    }
}

static void Panelbar_SetLangPopupVisible(bool visible) {
    if (!langPopup.window) {
        return;
    }
    if (visible) {
        Taskbar_CloseMenu();
        Panelbar_SetVolumePopupVisible(false);
        NetPopup_SetVisible(false, netBtnRect);
    }
    if (langPopup.visible != visible) {
        panelDirty = true;
    }
    langPopup.visible = visible;
    if (visible) {
        SystemStatusSnapshot snap = {0};
        SystemStatus_GetSnapshot(&snap);
        langPopup.layoutCount = snap.layoutCount > 0 ? snap.layoutCount : 2;
        langPopup.activeIndex = snap.activeLayoutIndex;
        langPopup.animFromIndex = (float)snap.activeLayoutIndex;
        langPopup.animToIndex = (float)snap.activeLayoutIndex;
        langPopup.animProgress = 1.0f;
        langPopup.openProgress = 0.0f;
        langPopup.autoClosePending = false;
        langPopup.autoCloseAtMs = 0;
        SDL_memset(langPopup.rowHover, 0, sizeof(langPopup.rowHover));
        SDL_memset(langPopup.rowPressed, 0, sizeof(langPopup.rowPressed));

        int popupH = Panelbar_GetLangPopupHeight(langPopup.layoutCount);
        SDL_SetWindowSize(langPopup.window, LANG_POPUP_W, popupH);
        if (langPopup.clayCtx) {
            Clay_Context* prevCtx = Clay_GetCurrentContext();
            Clay_SetCurrentContext(langPopup.clayCtx);
            Clay_SetLayoutDimensions((Clay_Dimensions){(float)LANG_POPUP_W, (float)popupH});
            Clay_SetCurrentContext(prevCtx);
        }
        langPopup.lastRenderedHeight = popupH;

        langPopupDirty = true;
        Panelbar_PositionPopupAboveRect(langPopup.window, layoutBtnRect, LANG_POPUP_W, popupH);
        SDL_ShowWindow(langPopup.window);
        SDL_RaiseWindow(langPopup.window);
        Panelbar_SyncGlobalInput();
    } else {
        langPopup.autoClosePending = false;
        langPopup.autoCloseAtMs = 0;
        SDL_memset(langPopup.rowPressed, 0, sizeof(langPopup.rowPressed));
        SDL_HideWindow(langPopup.window);
    }
}

static void Panelbar_PollOutsideClicks(void) {
    bool rawPressed = false;

    if (globalInput.display && globalInput.xiReady) {
        XEvent ev;
        while (XPending(globalInput.display) > 0) {
            XNextEvent(globalInput.display, &ev);
            if (ev.type == GenericEvent && ev.xcookie.extension == globalInput.xiOpcode) {
                if (XGetEventData(globalInput.display, &ev.xcookie)) {
                    if (ev.xcookie.evtype == XI_RawButtonPress) {
                        XIRawEvent* raw = (XIRawEvent*)ev.xcookie.data;
                        
                        if (raw && raw->detail >= 1 && raw->detail <= 3) {
                            rawPressed = true;
                        }
                    }
                    XFreeEventData(globalInput.display, &ev.xcookie);
                }
            }
        }
    }

    float gx = 0.0f, gy = 0.0f;
    SDL_MouseButtonFlags buttons = SDL_GetGlobalMouseState(&gx, &gy);
    SDL_MouseButtonFlags clickMask = SDL_BUTTON_LMASK | SDL_BUTTON_MMASK | SDL_BUTTON_RMASK;
    if (((buttons & ~globalInput.prevButtons) & clickMask) != 0) {
        rawPressed = true;
    }
    globalInput.prevButtons = buttons;

    if (!rawPressed) {
        return;
    }

    if (volPopup.visible && !Panelbar_GlobalPointInPopupOrToggle(gx, gy, volPopup.window, volBtnRect)) {
        volPopup.lastFocusHideMs = SDL_GetTicks();
        Panelbar_SetVolumePopupVisible(false);
    }
    if (langPopup.visible && !Panelbar_GlobalPointInPopupOrToggle(gx, gy, langPopup.window, layoutBtnRect)) {
        langPopup.lastFocusHideMs = SDL_GetTicks();
        Panelbar_SetLangPopupVisible(false);
    }
    DateCenter_Outside(gx,gy);
    NetPopup_OnOutsideClick(gx, gy, netBtnRect);
    Taskbar_OnOutsideClick(gx, gy);
    PanelWidgets_OnOutsideClick(gx, gy);
}

static void Panelbar_InitVolumePopup(void) {
    if (Panelbar_InitPopupWindow("Volume", VOL_POPUP_W, VOL_POPUP_H, &volPopup.window, &volPopup.rendererData,
                                 &volPopup.clayCtx, &volPopup.clayMemory, false)) {
        Panelbar_LoadVolumeIcons(volPopup.rendererData.renderer, &volPopup.icons);
    }
}

static void Panelbar_InitLangPopup(void) {
    int initialH = Panelbar_GetLangPopupHeight(langPopup.layoutCount);
    langPopup.lastRenderedHeight = initialH;
    Panelbar_InitPopupWindow("Language", LANG_POPUP_W, initialH, &langPopup.window, &langPopup.rendererData,
                             &langPopup.clayCtx, &langPopup.clayMemory, false);
}

static void Panelbar_SelectLanguage(int index) {
    if (!SystemStatus_SetLayoutGroup(index)) {
        return;
    }

    SystemStatusSnapshot snap = {0};
    SystemStatus_GetSnapshot(&snap);

    float currentPos =
        Ui_LerpFloat(langPopup.animFromIndex, langPopup.animToIndex, Ui_Smoothstep(langPopup.animProgress));
    langPopup.activeIndex = snap.activeLayoutIndex;
    langPopup.animFromIndex = currentPos;
    langPopup.animToIndex = (float)snap.activeLayoutIndex;
    langPopup.animProgress = 0.0f;

    if (activeLayoutCode[0] != '\0' && SDL_strcmp(activeLayoutCode, snap.layoutCode) != 0) {
        SDL_strlcpy(prevLayoutCode, activeLayoutCode, sizeof(prevLayoutCode));
        SDL_strlcpy(activeLayoutCode, snap.layoutCode, sizeof(activeLayoutCode));
        layoutSwitchAnim = 0.0f;
    }
    prevPanelStatus = snap;
    prevPanelStatusValid = true;
    panelDirty = true;
    langPopupDirty = true;
}

static void Panelbar_RenderVolumePopup(float theme, float deltaTime) {
    if (!volPopup.visible || !volPopup.window || !volPopup.clayCtx) {
        return;
    }

    Clay_Context* prevCtx = Clay_GetCurrentContext();
    Clay_SetCurrentContext(volPopup.clayCtx);

    float mx = 0.0f, my = 0.0f;
    SDL_MouseButtonFlags buttons = SDL_GetMouseState(&mx, &my);
    bool hasFocus = (SDL_GetMouseFocus() == volPopup.window);
    UiMouseState mouse = {.x = (volPopup.mouseInside && hasFocus) ? mx : -1.0f,
                          .y = (volPopup.mouseInside && hasFocus) ? my : -1.0f,
                          .down = hasFocus && (buttons & SDL_BUTTON_LMASK) != 0,
                          .pressed = volPopup.mousePressed,
                          .released = volPopup.mouseReleased,
                          .deltaTime = deltaTime,
                          .theme = theme};
    volPopup.mousePressed = false;
    volPopup.mouseReleased = false;

    Clay_SetPointerState((Clay_Vector2){mouse.x, mouse.y}, mouse.down || mouse.pressed);

    SystemStatusSnapshot snap = {0};
    SystemStatus_GetSnapshot(&snap);
    int pct = snap.volumePercent;
    bool muted = snap.volumeMuted;
    if (!volPopup.slider.dragging) {
        volPopup.slider.value = (float)pct / 100.0f;
    }
    if (pct != prevPopupPct || muted != prevPopupMuted) {
        prevPopupPct = pct;
        prevPopupMuted = muted;
        volPopupDirty = true;
    }
    if (SDL_fabsf(theme - prevPopupTheme) > 0.001f) {
        prevPopupTheme = theme;
        volPopupDirty = true;
    }
    bool hasPopupAnim = (volPopup.muteBtnHover > 0.001f && volPopup.muteBtnHover < 0.999f) ||
                        (volPopup.slider.hoverProgress > 0.001f && volPopup.slider.hoverProgress < 0.999f) ||
                        (volPopup.slider.dragProgress > 0.001f && volPopup.slider.dragProgress < 0.999f);
    if (!volPopupDirty && !hasPopupAnim && !volPopup.slider.dragging && !mouse.pressed && !mouse.released) {
        Clay_SetCurrentContext(prevCtx);
        return;
    }
    volPopupDirty = false;

    static char pctLabel[16];
    if (muted) {
        snprintf(pctLabel, sizeof(pctLabel), "Muted");
    } else {
        snprintf(pctLabel, sizeof(pctLabel), "%d%%", (int)SDL_roundf(volPopup.slider.value * 100.0f));
    }
    Clay_String pctText = {.isStaticallyAllocated = false, .length = (int32_t)SDL_strlen(pctLabel), .chars = pctLabel};

    Clay_Color cardBg = Ui_LerpColor((Clay_Color){246, 246, 249, 255}, UI_DARK(SURFACE), theme);
    Clay_Color border = Ui_LerpColor((Clay_Color){184, 184, 194, 255}, UI_DARK(BORDER), theme);
    Clay_Color text = Ui_LerpColor((Clay_Color){25, 25, 28, 255}, UI_DARK(TEXT), theme);
    Clay_Color mutedText = Ui_LerpColor((Clay_Color){96, 96, 106, 255}, UI_DARK(MUTED), theme);
    Clay_Color btnHoverBg = Ui_LerpColor((Clay_Color){226, 226, 234, 255}, UI_DARK(SELECTION), theme);

    Clay_BeginLayout();

    CLAY(CLAY_ID("VolPopupRoot"),
         {.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)},
                     .padding = {.left = 14, .right = 14, .top = 12, .bottom = 12},
                     .layoutDirection = CLAY_TOP_TO_BOTTOM,
                     .childGap = 12},
          .backgroundColor = cardBg,
          .border = {.width = {.left = 1, .right = 1, .top = 1, .bottom = 1}, .color = border}}) {
        CLAY(CLAY_ID("VolPopupHeader"),
             {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
            CLAY_TEXT(CLAY_STRING("Volume"),
                      CLAY_TEXT_CONFIG({.fontId = FONT_ID_GOOGLE_SANS, .fontSize = 13, .textColor = text}));

            CLAY(CLAY_ID("VolPopupSpacer"), {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}}}) {
            }

            CLAY_TEXT(pctText,
                      CLAY_TEXT_CONFIG({.fontId = FONT_ID_GOOGLE_SANS, .fontSize = 12, .textColor = mutedText}));
        }

        CLAY(CLAY_ID("VolPopupControls"),
             {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0), .height = CLAY_SIZING_GROW(0)},
                         .childGap = 10,
                         .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
            Clay_ElementId muteBtnId = CLAY_ID("VolPopupMuteBtn");
            bool muteHovered = Clay_PointerOver(muteBtnId);
            if (Ui_UpdateClickState(muteHovered, &volPopup.muteBtnActive, mouse)) {
                muted = !muted;
                Panelbar_SetMuted(muted);
                if (audioChangedCb) {
                    audioChangedCb(pct, muted, audioChangedUserdata);
                }
            }
            volPopup.muteBtnHover = Ui_Damp(volPopup.muteBtnHover, muteHovered ? 1.0f : 0.0f, 18.0f, deltaTime);
            float mh = volPopup.muteBtnHover;
            Clay_Color muteBg = {btnHoverBg.r, btnHoverBg.g, btnHoverBg.b, btnHoverBg.a * mh};

            SDL_Texture* popupIcon = Panelbar_SelectVolumeIcon(&volPopup.icons, pct, muted);
            if (popupIcon) {
                Clay_Color iconTint = (muted || pct <= 0) ? mutedText : text;
                SDL_SetTextureColorMod(popupIcon, (Uint8)iconTint.r, (Uint8)iconTint.g, (Uint8)iconTint.b);
            }

            CLAY(muteBtnId, {.layout = {.sizing = {.width = CLAY_SIZING_FIXED(28), .height = CLAY_SIZING_FIXED(28)},
                                        .childAlignment = {.x = CLAY_ALIGN_X_CENTER, .y = CLAY_ALIGN_Y_CENTER}},
                             .cornerRadius = CLAY_CORNER_RADIUS(6),
                             .backgroundColor = muteBg}) {
                CLAY(CLAY_ID("VolPopupMuteIcon"), {.layout = {.sizing = {.width = CLAY_SIZING_FIXED(PANELBAR_VOL_W),
                                                                         .height = CLAY_SIZING_FIXED(PANELBAR_VOL_H)}},
                                                   .image = {.imageData = popupIcon}}) {
                }
            }

            if (Slider(CLAY_ID("VolPopupSlider"), 200.0f, &volPopup.slider, mouse)) {
                int newPct = (int)SDL_roundf(volPopup.slider.value * 100.0f);
                bool unmute = (muted && newPct > 0);
                Panelbar_SetVolume(newPct);
                if (unmute) {
                    Panelbar_SetMuted(false);
                }
                if (audioChangedCb) {
                    audioChangedCb(newPct, unmute ? false : muted, audioChangedUserdata);
                }
            }
        }
    }

    Clay_RenderCommandArray cmds = Clay_EndLayout(deltaTime);
    SDL_Clay_RenderClayCommands(&volPopup.rendererData, &cmds);
    SDL_RenderPresent(volPopup.rendererData.renderer);

    Clay_SetCurrentContext(prevCtx);
}

static void Panelbar_RenderLangPopup(float theme, float deltaTime) {
    if (!langPopup.visible || !langPopup.window || !langPopup.clayCtx) {
        return;
    }

    Clay_Context* prevCtx = Clay_GetCurrentContext();
    Clay_SetCurrentContext(langPopup.clayCtx);

    float mx = 0.0f, my = 0.0f;
    SDL_MouseButtonFlags buttons = SDL_GetMouseState(&mx, &my);
    bool hasFocus = (SDL_GetMouseFocus() == langPopup.window);
    UiMouseState mouse = {.x = (langPopup.mouseInside && hasFocus) ? mx : -1.0f,
                          .y = (langPopup.mouseInside && hasFocus) ? my : -1.0f,
                          .down = hasFocus && (buttons & SDL_BUTTON_LMASK) != 0,
                          .pressed = langPopup.mousePressed,
                          .released = langPopup.mouseReleased,
                          .deltaTime = deltaTime,
                          .theme = theme};
    langPopup.mousePressed = false;
    langPopup.mouseReleased = false;

    Clay_SetPointerState((Clay_Vector2){mouse.x, mouse.y}, mouse.down || mouse.pressed);

    SystemStatusSnapshot snap = {0};
    SystemStatus_GetSnapshot(&snap);
    int count = snap.layoutCount > 0 ? snap.layoutCount : 2;
    if (count > SYSTEM_MAX_LAYOUTS) {
        count = SYSTEM_MAX_LAYOUTS;
    }
    int active = snap.activeLayoutIndex;
    if (active < 0 || active >= count) {
        active = 0;
    }

    if (count != langPopup.layoutCount) {
        langPopup.layoutCount = count;
        int popupH = Panelbar_GetLangPopupHeight(count);
        SDL_SetWindowSize(langPopup.window, LANG_POPUP_W, popupH);
        Clay_SetLayoutDimensions((Clay_Dimensions){(float)LANG_POPUP_W, (float)popupH});
        langPopup.lastRenderedHeight = popupH;
        Panelbar_PositionPopupAboveRect(langPopup.window, layoutBtnRect, LANG_POPUP_W, popupH);
        langPopupDirty = true;
    }

    if (active != langPopup.activeIndex) {
        float curPos =
            Ui_LerpFloat(langPopup.animFromIndex, langPopup.animToIndex, Ui_Smoothstep(langPopup.animProgress));
        langPopup.activeIndex = active;
        langPopup.animFromIndex = curPos;
        langPopup.animToIndex = (float)active;
        langPopup.animProgress = 0.0f;
        langPopupDirty = true;
    }

    if (SDL_fabsf(theme - prevLangPopupTheme) > 0.001f) {
        prevLangPopupTheme = theme;
        langPopupDirty = true;
    }

    bool hoverAnimating = false;
    for (int i = 0; i < count; i++) {
        if (langPopup.rowHover[i] > 0.001f && langPopup.rowHover[i] < 0.999f) {
            hoverAnimating = true;
            break;
        }
    }
    bool slideAnimating = (langPopup.animProgress < 0.999f);
    bool openAnimating = (langPopup.openProgress < 0.999f);
    if (!langPopupDirty && !hoverAnimating && !slideAnimating && !openAnimating && !mouse.pressed && !mouse.released) {
        Clay_SetCurrentContext(prevCtx);
        return;
    }
    langPopupDirty = false;

    float dt = Ui_ClampDt(deltaTime);
    langPopup.openProgress = Ui_Damp(langPopup.openProgress, 1.0f, 18.0f, dt);
    langPopup.animProgress = Ui_Damp(langPopup.animProgress, 1.0f, 20.0f, dt);

    float openEase = langPopup.openProgress;
    float pillIndex = Ui_LerpFloat(langPopup.animFromIndex, langPopup.animToIndex, langPopup.animProgress);
    float pillY = pillIndex * (float)(LANG_ROW_H + LANG_ROW_GAP);
    float openSlideY = 3.0f * (1.0f - openEase);
    float openAlpha = 0.35f + 0.65f * openEase;
    int popupH = Panelbar_GetLangPopupHeight(count);

    unsigned char ar = 0, ag = 122, ab = 255;
    XdeIpc_GetAccentRgb(panelAccentColor, &ar, &ag, &ab);
    Clay_Color cardBg = Ui_LerpColor((Clay_Color){217, 217, 217, 255}, UI_DARK(SURFACE), theme);
    Clay_Color activePillBg = Ui_LerpColor((Clay_Color){ar, ag, ab, 255}, UI_DARK(ACCENT), theme);
    Clay_Color hoverPillBg = Ui_LerpColor((Clay_Color){209, 209, 209, 255}, UI_DARK(SELECTION), theme);
    Clay_Color textActive = Ui_LerpColor((Clay_Color){25, 25, 28, 255}, UI_DARK(TEXT), theme);
    Clay_Color textInactive = Ui_LerpColor((Clay_Color){58, 58, 66, 255}, UI_DARK(MUTED), theme);

    int clickedIdx = -1;

    Clay_BeginLayout();

    CLAY(CLAY_ID("LangPopupRoot"), {.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)},
                                               .padding = {.left = LANG_POPUP_PAD,
                                                           .right = LANG_POPUP_PAD,
                                                           .top = LANG_POPUP_PAD,
                                                           .bottom = LANG_POPUP_PAD},
                                               .layoutDirection = CLAY_TOP_TO_BOTTOM,
                                               .childGap = LANG_ROW_GAP},
                                    .cornerRadius = CLAY_CORNER_RADIUS(5),
                                    .backgroundColor = cardBg}) {
        CLAY(
            CLAY_ID("LangActivePill"),
            {.layout = {.sizing = {.width = CLAY_SIZING_FIXED((float)LANG_ROW_W),
                                   .height = CLAY_SIZING_FIXED((float)LANG_ROW_H)}},
             .floating = {.attachTo = CLAY_ATTACH_TO_PARENT,
                          .attachPoints = {.element = CLAY_ATTACH_POINT_LEFT_TOP, .parent = CLAY_ATTACH_POINT_LEFT_TOP},
                          .offset = {(float)LANG_POPUP_PAD, (float)LANG_POPUP_PAD + pillY + openSlideY},
                          .zIndex = 1,
                          .pointerCaptureMode = CLAY_POINTER_CAPTURE_MODE_PASSTHROUGH},
             .cornerRadius = CLAY_CORNER_RADIUS(5),
             .backgroundColor = {activePillBg.r, activePillBg.g, activePillBg.b, activePillBg.a * openAlpha}}) {
        }

        CLAY(CLAY_ID("LangRowsLayer"), {.layout = {.sizing = {.width = CLAY_SIZING_FIXED((float)LANG_POPUP_W),
                                                              .height = CLAY_SIZING_FIXED((float)popupH)},
                                                   .padding = {.left = LANG_POPUP_PAD,
                                                               .right = LANG_POPUP_PAD,
                                                               .top = LANG_POPUP_PAD,
                                                               .bottom = LANG_POPUP_PAD},
                                                   .layoutDirection = CLAY_TOP_TO_BOTTOM,
                                                   .childGap = LANG_ROW_GAP},
                                        .floating = {.attachTo = CLAY_ATTACH_TO_PARENT,
                                                     .attachPoints = {.element = CLAY_ATTACH_POINT_LEFT_TOP,
                                                                      .parent = CLAY_ATTACH_POINT_LEFT_TOP},
                                                     .offset = {0.0f, openSlideY},
                                                     .zIndex = 2}}) {
            for (int i = 0; i < count; i++) {
                Clay_ElementId rowId = CLAY_IDI("LangRow", i);
                bool hovered = Clay_PointerOver(rowId);
                if (Ui_UpdateClickState(hovered, &langPopup.rowPressed[i], mouse)) {
                    clickedIdx = i;
                }

                langPopup.rowHover[i] = Ui_Damp(langPopup.rowHover[i], hovered ? 1.0f : 0.0f, 18.0f, dt);
                float h = langPopup.rowHover[i];
                float dist = SDL_fabsf(pillIndex - (float)i);
                float activeWeight = dist < 1.0f ? (1.0f - dist) : 0.0f;

                Clay_Color rowBg = {hoverPillBg.r, hoverPillBg.g, hoverPillBg.b,
                                    255.0f * h * (1.0f - activeWeight) * openAlpha};
                Clay_Color hoverTxt = Ui_LerpColor(textInactive, textActive, h * 0.65f);
                Clay_Color selectedText = Ui_LerpColor((Clay_Color){255, 255, 255, 255}, UI_DARK(ON_ACCENT), theme);
                Clay_Color rowText = Ui_LerpColor(hoverTxt, selectedText, activeWeight);
                rowText.a *= openAlpha;

                const char* rowName =
                    snap.layouts[i].name[0] ? snap.layouts[i].name : (i == 0 ? "English (US)" : "Русский");
                const char* rowCode = snap.layouts[i].code[0] ? snap.layouts[i].code : (i == 0 ? "EN" : "RU");

                CLAY(rowId, {.layout = {.sizing = {.width = CLAY_SIZING_FIXED((float)LANG_ROW_W),
                                                   .height = CLAY_SIZING_FIXED((float)LANG_ROW_H)},
                                        .padding = {.left = 7, .right = 8},
                                        .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}},
                             .cornerRadius = CLAY_CORNER_RADIUS(5),
                             .backgroundColor = rowBg}) {
                    CLAY_TEXT(Panelbar_DynString(rowName), CLAY_TEXT_CONFIG({.fontId = FONT_ID_GOOGLE_SANS,
                                                                             .fontSize = 13,
                                                                             .textColor = rowText,
                                                                             .wrapMode = CLAY_TEXT_WRAP_NONE}));

                    CLAY(CLAY_IDI("LangRowSpacer", i), {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}}}) {
                    }

                    CLAY_TEXT(Panelbar_DynString(rowCode), CLAY_TEXT_CONFIG({.fontId = FONT_ID_GOOGLE_SANS,
                                                                             .fontSize = 13,
                                                                             .textColor = rowText,
                                                                             .wrapMode = CLAY_TEXT_WRAP_NONE}));
                }
            }
        }
    }

    Clay_RenderCommandArray cmds = Clay_EndLayout(deltaTime);
    SDL_SetRenderDrawColor(langPopup.rendererData.renderer, (Uint8)cardBg.r, (Uint8)cardBg.g, (Uint8)cardBg.b,
                           (Uint8)cardBg.a);
    SDL_RenderClear(langPopup.rendererData.renderer);
    SDL_Clay_RenderClayCommands(&langPopup.rendererData, &cmds);
    SDL_RenderPresent(langPopup.rendererData.renderer);

    Clay_SetCurrentContext(prevCtx);

    if (clickedIdx >= 0) {
        Panelbar_SelectLanguage(clickedIdx);
        langPopup.autoClosePending = true;
        langPopup.autoCloseAtMs = SDL_GetTicks() + (langPopup.animProgress < 0.999f ? 190 : 80);
    }
}

static void Panelbar_DrawIcon(SDL_Texture* tex, float x, float y, float w, float h, Clay_Color tint) {
    if (!tex) {
        return;
    }
    SDL_SetTextureColorMod(tex, (Uint8)tint.r, (Uint8)tint.g, (Uint8)tint.b);
    SDL_SetTextureAlphaMod(tex, (Uint8)tint.a);
    SDL_FRect dst = {SDL_roundf(x), SDL_roundf(y), SDL_roundf(w), SDL_roundf(h)};
    SDL_RenderTexture(panelRenderer, tex, NULL, &dst);
}

static void Panelbar_ComputeGeometry(bool fullWidth, int position, int height, int* outX, int* outY, int* outW,
                                     int* outH) {
    SDL_Rect bounds = {0, 0, 800, 600};
    SDL_DisplayID primaryDisplay = SDL_GetPrimaryDisplay();
    if (primaryDisplay != 0) {
        SDL_GetDisplayBounds(primaryDisplay, &bounds);
    }

    int h = height;
    if (h < 32)
        h = 32;
    if (h > 56)
        h = 56;

    int sideMargin = fullWidth ? 0 : XdePanelbar_SideMargin(bounds.w);
    int panelWidth = bounds.w - sideMargin * 2;
    if (panelWidth < 1) {
        panelWidth = bounds.w;
        sideMargin = 0;
    }

    *outX = bounds.x + sideMargin;
    *outY = (position == 1) ? bounds.y : (bounds.y + bounds.h - h);
    *outW = panelWidth;
    *outH = h;
}

void Panelbar_Init(void) {
    Panelbar_ComputeGeometry(panelFullWidth, panelPosition, panelHeight, &panelWinX, &panelWinY, &panelWinW,
                             &panelWinH);

    SDL_WindowFlags flags = SDL_WINDOW_BORDERLESS | SDL_WINDOW_ALWAYS_ON_TOP | SDL_WINDOW_UTILITY | SDL_WINDOW_HIDDEN;
    if (!SDL_CreateWindowAndRenderer("Panelbar", panelWinW, panelWinH, flags, &panelWindow, &panelRenderer)) {
        SDL_LogError(SDL_LOG_CATEGORY_ERROR, "Failed to create panelbar window: %s", SDL_GetError());
        return;
    }
    PanelLayer_SetupWindow(panelWindow);
    panelWindowShown = false;

    SDL_SetWindowPosition(panelWindow, panelWinX, panelWinY);

    panelTextEngine = TTF_CreateRendererTextEngine(panelRenderer);
    if (panelTextEngine) {
        Panelbar_InitTextSlot(&timeSlot, 13.0f);
        Panelbar_InitTextSlot(&dateSlot, 11.0f);
        Panelbar_InitTextSlot(&layoutSlot, 13.0f);
        Panelbar_InitTextSlot(&layoutPrevSlot, 13.0f);
    }

    const struct {
        SDL_Texture** slot;
        const char* path;
        int w;
        int h;
    } netSpecs[] = {
        {&trayIcons.ethOff, "assets/svg/panelbar/ethernet/ethernet-off.svg", PANELBAR_ETH_W, PANELBAR_ETH_H},
        {&trayIcons.ethOn, "assets/svg/panelbar/ethernet/ethernet-on.svg", PANELBAR_ETH_W, PANELBAR_ETH_H},
        {&trayIcons.wifiOff, "assets/svg/panelbar/wifi/wifi-off.svg", PANELBAR_WIFI_W, PANELBAR_WIFI_H},
        {&trayIcons.wifiLevels[0], "assets/svg/panelbar/wifi/wifi-0.svg", PANELBAR_WIFI_W, PANELBAR_WIFI_H},
        {&trayIcons.wifiLevels[1], "assets/svg/panelbar/wifi/wifi-1.svg", PANELBAR_WIFI_W, PANELBAR_WIFI_H},
        {&trayIcons.wifiLevels[2], "assets/svg/panelbar/wifi/wifi-2.svg", PANELBAR_WIFI_W, PANELBAR_WIFI_H},
        {&trayIcons.wifiLevels[3], "assets/svg/panelbar/wifi/wifi-3.svg", PANELBAR_WIFI_W, PANELBAR_WIFI_H}};
    for (size_t i = 0; i < SDL_arraysize(netSpecs); i++) {
        *netSpecs[i].slot = Ui_LoadWhiteSvgTexture(panelRenderer, netSpecs[i].path, netSpecs[i].w, netSpecs[i].h);
    }
    Panelbar_LoadVolumeIcons(panelRenderer, &trayIcons.vol);

    panelVisible = true;
    SystemStatus_Init();
    Panelbar_InitGlobalInput();
    Panelbar_InitVolumePopup();
    Panelbar_InitLangPopup();
    NetPopup_Init(panelWindow);
    Taskbar_Init(panelWindow, panelRenderer, panelTextEngine);
    PanelWidgets_Init(panelWindow, panelRenderer, panelTextEngine);
    Taskbar_AddIgnoredWindow(volPopup.window);
    Taskbar_AddIgnoredWindow(langPopup.window);
    Taskbar_AddIgnoredWindow(DateCenter_Init(panelWindow));
    Taskbar_AddIgnoredWindow(NetPopup_GetWindow());
}

void Panelbar_HandleEvent(const SDL_Event* event) {
    if (!event) {
        return;
    }
    if (panelWindow && DateCenter_Click(event, panelWindow)) return;
    Taskbar_HandleEvent(event);
    NetPopup_HandleEvent(event);
    PanelWidgets_HandleEvent(event);

    SDL_WindowID panelId = panelWindow ? SDL_GetWindowID(panelWindow) : 0;
    SDL_WindowID popupId = volPopup.window ? SDL_GetWindowID(volPopup.window) : 0;
    SDL_WindowID langPopupId = langPopup.window ? SDL_GetWindowID(langPopup.window) : 0;

    if (panelId != 0) {
        if (event->type == SDL_EVENT_WINDOW_EXPOSED && event->window.windowID == panelId) {
            panelDirty = true;
        } else if (event->type == SDL_EVENT_WINDOW_MOUSE_ENTER && event->window.windowID == panelId) {
            panelMouseInside = true;
            panelDirty = true;
        } else if (event->type == SDL_EVENT_MOUSE_MOTION && event->motion.windowID == panelId) {
            panelMouseInside = true;
            panelMouseX = event->motion.x;
            panelMouseY = event->motion.y;
            panelDirty = true;
        } else if (event->type == SDL_EVENT_WINDOW_MOUSE_LEAVE && event->window.windowID == panelId) {
            panelMouseInside = false;
            volBtnActive = false;
            netBtnActive = false;
            layoutBtnActive = false;
            panelDirty = true;
        } else if (event->type == SDL_EVENT_MOUSE_BUTTON_DOWN && event->button.windowID == panelId) {
            panelMouseX = event->button.x;
            panelMouseY = event->button.y;
            if (volPopup.visible && !Panelbar_PointInFRect(panelMouseX, panelMouseY, volBtnRect)) {
                volPopup.lastFocusHideMs = SDL_GetTicks();
                Panelbar_SetVolumePopupVisible(false);
            }
            if (langPopup.visible && !Panelbar_PointInFRect(panelMouseX, panelMouseY, layoutBtnRect)) {
                langPopup.lastFocusHideMs = SDL_GetTicks();
                Panelbar_SetLangPopupVisible(false);
            }
            if (NetPopup_IsVisible() && !Panelbar_PointInFRect(panelMouseX, panelMouseY, netBtnRect)) {
                NetPopup_SetVisible(false, netBtnRect);
            }
            if (event->button.button == SDL_BUTTON_LEFT) {
                if (Panelbar_PointInFRect(panelMouseX, panelMouseY, volBtnRect)) {
                    volBtnActive = true;
                }
                if (Panelbar_PointInFRect(panelMouseX, panelMouseY, netBtnRect)) {
                    netBtnActive = true;
                }
                if (Panelbar_PointInFRect(panelMouseX, panelMouseY, layoutBtnRect)) {
                    layoutBtnActive = true;
                }
            }
            panelDirty = true;
        } else if (event->type == SDL_EVENT_MOUSE_BUTTON_UP && event->button.windowID == panelId &&
                   event->button.button == SDL_BUTTON_LEFT) {
            panelMouseX = event->button.x;
            panelMouseY = event->button.y;
            Uint64 nowMs = SDL_GetTicks();
            if (volBtnActive && Panelbar_PointInFRect(panelMouseX, panelMouseY, volBtnRect)) {
                if (volPopup.visible) {
                    Panelbar_SetVolumePopupVisible(false);
                } else if (nowMs - volPopup.lastFocusHideMs > 250) {
                    Panelbar_SetVolumePopupVisible(true);
                }
            }
            if (netBtnActive && Panelbar_PointInFRect(panelMouseX, panelMouseY, netBtnRect)) {
                if (NetPopup_IsVisible()) {
                    NetPopup_SetVisible(false, netBtnRect);
                } else if (!NetPopup_WasRecentlyHidden(nowMs)) {
                    Taskbar_CloseMenu();
                    Panelbar_SetVolumePopupVisible(false);
                    Panelbar_SetLangPopupVisible(false);
                    NetPopup_SetVisible(true, netBtnRect);
                    Panelbar_SyncGlobalInput();
                }
            }
            if (layoutBtnActive && Panelbar_PointInFRect(panelMouseX, panelMouseY, layoutBtnRect)) {
                if (langPopup.visible) {
                    Panelbar_SetLangPopupVisible(false);
                } else if (nowMs - langPopup.lastFocusHideMs > 250) {
                    Panelbar_SetLangPopupVisible(true);
                }
            }
            volBtnActive = false;
            netBtnActive = false;
            layoutBtnActive = false;
            panelDirty = true;
        }
    }

    if (popupId != 0) {
        if (event->type == SDL_EVENT_WINDOW_EXPOSED && event->window.windowID == popupId) {
            volPopupDirty = true;
        } else if (event->type == SDL_EVENT_WINDOW_CLOSE_REQUESTED && event->window.windowID == popupId) {
            Panelbar_SetVolumePopupVisible(false);
        } else if (event->type == SDL_EVENT_WINDOW_FOCUS_LOST && event->window.windowID == popupId) {
            if (volPopup.visible) {
                volPopup.lastFocusHideMs = SDL_GetTicks();
                Panelbar_SetVolumePopupVisible(false);
            }
        } else if (event->type == SDL_EVENT_KEY_DOWN && event->key.windowID == popupId &&
                   event->key.key == SDLK_ESCAPE) {
            Panelbar_SetVolumePopupVisible(false);
        } else if (event->type == SDL_EVENT_WINDOW_MOUSE_ENTER && event->window.windowID == popupId) {
            volPopup.mouseInside = true;
            volPopupDirty = true;
        } else if (event->type == SDL_EVENT_MOUSE_MOTION && event->motion.windowID == popupId) {
            volPopup.mouseInside = true;
            volPopupDirty = true;
        } else if (event->type == SDL_EVENT_WINDOW_MOUSE_LEAVE && event->window.windowID == popupId) {
            volPopup.mouseInside = false;
            volPopupDirty = true;
        } else if (event->type == SDL_EVENT_MOUSE_BUTTON_DOWN && event->button.windowID == popupId &&
                   event->button.button == SDL_BUTTON_LEFT) {
            volPopup.mousePressed = true;
            volPopupDirty = true;
        } else if (event->type == SDL_EVENT_MOUSE_BUTTON_UP && event->button.windowID == popupId &&
                   event->button.button == SDL_BUTTON_LEFT) {
            volPopup.mouseReleased = true;
            volPopupDirty = true;
        }
    }

    if (langPopupId != 0) {
        if (event->type == SDL_EVENT_WINDOW_EXPOSED && event->window.windowID == langPopupId) {
            langPopupDirty = true;
        } else if (event->type == SDL_EVENT_WINDOW_CLOSE_REQUESTED && event->window.windowID == langPopupId) {
            Panelbar_SetLangPopupVisible(false);
        } else if (event->type == SDL_EVENT_WINDOW_FOCUS_LOST && event->window.windowID == langPopupId) {
            if (langPopup.visible) {
                langPopup.lastFocusHideMs = SDL_GetTicks();
                Panelbar_SetLangPopupVisible(false);
            }
        } else if (event->type == SDL_EVENT_KEY_DOWN && event->key.windowID == langPopupId) {
            if (event->key.key == SDLK_ESCAPE || event->key.key == SDLK_RETURN || event->key.key == SDLK_KP_ENTER) {
                Panelbar_SetLangPopupVisible(false);
            } else if ((event->key.key == SDLK_UP || event->key.key == SDLK_DOWN) && langPopup.layoutCount > 0) {
                int dir = (event->key.key == SDLK_DOWN) ? 1 : -1;
                int nextIdx = (langPopup.activeIndex + dir + langPopup.layoutCount) % langPopup.layoutCount;
                Panelbar_SelectLanguage(nextIdx);
            }
        } else if (event->type == SDL_EVENT_WINDOW_MOUSE_ENTER && event->window.windowID == langPopupId) {
            langPopup.mouseInside = true;
            langPopupDirty = true;
        } else if (event->type == SDL_EVENT_MOUSE_MOTION && event->motion.windowID == langPopupId) {
            langPopup.mouseInside = true;
            langPopupDirty = true;
        } else if (event->type == SDL_EVENT_WINDOW_MOUSE_LEAVE && event->window.windowID == langPopupId) {
            langPopup.mouseInside = false;
            langPopupDirty = true;
        } else if (event->type == SDL_EVENT_MOUSE_BUTTON_DOWN && event->button.windowID == langPopupId &&
                   event->button.button == SDL_BUTTON_LEFT) {
            langPopup.mousePressed = true;
            langPopupDirty = true;
        } else if (event->type == SDL_EVENT_MOUSE_BUTTON_UP && event->button.windowID == langPopupId &&
                   event->button.button == SDL_BUTTON_LEFT) {
            langPopup.mouseReleased = true;
            langPopupDirty = true;
        }
    }
}

static bool Panelbar_IsPanelLayoutAnimating(void) {
    float targetMargin = panelFullWidth ? 0.0f : 1.0f;
    float targetHeight = (float)panelHeight;
    float targetHide = panelVisible ? 0.0f : 1.0f;
    float targetDate = panelShowDate ? 1.0f : 0.0f;
    return SDL_fabsf(animMargin - targetMargin) > 0.001f || SDL_fabsf(animHeight - targetHeight) > 0.1f ||
           SDL_fabsf(animHide - targetHide) > 0.001f || SDL_fabsf(animShowDate - targetDate) > 0.001f;
}

static void Panelbar_UpdateWindowGeometry(float deltaTime) {
    if (!panelWindow)
        return;

    float targetMargin = panelFullWidth ? 0.0f : 1.0f;
    float targetHeight = (float)panelHeight;
    float targetHide = panelVisible ? 0.0f : 1.0f;
    float targetDate = panelShowDate ? 1.0f : 0.0f;

    if (!animInitialized) {
        animMargin = targetMargin;
        animHeight = targetHeight;
        animHide = targetHide;
        animShowDate = targetDate;
        animInitialized = true;
    } else {
        float dt = Ui_ClampDt(deltaTime);
        animMargin = Ui_Damp(animMargin, targetMargin, 14.0f, dt);
        animHeight = Ui_DampValue(animHeight, targetHeight, 14.0f, dt, 0.1f);
        animHide = Ui_Damp(animHide, targetHide, 15.0f, dt);
        if (SDL_fabsf(animShowDate - targetDate) > 0.001f) {
            animShowDate = Ui_Damp(animShowDate, targetDate, 16.0f, dt);
            panelDirty = true;
        }
    }

    bool shouldShowWin = panelVisible || (animHide < 0.999f);
    if (!shouldShowWin) {
        if (panelWindowShown) {
            SDL_HideWindow(panelWindow);
            panelWindowShown = false;
        }
        return;
    }

    if (!panelWindowShown) {
        SDL_ShowWindow(panelWindow);
        panelWindowShown = true;
        panelDirty = true;
    }

    SDL_Rect bounds = {0, 0, 800, 600};
    SDL_DisplayID primaryDisplay = SDL_GetPrimaryDisplay();
    if (primaryDisplay != 0) {
        SDL_GetDisplayBounds(primaryDisplay, &bounds);
    }

    float mT = animMargin;
    float hideT = animHide;

    int maxSideMargin = XdePanelbar_SideMargin(bounds.w);
    int sideMargin = (int)SDL_roundf((float)maxSideMargin * mT);
    int nextW = bounds.w - sideMargin * 2;
    if (nextW < 1) {
        nextW = bounds.w;
        sideMargin = 0;
    }
    int nextH = (int)SDL_roundf(animHeight);
    if (nextH < 32)
        nextH = 32;
    if (nextH > 56)
        nextH = 56;

    int nextX = bounds.x + sideMargin;
    int hideOffset = (int)SDL_roundf((float)nextH * hideT);
    int nextY = (panelPosition == 1) ? (bounds.y - hideOffset) : (bounds.y + bounds.h - nextH + hideOffset);

    if (nextW != panelWinW || nextH != panelWinH || nextX != panelWinX || nextY != panelWinY) {
        bool sizeChanged = (nextW != panelWinW || nextH != panelWinH);
        panelWinX = nextX;
        panelWinY = nextY;
        panelWinW = nextW;
        panelWinH = nextH;

        SDL_PropertiesID props = SDL_GetWindowProperties(panelWindow);
        Display* dpy = (Display*)SDL_GetPointerProperty(props, SDL_PROP_WINDOW_X11_DISPLAY_POINTER, NULL);
        Window xwin = (Window)SDL_GetNumberProperty(props, SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0);
        if (dpy && xwin) {
            XMoveResizeWindow(dpy, xwin, nextX, nextY, (unsigned int)nextW, (unsigned int)nextH);
            XFlush(dpy);
        } else {
            SDL_SetWindowSize(panelWindow, nextW, nextH);
            SDL_SetWindowPosition(panelWindow, nextX, nextY);
        }
        if (sizeChanged && !Panelbar_IsPanelLayoutAnimating()) {
            SDL_SyncWindow(panelWindow);
        }
        panelDirty = true;
    }
}

bool Panelbar_IsAnimating(void) {
    bool volAnim = (volBtnHover > 0.001f && volBtnHover < 0.999f);
    bool netAnim = (netBtnHover > 0.001f && netBtnHover < 0.999f);
    bool layoutHoverAnim = (layoutBtnHover > 0.001f && layoutBtnHover < 0.999f);
    bool layoutCodeAnim = (layoutSwitchAnim < 0.999f);
    bool layoutWidthAnim = (SDL_fabsf(layoutBtnWidthAnim - layoutBtnTargetWidth) > 0.25f);
    bool popAnim = volPopup.visible &&
                   (volPopup.slider.dragging ||
                    (volPopup.muteBtnHover > 0.001f && volPopup.muteBtnHover < 0.999f) ||
                    (volPopup.slider.hoverProgress > 0.001f && volPopup.slider.hoverProgress < 0.999f) ||
                    (volPopup.slider.dragProgress > 0.001f && volPopup.slider.dragProgress < 0.999f));
    bool langAnim = false;
    if (langPopup.visible) {
        langAnim = langPopup.autoClosePending || (langPopup.animProgress < 0.999f) || (langPopup.openProgress < 0.999f);
        for (int i = 0; i < langPopup.layoutCount && !langAnim; i++) {
            if (langPopup.rowHover[i] > 0.001f && langPopup.rowHover[i] < 0.999f) {
                langAnim = true;
            }
        }
    }
    return panelDirty || volPopupDirty || langPopupDirty || volAnim || netAnim || layoutHoverAnim || layoutCodeAnim ||
           layoutWidthAnim || popAnim || langAnim || Panelbar_IsPanelLayoutAnimating() || NetPopup_IsAnimating() ||
           Taskbar_IsAnimating() || PanelWidgets_IsAnimating();
}

bool Panelbar_HasVisiblePopup(void) {
    return DateCenter_Visible() || volPopup.visible || langPopup.visible || NetPopup_IsVisible() || Taskbar_HasVisibleMenu() ||
           PanelWidgets_HasVisiblePopup();
}

void Panelbar_Render(float theme, float deltaTime) {
    Panelbar_UpdateWindowGeometry(deltaTime);
    Panelbar_PollOutsideClicks();
    for (int i = 0; i < 32 && g_main_context_iteration(NULL, FALSE); ++i) {}
    DateCenter_Render(theme, deltaTime);
    if (langPopup.visible && langPopup.autoClosePending && SDL_GetTicks() >= langPopup.autoCloseAtMs) {
        langPopup.autoClosePending = false;
        Panelbar_SetLangPopupVisible(false);
    }
    SystemStatus_Poll();

    if (!panelRenderer || !panelWindowShown) {
        NetPopup_Render(theme, deltaTime, netBtnRect);
        return;
    }

    SystemStatusSnapshot status = {0};
    SystemStatus_GetSnapshot(&status);

    if (activeLayoutCode[0] == '\0') {
        SDL_strlcpy(activeLayoutCode, status.layoutCode, sizeof(activeLayoutCode));
    } else if (SDL_strcmp(activeLayoutCode, status.layoutCode) != 0) {
        SDL_strlcpy(prevLayoutCode, activeLayoutCode, sizeof(prevLayoutCode));
        SDL_strlcpy(activeLayoutCode, status.layoutCode, sizeof(activeLayoutCode));
        layoutSwitchAnim = 0.0f;
        panelDirty = true;
    }

    time_t nowCheck = time(NULL);
    struct tm* localCheck = localtime(&nowCheck);
    int curMin = localCheck ? (localCheck->tm_hour * 60 + localCheck->tm_min) : -1;
    if (curMin != prevClockMinute) {
        prevClockMinute = curMin;
        panelDirty = true;
    }
    if (!prevPanelStatusValid || prevPanelStatus.ethUp != status.ethUp || prevPanelStatus.wifiUp != status.wifiUp ||
        prevPanelStatus.hasWifiAdapter != status.hasWifiAdapter || prevPanelStatus.wifiLevel != status.wifiLevel ||
        prevPanelStatus.volumePercent != status.volumePercent || prevPanelStatus.volumeMuted != status.volumeMuted ||
        SDL_strcmp(prevPanelStatus.layoutCode, status.layoutCode) != 0) {
        prevPanelStatus = status;
        prevPanelStatusValid = true;
        panelDirty = true;
    }
    if (SDL_fabsf(theme - prevPanelTheme) > 0.001f) {
        prevPanelTheme = theme;
        panelDirty = true;
    }
    bool volHoveredCheck =
        (panelMouseInside && Panelbar_PointInFRect(panelMouseX, panelMouseY, volBtnRect)) || volPopup.visible;
    float volHoverTarget = volHoveredCheck ? 1.0f : 0.0f;
    if (SDL_fabsf(volBtnHover - volHoverTarget) > 0.0005f) {
        panelDirty = true;
    }
    bool netHoveredCheck =
        (panelMouseInside && Panelbar_PointInFRect(panelMouseX, panelMouseY, netBtnRect)) || NetPopup_IsVisible();
    float netHoverTarget = netHoveredCheck ? 1.0f : 0.0f;
    if (SDL_fabsf(netBtnHover - netHoverTarget) > 0.0005f) {
        panelDirty = true;
    }
    bool layoutHoveredCheck =
        (panelMouseInside && Panelbar_PointInFRect(panelMouseX, panelMouseY, layoutBtnRect)) || langPopup.visible;
    float layoutHoverTarget = layoutHoveredCheck ? 1.0f : 0.0f;
    if (SDL_fabsf(layoutBtnHover - layoutHoverTarget) > 0.0005f) {
        panelDirty = true;
    }
    if (layoutSwitchAnim < 0.999f || SDL_fabsf(layoutBtnWidthAnim - layoutBtnTargetWidth) > 0.25f) {
        panelDirty = true;
    }
    if (Taskbar_Update(panelMouseInside, panelMouseX, panelMouseY)) {
        panelDirty = true;
    }
    if (PanelWidgets_IsBarDirty()) {
        panelDirty = true;
    }

    if (!panelDirty) {
        Panelbar_RenderVolumePopup(theme, deltaTime);
        Panelbar_RenderLangPopup(theme, deltaTime);
        NetPopup_Render(theme, deltaTime, netBtnRect);
        Taskbar_RenderMenu(theme, deltaTime);
        PanelWidgets_RenderPopup(theme, deltaTime);
        return;
    }
    panelDirty = false;

    Clay_Color bg = panelHighContrast
                        ? Ui_LerpColor((Clay_Color){255, 255, 255, 255}, UI_DARK(BACKGROUND), theme)
                        : Ui_LerpColor((Clay_Color){246, 246, 249, 255}, UI_DARK(SURFACE), theme);
    Clay_Color border = panelHighContrast
                            ? Ui_LerpColor((Clay_Color){30, 30, 36, 255}, UI_DARK(MUTED), theme)
                            : Ui_LerpColor((Clay_Color){184, 184, 194, 255}, UI_DARK(BORDER), theme);
    Clay_Color sepColor = Ui_LerpColor((Clay_Color){208, 208, 218, 255}, UI_DARK(BORDER), theme);
    Clay_Color timeColor = Ui_LerpColor((Clay_Color){25, 25, 28, 255}, UI_DARK(TEXT), theme);
    Clay_Color dateColor = Ui_LerpColor((Clay_Color){96, 96, 106, 255}, UI_DARK(MUTED), theme);
    Clay_Color iconMuted = Ui_LerpColor((Clay_Color){128, 128, 138, 255}, UI_DARK(MUTED), theme);
    Clay_Color volHoverBg = Ui_LerpColor((Clay_Color){226, 226, 234, 255}, UI_DARK(SELECTION), theme);

    SDL_SetRenderDrawColor(panelRenderer, (Uint8)bg.r, (Uint8)bg.g, (Uint8)bg.b, (Uint8)bg.a);
    SDL_RenderClear(panelRenderer);

    int w = 0, h = 0;
    SDL_GetWindowSize(panelWindow, &w, &h);
    SDL_SetRenderDrawColor(panelRenderer, (Uint8)border.r, (Uint8)border.g, (Uint8)border.b, (Uint8)border.a);
    float horizEdgeY = (panelPosition == 1) ? ((float)h - 1.0f) : 0.0f;
    SDL_FRect horizEdge = {0.0f, horizEdgeY, (float)w, 1.0f};
    SDL_RenderFillRect(panelRenderer, &horizEdge);

    float sideEdgeAlpha = Ui_Smoothstep(animMargin);
    if (sideEdgeAlpha > 0.01f) {
        SDL_SetRenderDrawBlendMode(panelRenderer, SDL_BLENDMODE_BLEND);
        SDL_SetRenderDrawColor(panelRenderer, (Uint8)border.r, (Uint8)border.g, (Uint8)border.b,
                               (Uint8)SDL_roundf(border.a * sideEdgeAlpha));
        SDL_FRect sideEdges[2] = {{0.0f, 0.0f, 1.0f, (float)h}, {(float)w - 1.0f, 0.0f, 1.0f, (float)h}};
        SDL_RenderFillRects(panelRenderer, sideEdges, 2);
    }

    const float rightPad = 14.0f;
    float rightCursor = (float)w - rightPad;

    if (timeSlot.text && dateSlot.text) {
        char timeBuf[16] = "--:--";
        char dateBuf[16] = "--.--.----";
        time_t now = time(NULL);
        struct tm* localNow = localtime(&now);
        if (localNow) {
            if (panelClock24h) {
                snprintf(timeBuf, sizeof(timeBuf), "%02d:%02d", localNow->tm_hour, localNow->tm_min);
            } else {
                int h12 = localNow->tm_hour % 12;
                if (h12 == 0) {
                    h12 = 12;
                }
                snprintf(timeBuf, sizeof(timeBuf), "%d:%02d %s", h12, localNow->tm_min,
                         localNow->tm_hour >= 12 ? "PM" : "AM");
            }
            snprintf(dateBuf, sizeof(dateBuf), "%02d.%02d.%04d", localNow->tm_mday, localNow->tm_mon + 1,
                     localNow->tm_year + 1900);
        }

        Panelbar_UpdateTextSlot(&timeSlot, timeBuf);
        Panelbar_UpdateTextSlot(&dateSlot, dateBuf);
        TTF_SetTextColor(timeSlot.text, (Uint8)timeColor.r, (Uint8)timeColor.g, (Uint8)timeColor.b, (Uint8)timeColor.a);

        int timeW = 0, timeH = 0;
        int dateW = 0, dateH = 0;
        TTF_GetTextSize(timeSlot.text, &timeW, &timeH);
        TTF_GetTextSize(dateSlot.text, &dateW, &dateH);

        float dateT = Ui_Smoothstep(animShowDate);
        const float lineOverlap = 1.0f;
        float blockW = Ui_LerpFloat((float)timeW, (float)(timeW > dateW ? timeW : dateW), dateT);
        float blockLeft = rightCursor - blockW;
        SDL_FRect clockRect = {blockLeft - 6, 0, blockW + 12, h};
        DateCenter_SetRect(clockRect, theme);
        if (panelMouseInside && Panelbar_PointInFRect(panelMouseX, panelMouseY, clockRect)) {
            SDL_FRect highlight = {clockRect.x, 3, clockRect.w, h - 6};
            Clay_SDL3RendererData panelData = {.renderer = panelRenderer};
            SDL_Clay_RenderFillRoundedRect(&panelData, highlight, CLAY_CORNER_RADIUS(10),
                Ui_LerpColor((Clay_Color){0,0,0,22}, UI_DARK_ALPHA(TEXT, 30), theme));
        }
        float centeredY = ((float)h - (float)timeH) * 0.5f;
        float stackedTotalH = (float)(timeH + dateH) - lineOverlap;
        float stackedY = ((float)h - stackedTotalH) * 0.5f;
        float startY = SDL_roundf(Ui_LerpFloat(centeredY, stackedY, dateT));

        TTF_DrawRendererText(timeSlot.text, SDL_roundf(blockLeft + (blockW - (float)timeW) * 0.5f), startY);
        if (dateT > 0.01f) {
            TTF_SetTextColor(dateSlot.text, (Uint8)dateColor.r, (Uint8)dateColor.g, (Uint8)dateColor.b,
                             (Uint8)SDL_roundf(dateColor.a * dateT));
            TTF_DrawRendererText(dateSlot.text, SDL_roundf(blockLeft + (blockW - (float)dateW) * 0.5f),
                                 startY + (float)timeH - lineOverlap);
        }

        rightCursor = blockLeft - 12.0f;
        SDL_SetRenderDrawColor(panelRenderer, (Uint8)sepColor.r, (Uint8)sepColor.g, (Uint8)sepColor.b,
                               (Uint8)sepColor.a);
        SDL_FRect sep = {SDL_roundf(rightCursor), SDL_roundf(((float)h - 18.0f) * 0.5f), 1.0f, 18.0f};
        SDL_RenderFillRect(panelRenderer, &sep);
        rightCursor -= 10.0f;
    }

    int volPct = status.volumePercent;
    bool volMuted = status.volumeMuted;
    SDL_Texture* volTex = Panelbar_SelectVolumeIcon(&trayIcons.vol, volPct, volMuted);
    Clay_Color volTint = (volMuted || volPct <= 0) ? iconMuted : timeColor;

    rightCursor -= (float)PANELBAR_VOL_BTN_SIZE;
    volBtnRect = (SDL_FRect){SDL_roundf(rightCursor), SDL_floorf(((float)h - (float)PANELBAR_VOL_BTN_SIZE) * 0.5f),
                             (float)PANELBAR_VOL_BTN_SIZE, (float)PANELBAR_VOL_BTN_SIZE};

    bool volHovered =
        (panelMouseInside && Panelbar_PointInFRect(panelMouseX, panelMouseY, volBtnRect)) || volPopup.visible;
    volBtnHover = Ui_Damp(volBtnHover, volHovered ? 1.0f : 0.0f, 18.0f, deltaTime);
    float vh = volBtnHover;
    if (vh > 0.001f) {
        SDL_SetRenderDrawBlendMode(panelRenderer, SDL_BLENDMODE_BLEND);
        Clay_Color pillCol = {volHoverBg.r, volHoverBg.g, volHoverBg.b, 255.0f * vh};
        Clay_SDL3RendererData panelData = {.renderer = panelRenderer};
        SDL_Clay_RenderFillRoundedRect(&panelData, volBtnRect, CLAY_CORNER_RADIUS(6), pillCol);
    }

    float volOffsetY = -2.0f;
    float volIconX = SDL_roundf(volBtnRect.x + (volBtnRect.w - (float)PANELBAR_VOL_W) * 0.5f);
    float volIconY = SDL_floorf(((float)h - (float)PANELBAR_VOL_H) * 0.5f) + volOffsetY;
    Panelbar_DrawIcon(volTex, volIconX, volIconY, (float)PANELBAR_VOL_W, (float)PANELBAR_VOL_H, volTint);
    rightCursor -= 5.0f;

    SDL_Texture* netTex = NULL;
    float netW = 0.0f;
    float netH = 0.0f;
    Clay_Color netTint = iconMuted;

    if (status.ethUp) {
        netTex = trayIcons.ethOn;
        netW = (float)PANELBAR_ETH_W;
        netH = (float)PANELBAR_ETH_H;
        netTint = timeColor;
    } else if (status.wifiUp) {
        int lvl = (status.wifiLevel >= 0 && status.wifiLevel <= 3) ? status.wifiLevel : 3;
        netTex = trayIcons.wifiLevels[lvl];
        netW = (float)PANELBAR_WIFI_W;
        netH = (float)PANELBAR_WIFI_H;
        netTint = timeColor;
    } else if (status.hasWifiAdapter) {
        netTex = trayIcons.wifiOff;
        netW = (float)PANELBAR_WIFI_W;
        netH = (float)PANELBAR_WIFI_H;
    } else {
        netTex = trayIcons.ethOff;
        netW = (float)PANELBAR_ETH_W;
        netH = (float)PANELBAR_ETH_H;
    }

    rightCursor -= (float)PANELBAR_NET_BTN_SIZE;
    netBtnRect = (SDL_FRect){SDL_roundf(rightCursor), SDL_floorf(((float)h - (float)PANELBAR_NET_BTN_SIZE) * 0.5f),
                             (float)PANELBAR_NET_BTN_SIZE, (float)PANELBAR_NET_BTN_SIZE};
    bool netHovered =
        (panelMouseInside && Panelbar_PointInFRect(panelMouseX, panelMouseY, netBtnRect)) || NetPopup_IsVisible();
    netBtnHover = Ui_Damp(netBtnHover, netHovered ? 1.0f : 0.0f, 18.0f, deltaTime);
    float nh = netBtnHover;
    if (nh > 0.001f) {
        SDL_SetRenderDrawBlendMode(panelRenderer, SDL_BLENDMODE_BLEND);
        Clay_Color pillCol = {volHoverBg.r, volHoverBg.g, volHoverBg.b, 255.0f * nh};
        Clay_SDL3RendererData panelData = {.renderer = panelRenderer};
        SDL_Clay_RenderFillRoundedRect(&panelData, netBtnRect, CLAY_CORNER_RADIUS(6), pillCol);
    }

    float netIconX = SDL_roundf(netBtnRect.x + (netBtnRect.w - netW) * 0.5f);
    float netIconY = SDL_floorf(netBtnRect.y + (netBtnRect.h - netH) * 0.5f);
    Panelbar_DrawIcon(netTex, netIconX, netIconY, netW, netH, netTint);

    if (layoutSlot.text) {
        Panelbar_UpdateTextSlot(&layoutSlot, activeLayoutCode);
        int layoutW = 0, layoutH = 0;
        TTF_GetTextSize(layoutSlot.text, &layoutW, &layoutH);

        float desiredBtnW = SDL_max(32.0f, (float)layoutW + 14.0f);
        layoutBtnTargetWidth = desiredBtnW;
        if (layoutBtnWidthAnim <= 0.0f) {
            layoutBtnWidthAnim = desiredBtnW;
        } else {
            layoutBtnWidthAnim = Ui_DampValue(layoutBtnWidthAnim, desiredBtnW, 18.0f, deltaTime, 0.25f);
        }

        rightCursor -= 4.0f + layoutBtnWidthAnim;
        layoutBtnRect =
            (SDL_FRect){SDL_roundf(rightCursor), SDL_floorf(((float)h - (float)PANELBAR_LAYOUT_BTN_H) * 0.5f),
                        SDL_roundf(layoutBtnWidthAnim), (float)PANELBAR_LAYOUT_BTN_H};

        bool layoutHovered =
            (panelMouseInside && Panelbar_PointInFRect(panelMouseX, panelMouseY, layoutBtnRect)) || langPopup.visible;
        layoutBtnHover = Ui_Damp(layoutBtnHover, layoutHovered ? 1.0f : 0.0f, 18.0f, deltaTime);
        float lh = layoutBtnHover;
        if (lh > 0.001f) {
            SDL_SetRenderDrawBlendMode(panelRenderer, SDL_BLENDMODE_BLEND);
            Clay_Color pillCol = {volHoverBg.r, volHoverBg.g, volHoverBg.b, 255.0f * lh};
            Clay_SDL3RendererData panelData = {.renderer = panelRenderer};
            SDL_Clay_RenderFillRoundedRect(&panelData, layoutBtnRect, CLAY_CORNER_RADIUS(6), pillCol);
        }

        layoutSwitchAnim = Ui_Damp(layoutSwitchAnim, 1.0f, 16.0f, deltaTime);
        float st = layoutSwitchAnim;

        SDL_Rect layoutClip = {(int)layoutBtnRect.x, (int)layoutBtnRect.y, (int)layoutBtnRect.w, (int)layoutBtnRect.h};
        SDL_SetRenderClipRect(panelRenderer, &layoutClip);

        float baseY = SDL_floorf(((float)h - (float)layoutH) * 0.5f);
        if (st < 0.999f && prevLayoutCode[0] != '\0' && layoutPrevSlot.text) {
            Panelbar_UpdateTextSlot(&layoutPrevSlot, prevLayoutCode);
            int prevW = 0, prevH = 0;
            TTF_GetTextSize(layoutPrevSlot.text, &prevW, &prevH);
            float prevX = SDL_roundf(layoutBtnRect.x + (layoutBtnRect.w - (float)prevW) * 0.5f);
            float currX = SDL_roundf(layoutBtnRect.x + (layoutBtnRect.w - (float)layoutW) * 0.5f);

            Uint8 outAlpha = (Uint8)SDL_roundf(timeColor.a * (1.0f - st));
            Uint8 inAlpha = (Uint8)SDL_roundf(timeColor.a * st);

            TTF_SetTextColor(layoutPrevSlot.text, (Uint8)timeColor.r, (Uint8)timeColor.g, (Uint8)timeColor.b, outAlpha);
            TTF_DrawRendererText(layoutPrevSlot.text, prevX, SDL_roundf(baseY - 10.0f * st));

            TTF_SetTextColor(layoutSlot.text, (Uint8)timeColor.r, (Uint8)timeColor.g, (Uint8)timeColor.b, inAlpha);
            TTF_DrawRendererText(layoutSlot.text, currX, SDL_roundf(baseY + 10.0f * (1.0f - st)));
        } else {
            float currX = SDL_roundf(layoutBtnRect.x + (layoutBtnRect.w - (float)layoutW) * 0.5f);
            TTF_SetTextColor(layoutSlot.text, (Uint8)timeColor.r, (Uint8)timeColor.g, (Uint8)timeColor.b,
                             (Uint8)timeColor.a);
            TTF_DrawRendererText(layoutSlot.text, currX, baseY);
        }

        SDL_SetRenderClipRect(panelRenderer, NULL);
    }

    float rightTrayLeft = layoutSlot.text ? (layoutBtnRect.x - 10.0f) : (rightCursor - 10.0f);
    float taskbarLeftStart = 14.0f;
    float taskbarMaxRight = rightTrayLeft;
    PanelWidgets_GetReservedEdges(rightTrayLeft, &taskbarLeftStart, &taskbarMaxRight);
    Taskbar_SetLeftInset(taskbarLeftStart);
    Taskbar_Render(theme, deltaTime, taskbarMaxRight, panelMouseInside, panelMouseX, panelMouseY);
    PanelWidgets_RenderBar(theme, deltaTime, rightTrayLeft, panelMouseInside, panelMouseX, panelMouseY);

    SDL_RenderPresent(panelRenderer);
    Panelbar_RenderVolumePopup(theme, deltaTime);
    Panelbar_RenderLangPopup(theme, deltaTime);
    NetPopup_Render(theme, deltaTime, netBtnRect);
    Taskbar_RenderMenu(theme, deltaTime);
    PanelWidgets_RenderPopup(theme, deltaTime);
}

void Panelbar_Cleanup(void) {
    DateCenter_Cleanup();
    PanelWidgets_Cleanup();
    Taskbar_Cleanup();
    NetPopup_Cleanup();
    Panelbar_DestroyGlobalInput();
    SystemStatus_Cleanup();

    Panelbar_DestroyVolumeIcons(&volPopup.icons);
    Panelbar_DestroyPopupWindow(&volPopup.window, &volPopup.rendererData, &volPopup.clayCtx, &volPopup.clayMemory);
    Panelbar_DestroyPopupWindow(&langPopup.window, &langPopup.rendererData, &langPopup.clayCtx, &langPopup.clayMemory);

    Panelbar_DestroyVolumeIcons(&trayIcons.vol);
    SDL_Texture** netTextures[] = {&trayIcons.ethOff,        &trayIcons.ethOn,         &trayIcons.wifiOff,
                                   &trayIcons.wifiLevels[0], &trayIcons.wifiLevels[1], &trayIcons.wifiLevels[2],
                                   &trayIcons.wifiLevels[3]};
    for (size_t i = 0; i < SDL_arraysize(netTextures); i++) {
        if (*netTextures[i]) {
            SDL_DestroyTexture(*netTextures[i]);
            *netTextures[i] = NULL;
        }
    }

    PanelTextSlot* slots[] = {&timeSlot, &dateSlot, &layoutSlot, &layoutPrevSlot};
    for (size_t i = 0; i < SDL_arraysize(slots); i++) {
        if (slots[i]->text) {
            TTF_DestroyText(slots[i]->text);
            slots[i]->text = NULL;
        }
        if (slots[i]->font) {
            TTF_CloseFont(slots[i]->font);
            slots[i]->font = NULL;
        }
        slots[i]->cached[0] = '\0';
    }
    if (panelTextEngine) {
        TTF_DestroyRendererTextEngine(panelTextEngine);
        panelTextEngine = NULL;
    }
    if (panelRenderer) {
        SDL_DestroyRenderer(panelRenderer);
        panelRenderer = NULL;
    }
    if (panelWindow) {
        SDL_DestroyWindow(panelWindow);
        panelWindow = NULL;
    }
}

bool Panelbar_IsAtTop(void) {
    return panelPosition == XDE_PANELBAR_POS_TOP;
}

SDL_Window* Panelbar_GetWindow(void) {
    return panelWindow;
}

void Panelbar_GetStatus(PanelbarStatus* outStatus) {
    if (!outStatus) {
        return;
    }
    SystemStatusSnapshot snap = {0};
    SystemStatus_GetSnapshot(&snap);
    NetSnapshot network;
    NetBackend_GetSnapshot(&network);
    outStatus->visible = panelVisible;
    outStatus->ethUp = network.nmcliAvailable ? network.ethUp : snap.ethUp;
    outStatus->wifiUp = network.nmcliAvailable ? network.wifiUp : snap.wifiUp;
    outStatus->hasWifiAdapter = network.nmcliAvailable ? network.hasWifiAdapter : snap.hasWifiAdapter;
    outStatus->wifiLevel = network.nmcliAvailable ? network.wifiLevel : snap.wifiLevel;
    outStatus->volumePercent = snap.volumePercent;
    outStatus->volumeMuted = snap.volumeMuted;
    SDL_strlcpy(outStatus->layoutCode, snap.layoutCode, sizeof(outStatus->layoutCode));
}

void Panelbar_SetVisible(bool visible) {
    if (!visible) DateCenter_Close();
    panelVisible = visible;
    if (visible) {
        panelDirty = true;
        if (panelWindow && !panelWindowShown) {
            SDL_ShowWindow(panelWindow);
            panelWindowShown = true;
        }
    } else {
        Taskbar_CloseMenu();
        Panelbar_SetVolumePopupVisible(false);
        Panelbar_SetLangPopupVisible(false);
        NetPopup_SetVisible(false, netBtnRect);
    }
    if (!animInitialized) {
        animHide = visible ? 0.0f : 1.0f;
        if (panelWindow && !visible) {
            SDL_HideWindow(panelWindow);
            panelWindowShown = false;
        }
    }
}

void Panelbar_Configure(bool fullWidth, int position, int height, bool showDate) {
    if (position != 0 && position != 1)
        position = 0;
    if (height < 32)
        height = 32;
    if (height > 56)
        height = 56;

    bool posChanged = (panelPosition != position);
    bool changed = (panelFullWidth != fullWidth || posChanged || panelHeight != height ||
                    panelShowDate != showDate);
    panelFullWidth = fullWidth;
    panelPosition = position;
    panelHeight = height;
    panelShowDate = showDate;

    if (!animInitialized) {
        animMargin = fullWidth ? 0.0f : 1.0f;
        animHeight = (float)height;
        animShowDate = showDate ? 1.0f : 0.0f;
    } else if (posChanged && panelVisible) {
        animHide = 1.0f;
    }

    if (changed) {
        Taskbar_CloseMenu();
        Panelbar_SetVolumePopupVisible(false);
        Panelbar_SetLangPopupVisible(false);
        panelDirty = true;
    }
}

void Panelbar_SetAppearance(int accentColor, bool clock24h, bool highContrast) {
    if (panelAccentColor != accentColor || panelClock24h != clock24h || panelHighContrast != highContrast) {
        panelAccentColor = accentColor;
        panelClock24h = clock24h;
        panelHighContrast = highContrast;
        panelDirty = true;
        langPopupDirty = true;
    }
}

void Panelbar_SetVolume(int percent) {
    SystemStatus_SetVolume(percent);
}

void Panelbar_SetMuted(bool muted) {
    SystemStatus_SetMuted(muted);
}

void Panelbar_SetAudioCallback(PanelbarAudioChangedFn cb, void* userdata) {
    audioChangedCb = cb;
    audioChangedUserdata = userdata;
}

void Panelbar_NotifyAudioSync(int percent, bool muted) {
    SystemStatus_ForceAudioSync(percent, muted);
    panelDirty = true;
    volPopupDirty = true;
}
