#ifndef DESKTOP_EWMH_H
#define DESKTOP_EWMH_H

#include "../core/desktop.h"

bool Ewmh_Init(DesktopState* d);
void Ewmh_Cleanup(DesktopState* d);
bool Ewmh_ShouldManageWindow(DesktopState* d, xcb_window_t win, bool* outFloating);
bool Ewmh_IsDesktopWindow(DesktopState* d, xcb_window_t win);
void Ewmh_UpdateClientList(DesktopState* d);
void Ewmh_UpdateActiveWindow(DesktopState* d, xcb_window_t win);
void Ewmh_UpdateWorkarea(DesktopState* d, DesktopRect area);
void Ewmh_SetClientDesktop(DesktopState* d, xcb_window_t win, uint32_t desktop);
void Ewmh_SetClientFullscreen(DesktopState* d, xcb_window_t win, bool fullscreen);
void Ewmh_SetClientAllowedActions(DesktopState* d, xcb_window_t win);
void Ewmh_UpdateClientState(DesktopState* d, const DesktopClient* c);

#endif
