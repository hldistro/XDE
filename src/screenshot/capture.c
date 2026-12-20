#include "capture.h"

#include <X11/Xutil.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int MaskShift(unsigned long mask) {
    if (mask == 0) {
        return 0;
    }
    int shift = 0;
    while ((mask & 1UL) == 0UL) {
        mask >>= 1;
        shift++;
    }
    return shift;
}

static unsigned long MaskMax(unsigned long mask, int shift) {
    return mask >> shift;
}

static uint32_t ScaleChannel(unsigned long raw, unsigned long maxVal) {
    if (maxVal == 0) {
        return 0;
    }
    if (maxVal == 255UL) {
        return (uint32_t)raw;
    }
    return (uint32_t)((raw * 255UL + maxVal / 2UL) / maxVal);
}

static bool IsNativeLittleEndian(void) {
    uint16_t v = 1;
    return *((const uint8_t*)&v) == 1;
}

bool Screenshot_CaptureRoot(Display* dpy, int screen, ScreenshotImage* out) {
    if (!dpy || !out) {
        return false;
    }
    memset(out, 0, sizeof(*out));

    Window root = RootWindow(dpy, screen);
    XWindowAttributes attrs;
    if (!XGetWindowAttributes(dpy, root, &attrs) || attrs.width <= 0 || attrs.height <= 0) {
        fprintf(stderr, "xde-screenshot: failed to query root window attributes\n");
        return false;
    }

    int w = attrs.width;
    int h = attrs.height;
    if (w > INT_MAX / 4 || (size_t)w * 4U > SIZE_MAX / (size_t)h) {
        fprintf(stderr, "xde-screenshot: root window dimensions overflow buffer size\n");
        return false;
    }

    XImage* img = XGetImage(dpy, root, 0, 0, (unsigned int)w, (unsigned int)h, AllPlanes, ZPixmap);
    if (!img) {
        fprintf(stderr, "xde-screenshot: XGetImage failed\n");
        return false;
    }

    unsigned long rMask = img->red_mask ? img->red_mask : (attrs.visual ? attrs.visual->red_mask : 0);
    unsigned long gMask = img->green_mask ? img->green_mask : (attrs.visual ? attrs.visual->green_mask : 0);
    unsigned long bMask = img->blue_mask ? img->blue_mask : (attrs.visual ? attrs.visual->blue_mask : 0);
    if (rMask == 0 || gMask == 0 || bMask == 0) {
        fprintf(stderr, "xde-screenshot: unsupported non-TrueColor root visual\n");
        XDestroyImage(img);
        return false;
    }

    int stride = w * 4;
    uint8_t* pixels = (uint8_t*)malloc((size_t)stride * (size_t)h);
    if (!pixels) {
        fprintf(stderr, "xde-screenshot: out of memory allocating capture buffer\n");
        XDestroyImage(img);
        return false;
    }

    int rShift = MaskShift(rMask);
    int gShift = MaskShift(gMask);
    int bShift = MaskShift(bMask);
    unsigned long rMax = MaskMax(rMask, rShift);
    unsigned long gMax = MaskMax(gMask, gShift);
    unsigned long bMax = MaskMax(bMask, bShift);

    bool direct32 = (img->bits_per_pixel == 32 && img->byte_order == LSBFirst && IsNativeLittleEndian());
    if (direct32) {
        bool standardBgrx = (rMask == 0x00FF0000UL && gMask == 0x0000FF00UL && bMask == 0x000000FFUL);
        for (int y = 0; y < h; y++) {
            const uint8_t* srcRow = (const uint8_t*)img->data + (size_t)y * (size_t)img->bytes_per_line;
            uint32_t* dstRow = (uint32_t*)(pixels + (size_t)y * (size_t)stride);
            if (standardBgrx) {
                for (int x = 0; x < w; x++) {
                    uint32_t px;
                    memcpy(&px, srcRow + (size_t)x * 4U, 4);
                    dstRow[x] = px | 0xFF000000U;
                }
            } else {
                for (int x = 0; x < w; x++) {
                    uint32_t px;
                    memcpy(&px, srcRow + (size_t)x * 4U, 4);
                    uint32_t r = ScaleChannel((px & rMask) >> rShift, rMax);
                    uint32_t g = ScaleChannel((px & gMask) >> gShift, gMax);
                    uint32_t b = ScaleChannel((px & bMask) >> bShift, bMax);
                    dstRow[x] = 0xFF000000U | (r << 16) | (g << 8) | b;
                }
            }
        }
    } else {
        for (int y = 0; y < h; y++) {
            uint32_t* dstRow = (uint32_t*)(pixels + (size_t)y * (size_t)stride);
            for (int x = 0; x < w; x++) {
                unsigned long px = XGetPixel(img, x, y);
                uint32_t r = ScaleChannel((px & rMask) >> rShift, rMax);
                uint32_t g = ScaleChannel((px & gMask) >> gShift, gMax);
                uint32_t b = ScaleChannel((px & bMask) >> bShift, bMax);
                dstRow[x] = 0xFF000000U | (r << 16) | (g << 8) | b;
            }
        }
    }

    XDestroyImage(img);
    out->width = w;
    out->height = h;
    out->stride = stride;
    out->pixels = pixels;
    return true;
}

bool Screenshot_Crop(const ScreenshotImage* src, int x, int y, int width, int height, ScreenshotImage* out) {
    if (!src || !src->pixels || !out || width <= 0 || height <= 0) {
        return false;
    }
    memset(out, 0, sizeof(*out));

    int x0 = x < 0 ? 0 : x;
    int y0 = y < 0 ? 0 : y;
    int x1 = x + width;
    int y1 = y + height;
    if (x1 > src->width) {
        x1 = src->width;
    }
    if (y1 > src->height) {
        y1 = src->height;
    }
    int cw = x1 - x0;
    int ch = y1 - y0;
    if (cw <= 0 || ch <= 0) {
        return false;
    }

    int stride = cw * 4;
    uint8_t* pixels = (uint8_t*)malloc((size_t)stride * (size_t)ch);
    if (!pixels) {
        return false;
    }

    for (int row = 0; row < ch; row++) {
        const uint8_t* srcRow = src->pixels + (size_t)(y0 + row) * (size_t)src->stride + (size_t)x0 * 4U;
        uint8_t* dstRow = pixels + (size_t)row * (size_t)stride;
        memcpy(dstRow, srcRow, (size_t)stride);
    }

    out->width = cw;
    out->height = ch;
    out->stride = stride;
    out->pixels = pixels;
    return true;
}

void Screenshot_Free(ScreenshotImage* img) {
    if (!img) {
        return;
    }
    free(img->pixels);
    img->pixels = NULL;
    img->width = 0;
    img->height = 0;
    img->stride = 0;
}
