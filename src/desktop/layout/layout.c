#include "layout.h"
#include "../decor/decor.h"
#include "../ewmh/ewmh.h"

/*
 * Compute the usable screen workarea, subtracting panel struts.
 * Clamps to a minimum of 128x128 pixels.
 */
DesktopRect Layout_GetWorkarea(const DesktopState* d) {
    int16_t x = (int16_t)d->strutLeft;
    int16_t y = (int16_t)d->strutTop;
    int32_t w = (int32_t)d->screen->width_in_pixels - (int32_t)d->strutLeft - (int32_t)d->strutRight;
    int32_t h = (int32_t)d->screen->height_in_pixels - (int32_t)d->strutTop - (int32_t)d->strutBottom;
    if (w < 128)
        w = 128;
    if (h < 128)
        h = 128;

    return (DesktopRect){.x = x, .y = y, .width = (uint16_t)w, .height = (uint16_t)h};
}

/*
 * Place a window within the workarea: clamp size, center if requested
 * with collision avoidance, then clamp position to stay on screen.
 */
void Layout_PlaceWindow(const DesktopState* d, DesktopClient* c, bool centerIfOrigin) {
    if (!c) {
        return;
    }
    DesktopRect wa = Layout_GetWorkarea(d);
    int bw2 = Decor_GetExtents(c).outerBorder * 2;
    int maxW = (int)wa.width - bw2;
    int maxH = (int)wa.height - bw2;
    if (maxW < 128)
        maxW = 128;
    if (maxH < 128)
        maxH = 128;

    if ((int)c->rect.width > maxW)
        c->rect.width = (uint16_t)maxW;
    if ((int)c->rect.height > maxH)
        c->rect.height = (uint16_t)maxH;
    if (c->rect.width < 120)
        c->rect.width = 120;
    if (c->rect.height < 80)
        c->rect.height = 80;

    if (centerIfOrigin) {
        int cx = wa.x + ((int)wa.width - (int)c->rect.width - bw2) / 2;
        int cy = wa.y + ((int)wa.height - (int)c->rect.height - bw2) / 2;

        
        for (int step = 0; step < 5; step++) {
            bool collides = false;
            for (DesktopClient* it = d->clients; it; it = it->next) {
                if (it != c && it->window != c->window && it->mapped && !it->minimized) {
                    int dx = (int)it->rect.x - cx;
                    int dy = (int)it->rect.y - cy;
                    if (dx >= -14 && dx <= 14 && dy >= -14 && dy <= 14) {
                        collides = true;
                        break;
                    }
                }
            }
            if (!collides) {
                break;
            }
            cx += 24;
            cy += 24;
        }
        c->rect.x = (int16_t)cx;
        c->rect.y = (int16_t)cy;
    }

    int minX = wa.x;
    int minY = wa.y;
    int maxX = wa.x + (int)wa.width - (int)c->rect.width - bw2;
    int maxY = wa.y + (int)wa.height - (int)c->rect.height - bw2;
    if (maxX < minX)
        maxX = minX;
    if (maxY < minY)
        maxY = minY;

    if (c->rect.x < minX)
        c->rect.x = (int16_t)minX;
    if (c->rect.y < minY)
        c->rect.y = (int16_t)minY;
    if (c->rect.x > maxX)
        c->rect.x = (int16_t)maxX;
    if (c->rect.y > maxY)
        c->rect.y = (int16_t)maxY;
}

DesktopRect Layout_HalfRect(const DesktopState* d, bool rightHalf) {
    DesktopRect wa = Layout_GetWorkarea(d);
    int bw2 = DESKTOP_BORDER_WIDTH * 2;
    int leftW = (int)wa.width / 2;
    int rightW = (int)wa.width - leftW;
    int h = (int)wa.height - bw2;
    if (h < 120)
        h = 120;

    if (!rightHalf) {
        return (DesktopRect){.x = wa.x,
                             .y = wa.y,
                             .width = (uint16_t)(leftW > bw2 + 64 ? leftW - bw2 : leftW),
                             .height = (uint16_t)h};
    }
    return (DesktopRect){.x = (int16_t)(wa.x + leftW),
                         .y = wa.y,
                         .width = (uint16_t)(rightW > bw2 + 64 ? rightW - bw2 : rightW),
                         .height = (uint16_t)h};
}

bool Layout_SnapRect(const DesktopState* d, int16_t rootX, int16_t rootY, DesktopRect* outRect, bool* outMaximize) {
    DesktopRect wa = Layout_GetWorkarea(d);
    if (outMaximize)
        *outMaximize = false;

    if (rootY <= wa.y + 8) {
        if (outMaximize)
            *outMaximize = true;
        return true;
    }
    if (rootX <= wa.x + 12) {
        if (outRect)
            *outRect = Layout_HalfRect(d, false);
        return true;
    }
    if (rootX >= wa.x + (int16_t)wa.width - 12) {
        if (outRect)
            *outRect = Layout_HalfRect(d, true);
        return true;
    }
    return false;
}

void Layout_Apply(DesktopState* d) {
    DesktopRect wa = Layout_GetWorkarea(d);
    Ewmh_UpdateWorkarea(d, wa);
}
