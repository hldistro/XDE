#include "switch.h"

typedef struct {
    Clay_Color bgRest;
    Clay_Color bgHover;
    Clay_Color bgPress;
    Clay_Color borderRest;
    Clay_Color borderHover;
    Clay_Color borderPress;
    Clay_Color thumbColor;
} SwitchTrackPalette;

static const SwitchTrackPalette SWITCH_LIGHT_PALETTES[2] = {[0] = {.bgRest = {194, 194, 202, 255},
                                                                   .bgHover = {204, 204, 212, 255},
                                                                   .bgPress = {182, 182, 190, 255},
                                                                   .borderRest = {156, 156, 166, 255},
                                                                   .borderHover = {120, 120, 130, 255},
                                                                   .borderPress = {102, 102, 112, 255},
                                                                   .thumbColor = {255, 255, 255, 255}},
                                                            [1] = {.bgRest = {38, 38, 44, 255},
                                                                   .bgHover = {54, 54, 62, 255},
                                                                   .bgPress = {26, 26, 30, 255},
                                                                   .borderRest = {28, 28, 34, 255},
                                                                   .borderHover = {38, 38, 44, 255},
                                                                   .borderPress = {20, 20, 24, 255},
                                                                   .thumbColor = {255, 255, 255, 255}}};

static const SwitchTrackPalette SWITCH_DARK_PALETTES[2] = {
    [0] = {.bgRest = UI_DARK(BORDER), .bgHover = UI_DARK(SELECTION), .bgPress = UI_DARK(BACKGROUND),
           .borderRest = UI_DARK(BORDER), .borderHover = UI_DARK(MUTED), .borderPress = UI_DARK(TEXT),
           .thumbColor = UI_DARK(TEXT)},
    [1] = {.bgRest = UI_DARK(ACCENT), .bgHover = UI_DARK(ACCENT), .bgPress = UI_DARK(SELECTION),
           .borderRest = UI_DARK(ACCENT), .borderHover = UI_DARK(MUTED), .borderPress = UI_DARK(ACCENT),
           .thumbColor = UI_DARK(ON_ACCENT)}};

static Clay_Color Switch_ResolveStateColor(const SwitchTrackPalette* pSet, bool isBorder, float tOn, float h, float p) {
    Clay_Color offRest = isBorder ? pSet[0].borderRest : pSet[0].bgRest;
    Clay_Color offHover = isBorder ? pSet[0].borderHover : pSet[0].bgHover;
    Clay_Color offPress = isBorder ? pSet[0].borderPress : pSet[0].bgPress;

    Clay_Color onRest = isBorder ? pSet[1].borderRest : pSet[1].bgRest;
    Clay_Color onHover = isBorder ? pSet[1].borderHover : pSet[1].bgHover;
    Clay_Color onPress = isBorder ? pSet[1].borderPress : pSet[1].bgPress;

    Clay_Color offColor = Ui_LerpColor(Ui_LerpColor(offRest, offHover, h), offPress, p);
    Clay_Color onColor = Ui_LerpColor(Ui_LerpColor(onRest, onHover, h), onPress, p);
    return Ui_LerpColor(offColor, onColor, tOn);
}

bool Switch(Clay_ElementId id, SwitchState* state, UiMouseState mouse) {
    static SwitchState fallbackState = {0};
    if (!state) {
        state = &fallbackState;
    }

    if (!state->initialized) {
        state->toggleProgress = state->checked ? 1.0f : 0.0f;
        state->initialized = true;
    }

    bool hovered = Clay_PointerOver(id);
    bool toggled = Ui_UpdateClickState(hovered, &state->active, mouse) || mouse.activate;
    if (toggled) {
        state->checked = !state->checked;
    }

    float dt = Ui_ClampDt(mouse.deltaTime);
    state->toggleProgress = Ui_Damp(state->toggleProgress, state->checked ? 1.0f : 0.0f, 18.0f, dt);
    state->hoverProgress = Ui_Damp(state->hoverProgress, hovered ? 1.0f : 0.0f, 18.0f, dt);

    float pressTarget = (state->active && hovered) ? 1.0f : 0.0f;
    float pressSpeed = (pressTarget > state->pressProgress) ? 28.0f : 18.0f;
    state->pressProgress = Ui_Damp(state->pressProgress, pressTarget, pressSpeed, dt);

    float tOn = state->toggleProgress;
    float h = state->hoverProgress;
    float p = state->pressProgress;

    Clay_Color trackBg = Ui_LerpColor(Switch_ResolveStateColor(SWITCH_LIGHT_PALETTES, false, tOn, h, p),
                                      Switch_ResolveStateColor(SWITCH_DARK_PALETTES, false, tOn, h, p), mouse.theme);
    Clay_Color trackBorder = Ui_LerpColor(Switch_ResolveStateColor(SWITCH_LIGHT_PALETTES, true, tOn, h, p),
                                          Switch_ResolveStateColor(SWITCH_DARK_PALETTES, true, tOn, h, p), mouse.theme);
    Clay_Color thumbColor = Ui_LerpColor(
        Ui_LerpColor(SWITCH_LIGHT_PALETTES[0].thumbColor, SWITCH_LIGHT_PALETTES[1].thumbColor, tOn),
        Ui_LerpColor(SWITCH_DARK_PALETTES[0].thumbColor, SWITCH_DARK_PALETTES[1].thumbColor, tOn), mouse.theme);

    const float trackWidth = 42.0f;
    const float trackHeight = 24.0f;
    const float paddingX = 3.0f;
    const float baseThumb = 18.0f;
    float thumbWidth = baseThumb + 3.0f * p;
    float travel = (trackWidth - paddingX * 2.0f) - thumbWidth;
    float spacerWidth = travel * tOn;

    CLAY(id, {.layout = {.sizing = {.width = CLAY_SIZING_FIXED(trackWidth), .height = CLAY_SIZING_FIXED(trackHeight)},
                         .padding = {.left = (uint16_t)paddingX, .right = (uint16_t)paddingX},
                         .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}},
              .cornerRadius = CLAY_CORNER_RADIUS(12),
              .backgroundColor = trackBg,
              .border = {.width = {.left = 1, .right = 1, .top = 1, .bottom = 1}, .color = trackBorder}}) {
        CLAY(CLAY_ID_LOCAL("SwitchSpacer"),
             {.layout = {.sizing = {.width = CLAY_SIZING_FIXED(spacerWidth), .height = CLAY_SIZING_FIXED(1)}}}) {
        }

        CLAY(CLAY_ID_LOCAL("SwitchThumb"),
             {.layout = {.sizing = {.width = CLAY_SIZING_FIXED(thumbWidth), .height = CLAY_SIZING_FIXED(baseThumb)}},
              .cornerRadius = CLAY_CORNER_RADIUS(9),
              .backgroundColor = thumbColor}) {
        }
    }

    return toggled;
}
