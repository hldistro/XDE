#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE

#include "x11_icon.h"
#include <SDL3_image/SDL_image.h>
#include <X11/Xatom.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

static bool g_x11IconErr = false;

static int Ui_X11IconErrorHandler(Display* dpy, XErrorEvent* ev) {
    (void)dpy;
    (void)ev;
    g_x11IconErr = true;
    return 0;
}

static SDL_Texture* Ui_LoadColorIconFile(SDL_Renderer* renderer, const char* path, int targetSize) {
    if (!renderer || !path || !path[0] || access(path, R_OK) != 0) {
        return NULL;
    }
    size_t len = strlen(path);
    SDL_Surface* surface = NULL;
    if (len >= 4 && strcasecmp(path + len - 4, ".svg") == 0) {
        SDL_IOStream* io = SDL_IOFromFile(path, "rb");
        if (io) {
            surface = IMG_LoadSizedSVG_IO(io, targetSize * 2, targetSize * 2);
            SDL_CloseIO(io);
        }
    } else {
        surface = IMG_Load(path);
    }
    if (!surface) {
        return NULL;
    }
    SDL_Texture* tex = SDL_CreateTextureFromSurface(renderer, surface);
    SDL_DestroySurface(surface);
    if (tex) {
        SDL_SetTextureScaleMode(tex, SDL_SCALEMODE_LINEAR);
        SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
    }
    return tex;
}

static SDL_Texture* Ui_LoadNetWmIcon(Display* dpy, Window win, Atom atomNetWmIcon, SDL_Renderer* renderer,
                                     int targetSize) {
    if (!dpy || !renderer || atomNetWmIcon == None) {
        return NULL;
    }

    Atom actualType = None;
    int actualFormat = 0;
    unsigned long nitems = 0, bytesAfter = 0;
    unsigned char* data = NULL;

    g_x11IconErr = false;
    int status = XGetWindowProperty(dpy, win, atomNetWmIcon, 0, 1024 * 1024, False, XA_CARDINAL, &actualType,
                                    &actualFormat, &nitems, &bytesAfter, &data);
    if (g_x11IconErr || status != Success || !data || actualFormat != 32 || nitems < 3) {
        if (data)
            XFree(data);
        return NULL;
    }

    unsigned long* cards = (unsigned long*)data;
    unsigned long bestIdx = 0;
    unsigned long bestW = 0;
    unsigned long bestH = 0;
    bool found = false;
    const unsigned long preferred = (unsigned long)(targetSize * 2);

    unsigned long idx = 0;
    while (idx + 2 < nitems) {
        unsigned long w = cards[idx];
        unsigned long h = cards[idx + 1];
        if (w == 0 || h == 0 || w > 512 || h > 512 || idx + 2 + w * h > nitems) {
            break;
        }
        if (!found) {
            found = true;
            bestIdx = idx;
            bestW = w;
            bestH = h;
        } else {
            bool bestMeets = (bestW >= preferred && bestH >= preferred);
            bool curMeets = (w >= preferred && h >= preferred);
            if (curMeets && (!bestMeets || w < bestW)) {
                bestIdx = idx;
                bestW = w;
                bestH = h;
            } else if (!bestMeets && w > bestW) {
                bestIdx = idx;
                bestW = w;
                bestH = h;
            }
        }
        idx += 2 + w * h;
    }

    SDL_Texture* tex = NULL;
    if (found && bestW > 0 && bestH > 0) {
        size_t pixelCount = (size_t)bestW * (size_t)bestH;
        uint32_t* pixels = malloc(pixelCount * sizeof(uint32_t));
        if (pixels) {
            for (size_t i = 0; i < pixelCount; i++) {
                pixels[i] = (uint32_t)cards[bestIdx + 2 + i];
            }
            SDL_Surface* surf =
                SDL_CreateSurfaceFrom((int)bestW, (int)bestH, SDL_PIXELFORMAT_ARGB8888, pixels, (int)bestW * 4);
            if (surf) {
                tex = SDL_CreateTextureFromSurface(renderer, surf);
                SDL_DestroySurface(surf);
                if (tex) {
                    SDL_SetTextureScaleMode(tex, SDL_SCALEMODE_LINEAR);
                    SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
                }
            }
            free(pixels);
        }
    }

    XFree(data);
    return tex;
}

SDL_Texture* Ui_LoadX11WindowIcon(Display* dpy, Window win, SDL_Renderer* renderer, XdeDesktopIconIndex** iconIndex,
                                  const char* resClass, const char* resName, int targetSize) {
    if (!dpy || win == None || !renderer || targetSize <= 0) {
        return NULL;
    }

    Atom atomNetWmIcon = XInternAtom(dpy, "_NET_WM_ICON", False);
    Atom atomGtkAppId = XInternAtom(dpy, "_GTK_APPLICATION_ID", False);

    int (*prevHandler)(Display*, XErrorEvent*) = XSetErrorHandler(Ui_X11IconErrorHandler);
    SDL_Texture* tex = Ui_LoadNetWmIcon(dpy, win, atomNetWmIcon, renderer, targetSize);
    if (!tex && iconIndex) {
        char gtkAppId[128] = {0};
        if (atomGtkAppId != None) {
            Atom actualType = None;
            int actualFormat = 0;
            unsigned long nitems = 0, bytesAfter = 0;
            unsigned char* data = NULL;
            g_x11IconErr = false;
            if (XGetWindowProperty(dpy, win, atomGtkAppId, 0, 128, False, AnyPropertyType, &actualType, &actualFormat,
                                   &nitems, &bytesAfter, &data) == Success &&
                data) {
                if (!g_x11IconErr && nitems > 0) {
                    SDL_strlcpy(gtkAppId, (const char*)data, sizeof(gtkAppId));
                }
                XFree(data);
            }
        }

        tex = Ui_LoadDesktopIcon(renderer, iconIndex, resClass, resName, gtkAppId, targetSize);
    }
    XSetErrorHandler(prevHandler);
    return tex;
}

SDL_Texture* Ui_LoadDesktopIcon(SDL_Renderer* renderer, XdeDesktopIconIndex** iconIndex, const char* resClass,
                                const char* resName, const char* gtkAppId, int targetSize) {
    if (!renderer || !iconIndex || targetSize <= 0) {
        return NULL;
    }
    if (!*iconIndex) {
        *iconIndex = XdeIconLookup_CreateIndex();
    }
    char iconPath[1024] = {0};
    if (XdeIconLookup_FindFile(*iconIndex, resClass, resName, gtkAppId, true, iconPath, sizeof(iconPath))) {
        return Ui_LoadColorIconFile(renderer, iconPath, targetSize);
    }
    return NULL;
}
