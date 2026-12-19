#ifndef XDE_WALLPAPER_COLORS_H
#define XDE_WALLPAPER_COLORS_H

#include "common/xde_ipc.h"
#include "widgets/ui_common.h"

/* The desktop and the settings preview use the same gradient endpoints. */
static inline void Ui_WallpaperColors(int mode, float theme, Clay_Color* top, Clay_Color* bottom) {
    static const Clay_Color light[][2] = {
        {{42, 62, 82, 255}, {60, 86, 112, 255}}, {{28, 78, 120, 255}, {68, 148, 182, 255}},
        {{132, 68, 118, 255}, {222, 124, 92, 255}}, {{36, 78, 66, 255}, {72, 124, 96, 255}},
        {{228, 232, 238, 255}, {228, 232, 238, 255}},
    };
    Clay_Color start = UI_DARK(BACKGROUND), end = UI_DARK(SURFACE);
    switch (mode) {
    case XDE_WP_OCEAN:
        end = Ui_LerpColor(start, UI_DARK(ACCENT), 0.7f);
        break;
    case XDE_WP_SUNSET:
        end = Ui_LerpColor(start, UI_DARK(DANGER), 0.6f);
        break;
    case XDE_WP_FOREST:
        start = Ui_LerpColor(start, UI_DARK(ACCENT), 0.16f);
        end = Ui_LerpColor(UI_DARK(SELECTION), UI_DARK(ACCENT), 0.35f);
        break;
    case XDE_WP_MINIMAL:
        end = start;
        break;
    default:
        mode = XDE_WP_DEFAULT;
        break;
    }
    *top = Ui_LerpColor(light[mode][0], start, theme);
    *bottom = Ui_LerpColor(light[mode][1], end, theme);
}

#endif
