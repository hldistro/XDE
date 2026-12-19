#include "button.h"
#include "../../fonts.h"

typedef struct {
    Clay_Color bgRest;
    Clay_Color bgHover;
    Clay_Color bgPress;
    Clay_Color borderRest;
    Clay_Color borderHover;
    Clay_Color borderPress;
    Clay_Color textRest;
    Clay_Color textHover;
    Clay_Color textPress;
} ButtonPalette;

static const ButtonPalette BUTTON_LIGHT_PALETTES[BUTTON_VARIANT_COUNT] = {
    [BUTTON_VARIANT_OUTLINE] = {.bgRest = {255, 255, 255, 0},
                                .bgHover = {255, 255, 255, 140},
                                .bgPress = {190, 190, 198, 180},
                                .borderRest = {138, 138, 148, 255},
                                .borderHover = {72, 72, 82, 255},
                                .borderPress = {54, 54, 62, 255},
                                .textRest = {34, 34, 40, 255},
                                .textHover = {20, 20, 24, 255},
                                .textPress = {20, 20, 24, 255}},
    [BUTTON_VARIANT_SURFACE] = {.bgRest = {246, 246, 249, 255},
                                .bgHover = {255, 255, 255, 255},
                                .bgPress = {226, 226, 232, 255},
                                .borderRest = {184, 184, 194, 255},
                                .borderHover = {128, 128, 138, 255},
                                .borderPress = {104, 104, 114, 255},
                                .textRest = {28, 28, 34, 255},
                                .textHover = {18, 18, 22, 255},
                                .textPress = {18, 18, 22, 255}},
    [BUTTON_VARIANT_DARK] = {.bgRest = {38, 38, 44, 255},
                             .bgHover = {54, 54, 62, 255},
                             .bgPress = {26, 26, 30, 255},
                             .borderRest = {28, 28, 34, 255},
                             .borderHover = {38, 38, 44, 255},
                             .borderPress = {20, 20, 24, 255},
                             .textRest = {248, 248, 250, 255},
                             .textHover = {255, 255, 255, 255},
                             .textPress = {235, 235, 240, 255}}};

static const ButtonPalette BUTTON_DARK_PALETTES[BUTTON_VARIANT_COUNT] = {
    [BUTTON_VARIANT_OUTLINE] = {
        .bgRest = UI_DARK_ALPHA(SELECTION, 0), .bgHover = UI_DARK(SELECTION), .bgPress = UI_DARK(BACKGROUND),
        .borderRest = UI_DARK(BORDER), .borderHover = UI_DARK(MUTED), .borderPress = UI_DARK(ACCENT),
        .textRest = UI_DARK(TEXT), .textHover = UI_DARK(TEXT), .textPress = UI_DARK(TEXT)},
    [BUTTON_VARIANT_SURFACE] = {
        .bgRest = UI_DARK(RAISED), .bgHover = UI_DARK(SELECTION), .bgPress = UI_DARK(BACKGROUND),
        .borderRest = UI_DARK(BORDER), .borderHover = UI_DARK(MUTED), .borderPress = UI_DARK(ACCENT),
        .textRest = UI_DARK(TEXT), .textHover = UI_DARK(TEXT), .textPress = UI_DARK(TEXT)},
    [BUTTON_VARIANT_DARK] = {
        .bgRest = UI_DARK(ACCENT), .bgHover = UI_DARK(ACCENT), .bgPress = UI_DARK(SELECTION),
        .borderRest = UI_DARK(ACCENT), .borderHover = UI_DARK(MUTED), .borderPress = UI_DARK(ACCENT),
        .textRest = UI_DARK(ON_ACCENT), .textHover = UI_DARK(ON_ACCENT), .textPress = UI_DARK(TEXT)}};

static Clay_Color Button_ResolveColor(Clay_Color rest, Clay_Color hover, Clay_Color press, float h, float p) {
    Clay_Color hoveredColor = Ui_LerpColor(rest, hover, h);
    return Ui_LerpColor(hoveredColor, press, p);
}

static Clay_Color Button_ThemedColor(Clay_Color lRest, Clay_Color lHover, Clay_Color lPress, Clay_Color dRest,
                                     Clay_Color dHover, Clay_Color dPress, float theme, float h, float p) {
    Clay_Color light = Button_ResolveColor(lRest, lHover, lPress, h, p);
    Clay_Color dark = Button_ResolveColor(dRest, dHover, dPress, h, p);
    return Ui_LerpColor(light, dark, theme);
}

bool Button(Clay_ElementId id, Clay_String label, ButtonVariant variant, ButtonState* state, UiMouseState mouse) {
    static ButtonState fallbackState = {0};
    if (!state) {
        state = &fallbackState;
    }
    if (variant < 0 || variant >= BUTTON_VARIANT_COUNT) {
        variant = BUTTON_VARIANT_OUTLINE;
    }

    const ButtonPalette* light = &BUTTON_LIGHT_PALETTES[variant];
    const ButtonPalette* dark = &BUTTON_DARK_PALETTES[variant];

    bool hovered = Clay_PointerOver(id);
    bool clicked = Ui_UpdateClickState(hovered, &state->active, mouse) || mouse.activate;
    float dt = Ui_ClampDt(mouse.deltaTime);

    state->hoverProgress = Ui_Damp(state->hoverProgress, hovered ? 1.0f : 0.0f, 18.0f, dt);
    float pressTarget = (state->active && hovered) ? 1.0f : 0.0f;
    float pressSpeed = (pressTarget > state->pressProgress) ? 28.0f : 18.0f;
    state->pressProgress = Ui_Damp(state->pressProgress, pressTarget, pressSpeed, dt);

    float h = state->hoverProgress;
    float p = state->pressProgress;

    Clay_Color bgColor = Button_ThemedColor(light->bgRest, light->bgHover, light->bgPress, dark->bgRest, dark->bgHover,
                                            dark->bgPress, mouse.theme, h, p);
    Clay_Color borderColor =
        Button_ThemedColor(light->borderRest, light->borderHover, light->borderPress, dark->borderRest,
                           dark->borderHover, dark->borderPress, mouse.theme, h, p);
    Clay_Color textColor = Button_ThemedColor(light->textRest, light->textHover, light->textPress, dark->textRest,
                                              dark->textHover, dark->textPress, mouse.theme, h, p);
    int borderWidth = mouse.keyboardFocused ? 2 : 1;
    if (mouse.keyboardFocused) {
        borderColor = Ui_LerpColor((Clay_Color){14, 91, 135, 255}, Ui_DarkInk(UI_DARK(ACCENT)), mouse.theme);
    }

    CLAY(id, {.layout = {.padding = {.left = 18, .right = 18, .top = 9, .bottom = 9},
                         .childAlignment = {.x = CLAY_ALIGN_X_CENTER, .y = CLAY_ALIGN_Y_CENTER}},
              .cornerRadius = CLAY_CORNER_RADIUS(8),
              .backgroundColor = bgColor,
              .border = {.width = {borderWidth, borderWidth, borderWidth, borderWidth}, .color = borderColor}}) {
        CLAY_TEXT(label, CLAY_TEXT_CONFIG({.fontId = FONT_ID_GOOGLE_SANS, .fontSize = 14, .textColor = textColor}));
    }

    return clicked;
}
