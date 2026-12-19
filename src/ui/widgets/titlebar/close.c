#include "close.h"

bool CloseButton(TitlebarMouseState mouse, SDL_Texture* icon) {
    static TitlebarButtonState state = {0};

    return TitlebarButton_Icon(
        (TitlebarButtonConfig){
            .buttonId = CLAY_ID("BtnClose"),
            .circleId = CLAY_ID("CloseCircle"),
            .iconId = CLAY_ID("CloseIcon"),
            .iconWidth = 10.0f,
            .iconHeight = 10.0f,
            .hoverColor = Ui_LerpColor(TITLEBAR_HOVER_CIRCLE_LIGHT, UI_DARK(DANGER), mouse.theme),
            .icon = icon,
            .tintIcon = true,
            .iconColor = Ui_LerpColor((Clay_Color){130, 130, 138, 255}, UI_DARK(MUTED), mouse.theme),
            .iconHoverColor = Ui_LerpColor((Clay_Color){232, 17, 35, 255}, UI_DARK(ON_ACCENT), mouse.theme)},
        &state, mouse);
}
