#ifndef DESKTOP_CLIENT_H
#define DESKTOP_CLIENT_H

#include "../core/desktop.h"

xcb_window_t Client_TopWindow(const DesktopClient* c);
DesktopClient* Client_Find(const DesktopState* d, xcb_window_t win);
DesktopClient* Client_FindByFrame(const DesktopState* d, xcb_window_t frame);
DesktopClient* Client_FindAny(const DesktopState* d, xcb_window_t win);
DesktopClient* Client_Add(DesktopState* d, xcb_window_t win, DesktopRect geom, bool floating);
void Client_Remove(DesktopState* d, DesktopClient* c, bool reparentToRoot);
void Client_UpdateDecorations(DesktopState* d, DesktopClient* c);
uint16_t Client_MinHeight(const DesktopClient* c);
void Client_MoveResize(DesktopState* d, DesktopClient* c, DesktopRect rect);
void Client_SendConfigureNotify(DesktopState* d, const DesktopClient* c);
void Client_SetMapped(DesktopState* d, DesktopClient* c, bool mapped);
void Client_Focus(DesktopState* d, DesktopClient* c);
void Client_FocusNext(DesktopState* d, int direction);
void Client_Close(DesktopState* d, DesktopClient* c);
void Client_SetFullscreen(DesktopState* d, DesktopClient* c, bool fullscreen);
void Client_ToggleFloating(DesktopState* d, DesktopClient* c);
void Client_SetMaximizedAxes(DesktopState* d, DesktopClient* c, bool horz, bool vert);
void Client_SetMaximized(DesktopState* d, DesktopClient* c, bool maximized);
void Client_ToggleMaximize(DesktopState* d, DesktopClient* c);
void Client_ToggleShade(DesktopState* d, DesktopClient* c);
void Client_SetMinimized(DesktopState* d, DesktopClient* c, bool minimized);
void Client_ToggleShowDesktop(DesktopState* d);
void Client_RefreshAllDecor(DesktopState* d);

#endif
