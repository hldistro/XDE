#ifndef TITLEBAR_BUTTON_COMMON_H
#define TITLEBAR_BUTTON_COMMON_H

#include "../ui_common.h"
#include <SDL3/SDL.h>

#define TITLEBAR_HOVER_CIRCLE_LIGHT (Clay_Color){180, 180, 188, 128}
#define TITLEBAR_HOVER_CIRCLE_DARK UI_DARK_ALPHA(BORDER, 180)

typedef UiMouseState TitlebarMouseState;

typedef struct {
    bool active;
    bool pulseOut;
    float hoverProgress;
    float pressDip;
} TitlebarButtonState;

typedef struct {
    Clay_ElementId buttonId;
    Clay_ElementId circleId;
    Clay_ElementId iconId;
    float iconWidth;
    float iconHeight;
    Clay_Color hoverColor;
    SDL_Texture* icon;
    bool tintIcon;
    Clay_Color iconColor;
    Clay_Color iconHoverColor;
} TitlebarButtonConfig;

static inline bool TitlebarButton_HandleClick(bool hovered, TitlebarButtonState* state, TitlebarMouseState mouse) {
    if (hovered && mouse.pressed) {
        state->pulseOut = true;
    }
    return Ui_UpdateClickState(hovered, &state->active, mouse);
}

static inline bool TitlebarButton_Icon(TitlebarButtonConfig cfg, TitlebarButtonState* state, TitlebarMouseState mouse) {
    bool hovered = Clay_PointerOver(cfg.buttonId);
    bool clicked = TitlebarButton_HandleClick(hovered, state, mouse);
    float dt = Ui_ClampDt(mouse.deltaTime);

    state->hoverProgress = Ui_Damp(state->hoverProgress, hovered ? 1.0f : 0.0f, 18.0f, dt);

    if (state->pulseOut) {
        state->pressDip = Ui_Damp(state->pressDip, 1.0f, 32.0f, dt);
        if (state->pressDip >= 0.99f && !state->active) {
            state->pulseOut = false;
        }
    } else if (state->active) {
        state->pressDip = Ui_Damp(state->pressDip, 1.0f, 32.0f, dt);
    } else {
        state->pressDip = Ui_Damp(state->pressDip, 0.0f, 18.0f, dt);
    }

    float t = state->hoverProgress;
    float dip = state->pressDip;

    Clay_Color circleColor = {cfg.hoverColor.r, cfg.hoverColor.g, cfg.hoverColor.b,
                              cfg.hoverColor.a * t * (1.0f - dip)};

    if (cfg.icon && cfg.tintIcon) {
        Uint8 r = Ui_LerpByte(cfg.iconColor.r, cfg.iconHoverColor.r, t);
        Uint8 g = Ui_LerpByte(cfg.iconColor.g, cfg.iconHoverColor.g, t);
        Uint8 b = Ui_LerpByte(cfg.iconColor.b, cfg.iconHoverColor.b, t);
        SDL_SetTextureColorMod(cfg.icon, r, g, b);
    }

    CLAY(cfg.buttonId, {.layout = {.sizing = {.width = CLAY_SIZING_FIXED(28), .height = CLAY_SIZING_FIXED(32)},
                                   .childAlignment = {.x = CLAY_ALIGN_X_CENTER, .y = CLAY_ALIGN_Y_CENTER}}}) {
        CLAY(cfg.circleId, {.layout = {.sizing = {.width = CLAY_SIZING_FIXED(22), .height = CLAY_SIZING_FIXED(22)},
                                       .childAlignment = {.x = CLAY_ALIGN_X_CENTER, .y = CLAY_ALIGN_Y_CENTER}},
                            .cornerRadius = CLAY_CORNER_RADIUS(11),
                            .backgroundColor = circleColor}) {
            CLAY(cfg.iconId, {.layout = {.sizing = {.width = CLAY_SIZING_FIXED(cfg.iconWidth),
                                                    .height = CLAY_SIZING_FIXED(cfg.iconHeight)}},
                              .image = {.imageData = cfg.icon}}) {
            }
        }
    }

    return clicked;
}

#endif
