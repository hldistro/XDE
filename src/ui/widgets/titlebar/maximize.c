#include "maximize.h"

bool MaximizeButton(TitlebarMouseState mouse, SDL_Texture* icon) {
    static TitlebarButtonState state = {0};
    Clay_Color iconColor = Ui_LerpColor((Clay_Color){40, 40, 45, 255}, UI_DARK(TEXT), mouse.theme);

    return TitlebarButton_Icon(
        (TitlebarButtonConfig){.buttonId = CLAY_ID("BtnMaximize"),
                               .circleId = CLAY_ID("MaxCircle"),
                               .iconId = CLAY_ID("MaxIcon"),
                               .iconWidth = 10.0f,
                               .iconHeight = 10.0f,
                               .hoverColor =
                                   Ui_LerpColor(TITLEBAR_HOVER_CIRCLE_LIGHT, TITLEBAR_HOVER_CIRCLE_DARK, mouse.theme),
                               .icon = icon,
                               .tintIcon = true,
                               .iconColor = iconColor,
                               .iconHoverColor = iconColor},
        &state, mouse);
}
