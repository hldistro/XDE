#ifndef XDE_SCREENSHOT_CAPTURE_H
#define XDE_SCREENSHOT_CAPTURE_H

#include <X11/Xlib.h>
#include <stdbool.h>
#include <stdint.h>

/* Pixel buffer in Cairo ARGB32 native-endian layout with opaque alpha (0xFF). */
typedef struct {
    int width;
    int height;
    int stride;
    uint8_t* pixels;
} ScreenshotImage;

bool Screenshot_CaptureRoot(Display* dpy, int screen, ScreenshotImage* out);
bool Screenshot_Crop(const ScreenshotImage* src, int x, int y, int width, int height, ScreenshotImage* out);
void Screenshot_Free(ScreenshotImage* img);

#endif
