#ifndef XDE_SCREENSHOT_OVERLAY_H
#define XDE_SCREENSHOT_OVERLAY_H

#include "capture.h"

#include <X11/Xlib.h>

typedef enum {
    SCREENSHOT_SELECT_CANCEL = 0,
    SCREENSHOT_SELECT_RECT = 1,
    SCREENSHOT_SELECT_FULL = 2,
    SCREENSHOT_SELECT_ERROR = -1,
} ScreenshotSelectResult;

typedef struct {
    int x;
    int y;
    int width;
    int height;
} ScreenshotRect;

ScreenshotSelectResult Screenshot_SelectRegion(Display* dpy, int screen, const ScreenshotImage* captured,
                                               ScreenshotRect* outRect);

/* Play a brief translucent shutter flash over the live screen after --full capture. */
void Screenshot_PlayFullFlash(void);

#endif
