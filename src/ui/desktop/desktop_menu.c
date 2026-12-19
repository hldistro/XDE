#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE

#include "desktop_menu.h"
#include "../asset_path.h"
#include "../fonts.h"
#include "../svg_icon.h"
#include "../widgets/ui_common.h"
#include "clay.h"
#include "clay_renderer_SDL3.c"
#include <SDL3_ttf/SDL_ttf.h>
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DMENU_W 240
#define DMENU_PAD 8
#define DMENU_ROW_H 34
#define DMENU_ROW_GAP 2
#define DMENU_SEPARATOR_H 7
#define DMENU_MAX_ROWS 8

typedef enum { DMENU_MODE_BG = 0, DMENU_MODE_ITEM, DMENU_MODE_WIDGET } DesktopMenuMode;

typedef struct {
    SDL_Window* window;
    Clay_SDL3RendererData rendererData;
    SDL_Texture* icons[DMENU_WIDGET_REMOVE + 1];
    Clay_Context* clayCtx;
    void* clayMemory;
    bool visible;
    DesktopMenuMode mode;
    bool showHidden;
    bool isExec;
    int targetIndex;
    char targetWidgetId[64];
    int selectedCount;
    int rowCount;
    int currentH;
    float mouseX;
    float mouseY;
    bool mouseDown;
    bool mousePressed;
    bool mouseReleased;
    bool mouseInside;
    bool dirty;
    float prevTheme;
    float openProgress;
    float rowHover[DMENU_MAX_ROWS];
    bool rowPressed[DMENU_MAX_ROWS];
    Uint64 openedAtMs;
} DesktopMenuState;

static DesktopMenuState g_menu = {.targetIndex = -1, .prevTheme = -1.0f, .openProgress = 1.0f};

static inline Clay_Dimensions Menu_MeasureText(Clay_StringSlice text, Clay_TextElementConfig* config, void* userData) {
    TTF_Font** fonts = userData;
    TTF_Font* font = fonts ? fonts[config->fontId] : NULL;
    int w = 0, h = 0;
    if (!font) {
        return (Clay_Dimensions){0, 0};
    }
    TTF_SetFontSize(font, config->fontSize);
    TTF_GetStringSize(font, text.chars, text.length, &w, &h);
    return (Clay_Dimensions){(float)w, (float)h};
}

static void Menu_HandleClayError(Clay_ErrorData errorData) {
    SDL_LogError(SDL_LOG_CATEGORY_ERROR, "DesktopMenu Clay error: %s", errorData.errorText.chars);
}

static Clay_String Menu_DynString(const char* s) {
    return (Clay_String){.isStaticallyAllocated = false, .length = (int32_t)SDL_strlen(s), .chars = s};
}

static void Menu_SetupX11Props(SDL_Window* win) {
    if (!win) {
        return;
    }
    SDL_PropertiesID props = SDL_GetWindowProperties(win);
    Display* dpy = (Display*)SDL_GetPointerProperty(props, SDL_PROP_WINDOW_X11_DISPLAY_POINTER, NULL);
    Window xwin = (Window)SDL_GetNumberProperty(props, SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0);
    if (!dpy || !xwin) {
        return;
    }

    Atom wmType = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE", False);
    Atom typePopup = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_POPUP_MENU", False);
    XChangeProperty(dpy, xwin, wmType, XA_ATOM, 32, PropModeReplace, (unsigned char*)&typePopup, 1);

    Atom wmState = XInternAtom(dpy, "_NET_WM_STATE", False);
    Atom states[3] = {
        XInternAtom(dpy, "_NET_WM_STATE_ABOVE", False),
        XInternAtom(dpy, "_NET_WM_STATE_SKIP_TASKBAR", False),
        XInternAtom(dpy, "_NET_WM_STATE_SKIP_PAGER", False),
    };
    XChangeProperty(dpy, xwin, wmState, XA_ATOM, 32, PropModeReplace, (unsigned char*)states, 3);

    XClassHint hint = {.res_name = "xde-desktop", .res_class = "xde-desktop"};
    XSetClassHint(dpy, xwin, &hint);
    XFlush(dpy);
}

static int Menu_SeparatorCount(DesktopMenuMode mode) {
    return mode == DMENU_MODE_BG ? 3 : 1;
}

static bool Menu_SeparatorBefore(DesktopMenuMode mode, int row) {
    return mode == DMENU_MODE_BG ? (row == 2 || row == 4 || row == 7)
                                 : (mode == DMENU_MODE_ITEM ? row == 3 : row == 1);
}

static int Menu_CalcHeight(int rows, DesktopMenuMode mode) {
    if (rows < 1) {
        rows = 1;
    }
    return DMENU_PAD * 2 + rows * DMENU_ROW_H + (rows - 1) * DMENU_ROW_GAP +
           Menu_SeparatorCount(mode) * (DMENU_SEPARATOR_H + DMENU_ROW_GAP);
}

bool DesktopMenu_Init(void) {
    int initH = Menu_CalcHeight(DMENU_MAX_ROWS, DMENU_MODE_BG);
    SDL_WindowFlags flags = SDL_WINDOW_BORDERLESS | SDL_WINDOW_ALWAYS_ON_TOP | SDL_WINDOW_UTILITY |
                              SDL_WINDOW_TRANSPARENT | SDL_WINDOW_HIDDEN;
    if (!SDL_CreateWindowAndRenderer("DesktopMenu", DMENU_W, initH, flags, &g_menu.window,
                                     &g_menu.rendererData.renderer)) {
        SDL_LogError(SDL_LOG_CATEGORY_ERROR, "DesktopMenu: failed to create window: %s", SDL_GetError());
        return false;
    }
    Menu_SetupX11Props(g_menu.window);

    static const char* iconPaths[] = {
        "folder-new", "file-new", "terminal", "folder", "sort", "eye", "refresh", "settings",
        "open", "rename", "copy", "trash", "reset", "trash"
    };
    for (int i = 0; i <= DMENU_WIDGET_REMOVE; i++) {
        char path[128];
        snprintf(path, sizeof(path), "assets/svg/desktop-menu/%s.svg", iconPaths[i]);
        g_menu.icons[i] = Ui_LoadWhiteSvgTexture(g_menu.rendererData.renderer, path, 17, 17);
    }

    g_menu.rendererData.textEngine = TTF_CreateRendererTextEngine(g_menu.rendererData.renderer);
    g_menu.rendererData.fonts = SDL_calloc(FONT_COUNT, sizeof(TTF_Font*));
    if (g_menu.rendererData.fonts) {
        char fontPath[768];
        Ui_ResolveAssetPath("assets/fonts/GoogleSans-Regular.ttf", fontPath, sizeof(fontPath));
        g_menu.rendererData.fonts[FONT_ID_GOOGLE_SANS] = TTF_OpenFont(fontPath, 14.0f);
        if (g_menu.rendererData.fonts[FONT_ID_GOOGLE_SANS]) {
            TTF_SetFontHinting(g_menu.rendererData.fonts[FONT_ID_GOOGLE_SANS], TTF_HINTING_LIGHT);
        }
    }

    Clay_Context* prevCtx = Clay_GetCurrentContext();
    uint64_t memSize = Clay_MinMemorySize();
    g_menu.clayMemory = malloc(memSize);
    if (g_menu.clayMemory) {
        Clay_Arena arena = Clay_CreateArenaWithCapacityAndMemory(memSize, g_menu.clayMemory);
        g_menu.clayCtx = Clay_Initialize(arena, (Clay_Dimensions){(float)DMENU_W, (float)initH},
                                         (Clay_ErrorHandler){Menu_HandleClayError});
        Clay_SetMeasureTextFunction(Menu_MeasureText, g_menu.rendererData.fonts);
    }
    Clay_SetCurrentContext(prevCtx);
    g_menu.currentH = initH;
    return true;
}

void DesktopMenu_Cleanup(void) {
    DesktopMenu_Close();
    for (int i = 0; i <= DMENU_WIDGET_REMOVE; i++) {
        SDL_DestroyTexture(g_menu.icons[i]);
        g_menu.icons[i] = NULL;
    }
    if (g_menu.rendererData.fonts) {
        for (int i = 0; i < FONT_COUNT; i++) {
            if (g_menu.rendererData.fonts[i]) {
                TTF_CloseFont(g_menu.rendererData.fonts[i]);
            }
        }
        SDL_free(g_menu.rendererData.fonts);
        g_menu.rendererData.fonts = NULL;
    }
    free(g_menu.clayMemory);
    g_menu.clayMemory = NULL;
    g_menu.clayCtx = NULL;
    if (g_menu.rendererData.textEngine) {
        TTF_DestroyRendererTextEngine(g_menu.rendererData.textEngine);
        g_menu.rendererData.textEngine = NULL;
    }
    if (g_menu.rendererData.renderer) {
        SDL_DestroyRenderer(g_menu.rendererData.renderer);
        g_menu.rendererData.renderer = NULL;
    }
    if (g_menu.window) {
        SDL_DestroyWindow(g_menu.window);
        g_menu.window = NULL;
    }
}

static void Menu_ShowAt(int screenX, int screenY, int screenW, int screenH, int rows) {
    if (!g_menu.window) {
        return;
    }
    g_menu.rowCount = rows;
    int h = Menu_CalcHeight(rows, g_menu.mode);
    int x = screenX;
    int y = screenY;
    if (x + DMENU_W > screenW - 6) {
        x = screenW - DMENU_W - 6;
    }
    if (y + h > screenH - 6) {
        y = screenH - h - 6;
    }
    if (x < 6) {
        x = 6;
    }
    if (y < 6) {
        y = 6;
    }

    for (int i = 0; i < DMENU_MAX_ROWS; i++) {
        g_menu.rowHover[i] = 0.0f;
        g_menu.rowPressed[i] = false;
    }
    g_menu.mouseDown = false;
    g_menu.mousePressed = false;
    g_menu.mouseReleased = false;
    g_menu.mouseInside = false;
    g_menu.openProgress = 0.0f;
    g_menu.dirty = true;
    g_menu.visible = true;
    g_menu.openedAtMs = SDL_GetTicks();

    if (h != g_menu.currentH) {
        g_menu.currentH = h;
        SDL_SetWindowSize(g_menu.window, DMENU_W, h);
        Clay_Context* prevCtx = Clay_GetCurrentContext();
        if (g_menu.clayCtx) {
            Clay_SetCurrentContext(g_menu.clayCtx);
            Clay_SetLayoutDimensions((Clay_Dimensions){(float)DMENU_W, (float)h});
        }
        Clay_SetCurrentContext(prevCtx);
    }

    SDL_SetWindowPosition(g_menu.window, x, y);
    SDL_ShowWindow(g_menu.window);
    SDL_RaiseWindow(g_menu.window);
}

void DesktopMenu_OpenBg(int screenX, int screenY, int screenW, int screenH, bool showHidden) {
    g_menu.mode = DMENU_MODE_BG;
    g_menu.targetIndex = -1;
    g_menu.targetWidgetId[0] = '\0';
    g_menu.selectedCount = 0;
    g_menu.showHidden = showHidden;
    Menu_ShowAt(screenX, screenY, screenW, screenH, 8);
}

void DesktopMenu_OpenItem(int screenX, int screenY, int screenW, int screenH, int targetIdx, int selectedCount,
                          bool isExec) {
    g_menu.mode = DMENU_MODE_ITEM;
    g_menu.targetIndex = targetIdx;
    g_menu.targetWidgetId[0] = '\0';
    g_menu.selectedCount = selectedCount > 0 ? selectedCount : 1;
    g_menu.isExec = isExec;
    Menu_ShowAt(screenX, screenY, screenW, screenH, 4);
}

void DesktopMenu_OpenWidget(int screenX, int screenY, int screenW, int screenH, const char* widgetId) {
    g_menu.mode = DMENU_MODE_WIDGET;
    g_menu.targetIndex = -1;
    snprintf(g_menu.targetWidgetId, sizeof(g_menu.targetWidgetId), "%s", widgetId ? widgetId : "");
    g_menu.selectedCount = 1;
    Menu_ShowAt(screenX, screenY, screenW, screenH, 2);
}

void DesktopMenu_Close(void) {
    if (!g_menu.visible) {
        return;
    }
    g_menu.visible = false;
    g_menu.mouseDown = false;
    g_menu.mousePressed = false;
    g_menu.mouseReleased = false;
    if (g_menu.window) {
        SDL_HideWindow(g_menu.window);
    }
}

bool DesktopMenu_IsVisible(void) {
    return g_menu.visible;
}

int DesktopMenu_GetTargetIndex(void) {
    return g_menu.targetIndex;
}

const char* DesktopMenu_GetTargetWidgetId(void) {
    return g_menu.targetWidgetId;
}

void DesktopMenu_HandleEvent(const SDL_Event* ev) {
    if (!g_menu.visible || !g_menu.window || !ev) {
        return;
    }
    SDL_WindowID menuId = SDL_GetWindowID(g_menu.window);
    if (ev->type == SDL_EVENT_WINDOW_EXPOSED && ev->window.windowID == menuId) {
        g_menu.dirty = true;
    } else if (ev->type == SDL_EVENT_WINDOW_MOUSE_ENTER && ev->window.windowID == menuId) {
        g_menu.mouseInside = true;
        g_menu.dirty = true;
    } else if (ev->type == SDL_EVENT_WINDOW_MOUSE_LEAVE && ev->window.windowID == menuId) {
        g_menu.mouseInside = false;
        g_menu.mouseX = -1000.0f;
        g_menu.mouseY = -1000.0f;
        g_menu.dirty = true;
    } else if (ev->type == SDL_EVENT_MOUSE_MOTION && ev->motion.windowID == menuId) {
        g_menu.mouseInside = true;
        g_menu.mouseX = ev->motion.x;
        g_menu.mouseY = ev->motion.y;
        g_menu.dirty = true;
    } else if (ev->type == SDL_EVENT_MOUSE_BUTTON_DOWN && ev->button.windowID == menuId) {
        if (ev->button.button == SDL_BUTTON_LEFT) {
            g_menu.mouseDown = true;
            g_menu.mousePressed = true;
            g_menu.mouseX = ev->button.x;
            g_menu.mouseY = ev->button.y;
            g_menu.dirty = true;
        }
    } else if (ev->type == SDL_EVENT_MOUSE_BUTTON_UP && ev->button.windowID == menuId) {
        if (ev->button.button == SDL_BUTTON_LEFT) {
            g_menu.mouseDown = false;
            g_menu.mouseReleased = true;
            g_menu.mouseX = ev->button.x;
            g_menu.mouseY = ev->button.y;
            g_menu.dirty = true;
        }
    } else if (ev->type == SDL_EVENT_WINDOW_FOCUS_LOST && ev->window.windowID == menuId) {
        if (SDL_GetTicks() - g_menu.openedAtMs > 120) {
            DesktopMenu_Close();
        }
    } else if (ev->type == SDL_EVENT_KEY_DOWN && ev->key.windowID == menuId) {
        if (ev->key.key == SDLK_ESCAPE) {
            DesktopMenu_Close();
        }
    }
}

bool DesktopMenu_IsAnimating(void) {
    if (!g_menu.visible) {
        return false;
    }
    if (g_menu.dirty || g_menu.openProgress < 0.999f) {
        return true;
    }
    for (int i = 0; i < g_menu.rowCount; i++) {
        if (g_menu.rowHover[i] > 0.001f && g_menu.rowHover[i] < 0.999f) {
            return true;
        }
    }
    return false;
}

DesktopMenuAction DesktopMenu_RenderAndPollAction(float theme, float deltaTime) {
    if (!g_menu.visible || !g_menu.clayCtx || !g_menu.rendererData.renderer) {
        return DMENU_NONE;
    }

    Clay_Context* prevCtx = Clay_GetCurrentContext();
    Clay_SetCurrentContext(g_menu.clayCtx);

    UiMouseState mouse = {.x = g_menu.mouseInside ? g_menu.mouseX : -1000.0f,
                          .y = g_menu.mouseInside ? g_menu.mouseY : -1000.0f,
                          .down = g_menu.mouseDown,
                          .pressed = g_menu.mousePressed,
                          .released = g_menu.mouseReleased,
                          .deltaTime = deltaTime,
                          .theme = theme};
    g_menu.mousePressed = false;
    g_menu.mouseReleased = false;

    Clay_SetPointerState((Clay_Vector2){mouse.x, mouse.y}, mouse.down || mouse.pressed);

    if (SDL_fabsf(theme - g_menu.prevTheme) > 0.001f) {
        g_menu.prevTheme = theme;
        g_menu.dirty = true;
    }

    if (!DesktopMenu_IsAnimating() && !mouse.pressed && !mouse.released) {
        Clay_SetCurrentContext(prevCtx);
        return DMENU_NONE;
    }
    g_menu.dirty = false;

    float dt = Ui_ClampDt(deltaTime);
    g_menu.openProgress = Ui_Damp(g_menu.openProgress, 1.0f, 20.0f, dt);
    float openEase = g_menu.openProgress;
    float openSlideY = 3.0f * (1.0f - openEase);
    float openAlpha = 0.35f + 0.65f * openEase;

    Clay_Color cardBg = Ui_LerpColor((Clay_Color){248, 248, 250, 255}, UI_DARK(SURFACE), theme);
    Clay_Color cardBorder = Ui_LerpColor((Clay_Color){211, 214, 220, 255}, UI_DARK(BORDER), theme);
    Clay_Color hoverPillBg = Ui_LerpColor((Clay_Color){228, 233, 237, 255}, UI_DARK(SELECTION), theme);
    Clay_Color trashHoverBg = Ui_LerpColor((Clay_Color){232, 198, 198, 255}, Ui_LerpColor(UI_DARK(SURFACE), UI_DARK(DANGER), .25f), theme);
    Clay_Color textActive = Ui_LerpColor((Clay_Color){25, 25, 28, 255}, UI_DARK(TEXT), theme);
    Clay_Color textDisabled = Ui_LerpColor((Clay_Color){136, 136, 146, 255}, UI_DARK(MUTED), theme);
    Clay_Color trashTextCol = Ui_LerpColor((Clay_Color){192, 46, 52, 255}, Ui_DarkInk(UI_DARK(DANGER)), theme);

    const char* labels[DMENU_MAX_ROWS];
    DesktopMenuAction actions[DMENU_MAX_ROWS];
    bool enabled[DMENU_MAX_ROWS];
    bool isDanger[DMENU_MAX_ROWS];

    if (g_menu.mode == DMENU_MODE_WIDGET) {
        labels[0] = "Reset Position";
        actions[0] = DMENU_WIDGET_RESET_POS;
        enabled[0] = true;
        isDanger[0] = false;

        labels[1] = "Remove Widget";
        actions[1] = DMENU_WIDGET_REMOVE;
        enabled[1] = true;
        isDanger[1] = true;
    } else if (g_menu.mode == DMENU_MODE_ITEM) {
        labels[0] = g_menu.isExec ? "Run" : "Open";
        actions[0] = DMENU_ITEM_OPEN;
        enabled[0] = true;
        isDanger[0] = false;

        labels[1] = "Rename";
        actions[1] = DMENU_ITEM_RENAME;
        enabled[1] = (g_menu.selectedCount == 1);
        isDanger[1] = false;

        labels[2] = "Copy Path";
        actions[2] = DMENU_ITEM_COPY_PATH;
        enabled[2] = true;
        isDanger[2] = false;

        labels[3] = "Move to Trash";
        actions[3] = DMENU_ITEM_TRASH;
        enabled[3] = true;
        isDanger[3] = true;
    } else {
        labels[0] = "New Folder";
        actions[0] = DMENU_BG_NEW_FOLDER;
        labels[1] = "New Text File";
        actions[1] = DMENU_BG_NEW_FILE;
        labels[2] = "Open Terminal Here";
        actions[2] = DMENU_BG_TERMINAL;
        labels[3] = "Open Desktop Folder";
        actions[3] = DMENU_BG_OPEN_DIR;
        labels[4] = "Sort by Name";
        actions[4] = DMENU_BG_SORT;
        labels[5] = g_menu.showHidden ? "Hide Hidden Files" : "Show Hidden Files";
        actions[5] = DMENU_BG_TOGGLE_HIDDEN;
        labels[6] = "Refresh";
        actions[6] = DMENU_BG_REFRESH;
        labels[7] = "Desktop Settings";
        actions[7] = DMENU_BG_SETTINGS;
        for (int i = 0; i < 8; i++) {
            enabled[i] = true;
            isDanger[i] = false;
        }
    }

    int rowW = DMENU_W - DMENU_PAD * 2;
    DesktopMenuAction picked = DMENU_NONE;

    Clay_BeginLayout();

    CLAY(CLAY_ID("DesktopMenuRoot"),
         {.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)},
                     .padding = {.left = DMENU_PAD, .right = DMENU_PAD, .top = DMENU_PAD, .bottom = DMENU_PAD},
                     .layoutDirection = CLAY_TOP_TO_BOTTOM,
                     .childGap = DMENU_ROW_GAP},
          .cornerRadius = CLAY_CORNER_RADIUS(14),
          .backgroundColor = cardBg,
          .border = {.width = {.left = 1, .right = 1, .top = 1, .bottom = 1}, .color = cardBorder}}) {
        CLAY(CLAY_ID("DesktopMenuRows"),
             {.layout = {.sizing = {.width = CLAY_SIZING_FIXED((float)rowW),
                                    .height = CLAY_SIZING_FIXED((float)(g_menu.currentH - DMENU_PAD * 2))},
                         .layoutDirection = CLAY_TOP_TO_BOTTOM,
                         .childGap = DMENU_ROW_GAP},
              .floating = {.attachTo = CLAY_ATTACH_TO_PARENT,
                           .attachPoints = {.element = CLAY_ATTACH_POINT_LEFT_TOP, .parent = CLAY_ATTACH_POINT_LEFT_TOP},
                           .offset = {(float)DMENU_PAD, (float)DMENU_PAD + openSlideY},
                           .zIndex = 2}}) {
            for (int i = 0; i < g_menu.rowCount; i++) {
                if (Menu_SeparatorBefore(g_menu.mode, i)) {
                    CLAY(CLAY_IDI("DesktopMenuSeparatorSpace", i),
                         {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0),
                                                .height = CLAY_SIZING_FIXED(DMENU_SEPARATOR_H)},
                                     .padding = {.left = 10, .right = 10},
                                     .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
                        CLAY(CLAY_IDI("DesktopMenuSeparator", i),
                             {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0), .height = CLAY_SIZING_FIXED(1)}},
                              .backgroundColor = cardBorder}) {}
                    }
                }
                Clay_ElementId rowId = CLAY_IDI("DesktopMenuRow", i);
                bool hovered = enabled[i] && Clay_PointerOver(rowId);
                if (enabled[i]) {
                    if (Ui_UpdateClickState(hovered, &g_menu.rowPressed[i], mouse)) {
                        picked = actions[i];
                    }
                } else {
                    g_menu.rowPressed[i] = false;
                }

                g_menu.rowHover[i] = Ui_Damp(g_menu.rowHover[i], hovered ? 1.0f : 0.0f, 20.0f, dt);
                float h = g_menu.rowHover[i];

                Clay_Color baseHover = isDanger[i] ? trashHoverBg : hoverPillBg;
                Clay_Color rowBg = {baseHover.r, baseHover.g, baseHover.b, 255.0f * h * openAlpha};
                Clay_Color rowText = enabled[i] ? (isDanger[i] ? trashTextCol : textActive) : textDisabled;
                rowText.a *= openAlpha;
                SDL_Texture* icon = g_menu.icons[actions[i]];
                if (icon) {
                    Clay_Color iconColor = enabled[i] && !isDanger[i]
                                               ? Ui_LerpColor(textDisabled, textActive, 0.35f)
                                               : rowText;
                    SDL_SetTextureColorMod(icon, (Uint8)iconColor.r, (Uint8)iconColor.g, (Uint8)iconColor.b);
                    SDL_SetTextureAlphaMod(icon, (Uint8)rowText.a);
                }

                CLAY(rowId, {.layout = {.sizing = {.width = CLAY_SIZING_FIXED((float)rowW),
                                                   .height = CLAY_SIZING_FIXED((float)DMENU_ROW_H)},
                                        .padding = {.left = 11, .right = 10},
                                        .childGap = 12,
                                        .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}},
                             .cornerRadius = CLAY_CORNER_RADIUS(8),
                             .backgroundColor = rowBg}) {
                    CLAY(CLAY_IDI("DesktopMenuIcon", i),
                         {.layout = {.sizing = {.width = CLAY_SIZING_FIXED(17), .height = CLAY_SIZING_FIXED(17)}},
                          .image = {.imageData = icon}}) {}
                    CLAY_TEXT(Menu_DynString(labels[i]), CLAY_TEXT_CONFIG({.fontId = FONT_ID_GOOGLE_SANS,
                                                                           .fontSize = 14,
                                                                           .textColor = rowText,
                                                                           .wrapMode = CLAY_TEXT_WRAP_NONE}));
                }
            }
        }
    }

    Clay_RenderCommandArray cmds = Clay_EndLayout(deltaTime);
    SDL_SetRenderDrawColor(g_menu.rendererData.renderer, 0, 0, 0, 0);
    SDL_RenderClear(g_menu.rendererData.renderer);
    SDL_Clay_RenderClayCommands(&g_menu.rendererData, &cmds);
    SDL_RenderPresent(g_menu.rendererData.renderer);

    Clay_SetCurrentContext(prevCtx);

    if (picked != DMENU_NONE) {
        DesktopMenu_Close();
    }
    return picked;
}
