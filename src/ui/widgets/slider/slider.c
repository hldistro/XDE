#include "slider.h"
#include <SDL3/SDL.h>

static float Slider_Clamp01(float v) {
    if (v < 0.0f)
        return 0.0f;
    if (v > 1.0f)
        return 1.0f;
    return v;
}

bool Slider(Clay_ElementId id, float width, SliderState* state, UiMouseState mouse) {
    static SliderState fallbackState = {.value = 0.5f};
    if (!state) {
        state = &fallbackState;
    }

    state->value = Slider_Clamp01(state->value);

    const float thumbSize = 14.0f;
    const float trackHeight = 6.0f;
    const float hitHeight = 22.0f;

    bool hovered = Clay_PointerOver(id);
    if (hovered && mouse.pressed) {
        state->dragging = true;
    }
    bool changed = false;
    if (mouse.adjust) {
        float adjusted = Slider_Clamp01(state->value + mouse.adjust * 0.05f);
        changed = adjusted != state->value;
        state->value = adjusted;
    }
    Clay_ElementData elemData = Clay_GetElementData(id);
    if (state->dragging && (mouse.down || mouse.released) && mouse.x >= 0.0f && elemData.found &&
        elemData.boundingBox.width > thumbSize) {
        float usableW = elemData.boundingBox.width - thumbSize;
        float norm = Slider_Clamp01((mouse.x - elemData.boundingBox.x - thumbSize * 0.5f) / usableW);
        if (SDL_fabsf(norm - state->value) > 0.001f) {
            state->value = norm;
            changed = true;
        }
    }
    if (mouse.released || !mouse.down) {
        state->dragging = false;
    }

    float dt = Ui_ClampDt(mouse.deltaTime);
    state->hoverProgress = Ui_Damp(state->hoverProgress, (hovered || state->dragging) ? 1.0f : 0.0f, 18.0f, dt);
    state->dragProgress = Ui_Damp(state->dragProgress, state->dragging ? 1.0f : 0.0f, 24.0f, dt);

    float h = state->hoverProgress;
    float d = state->dragProgress;

    Clay_Color trackBg = Ui_LerpColor((Clay_Color){194, 194, 204, 255}, UI_DARK(BORDER), mouse.theme);
    Clay_Color fillRest = Ui_LerpColor((Clay_Color){42, 42, 50, 255}, UI_DARK(ACCENT), mouse.theme);
    Clay_Color fillHover = Ui_LerpColor((Clay_Color){24, 24, 30, 255}, Ui_LerpColor(UI_DARK(ACCENT), UI_DARK(TEXT), .16f), mouse.theme);
    Clay_Color fillBg = Ui_LerpColor(fillRest, fillHover, h);

    Clay_Color thumbBg = Ui_LerpColor((Clay_Color){255, 255, 255, 255}, UI_DARK(ON_ACCENT), mouse.theme);
    Clay_Color thumbBorder =
        Ui_LerpColor((Clay_Color){120, 120, 132, 255}, UI_DARK(BORDER), mouse.theme);
    thumbBorder = Ui_LerpColor(thumbBorder, fillBg, d);
    int borderWidth = mouse.keyboardFocused ? 2 : 1;
    if (mouse.keyboardFocused) {
        thumbBorder = Ui_LerpColor((Clay_Color){14, 91, 135, 255}, Ui_DarkInk(UI_DARK(ACCENT)), mouse.theme);
    }

    float activeThumbSize = thumbSize + 2.0f * d;
    float travel = width - thumbSize;
    float thumbX = travel * state->value + (thumbSize - activeThumbSize) * 0.5f;
    float fillW = travel * state->value + thumbSize * 0.5f;

    CLAY(id, {.layout = {.sizing = {.width = CLAY_SIZING_FIXED(width), .height = CLAY_SIZING_FIXED(hitHeight)},
                         .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
        CLAY(CLAY_ID_LOCAL("SliderTrack"),
             {.layout = {.sizing = {.width = CLAY_SIZING_FIXED(width), .height = CLAY_SIZING_FIXED(trackHeight)},
                         .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}},
              .cornerRadius = CLAY_CORNER_RADIUS(3),
              .backgroundColor = trackBg}) {
            CLAY(CLAY_ID_LOCAL("SliderFill"),
                 {.layout = {.sizing = {.width = CLAY_SIZING_FIXED(fillW), .height = CLAY_SIZING_FIXED(trackHeight)}},
                  .cornerRadius = CLAY_CORNER_RADIUS(3),
                  .backgroundColor = fillBg}) {
            }
        }

        CLAY(CLAY_ID_LOCAL("SliderThumb"),
             {.layout = {.sizing = {.width = CLAY_SIZING_FIXED(activeThumbSize),
                                    .height = CLAY_SIZING_FIXED(activeThumbSize)}},
              .floating = {.attachTo = CLAY_ATTACH_TO_PARENT,
                           .attachPoints = {.element = CLAY_ATTACH_POINT_LEFT_CENTER,
                                            .parent = CLAY_ATTACH_POINT_LEFT_CENTER},
                           .offset = {thumbX, 0.0f},
                           .pointerCaptureMode = CLAY_POINTER_CAPTURE_MODE_PASSTHROUGH},
              .cornerRadius = CLAY_CORNER_RADIUS(activeThumbSize * 0.5f),
              .backgroundColor = thumbBg,
              .border = {.width = {borderWidth, borderWidth, borderWidth, borderWidth}, .color = thumbBorder}}) {
        }
    }

    return changed;
}
