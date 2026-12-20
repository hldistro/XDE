#define _POSIX_C_SOURCE 200809L
#include "capture.h"
#include "clipboard.h"
#include "notify.h"
#include "overlay.h"

#include <X11/Xlib.h>
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <unistd.h>

static void PrintUsage(const char* prog) {
    fprintf(stderr, "Usage: %s [--region | --full | --help]\n", prog ? prog : "xde-screenshot");
}

static int AcquireUiLock(void) {
    char path[256];
    const char* runtimeDir = getenv("XDG_RUNTIME_DIR");
    if (runtimeDir && runtimeDir[0]) {
        snprintf(path, sizeof(path), "%s/xde-screenshot-ui.lock", runtimeDir);
    } else {
        snprintf(path, sizeof(path), "/tmp/xde-screenshot-ui-%lu.lock", (unsigned long)getuid());
    }

    int fd = open(path, O_CREAT | O_RDWR | O_CLOEXEC, 0600);
    if (fd < 0) {
        return -2;
    }
    if (flock(fd, LOCK_EX | LOCK_NB) != 0) {
        int err = errno;
        close(fd);
        return (err == EWOULDBLOCK || err == EAGAIN) ? -1 : -2;
    }
    return fd;
}

int main(int argc, char** argv) {
    bool fullScreen = false;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--full") == 0) {
            fullScreen = true;
        } else if (strcmp(argv[i], "--region") == 0) {
            fullScreen = false;
        } else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            PrintUsage(argv[0]);
            return 0;
        } else {
            fprintf(stderr, "xde-screenshot: unknown option: %s\n", argv[i]);
            PrintUsage(argv[0]);
            return 1;
        }
    }

    int lockFd = -2;
    if (!fullScreen) {
        lockFd = AcquireUiLock();
        if (lockFd == -1) {
            /* An interactive screenshot overlay is already active. */
            return 0;
        }
    }

    Display* dpy = XOpenDisplay(NULL);
    if (!dpy) {
        fprintf(stderr, "xde-screenshot: failed to open X display\n");
        if (lockFd >= 0) {
            close(lockFd);
        }
        return 1;
    }
    int screen = DefaultScreen(dpy);

    ScreenshotImage fullImg = {0};
    if (!Screenshot_CaptureRoot(dpy, screen, &fullImg)) {
        XCloseDisplay(dpy);
        if (lockFd >= 0) {
            close(lockFd);
        }
        return 1;
    }

    ScreenshotImage targetImg = {0};
    const ScreenshotImage* toEncode = &fullImg;
    bool usingCrop = false;

    if (!fullScreen) {
        ScreenshotRect rect = {0};
        ScreenshotSelectResult sel = Screenshot_SelectRegion(dpy, screen, &fullImg, &rect);
        if (sel == SCREENSHOT_SELECT_CANCEL) {
            Screenshot_Free(&fullImg);
            XCloseDisplay(dpy);
            if (lockFd >= 0) {
                close(lockFd);
            }
            return 0;
        }
        if (sel == SCREENSHOT_SELECT_ERROR) {
            Screenshot_Free(&fullImg);
            XCloseDisplay(dpy);
            if (lockFd >= 0) {
                close(lockFd);
            }
            return 1;
        }
        if (sel == SCREENSHOT_SELECT_RECT) {
            if (!Screenshot_Crop(&fullImg, rect.x, rect.y, rect.width, rect.height, &targetImg)) {
                fprintf(stderr, "xde-screenshot: failed to crop selection\n");
                Screenshot_Free(&fullImg);
                XCloseDisplay(dpy);
                if (lockFd >= 0) {
                    close(lockFd);
                }
                return 1;
            }
            toEncode = &targetImg;
            usingCrop = true;
        }
    }

    /* Release the UI lock and overlay display before spawning the clipboard holder. */
    XCloseDisplay(dpy);
    if (lockFd >= 0) {
        close(lockFd);
        lockFd = -2;
    }

    uint8_t* pngData = NULL;
    size_t pngLen = 0;
    int finalW = toEncode->width;
    int finalH = toEncode->height;
    bool encoded = Screenshot_EncodePng(toEncode, &pngData, &pngLen);

    if (usingCrop) {
        Screenshot_Free(&targetImg);
    }
    Screenshot_Free(&fullImg);

    if (!encoded) {
        fprintf(stderr, "xde-screenshot: failed to encode PNG\n");
        return 1;
    }

    bool copied = Screenshot_CopyPngToClipboardDaemon(pngData, pngLen);
    free(pngData);
    if (!copied) {
        fprintf(stderr, "xde-screenshot: failed to copy screenshot to clipboard\n");
        return 1;
    }

    char body[96];
    snprintf(body, sizeof(body), "%d\xC3\x97%d copied to clipboard", finalW, finalH);
    Screenshot_SendNotification("Screenshot copied", body);
    if (fullScreen) {
        Screenshot_PlayFullFlash();
    }
    return 0;
}
