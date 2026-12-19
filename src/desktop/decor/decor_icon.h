#ifndef DESKTOP_DECOR_ICON_H
#define DESKTOP_DECOR_ICON_H

#include "../core/desktop.h"
#include <cairo/cairo.h>

cairo_surface_t* DecorIcon_LoadForWindow(DesktopState* d, DesktopClient* c, int targetSize);
void DecorIcon_Cleanup(void);

#endif
