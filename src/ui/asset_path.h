#ifndef UI_ASSET_PATH_H
#define UI_ASSET_PATH_H

#include <SDL3/SDL.h>
#include <stdio.h>

static inline void Ui_ResolveAssetPath(const char* relPath, char* out, size_t outSize) {
    if (!relPath || !out || outSize == 0) {
        return;
    }
    if (SDL_GetPathInfo(relPath, NULL)) {
        snprintf(out, outSize, "%s", relPath);
        return;
    }

    const char* base = SDL_GetBasePath();
    if (base) {
        char candidate[768];
        snprintf(candidate, sizeof(candidate), "%s../share/xde/%s", base, relPath);
        if (SDL_GetPathInfo(candidate, NULL)) {
            snprintf(out, outSize, "%s", candidate);
            return;
        }
        snprintf(candidate, sizeof(candidate), "%s../../%s", base, relPath);
        if (SDL_GetPathInfo(candidate, NULL)) {
            snprintf(out, outSize, "%s", candidate);
            return;
        }
        snprintf(candidate, sizeof(candidate), "%s../%s", base, relPath);
        if (SDL_GetPathInfo(candidate, NULL)) {
            snprintf(out, outSize, "%s", candidate);
            return;
        }
    }

    snprintf(out, outSize, "%s", relPath);
}

#endif
