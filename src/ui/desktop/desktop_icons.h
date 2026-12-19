#ifndef XDE_DESKTOP_ICONS_H
#define XDE_DESKTOP_ICONS_H

#include "desktop_fs.h"
#include <SDL3/SDL.h>

typedef struct DesktopIconCache DesktopIconCache;

DesktopIconCache* DesktopIcons_CreateCache(SDL_Renderer* renderer);
void DesktopIcons_DestroyCache(DesktopIconCache* cache);
void DesktopIcons_ResolveAll(DesktopIconCache* cache, DesktopFsState* fs, int targetSize);

#endif
