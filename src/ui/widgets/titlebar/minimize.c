#include "minimize.h"

bool MinimizeButton(TitlebarMouseState mouse, SDL_Texture* icon) {
    static TitlebarButtonState state = {0};
    Clay_Color iconColor = Ui_LerpColor((Clay_Color){40, 40, 45, 255}, UI_DARK(TEXT), mouse.theme);

    return TitlebarButton_Icon(
        (TitlebarButtonConfig){.buttonId = CLAY_ID("BtnMinimize"),
                               .circleId = CLAY_ID("MinCircle"),
                               .iconId = CLAY_ID("MinIcon"),
                               .iconWidth = 10.0f,
                               .iconHeight = 2.0f,
                               .hoverColor =
                                   Ui_LerpColor(TITLEBAR_HOVER_CIRCLE_LIGHT, TITLEBAR_HOVER_CIRCLE_DARK, mouse.theme),
                               .icon = icon,
                               .tintIcon = true,
                               .iconColor = iconColor,
                               .iconHoverColor = iconColor},
        &state, mouse);
}
