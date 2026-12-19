#ifndef XDE_PANEL_LAYER_H
#define XDE_PANEL_LAYER_H

#include "../../common/xde_ipc.h"
#include <SDL3/SDL.h>
#include <X11/Xatom.h>
#include <X11/Xlib.h>

static inline void PanelLayer_ConfigureWindow(SDL_Window* window, bool glass) {
    if (!window)
        return;
    SDL_PropertiesID props = SDL_GetWindowProperties(window);
    Display* display = (Display*)SDL_GetPointerProperty(props, SDL_PROP_WINDOW_X11_DISPLAY_POINTER, NULL);
    Window xid = (Window)SDL_GetNumberProperty(props, SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0);
    if (!display || !xid)
        return;

    // Do not blur the entire rectangular backing surface of a transparent popup.
    unsigned long glassSurface = glass ? 1 : 0;
    XChangeProperty(display, xid, XInternAtom(display, XDE_PANEL_GLASS_ATOM, False), XA_CARDINAL, 32,
                    PropModeReplace, (unsigned char*)&glassSurface, 1);
    Atom typeProperty = XInternAtom(display, "_NET_WM_WINDOW_TYPE", False);
    Atom dockType = XInternAtom(display, "_NET_WM_WINDOW_TYPE_DOCK", False);
    XChangeProperty(display, xid, typeProperty, XA_ATOM, 32, PropModeReplace, (unsigned char*)&dockType, 1);

    Atom stateProperty = XInternAtom(display, "_NET_WM_STATE", False);
    Atom states[] = {XInternAtom(display, "_NET_WM_STATE_ABOVE", False),
                     XInternAtom(display, "_NET_WM_STATE_SKIP_TASKBAR", False),
                     XInternAtom(display, "_NET_WM_STATE_SKIP_PAGER", False)};
    XChangeProperty(display, xid, stateProperty, XA_ATOM, 32, PropModeReplace, (unsigned char*)states, 3);
    XFlush(display);
}

static inline void PanelLayer_SetupWindow(SDL_Window* window) { PanelLayer_ConfigureWindow(window, true); }
#endif
