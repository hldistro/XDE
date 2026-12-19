#ifndef UI_X11_ICON_H
#define UI_X11_ICON_H

#include "../common/xde_icon_lookup.h"
#include <SDL3/SDL.h>
#include <X11/Xlib.h>

SDL_Texture* Ui_LoadX11WindowIcon(Display* dpy, Window win, SDL_Renderer* renderer, XdeDesktopIconIndex** iconIndex,
                                  const char* resClass, const char* resName, int targetSize);

SDL_Texture* Ui_LoadDesktopIcon(SDL_Renderer* renderer, XdeDesktopIconIndex** iconIndex, const char* resClass,
                                const char* resName, const char* gtkAppId, int targetSize);

#endif
