#include "titlebar.h"
#include "../fonts.h"
#include "../svg_icon.h"
#include "../widgets/titlebar/close.h"
#include "../widgets/titlebar/maximize.h"
#include "../widgets/titlebar/minimize.h"
#include "clay.h"

typedef struct {
    SDL_Texture* minimize;
    SDL_Texture* maximize;
    SDL_Texture* close;
} TitlebarIcons;

static TitlebarIcons icons = {0};

void Titlebar_Init(SDL_Renderer* renderer) {
    if (!renderer) {
        return;
    }
    icons.minimize = Ui_LoadWhiteSvgTexture(renderer, "assets/svg/titlebar/minimize.svg", 10, 2);
    icons.maximize = Ui_LoadWhiteSvgTexture(renderer, "assets/svg/titlebar/maximize.svg", 10, 10);
    icons.close = Ui_LoadWhiteSvgTexture(renderer, "assets/svg/titlebar/close.svg", 10, 10);
}

void Titlebar_Cleanup(void) {
    SDL_Texture** textures[] = {&icons.minimize, &icons.maximize, &icons.close};
    for (size_t i = 0; i < SDL_arraysize(textures); i++) {
        if (*textures[i]) {
            SDL_DestroyTexture(*textures[i]);
            *textures[i] = NULL;
        }
    }
}

static bool PointInBoundingBox(const SDL_Point* point, Clay_BoundingBox box) {
    return (float)point->x >= box.x && (float)point->x < box.x + box.width && (float)point->y >= box.y &&
           (float)point->y < box.y + box.height;
}

static SDL_HitTestResult SDLCALL Titlebar_HitTestCallback(SDL_Window* win, const SDL_Point* area, void* data) {
    const TitlebarHitTestData* hitData = (const TitlebarHitTestData*)data;
    int winW = 0, winH = 0;
    SDL_GetWindowSize(win, &winW, &winH);

    bool maximized = (SDL_GetWindowFlags(win) & SDL_WINDOW_MAXIMIZED) != 0;
    bool resizable = (SDL_GetWindowFlags(win) & SDL_WINDOW_RESIZABLE) != 0;

    Clay_BoundingBox titlebarBox = {0.0f, 0.0f, (float)winW, (float)TITLEBAR_HEIGHT};
    Clay_BoundingBox controlsBox = {(float)winW - 100.0f, 0.0f, 100.0f, (float)TITLEBAR_HEIGHT};
    if (hitData && hitData->hasLayout) {
        titlebarBox = hitData->titlebarBox;
        controlsBox = hitData->controlsBox;
        controlsBox.y = titlebarBox.y;
        if (titlebarBox.height > controlsBox.height) {
            controlsBox.height = titlebarBox.height;
        }
    }

    if (resizable && !maximized) {
        const int border = 5;
        bool left = area->x < border;
        bool right = area->x >= winW - border;
        bool top = area->y < border;
        bool bottom = area->y >= winH - border;

        if (bottom && left)
            return SDL_HITTEST_RESIZE_BOTTOMLEFT;
        if (bottom && right)
            return SDL_HITTEST_RESIZE_BOTTOMRIGHT;
        if (bottom)
            return SDL_HITTEST_RESIZE_BOTTOM;
        if (left && !top)
            return SDL_HITTEST_RESIZE_LEFT;
        if (right && !top)
            return SDL_HITTEST_RESIZE_RIGHT;

        
        if (PointInBoundingBox(area, controlsBox)) {
            return SDL_HITTEST_NORMAL;
        }

        if (top && left)
            return SDL_HITTEST_RESIZE_TOPLEFT;
        if (top && right)
            return SDL_HITTEST_RESIZE_TOPRIGHT;
        if (top)
            return SDL_HITTEST_RESIZE_TOP;
    } else if (PointInBoundingBox(area, controlsBox)) {
        return SDL_HITTEST_NORMAL;
    }

    if (PointInBoundingBox(area, titlebarBox)) {
        return SDL_HITTEST_DRAGGABLE;
    }

    return SDL_HITTEST_NORMAL;
}

void Titlebar_AttachToWindow(SDL_Window* window, TitlebarHitTestData* hitTestData) {
    if (!window) {
        return;
    }
    if (!SDL_SetWindowHitTest(window, Titlebar_HitTestCallback, hitTestData)) {
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "Failed to set window hit test: %s", SDL_GetError());
    }
}

void Titlebar_UpdateHitTest(TitlebarHitTestData* hitTestData) {
    if (!hitTestData) {
        return;
    }
    Clay_ElementData titlebarData = Clay_GetElementData(CLAY_ID("Titlebar"));
    Clay_ElementData controlsData = Clay_GetElementData(CLAY_ID("WindowControls"));
    if (titlebarData.found && controlsData.found) {
        hitTestData->titlebarBox = titlebarData.boundingBox;
        hitTestData->controlsBox = controlsData.boundingBox;
        hitTestData->hasLayout = true;
    }
}

bool Titlebar(SDL_Window* window, TitlebarMouseState mouse) {
    bool shouldQuit = false;
    const char* windowTitle = window ? SDL_GetWindowTitle(window) : NULL;
    if (!windowTitle || windowTitle[0] == '\0') {
        windowTitle = "Showcase";
    }
    Clay_String titleText = {.isStaticallyAllocated = false,
                             .length = (int32_t)SDL_strlen(windowTitle),
                             .chars = windowTitle};

    Clay_Color titlebarBg = Ui_LerpColor((Clay_Color){255, 255, 255, 255}, UI_DARK(SURFACE), mouse.theme);
    Clay_Color titleColor = Ui_LerpColor((Clay_Color){25, 25, 28, 255}, UI_DARK(TEXT), mouse.theme);

    CLAY(CLAY_ID("Titlebar"),
         {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0), .height = CLAY_SIZING_FIXED(TITLEBAR_HEIGHT)},
                     .padding = {.left = 14, .right = 8},
                     .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}},
          .backgroundColor = titlebarBg}) {
        CLAY_TEXT(titleText,
                  CLAY_TEXT_CONFIG({.fontId = FONT_ID_GOOGLE_SANS, .fontSize = 14, .textColor = titleColor}));

        CLAY(CLAY_ID("TitlebarSpacer"), {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}}}) {
        }

        CLAY(CLAY_ID("WindowControls"), {.layout = {.childGap = 4}}) {
            if (MinimizeButton(mouse, icons.minimize) && window) {
                SDL_MinimizeWindow(window);
            }
            if (MaximizeButton(mouse, icons.maximize) && window) {
                if (SDL_GetWindowFlags(window) & SDL_WINDOW_MAXIMIZED) {
                    SDL_RestoreWindow(window);
                } else {
                    SDL_MaximizeWindow(window);
                }
            }
            if (CloseButton(mouse, icons.close)) {
                shouldQuit = true;
            }
        }
    }

    return shouldQuit;
}
