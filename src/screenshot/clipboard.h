#ifndef XDE_SCREENSHOT_CLIPBOARD_H
#define XDE_SCREENSHOT_CLIPBOARD_H

#include "capture.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

bool Screenshot_EncodePng(const ScreenshotImage* img, uint8_t** outData, size_t* outLen);

/*
 * Fork a detached background process that claims the X11 CLIPBOARD selection
 * and serves image/png (including ICCCM INCR transfers) until SelectionClear
 * or termination. Waits until ownership is confirmed before returning.
 */
bool Screenshot_CopyPngToClipboardDaemon(const uint8_t* pngData, size_t pngLen);

#endif
