#ifndef DESKTOP_LAYOUT_H
#define DESKTOP_LAYOUT_H

#include "../core/desktop.h"

DesktopRect Layout_GetWorkarea(const DesktopState* d);
void Layout_PlaceWindow(const DesktopState* d, DesktopClient* c, bool centerIfOrigin);
bool Layout_SnapRect(const DesktopState* d, int16_t rootX, int16_t rootY, DesktopRect* outRect, bool* outMaximize);
DesktopRect Layout_HalfRect(const DesktopState* d, bool rightHalf);
void Layout_Apply(DesktopState* d);

#endif
