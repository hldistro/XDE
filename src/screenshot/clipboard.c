#define _POSIX_C_SOURCE 200809L
#include "clipboard.h"

#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <cairo/cairo.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define MAX_INCR_TRANSFERS 16
#define INCR_CHUNK_CAP (256U * 1024U)
#define INCR_TIMEOUT_MS 10000ULL

typedef struct {
    uint8_t* data;
    size_t len;
    size_t cap;
} PngBuffer;

typedef struct {
    bool active;
    Window requestor;
    Atom property;
    Atom target;
    size_t offset;
    size_t chunkSize;
    uint64_t lastActivityMs;
} IncrTransfer;

static volatile sig_atomic_t g_stopClipboard = 0;

static void HandleStopSignal(int sig) {
    (void)sig;
    g_stopClipboard = 1;
}

static int IgnoreXErrors(Display* dpy, XErrorEvent* ev) {
    (void)dpy;
    (void)ev;
    return 0;
}

static uint64_t NowMs(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000ULL);
}

static cairo_status_t PngWriteCallback(void* closure, const unsigned char* data, unsigned int length) {
    PngBuffer* buf = (PngBuffer*)closure;
    if (length == 0) {
        return CAIRO_STATUS_SUCCESS;
    }
    if (length > SIZE_MAX - buf->len) {
        return CAIRO_STATUS_WRITE_ERROR;
    }
    size_t needed = buf->len + length;
    if (needed > buf->cap) {
        size_t nextCap = buf->cap ? buf->cap : 65536U;
        while (nextCap < needed) {
            if (nextCap > SIZE_MAX / 2U) {
                nextCap = needed;
                break;
            }
            nextCap *= 2U;
        }
        uint8_t* grown = (uint8_t*)realloc(buf->data, nextCap);
        if (!grown) {
            return CAIRO_STATUS_NO_MEMORY;
        }
        buf->data = grown;
        buf->cap = nextCap;
    }
    memcpy(buf->data + buf->len, data, length);
    buf->len = needed;
    return CAIRO_STATUS_SUCCESS;
}

bool Screenshot_EncodePng(const ScreenshotImage* img, uint8_t** outData, size_t* outLen) {
    if (!img || !img->pixels || !outData || !outLen || img->width <= 0 || img->height <= 0) {
        return false;
    }
    *outData = NULL;
    *outLen = 0;

    cairo_surface_t* surf = cairo_image_surface_create_for_data(img->pixels, CAIRO_FORMAT_ARGB32, img->width,
                                                                img->height, img->stride);
    if (cairo_surface_status(surf) != CAIRO_STATUS_SUCCESS) {
        cairo_surface_destroy(surf);
        return false;
    }

    PngBuffer buf = {0};
    cairo_status_t status = cairo_surface_write_to_png_stream(surf, PngWriteCallback, &buf);
    cairo_surface_destroy(surf);

    if (status != CAIRO_STATUS_SUCCESS || !buf.data || buf.len == 0) {
        free(buf.data);
        return false;
    }

    *outData = buf.data;
    *outLen = buf.len;
    return true;
}

static size_t MaxIncrChunkSize(Display* dpy) {
    long reqWords = XExtendedMaxRequestSize(dpy);
    if (reqWords <= 0) {
        reqWords = XMaxRequestSize(dpy);
    }
    size_t maxBytes = (reqWords > 0) ? (size_t)reqWords * 4U : 65536U;
    if (maxBytes <= 1024U) {
        return 4096U;
    }
    size_t usable = maxBytes - 1024U;
    return usable < INCR_CHUNK_CAP ? usable : INCR_CHUNK_CAP;
}

static Time AcquireServerTimestamp(Display* dpy, Window win, Atom prop) {
    unsigned char empty = 0;
    XChangeProperty(dpy, win, prop, XA_STRING, 8, PropModeAppend, &empty, 0);
    XFlush(dpy);

    struct pollfd pfd = {.fd = ConnectionNumber(dpy), .events = POLLIN, .revents = 0};
    uint64_t deadline = NowMs() + 500ULL;
    while (NowMs() < deadline) {
        while (XPending(dpy) > 0) {
            XEvent ev;
            XNextEvent(dpy, &ev);
            if (ev.type == PropertyNotify && ev.xproperty.window == win && ev.xproperty.atom == prop) {
                return ev.xproperty.time;
            }
        }
        int remaining = (int)(deadline - NowMs());
        if (remaining <= 0) {
            break;
        }
        if (poll(&pfd, 1, remaining) <= 0) {
            break;
        }
    }
    return CurrentTime;
}

static void RedirectStdioToNull(void) {
    int devNull = open("/dev/null", O_RDWR);
    if (devNull >= 0) {
        dup2(devNull, STDIN_FILENO);
        dup2(devNull, STDOUT_FILENO);
        dup2(devNull, STDERR_FILENO);
        if (devNull > STDERR_FILENO) {
            close(devNull);
        }
    }
}

static void WriteAckByte(int fd, uint8_t ok) {
    ssize_t res;
    do {
        res = write(fd, &ok, 1);
    } while (res < 0 && errno == EINTR);
}

static void RunClipboardOwner(int ackFd, const uint8_t* pngData, size_t pngLen) {
    signal(SIGTERM, HandleStopSignal);
    signal(SIGINT, HandleStopSignal);
    signal(SIGHUP, SIG_IGN);
    signal(SIGPIPE, SIG_IGN);

    Display* dpy = XOpenDisplay(NULL);
    if (!dpy) {
        WriteAckByte(ackFd, 0);
        close(ackFd);
        _exit(1);
    }
    XSetErrorHandler(IgnoreXErrors);

    int screen = DefaultScreen(dpy);
    Window root = RootWindow(dpy, screen);
    XSetWindowAttributes swa;
    memset(&swa, 0, sizeof(swa));
    swa.override_redirect = True;
    swa.event_mask = PropertyChangeMask;
    Window win = XCreateWindow(dpy, root, -100, -100, 1, 1, 0, CopyFromParent, InputOutput, CopyFromParent,
                               CWOverrideRedirect | CWEventMask, &swa);

    Atom clipboard = XInternAtom(dpy, "CLIPBOARD", False);
    Atom targetsAtom = XInternAtom(dpy, "TARGETS", False);
    Atom timestampAtom = XInternAtom(dpy, "TIMESTAMP", False);
    Atom saveTargetsAtom = XInternAtom(dpy, "SAVE_TARGETS", False);
    Atom pngAtom = XInternAtom(dpy, "image/png", False);
    Atom incrAtom = XInternAtom(dpy, "INCR", False);
    Atom stampProp = XInternAtom(dpy, "_XDE_CLIPBOARD_STAMP", False);

    Time ownerTime = AcquireServerTimestamp(dpy, win, stampProp);
    XSetSelectionOwner(dpy, clipboard, win, ownerTime);
    XSync(dpy, False);

    if (XGetSelectionOwner(dpy, clipboard) != win) {
        WriteAckByte(ackFd, 0);
        close(ackFd);
        XDestroyWindow(dpy, win);
        XCloseDisplay(dpy);
        _exit(1);
    }

    WriteAckByte(ackFd, 1);
    close(ackFd);
    RedirectStdioToNull();

    size_t maxChunk = MaxIncrChunkSize(dpy);
    IncrTransfer transfers[MAX_INCR_TRANSFERS];
    memset(transfers, 0, sizeof(transfers));

    struct pollfd pfd = {.fd = ConnectionNumber(dpy), .events = POLLIN, .revents = 0};
    while (!g_stopClipboard) {
        while (XPending(dpy) > 0 && !g_stopClipboard) {
            XEvent ev;
            XNextEvent(dpy, &ev);

            if (ev.type == SelectionClear) {
                if (ev.xselectionclear.selection == clipboard) {
                    g_stopClipboard = 1;
                    break;
                }
            } else if (ev.type == SelectionRequest) {
                const XSelectionRequestEvent* req = &ev.xselectionrequest;
                XSelectionEvent reply;
                memset(&reply, 0, sizeof(reply));
                reply.type = SelectionNotify;
                reply.display = req->display;
                reply.requestor = req->requestor;
                reply.selection = req->selection;
                reply.target = req->target;
                reply.property = None;
                reply.time = req->time;

                Atom prop = req->property != None ? req->property : req->target;
                if (req->selection == clipboard && req->target == targetsAtom) {
                    Atom offered[4] = {targetsAtom, timestampAtom, saveTargetsAtom, pngAtom};
                    XChangeProperty(dpy, req->requestor, prop, XA_ATOM, 32, PropModeReplace,
                                    (const unsigned char*)offered, 4);
                    reply.property = prop;
                } else if (req->selection == clipboard && req->target == timestampAtom) {
                    unsigned long tsVal = (unsigned long)ownerTime;
                    XChangeProperty(dpy, req->requestor, prop, XA_INTEGER, 32, PropModeReplace,
                                    (const unsigned char*)&tsVal, 1);
                    reply.property = prop;
                } else if (req->selection == clipboard && req->target == saveTargetsAtom) {
                    XChangeProperty(dpy, req->requestor, prop, XA_ATOM, 32, PropModeReplace, NULL, 0);
                    reply.property = prop;
                } else if (req->selection == clipboard && req->target == pngAtom) {
                    if (pngLen <= maxChunk) {
                        XChangeProperty(dpy, req->requestor, prop, pngAtom, 8, PropModeReplace, pngData,
                                        (int)pngLen);
                        reply.property = prop;
                    } else {
                        int slot = -1;
                        uint64_t now = NowMs();
                        for (int i = 0; i < MAX_INCR_TRANSFERS; i++) {
                            if (transfers[i].active && transfers[i].requestor == req->requestor &&
                                transfers[i].property == prop) {
                                slot = i;
                                break;
                            }
                            if (!transfers[i].active && slot < 0) {
                                slot = i;
                            }
                        }
                        if (slot >= 0) {
                            XSelectInput(dpy, req->requestor, PropertyChangeMask);
                            unsigned long totalSize = (unsigned long)pngLen;
                            XChangeProperty(dpy, req->requestor, prop, incrAtom, 32, PropModeReplace,
                                            (const unsigned char*)&totalSize, 1);
                            transfers[slot].active = true;
                            transfers[slot].requestor = req->requestor;
                            transfers[slot].property = prop;
                            transfers[slot].target = pngAtom;
                            transfers[slot].offset = 0;
                            transfers[slot].chunkSize = maxChunk;
                            transfers[slot].lastActivityMs = now;
                            reply.property = prop;
                        }
                    }
                }

                XSendEvent(dpy, req->requestor, False, 0, (XEvent*)&reply);
                XFlush(dpy);
            } else if (ev.type == PropertyNotify && ev.xproperty.state == PropertyDelete) {
                for (int i = 0; i < MAX_INCR_TRANSFERS; i++) {
                    IncrTransfer* tr = &transfers[i];
                    if (!tr->active || tr->requestor != ev.xproperty.window ||
                        tr->property != ev.xproperty.atom) {
                        continue;
                    }
                    if (tr->offset >= pngLen) {
                        XChangeProperty(dpy, tr->requestor, tr->property, tr->target, 8, PropModeReplace, NULL, 0);
                        tr->active = false;
                    } else {
                        size_t remaining = pngLen - tr->offset;
                        size_t n = remaining < tr->chunkSize ? remaining : tr->chunkSize;
                        XChangeProperty(dpy, tr->requestor, tr->property, tr->target, 8, PropModeReplace,
                                        pngData + tr->offset, (int)n);
                        tr->offset += n;
                        tr->lastActivityMs = NowMs();
                    }
                    XFlush(dpy);
                    break;
                }
            }
        }

        if (g_stopClipboard) {
            break;
        }

        uint64_t now = NowMs();
        bool anyTransfer = false;
        for (int i = 0; i < MAX_INCR_TRANSFERS; i++) {
            if (transfers[i].active) {
                if (now - transfers[i].lastActivityMs > INCR_TIMEOUT_MS) {
                    transfers[i].active = false;
                } else {
                    anyTransfer = true;
                }
            }
        }

        int timeoutMs = anyTransfer ? 500 : -1;
        int pret = poll(&pfd, 1, timeoutMs);
        if (pret < 0 && errno != EINTR) {
            break;
        }
        if (pret > 0 && (pfd.revents & (POLLERR | POLLHUP | POLLNVAL))) {
            break;
        }
    }

    XDestroyWindow(dpy, win);
    XCloseDisplay(dpy);
    _exit(0);
}

bool Screenshot_CopyPngToClipboardDaemon(const uint8_t* pngData, size_t pngLen) {
    if (!pngData || pngLen == 0) {
        return false;
    }

    int ackPipe[2];
    if (pipe(ackPipe) != 0) {
        perror("xde-screenshot: pipe");
        return false;
    }

    pid_t mid = fork();
    if (mid < 0) {
        perror("xde-screenshot: fork");
        close(ackPipe[0]);
        close(ackPipe[1]);
        return false;
    }

    if (mid == 0) {
        close(ackPipe[0]);
        if (setsid() < 0) {
            WriteAckByte(ackPipe[1], 0);
            close(ackPipe[1]);
            _exit(1);
        }
        pid_t grand = fork();
        if (grand < 0) {
            WriteAckByte(ackPipe[1], 0);
            close(ackPipe[1]);
            _exit(1);
        }
        if (grand > 0) {
            close(ackPipe[1]);
            _exit(0);
        }
        RunClipboardOwner(ackPipe[1], pngData, pngLen);
    }

    close(ackPipe[1]);
    int status = 0;
    pid_t wres;
    do {
        wres = waitpid(mid, &status, 0);
    } while (wres < 0 && errno == EINTR);

    uint8_t ok = 0;
    ssize_t rres;
    do {
        rres = read(ackPipe[0], &ok, 1);
    } while (rres < 0 && errno == EINTR);
    close(ackPipe[0]);

    return (wres >= 0 && WIFEXITED(status) && WEXITSTATUS(status) == 0 && rres == 1 && ok == 1);
}
