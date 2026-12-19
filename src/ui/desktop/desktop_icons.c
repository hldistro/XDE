#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE

#include "desktop_icons.h"
#include "../../common/xde_icon_lookup.h"
#include <SDL3_image/SDL_image.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define ICON_CACHE_MAX 256

typedef struct {
    char key[1088];
    SDL_Texture* tex;
    int w;
    int h;
} IconCacheEntry;

struct DesktopIconCache {
    SDL_Renderer* renderer;
    XdeDesktopIconIndex* appIndex;
    IconCacheEntry entries[ICON_CACHE_MAX];
    int count;
    SDL_Texture* uncached[DESKTOP_MAX_ITEMS];
    int uncachedCount;
    SDL_Texture* fallbackFolder;
    SDL_Texture* fallbackFile;
    SDL_Texture* fallbackExec;
    SDL_Texture* fallbackLink;
};

static bool Icons_HasExt(const char* name, const char* ext) {
    size_t n = strlen(name);
    size_t e = strlen(ext);
    return n > e && strcasecmp(name + n - e, ext) == 0;
}

static void Icons_FillRoundedSurfaceRect(SDL_Surface* surf, int x0, int y0, int w, int h, int radius, Uint8 r, Uint8 g,
                                         Uint8 b, Uint8 a) {
    int x1 = x0 + w - 1;
    int y1 = y0 + h - 1;
    for (int y = y0; y <= y1; y++) {
        for (int x = x0; x <= x1; x++) {
            int dx = 0;
            int dy = 0;
            if (x < x0 + radius && y < y0 + radius) {
                dx = x0 + radius - x;
                dy = y0 + radius - y;
            } else if (x > x1 - radius && y < y0 + radius) {
                dx = x - (x1 - radius);
                dy = y0 + radius - y;
            } else if (x < x0 + radius && y > y1 - radius) {
                dx = x0 + radius - x;
                dy = y - (y1 - radius);
            } else if (x > x1 - radius && y > y1 - radius) {
                dx = x - (x1 - radius);
                dy = y - (y1 - radius);
            }
            if (dx * dx + dy * dy <= radius * radius) {
                SDL_WriteSurfacePixel(surf, x, y, r, g, b, a);
            }
        }
    }
}

static SDL_Texture* Icons_BuildFallbackFolder(SDL_Renderer* r) {
    SDL_Surface* s = SDL_CreateSurface(96, 96, SDL_PIXELFORMAT_ARGB8888);
    if (!s) {
        return NULL;
    }
    SDL_FillSurfaceRect(s, NULL, 0);
    Icons_FillRoundedSurfaceRect(s, 10, 18, 34, 18, 6, 72, 148, 212, 255);
    Icons_FillRoundedSurfaceRect(s, 10, 26, 76, 54, 8, 92, 174, 238, 255);
    Icons_FillRoundedSurfaceRect(s, 14, 34, 68, 42, 6, 114, 190, 246, 255);
    SDL_Texture* tex = SDL_CreateTextureFromSurface(r, s);
    SDL_DestroySurface(s);
    if (tex) {
        SDL_SetTextureScaleMode(tex, SDL_SCALEMODE_LINEAR);
        SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
    }
    return tex;
}

static SDL_Texture* Icons_BuildFallbackFile(SDL_Renderer* r, Uint8 accentR, Uint8 accentG, Uint8 accentB) {
    SDL_Surface* s = SDL_CreateSurface(96, 96, SDL_PIXELFORMAT_ARGB8888);
    if (!s) {
        return NULL;
    }
    SDL_FillSurfaceRect(s, NULL, 0);
    Icons_FillRoundedSurfaceRect(s, 20, 12, 56, 72, 7, 232, 236, 242, 255);
    Icons_FillRoundedSurfaceRect(s, 26, 26, 44, 6, 2, accentR, accentG, accentB, 255);
    Icons_FillRoundedSurfaceRect(s, 26, 40, 44, 5, 2, 165, 172, 184, 255);
    Icons_FillRoundedSurfaceRect(s, 26, 51, 36, 5, 2, 165, 172, 184, 255);
    Icons_FillRoundedSurfaceRect(s, 26, 62, 28, 5, 2, 165, 172, 184, 255);
    SDL_Texture* tex = SDL_CreateTextureFromSurface(r, s);
    SDL_DestroySurface(s);
    if (tex) {
        SDL_SetTextureScaleMode(tex, SDL_SCALEMODE_LINEAR);
        SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
    }
    return tex;
}

DesktopIconCache* DesktopIcons_CreateCache(SDL_Renderer* renderer) {
    DesktopIconCache* c = calloc(1, sizeof(DesktopIconCache));
    if (!c) {
        return NULL;
    }
    c->renderer = renderer;
    c->appIndex = XdeIconLookup_CreateIndex();
    c->fallbackFolder = Icons_BuildFallbackFolder(renderer);
    c->fallbackFile = Icons_BuildFallbackFile(renderer, 110, 130, 165);
    c->fallbackExec = Icons_BuildFallbackFile(renderer, 64, 168, 128);
    c->fallbackLink = Icons_BuildFallbackFile(renderer, 86, 152, 224);
    return c;
}

static void Icons_ClearUncached(DesktopIconCache* cache) {
    for (int i = 0; i < cache->uncachedCount; ++i) {
        SDL_DestroyTexture(cache->uncached[i]);
    }
    cache->uncachedCount = 0;
}

void DesktopIcons_DestroyCache(DesktopIconCache* cache) {
    if (!cache) {
        return;
    }
    Icons_ClearUncached(cache);
    for (int i = 0; i < cache->count; i++) {
        if (cache->entries[i].tex) {
            SDL_DestroyTexture(cache->entries[i].tex);
        }
    }
    if (cache->fallbackFolder) {
        SDL_DestroyTexture(cache->fallbackFolder);
    }
    if (cache->fallbackFile) {
        SDL_DestroyTexture(cache->fallbackFile);
    }
    if (cache->fallbackExec) {
        SDL_DestroyTexture(cache->fallbackExec);
    }
    if (cache->fallbackLink) {
        SDL_DestroyTexture(cache->fallbackLink);
    }
    XdeIconLookup_DestroyIndex(cache->appIndex);
    free(cache);
}

static bool Icons_Readable(const char* path) {
    return path && path[0] && access(path, R_OK) == 0 && !Icons_HasExt(path, ".xpm");
}

static bool Icons_FindThemeIcon(const char* iconName, char* outPath, size_t outSize) {
    if (!iconName || !iconName[0] || !outPath || outSize == 0) {
        return false;
    }
    if (iconName[0] == '/') {
        if (Icons_Readable(iconName)) {
            snprintf(outPath, outSize, "%s", iconName);
            return true;
        }
        return false;
    }

    const char* themes[] = {"Papirus", "Papirus-Dark", "Adwaita", "breeze", "hicolor"};
    const char* sizes[] = {"64x64", "48x48", "scalable", "128x128", "32x32"};
    const char* cats[] = {"places", "mimetypes", "apps", "devices", "categories", "status"};
    const char* exts[] = {"svg", "png"};
    const char* home = getenv("HOME");
    char path[1024];

    if (home && home[0]) {
        for (size_t s = 0; s < sizeof(sizes) / sizeof(sizes[0]); s++) {
            for (size_t c = 0; c < sizeof(cats) / sizeof(cats[0]); c++) {
                for (size_t e = 0; e < 2; e++) {
                    snprintf(path, sizeof(path), "%s/.local/share/icons/hicolor/%s/%s/%s.%s", home, sizes[s], cats[c],
                             iconName, exts[e]);
                    if (Icons_Readable(path)) {
                        snprintf(outPath, outSize, "%s", path);
                        return true;
                    }
                }
            }
        }
    }

    for (size_t t = 0; t < sizeof(themes) / sizeof(themes[0]); t++) {
        for (size_t s = 0; s < sizeof(sizes) / sizeof(sizes[0]); s++) {
            for (size_t c = 0; c < sizeof(cats) / sizeof(cats[0]); c++) {
                for (size_t e = 0; e < 2; e++) {
                    snprintf(path, sizeof(path), "/usr/share/icons/%s/%s/%s/%s.%s", themes[t], sizes[s], cats[c],
                             iconName, exts[e]);
                    if (Icons_Readable(path)) {
                        snprintf(outPath, outSize, "%s", path);
                        return true;
                    }
                }
            }
        }
    }

    const char* breezeSizes[] = {"64", "48", "32"};
    for (size_t c = 0; c < 3; c++) {
        for (size_t s = 0; s < sizeof(breezeSizes) / sizeof(breezeSizes[0]); s++) {
            for (size_t e = 0; e < 2; e++) {
                snprintf(path, sizeof(path), "/usr/share/icons/breeze/%s/%s/%s.%s", cats[c], breezeSizes[s], iconName,
                         exts[e]);
                if (Icons_Readable(path)) {
                    snprintf(outPath, outSize, "%s", path);
                    return true;
                }
            }
        }
    }

    for (size_t e = 0; e < 2; e++) {
        snprintf(path, sizeof(path), "/usr/share/pixmaps/%s.%s", iconName, exts[e]);
        if (Icons_Readable(path)) {
            snprintf(outPath, outSize, "%s", path);
            return true;
        }
    }

    return false;
}

static SDL_Texture* Icons_LoadTextureFile(SDL_Renderer* renderer, const char* path, int targetSize, bool isThumb,
                                          int* outW, int* outH) {
    if (!renderer || !path || !path[0]) {
        return NULL;
    }

    struct stat st;
    if (stat(path, &st) != 0 || st.st_size <= 0 || (isThumb && st.st_size > 16 * 1024 * 1024)) {
        return NULL;
    }

    SDL_Surface* surface = NULL;
    if (Icons_HasExt(path, ".svg")) {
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

    int maxDim = targetSize * 2;
    if (surface->w > maxDim * 2 || surface->h > maxDim * 2) {
        float scale = (surface->w > surface->h) ? ((float)maxDim / (float)surface->w)
                                                : ((float)maxDim / (float)surface->h);
        int nw = (int)((float)surface->w * scale);
        int nh = (int)((float)surface->h * scale);
        if (nw < 1)
            nw = 1;
        if (nh < 1)
            nh = 1;
        SDL_Surface* scaled = SDL_ScaleSurface(surface, nw, nh, SDL_SCALEMODE_LINEAR);
        if (scaled) {
            SDL_DestroySurface(surface);
            surface = scaled;
        }
    }

    SDL_Texture* tex = SDL_CreateTextureFromSurface(renderer, surface);
    if (tex) {
        if (outW)
            *outW = surface->w;
        if (outH)
            *outH = surface->h;
        SDL_SetTextureScaleMode(tex, SDL_SCALEMODE_LINEAR);
        SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
    }
    SDL_DestroySurface(surface);
    return tex;
}

static const char* Icons_GuessMimeIcon(const DesktopItem* item) {
    if (item->kind == DESKTOP_ITEM_DIR) {
        return "folder";
    }
    if (item->kind == DESKTOP_ITEM_LINK) {
        return "text-html";
    }
    if (item->kind == DESKTOP_ITEM_EXEC) {
        return "application-x-executable";
    }
    const char* n = item->name;
    if (Icons_HasExt(n, ".pdf"))
        return "application-pdf";
    if (Icons_HasExt(n, ".zip") || Icons_HasExt(n, ".tar") || Icons_HasExt(n, ".gz") || Icons_HasExt(n, ".xz") ||
        Icons_HasExt(n, ".bz2") || Icons_HasExt(n, ".7z") || Icons_HasExt(n, ".rar") || Icons_HasExt(n, ".zst")) {
        return "package-x-generic";
    }
    if (Icons_HasExt(n, ".mp3") || Icons_HasExt(n, ".wav") || Icons_HasExt(n, ".flac") || Icons_HasExt(n, ".ogg") ||
        Icons_HasExt(n, ".m4a") || Icons_HasExt(n, ".opus")) {
        return "audio-x-generic";
    }
    if (Icons_HasExt(n, ".mp4") || Icons_HasExt(n, ".mkv") || Icons_HasExt(n, ".webm") || Icons_HasExt(n, ".avi") ||
        Icons_HasExt(n, ".mov")) {
        return "video-x-generic";
    }
    if (Icons_HasExt(n, ".c") || Icons_HasExt(n, ".h") || Icons_HasExt(n, ".cpp") || Icons_HasExt(n, ".py") ||
        Icons_HasExt(n, ".js") || Icons_HasExt(n, ".ts") || Icons_HasExt(n, ".sh") || Icons_HasExt(n, ".zig") ||
        Icons_HasExt(n, ".rs") || Icons_HasExt(n, ".go") || Icons_HasExt(n, ".lua") || Icons_HasExt(n, ".json") ||
        Icons_HasExt(n, ".html") || Icons_HasExt(n, ".css")) {
        return "text-x-script";
    }
    if (Icons_HasExt(n, ".doc") || Icons_HasExt(n, ".docx") || Icons_HasExt(n, ".odt")) {
        return "x-office-document";
    }
    if (Icons_HasExt(n, ".xls") || Icons_HasExt(n, ".xlsx") || Icons_HasExt(n, ".ods") || Icons_HasExt(n, ".csv")) {
        return "x-office-spreadsheet";
    }
    return "text-x-generic";
}

static IconCacheEntry* Icons_FindCached(DesktopIconCache* cache, const char* key) {
    for (int i = 0; i < cache->count; i++) {
        if (strcmp(cache->entries[i].key, key) == 0) {
            return &cache->entries[i];
        }
    }
    return NULL;
}

static void Icons_StoreCached(DesktopIconCache* cache, const char* key, SDL_Texture* tex, int w, int h) {
    if (!cache || !tex || cache->count >= ICON_CACHE_MAX) {
        return;
    }
    IconCacheEntry* e = &cache->entries[cache->count++];
    snprintf(e->key, sizeof(e->key), "%s", key);
    e->tex = tex;
    e->w = w;
    e->h = h;
}

void DesktopIcons_ResolveAll(DesktopIconCache* cache, DesktopFsState* fs, int targetSize) {
    if (!cache || !fs) {
        return;
    }

    Icons_ClearUncached(cache);
    for (int i = 0; i < fs->count; i++) {
        DesktopItem* it = &fs->items[i];
        char key[1088];
        if (it->kind == DESKTOP_ITEM_IMAGE) {
            snprintf(key, sizeof(key), "thumb:%s", it->fullPath);
        } else if (it->iconName[0]) {
            snprintf(key, sizeof(key), "name:%s", it->iconName);
        } else {
            snprintf(key, sizeof(key), "mime:%s", Icons_GuessMimeIcon(it));
        }

        IconCacheEntry* hit = Icons_FindCached(cache, key);
        if (hit) {
            it->iconTex = hit->tex;
            it->texW = hit->w;
            it->texH = hit->h;
            continue;
        }

        SDL_Texture* tex = NULL;
        int w = 96, h = 96;
        char iconPath[1024] = {0};

        if (it->kind == DESKTOP_ITEM_IMAGE) {
            tex = Icons_LoadTextureFile(cache->renderer, it->fullPath, targetSize, true, &w, &h);
            if (!tex && Icons_FindThemeIcon("image-x-generic", iconPath, sizeof(iconPath))) {
                tex = Icons_LoadTextureFile(cache->renderer, iconPath, targetSize, false, &w, &h);
            }
        } else {
            if (it->iconName[0]) {
                if (!Icons_FindThemeIcon(it->iconName, iconPath, sizeof(iconPath)) && cache->appIndex) {
                    XdeIconLookup_FindFile(cache->appIndex, it->iconName, it->iconName, it->iconName, false, iconPath,
                                           sizeof(iconPath));
                }
            }
            if (!iconPath[0]) {
                const char* mimeIcon = Icons_GuessMimeIcon(it);
                if (!Icons_FindThemeIcon(mimeIcon, iconPath, sizeof(iconPath))) {
                    if (it->kind == DESKTOP_ITEM_DIR) {
                        Icons_FindThemeIcon("inode-directory", iconPath, sizeof(iconPath));
                    } else if (it->kind == DESKTOP_ITEM_EXEC) {
                        Icons_FindThemeIcon("utilities-terminal", iconPath, sizeof(iconPath));
                    } else {
                        Icons_FindThemeIcon("text-x-generic", iconPath, sizeof(iconPath));
                    }
                }
            }
            if (iconPath[0]) {
                tex = Icons_LoadTextureFile(cache->renderer, iconPath, targetSize, false, &w, &h);
            }
        }

        if (tex) {
            if (cache->count < ICON_CACHE_MAX) {
                Icons_StoreCached(cache, key, tex, w, h);
            } else {
                cache->uncached[cache->uncachedCount++] = tex;
            }
            it->iconTex = tex;
            it->texW = w;
            it->texH = h;
        } else {
            if (it->kind == DESKTOP_ITEM_DIR) {
                it->iconTex = cache->fallbackFolder;
            } else if (it->kind == DESKTOP_ITEM_EXEC) {
                it->iconTex = cache->fallbackExec;
            } else if (it->kind == DESKTOP_ITEM_LINK) {
                it->iconTex = cache->fallbackLink;
            } else {
                it->iconTex = cache->fallbackFile;
            }
            it->texW = 96;
            it->texH = 96;
        }
    }
}
