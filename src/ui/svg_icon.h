#ifndef UI_SVG_ICON_H
#define UI_SVG_ICON_H

#include "asset_path.h"
#include <SDL3/SDL.h>
#include <SDL3_image/SDL_image.h>

static inline SDL_Texture* Ui_LoadWhiteSvgTexture(SDL_Renderer* renderer, const char* path, int width, int height) {
    if (!renderer || !path || width <= 0 || height <= 0) {
        return NULL;
    }

    const int samplesPerAxis = 4;
    float scaleX = 1.0f, scaleY = 1.0f;
    SDL_GetRenderScale(renderer, &scaleX, &scaleY);
    int pixelWidth = SDL_max(1, (int)SDL_roundf(width * scaleX));
    int pixelHeight = SDL_max(1, (int)SDL_roundf(height * scaleY));

    char resolved[768];
    Ui_ResolveAssetPath(path, resolved, sizeof(resolved));

    SDL_IOStream* io = SDL_IOFromFile(resolved, "rb");
    if (!io) {
        SDL_LogError(SDL_LOG_CATEGORY_ERROR, "Failed to open SVG '%s': %s", path, SDL_GetError());
        return NULL;
    }

    SDL_Surface* raster = IMG_LoadSizedSVG_IO(io, pixelWidth * samplesPerAxis, pixelHeight * samplesPerAxis);
    SDL_CloseIO(io);
    if (!raster) {
        SDL_LogError(SDL_LOG_CATEGORY_ERROR, "Failed to load SVG '%s': %s", path, SDL_GetError());
        return NULL;
    }
    if (raster->w != pixelWidth * samplesPerAxis || raster->h != pixelHeight * samplesPerAxis) {
        SDL_Surface* resized = SDL_ScaleSurface(raster, pixelWidth * samplesPerAxis, pixelHeight * samplesPerAxis,
                                               SDL_SCALEMODE_LINEAR);
        SDL_DestroySurface(raster);
        raster = resized;
        if (!raster) {
            return NULL;
        }
    }

    SDL_Surface* rgba = SDL_ConvertSurface(raster, SDL_PIXELFORMAT_RGBA32);
    SDL_DestroySurface(raster);
    if (!rgba) {
        return NULL;
    }
    SDL_Surface* surface = SDL_CreateSurface(pixelWidth, pixelHeight, SDL_PIXELFORMAT_RGBA32);
    if (!surface) {
        SDL_DestroySurface(rgba);
        return NULL;
    }

    /* Average all SVG samples covered by each output pixel. Keep the mask white for tinting. */
    const int sampleCount = samplesPerAxis * samplesPerAxis;
    for (int y = 0; y < pixelHeight; y++) {
        Uint8* dst = (Uint8*)surface->pixels + y * surface->pitch;
        for (int x = 0; x < pixelWidth; x++, dst += 4) {
            int alpha = 0;
            for (int sy = 0; sy < samplesPerAxis; sy++) {
                const Uint8* src = (const Uint8*)rgba->pixels + (y * samplesPerAxis + sy) * rgba->pitch;
                src += x * samplesPerAxis * 4;
                for (int sx = 0; sx < samplesPerAxis; sx++) {
                    alpha += src[sx * 4 + 3];
                }
            }
            dst[0] = dst[1] = dst[2] = 255;
            dst[3] = (Uint8)((alpha + sampleCount / 2) / sampleCount);
        }
    }
    SDL_DestroySurface(rgba);

    SDL_Texture* texture = SDL_CreateTextureFromSurface(renderer, surface);
    SDL_DestroySurface(surface);
    if (!texture) {
        SDL_LogError(SDL_LOG_CATEGORY_ERROR, "Failed to create texture from SVG '%s': %s", path, SDL_GetError());
        return NULL;
    }

    SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_BLEND);
    SDL_SetTextureScaleMode(texture, SDL_SCALEMODE_LINEAR);
    return texture;
}

#endif
