#include "decor_icon.h"
#include "../../common/xde_icon_lookup.h"
#include <librsvg/rsvg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <xcb/xcb_icccm.h>

static XdeDesktopIconIndex* g_decorIconIndex = NULL;

static cairo_surface_t* DecorIcon_ScaleSurface(cairo_surface_t* src, int targetSize) {
    if (!src || cairo_surface_status(src) != CAIRO_STATUS_SUCCESS) {
        return NULL;
    }
    int srcW = cairo_image_surface_get_width(src);
    int srcH = cairo_image_surface_get_height(src);
    if (srcW <= 0 || srcH <= 0) {
        return NULL;
    }
    if (srcW == targetSize && srcH == targetSize) {
        cairo_surface_reference(src);
        return src;
    }

    cairo_surface_t* dst = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, targetSize, targetSize);
    if (!dst || cairo_surface_status(dst) != CAIRO_STATUS_SUCCESS) {
        if (dst)
            cairo_surface_destroy(dst);
        return NULL;
    }

    cairo_t* cr = cairo_create(dst);
    double sx = (double)targetSize / (double)srcW;
    double sy = (double)targetSize / (double)srcH;
    cairo_scale(cr, sx, sy);
    cairo_set_source_surface(cr, src, 0.0, 0.0);
    cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR);
    cairo_paint(cr);
    cairo_destroy(cr);
    return dst;
}

static cairo_surface_t* DecorIcon_LoadNetWmIcon(DesktopState* d, xcb_window_t win, int targetSize) {
    if (!d || d->atomNetWmIcon == XCB_NONE) {
        return NULL;
    }

    xcb_get_property_cookie_t cookie =
        xcb_get_property(d->conn, 0, win, d->atomNetWmIcon, XCB_ATOM_CARDINAL, 0, 1024 * 1024);
    xcb_get_property_reply_t* reply = xcb_get_property_reply(d->conn, cookie, NULL);
    if (!reply) {
        return NULL;
    }

    cairo_surface_t* result = NULL;
    int byteLen = xcb_get_property_value_length(reply);
    if (reply->format == 32 && byteLen >= 12) {
        const uint32_t* cards = (const uint32_t*)xcb_get_property_value(reply);
        size_t nitems = (size_t)byteLen / sizeof(uint32_t);
        size_t bestIdx = 0;
        uint32_t bestW = 0;
        uint32_t bestH = 0;
        bool found = false;
        uint32_t preferred = (uint32_t)(targetSize * 2);

        size_t idx = 0;
        while (idx + 2 < nitems) {
            uint32_t w = cards[idx];
            uint32_t h = cards[idx + 1];
            if (w == 0 || h == 0 || w > 512 || h > 512 || idx + 2 + (size_t)w * (size_t)h > nitems) {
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
            idx += 2 + (size_t)w * (size_t)h;
        }

        if (found && bestW > 0 && bestH > 0) {
            cairo_surface_t* raw = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, (int)bestW, (int)bestH);
            if (raw && cairo_surface_status(raw) == CAIRO_STATUS_SUCCESS) {
                cairo_surface_flush(raw);
                uint8_t* dstBytes = cairo_image_surface_get_data(raw);
                int stride = cairo_image_surface_get_stride(raw);
                const uint32_t* srcPixels = &cards[bestIdx + 2];

                for (uint32_t y = 0; y < bestH; y++) {
                    uint32_t* row = (uint32_t*)(dstBytes + (size_t)y * (size_t)stride);
                    for (uint32_t x = 0; x < bestW; x++) {
                        uint32_t px = srcPixels[(size_t)y * (size_t)bestW + (size_t)x];
                        uint32_t a = (px >> 24) & 0xFFu;
                        uint32_t r = (((px >> 16) & 0xFFu) * a + 127u) / 255u;
                        uint32_t g = (((px >> 8) & 0xFFu) * a + 127u) / 255u;
                        uint32_t b = ((px & 0xFFu) * a + 127u) / 255u;
                        row[x] = (a << 24) | (r << 16) | (g << 8) | b;
                    }
                }
                cairo_surface_mark_dirty(raw);
                result = DecorIcon_ScaleSurface(raw, targetSize);
            }
            if (raw) {
                cairo_surface_destroy(raw);
            }
        }
    }

    free(reply);
    return result;
}

static cairo_surface_t* DecorIcon_LoadFile(const char* path, int targetSize) {
    if (!path || !path[0]) {
        return NULL;
    }
    size_t len = strlen(path);
    if (len >= 4 && strcasecmp(path + len - 4, ".svg") == 0) {
        RsvgHandle* handle = rsvg_handle_new_from_file(path, NULL);
        if (!handle) {
            return NULL;
        }
        cairo_surface_t* surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, targetSize, targetSize);
        if (surf && cairo_surface_status(surf) == CAIRO_STATUS_SUCCESS) {
            cairo_t* cr = cairo_create(surf);
            RsvgRectangle viewport = {0.0, 0.0, (double)targetSize, (double)targetSize};
            if (!rsvg_handle_render_document(handle, cr, &viewport, NULL)) {
                cairo_destroy(cr);
                cairo_surface_destroy(surf);
                surf = NULL;
            } else {
                cairo_destroy(cr);
            }
        } else if (surf) {
            cairo_surface_destroy(surf);
            surf = NULL;
        }
        g_object_unref(handle);
        return surf;
    }

    cairo_surface_t* png = cairo_image_surface_create_from_png(path);
    if (!png) {
        return NULL;
    }
    cairo_surface_t* scaled = DecorIcon_ScaleSurface(png, targetSize);
    cairo_surface_destroy(png);
    return scaled;
}

static void DecorIcon_ReadGtkAppId(DesktopState* d, xcb_window_t win, char* out, size_t outSize) {
    out[0] = '\0';
    if (!d || d->atomGtkAppId == XCB_NONE) {
        return;
    }
    xcb_get_property_cookie_t cookie =
        xcb_get_property(d->conn, 0, win, d->atomGtkAppId, XCB_GET_PROPERTY_TYPE_ANY, 0, 128);
    xcb_get_property_reply_t* reply = xcb_get_property_reply(d->conn, cookie, NULL);
    if (!reply) {
        return;
    }
    int len = xcb_get_property_value_length(reply);
    if (len > 0) {
        size_t copyLen = (size_t)len < outSize - 1 ? (size_t)len : outSize - 1;
        memcpy(out, xcb_get_property_value(reply), copyLen);
        out[copyLen] = '\0';
    }
    free(reply);
}

cairo_surface_t* DecorIcon_LoadForWindow(DesktopState* d, DesktopClient* c, int targetSize) {
    if (!d || !c || targetSize <= 0) {
        return NULL;
    }

    char resName[64] = {0};
    xcb_icccm_get_wm_class_reply_t wmClass;
    xcb_get_property_cookie_t classCookie = xcb_icccm_get_wm_class(d->conn, c->window);
    if (xcb_icccm_get_wm_class_reply(d->conn, classCookie, &wmClass, NULL)) {
        if (wmClass.instance_name && wmClass.instance_name[0]) {
            snprintf(resName, sizeof(resName), "%s", wmClass.instance_name);
        }
        if (wmClass.class_name && wmClass.class_name[0]) {
            snprintf(c->resClass, sizeof(c->resClass), "%s", wmClass.class_name);
        }
        xcb_icccm_get_wm_class_reply_wipe(&wmClass);
    }

    cairo_surface_t* surf = DecorIcon_LoadNetWmIcon(d, c->window, targetSize);
    if (surf) {
        return surf;
    }

    char gtkAppId[128] = {0};
    DecorIcon_ReadGtkAppId(d, c->window, gtkAppId, sizeof(gtkAppId));

    if (!g_decorIconIndex) {
        g_decorIconIndex = XdeIconLookup_CreateIndex();
    }
    char iconPath[1024] = {0};
    if (XdeIconLookup_FindFile(g_decorIconIndex, c->resClass, resName, gtkAppId, false, iconPath, sizeof(iconPath))) {
        surf = DecorIcon_LoadFile(iconPath, targetSize);
    }
    return surf;
}

void DecorIcon_Cleanup(void) {
    XdeIconLookup_DestroyIndex(g_decorIconIndex);
    g_decorIconIndex = NULL;
}
