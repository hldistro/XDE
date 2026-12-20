#define _POSIX_C_SOURCE 200809L
#define _GNU_SOURCE
#include "x11_clip.h"

#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/extensions/XTest.h>
#include <X11/extensions/Xfixes.h>
#include <X11/keysym.h>
#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#define MAX_INCR_TRANSFERS 16
#define INCR_CHUNK_CAP (256U * 1024U)
#define TRANSFER_TIMEOUT_MS 10000ULL

typedef enum {
    READ_IDLE = 0,
    READ_TARGETS,
    READ_PWD_HINT,
    READ_DATA,
    READ_DATA_INCR,
} ReadState;

typedef struct {
    bool active;
    Window requestor;
    Atom property;
    Atom target;
    size_t offset;
    size_t chunkSize;
    uint64_t lastActivityMs;
} OutTransfer;

struct XdeClipCtx {
    Display* dpy;
    Window win;
    int xfixesEventBase;
    bool hasXtest;
    size_t maxChunk;

    Atom clipboard;
    Atom activeWinAtom;
    Atom targetsAtom;
    Atom timestampAtom;
    Atom saveTargetsAtom;
    Atom utf8Atom;
    Atom stringAtom;
    Atom textAtom;
    Atom textPlainAtom;
    Atom textPlainUtf8Atom;
    Atom pngAtom;
    Atom incrAtom;
    Atom pwdHintAtom;
    Atom readProp;
    Atom stampProp;

    XdeClipTextFn onText;
    XdeClipImageFn onImage;
    XdeClipOwnerLostFn onOwnerLost;
    void* userData;

    /* Outgoing owned selection state */
    bool isOwner;
    Time ownerTime;
    ClipboardItemKind ownedKind;
    uint8_t* ownedData;
    size_t ownedLen;
    OutTransfer outTransfers[MAX_INCR_TRANSFERS];

    /* Incoming selection read state */
    ReadState readState;
    Atom readTarget;
    Atom pendingDataTarget;
    uint8_t* readBuf;
    size_t readLen;
    size_t readCap;
    uint64_t readDeadlineMs;
};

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

static size_t CalcMaxChunkSize(Display* dpy) {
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

static void ResetRead(XdeClipCtx* ctx) {
    free(ctx->readBuf);
    ctx->readBuf = NULL;
    ctx->readLen = 0;
    ctx->readCap = 0;
    ctx->readState = READ_IDLE;
    ctx->readTarget = None;
    ctx->pendingDataTarget = None;
    ctx->readDeadlineMs = 0;
}

static bool AppendReadBuf(XdeClipCtx* ctx, const uint8_t* data, size_t len) {
    if (len == 0) {
        return true;
    }
    if (len > CLIPBOARD_MAX_ITEM_BYTES || ctx->readLen > CLIPBOARD_MAX_ITEM_BYTES - len) {
        return false;
    }
    size_t needed = ctx->readLen + len;
    if (needed > ctx->readCap) {
        size_t nextCap = ctx->readCap ? ctx->readCap : 65536U;
        while (nextCap < needed) {
            if (nextCap > CLIPBOARD_MAX_ITEM_BYTES / 2U) {
                nextCap = needed;
                break;
            }
            nextCap *= 2U;
        }
        uint8_t* grown = (uint8_t*)realloc(ctx->readBuf, nextCap);
        if (!grown) {
            return false;
        }
        ctx->readBuf = grown;
        ctx->readCap = nextCap;
    }
    memcpy(ctx->readBuf + ctx->readLen, data, len);
    ctx->readLen = needed;
    return true;
}

typedef struct {
    Window win;
    Atom atom;
} StampMatch;

static Bool MatchStampEvent(Display* dpy, XEvent* ev, XPointer arg) {
    (void)dpy;
    const StampMatch* m = (const StampMatch*)arg;
    return ev->type == PropertyNotify && ev->xproperty.window == m->win && ev->xproperty.atom == m->atom;
}

static Time AcquireServerTimestamp(XdeClipCtx* ctx) {
    unsigned char empty = 0;
    XChangeProperty(ctx->dpy, ctx->win, ctx->stampProp, XA_STRING, 8, PropModeAppend, &empty, 0);
    XFlush(ctx->dpy);

    StampMatch m = {.win = ctx->win, .atom = ctx->stampProp};
    struct pollfd pfd = {.fd = ConnectionNumber(ctx->dpy), .events = POLLIN, .revents = 0};
    uint64_t deadline = NowMs() + 500ULL;
    while (NowMs() < deadline) {
        XEvent ev;
        if (XCheckIfEvent(ctx->dpy, &ev, MatchStampEvent, (XPointer)&m)) {
            return ev.xproperty.time;
        }
        int rem = (int)(deadline - NowMs());
        if (rem <= 0) {
            break;
        }
        if (poll(&pfd, 1, rem) <= 0) {
            break;
        }
    }
    return CurrentTime;
}

static void StartReadTargets(XdeClipCtx* ctx, Time ts) {
    ResetRead(ctx);
    XDeleteProperty(ctx->dpy, ctx->win, ctx->readProp);
    ctx->readState = READ_TARGETS;
    ctx->readTarget = ctx->targetsAtom;
    ctx->readDeadlineMs = NowMs() + TRANSFER_TIMEOUT_MS;
    XConvertSelection(ctx->dpy, ctx->clipboard, ctx->targetsAtom, ctx->readProp, ctx->win, ts);
    XFlush(ctx->dpy);
}

static void StartReadTarget(XdeClipCtx* ctx, ReadState state, Atom target) {
    XDeleteProperty(ctx->dpy, ctx->win, ctx->readProp);
    ctx->readState = state;
    ctx->readTarget = target;
    ctx->readDeadlineMs = NowMs() + TRANSFER_TIMEOUT_MS;
    XConvertSelection(ctx->dpy, ctx->clipboard, target, ctx->readProp, ctx->win, CurrentTime);
    XFlush(ctx->dpy);
}

static void DeliverReadData(XdeClipCtx* ctx, const uint8_t* data, size_t len) {
    if (!data || len == 0) {
        return;
    }
    if (ctx->readTarget == ctx->pngAtom) {
        if (ctx->onImage) {
            ctx->onImage(data, len, ctx->userData);
        }
    } else {
        if (ctx->onText) {
            ctx->onText((const char*)data, len, ctx->userData);
        }
    }
}

static bool IsTargetPresent(const Atom* atoms, unsigned long count, Atom target) {
    for (unsigned long i = 0; i < count; i++) {
        if (atoms[i] == target) {
            return true;
        }
    }
    return false;
}

static void HandleReadProperty(XdeClipCtx* ctx, bool fromIncr) {
    Atom actualType = None;
    int actualFormat = 0;
    unsigned long nItems = 0;
    unsigned long bytesAfter = 0;
    unsigned char* prop = NULL;

    unsigned long maxWords = (CLIPBOARD_MAX_ITEM_BYTES / 4U) + 16U;
    int rc = XGetWindowProperty(ctx->dpy, ctx->win, ctx->readProp, 0, (long)maxWords, True, AnyPropertyType,
                                &actualType, &actualFormat, &nItems, &bytesAfter, &prop);
    if (rc != Success || !prop) {
        if (prop) {
            XFree(prop);
        }
        ResetRead(ctx);
        return;
    }

    size_t itemBytes = (actualFormat == 32) ? sizeof(unsigned long)
                       : (actualFormat == 16) ? 2U
                                              : 1U;
    size_t byteLen = nItems * itemBytes;

    if (ctx->readState == READ_TARGETS) {
        if (actualType == XA_ATOM && actualFormat == 32 && nItems > 0) {
            const Atom* atoms = (const Atom*)prop;
            Atom best = None;
            if (IsTargetPresent(atoms, nItems, ctx->pngAtom)) {
                best = ctx->pngAtom;
            } else if (IsTargetPresent(atoms, nItems, ctx->utf8Atom)) {
                best = ctx->utf8Atom;
            } else if (IsTargetPresent(atoms, nItems, ctx->textPlainUtf8Atom)) {
                best = ctx->textPlainUtf8Atom;
            } else if (IsTargetPresent(atoms, nItems, ctx->textPlainAtom)) {
                best = ctx->textPlainAtom;
            } else if (IsTargetPresent(atoms, nItems, ctx->stringAtom)) {
                best = ctx->stringAtom;
            } else if (IsTargetPresent(atoms, nItems, ctx->textAtom)) {
                best = ctx->textAtom;
            }

            if (best == None) {
                XFree(prop);
                ResetRead(ctx);
                return;
            }

            if (IsTargetPresent(atoms, nItems, ctx->pwdHintAtom)) {
                ctx->pendingDataTarget = best;
                XFree(prop);
                StartReadTarget(ctx, READ_PWD_HINT, ctx->pwdHintAtom);
                return;
            }

            XFree(prop);
            StartReadTarget(ctx, READ_DATA, best);
            return;
        }
        XFree(prop);
        ResetRead(ctx);
        return;
    }

    if (ctx->readState == READ_PWD_HINT) {
        bool isSecret = false;
        if (actualFormat == 8 && nItems > 0) {
            size_t cmpLen = nItems < 16 ? nItems : 16;
            char tmp[20];
            memcpy(tmp, prop, cmpLen);
            tmp[cmpLen] = '\0';
            if (strcasecmp(tmp, "secret") == 0) {
                isSecret = true;
            }
        }
        Atom nextTarget = ctx->pendingDataTarget;
        XFree(prop);
        if (isSecret || nextTarget == None) {
            ResetRead(ctx);
            return;
        }
        StartReadTarget(ctx, READ_DATA, nextTarget);
        return;
    }

    if (!fromIncr && ctx->readState == READ_DATA) {
        if (actualType == ctx->incrAtom) {
            XFree(prop);
            free(ctx->readBuf);
            ctx->readBuf = NULL;
            ctx->readLen = 0;
            ctx->readCap = 0;
            ctx->readState = READ_DATA_INCR;
            ctx->readDeadlineMs = NowMs() + TRANSFER_TIMEOUT_MS;
            return;
        }
        if (actualFormat == 8 && byteLen > 0 && byteLen <= CLIPBOARD_MAX_ITEM_BYTES) {
            DeliverReadData(ctx, prop, byteLen);
        }
        XFree(prop);
        ResetRead(ctx);
        return;
    }

    if (fromIncr && ctx->readState == READ_DATA_INCR) {
        if (byteLen == 0) {
            XFree(prop);
            if (ctx->readBuf && ctx->readLen > 0) {
                DeliverReadData(ctx, ctx->readBuf, ctx->readLen);
            }
            ResetRead(ctx);
            return;
        }
        if (actualFormat != 8 || !AppendReadBuf(ctx, prop, byteLen)) {
            XFree(prop);
            ResetRead(ctx);
            return;
        }
        ctx->readDeadlineMs = NowMs() + TRANSFER_TIMEOUT_MS;
        XFree(prop);
        return;
    }

    XFree(prop);
}

static void HandleSelectionRequest(XdeClipCtx* ctx, const XSelectionRequestEvent* req) {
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
    if (!ctx->isOwner || !ctx->ownedData || ctx->ownedLen == 0 || req->selection != ctx->clipboard) {
        XSendEvent(ctx->dpy, req->requestor, False, 0, (XEvent*)&reply);
        XFlush(ctx->dpy);
        return;
    }

    if (req->target == ctx->targetsAtom) {
        if (ctx->ownedKind == CLIP_ITEM_IMAGE) {
            Atom offered[4] = {ctx->targetsAtom, ctx->timestampAtom, ctx->saveTargetsAtom, ctx->pngAtom};
            XChangeProperty(ctx->dpy, req->requestor, prop, XA_ATOM, 32, PropModeReplace,
                            (const unsigned char*)offered, 4);
        } else {
            Atom offered[8] = {ctx->targetsAtom, ctx->timestampAtom, ctx->saveTargetsAtom, ctx->utf8Atom,
                               ctx->textPlainUtf8Atom, ctx->textPlainAtom, ctx->stringAtom, ctx->textAtom};
            XChangeProperty(ctx->dpy, req->requestor, prop, XA_ATOM, 32, PropModeReplace,
                            (const unsigned char*)offered, 8);
        }
        reply.property = prop;
    } else if (req->target == ctx->timestampAtom) {
        unsigned long tsVal = (unsigned long)ctx->ownerTime;
        XChangeProperty(ctx->dpy, req->requestor, prop, XA_INTEGER, 32, PropModeReplace,
                        (const unsigned char*)&tsVal, 1);
        reply.property = prop;
    } else if (req->target == ctx->saveTargetsAtom) {
        XChangeProperty(ctx->dpy, req->requestor, prop, XA_ATOM, 32, PropModeReplace, NULL, 0);
        reply.property = prop;
    } else {
        bool targetOk = false;
        Atom replyType = req->target;
        if (ctx->ownedKind == CLIP_ITEM_IMAGE) {
            targetOk = (req->target == ctx->pngAtom);
        } else {
            targetOk = (req->target == ctx->utf8Atom || req->target == ctx->textPlainUtf8Atom ||
                        req->target == ctx->textPlainAtom || req->target == ctx->stringAtom ||
                        req->target == ctx->textAtom);
            if (req->target == ctx->textAtom) {
                replyType = ctx->utf8Atom;
            }
        }

        if (targetOk) {
            if (ctx->ownedLen <= ctx->maxChunk) {
                XChangeProperty(ctx->dpy, req->requestor, prop, replyType, 8, PropModeReplace, ctx->ownedData,
                                (int)ctx->ownedLen);
                reply.property = prop;
            } else {
                int slot = -1;
                for (int i = 0; i < MAX_INCR_TRANSFERS; i++) {
                    if (ctx->outTransfers[i].active && ctx->outTransfers[i].requestor == req->requestor &&
                        ctx->outTransfers[i].property == prop) {
                        slot = i;
                        break;
                    }
                    if (!ctx->outTransfers[i].active && slot < 0) {
                        slot = i;
                    }
                }
                if (slot >= 0) {
                    XSelectInput(ctx->dpy, req->requestor, PropertyChangeMask);
                    unsigned long totalSize = (unsigned long)ctx->ownedLen;
                    XChangeProperty(ctx->dpy, req->requestor, prop, ctx->incrAtom, 32, PropModeReplace,
                                    (const unsigned char*)&totalSize, 1);
                    ctx->outTransfers[slot].active = true;
                    ctx->outTransfers[slot].requestor = req->requestor;
                    ctx->outTransfers[slot].property = prop;
                    ctx->outTransfers[slot].target = replyType;
                    ctx->outTransfers[slot].offset = 0;
                    ctx->outTransfers[slot].chunkSize = ctx->maxChunk;
                    ctx->outTransfers[slot].lastActivityMs = NowMs();
                    reply.property = prop;
                }
            }
        }
    }

    XSendEvent(ctx->dpy, req->requestor, False, 0, (XEvent*)&reply);
    XFlush(ctx->dpy);
}

XdeClipCtx* XdeClip_Create(XdeClipTextFn onText, XdeClipImageFn onImage, XdeClipOwnerLostFn onOwnerLost,
                           void* userData) {
    Display* dpy = XOpenDisplay(NULL);
    if (!dpy) {
        fprintf(stderr, "xde-clipboardd: failed to open X display\n");
        return NULL;
    }

    int evBase = 0, errBase = 0;
    if (!XFixesQueryExtension(dpy, &evBase, &errBase)) {
        fprintf(stderr, "xde-clipboardd: XFixes extension is not available\n");
        XCloseDisplay(dpy);
        return NULL;
    }

    XdeClipCtx* ctx = (XdeClipCtx*)calloc(1, sizeof(XdeClipCtx));
    if (!ctx) {
        XCloseDisplay(dpy);
        return NULL;
    }

    XSetErrorHandler(IgnoreXErrors);
    ctx->dpy = dpy;
    ctx->xfixesEventBase = evBase;
    int xtEv = 0, xtErr = 0, xtMaj = 0, xtMin = 0;
    ctx->hasXtest = XTestQueryExtension(dpy, &xtEv, &xtErr, &xtMaj, &xtMin) != 0;
    ctx->maxChunk = CalcMaxChunkSize(dpy);
    ctx->onText = onText;
    ctx->onImage = onImage;
    ctx->onOwnerLost = onOwnerLost;
    ctx->userData = userData;

    int screen = DefaultScreen(dpy);
    Window root = RootWindow(dpy, screen);
    XSetWindowAttributes swa;
    memset(&swa, 0, sizeof(swa));
    swa.override_redirect = True;
    swa.event_mask = PropertyChangeMask;
    ctx->win = XCreateWindow(dpy, root, -100, -100, 1, 1, 0, CopyFromParent, InputOutput, CopyFromParent,
                             CWOverrideRedirect | CWEventMask, &swa);

    ctx->clipboard = XInternAtom(dpy, "CLIPBOARD", False);
    ctx->activeWinAtom = XInternAtom(dpy, "_NET_ACTIVE_WINDOW", False);
    ctx->targetsAtom = XInternAtom(dpy, "TARGETS", False);
    ctx->timestampAtom = XInternAtom(dpy, "TIMESTAMP", False);
    ctx->saveTargetsAtom = XInternAtom(dpy, "SAVE_TARGETS", False);
    ctx->utf8Atom = XInternAtom(dpy, "UTF8_STRING", False);
    ctx->stringAtom = XA_STRING;
    ctx->textAtom = XInternAtom(dpy, "TEXT", False);
    ctx->textPlainAtom = XInternAtom(dpy, "text/plain", False);
    ctx->textPlainUtf8Atom = XInternAtom(dpy, "text/plain;charset=utf-8", False);
    ctx->pngAtom = XInternAtom(dpy, "image/png", False);
    ctx->incrAtom = XInternAtom(dpy, "INCR", False);
    ctx->pwdHintAtom = XInternAtom(dpy, "x-kde-passwordManagerHint", False);
    ctx->readProp = XInternAtom(dpy, "_XDE_CLIP_READ", False);
    ctx->stampProp = XInternAtom(dpy, "_XDE_CLIP_STAMP", False);

    XFixesSelectSelectionInput(dpy, ctx->win, ctx->clipboard,
                               XFixesSetSelectionOwnerNotifyMask | XFixesSelectionWindowDestroyNotifyMask |
                                   XFixesSelectionClientCloseNotifyMask);
    XFlush(dpy);
    return ctx;
}

void XdeClip_Destroy(XdeClipCtx* ctx) {
    if (!ctx) {
        return;
    }
    ResetRead(ctx);
    free(ctx->ownedData);
    if (ctx->dpy) {
        if (ctx->win != None) {
            XDestroyWindow(ctx->dpy, ctx->win);
        }
        XCloseDisplay(ctx->dpy);
    }
    free(ctx);
}

int XdeClip_GetFd(const XdeClipCtx* ctx) {
    return (ctx && ctx->dpy) ? ConnectionNumber(ctx->dpy) : -1;
}

bool XdeClip_HasActiveTransfer(const XdeClipCtx* ctx) {
    if (!ctx) {
        return false;
    }
    if (ctx->readState != READ_IDLE) {
        return true;
    }
    for (int i = 0; i < MAX_INCR_TRANSFERS; i++) {
        if (ctx->outTransfers[i].active) {
            return true;
        }
    }
    return false;
}

void XdeClip_RequestCurrent(XdeClipCtx* ctx) {
    if (!ctx || !ctx->dpy) {
        return;
    }
    Window owner = XGetSelectionOwner(ctx->dpy, ctx->clipboard);
    if (owner != None && owner != ctx->win) {
        StartReadTargets(ctx, CurrentTime);
    }
}

bool XdeClip_ClaimItem(XdeClipCtx* ctx, const ClipboardItem* item) {
    if (!ctx || !ctx->dpy || !item || !item->data || item->size == 0) {
        return false;
    }

    uint8_t* copy = (uint8_t*)malloc(item->size);
    if (!copy) {
        return false;
    }
    memcpy(copy, item->data, item->size);

    memset(ctx->outTransfers, 0, sizeof(ctx->outTransfers));
    free(ctx->ownedData);
    ctx->ownedData = copy;
    ctx->ownedLen = item->size;
    ctx->ownedKind = item->kind;

    ctx->ownerTime = AcquireServerTimestamp(ctx);
    XSetSelectionOwner(ctx->dpy, ctx->clipboard, ctx->win, ctx->ownerTime);
    XSync(ctx->dpy, False);

    ctx->isOwner = (XGetSelectionOwner(ctx->dpy, ctx->clipboard) == ctx->win);
    return ctx->isOwner;
}

void XdeClip_ProcessEvents(XdeClipCtx* ctx) {
    if (!ctx || !ctx->dpy) {
        return;
    }

    while (XPending(ctx->dpy) > 0) {
        XEvent ev;
        XNextEvent(ctx->dpy, &ev);

        if (ev.type == ctx->xfixesEventBase + XFixesSelectionNotify) {
            const XFixesSelectionNotifyEvent* sev = (const XFixesSelectionNotifyEvent*)&ev;
            if (sev->selection != ctx->clipboard) {
                continue;
            }
            if (sev->subtype == XFixesSetSelectionOwnerNotify) {
                if (sev->owner != None && sev->owner != ctx->win) {
                    StartReadTargets(ctx, CurrentTime);
                }
            } else if (sev->subtype == XFixesSelectionWindowDestroyNotify ||
                       sev->subtype == XFixesSelectionClientCloseNotify) {
                if (!ctx->isOwner && sev->owner != ctx->win && ctx->onOwnerLost) {
                    ctx->onOwnerLost(ctx->userData);
                }
            }
        } else if (ev.type == SelectionClear) {
            if (ev.xselectionclear.selection == ctx->clipboard) {
                ctx->isOwner = false;
                memset(ctx->outTransfers, 0, sizeof(ctx->outTransfers));
            }
        } else if (ev.type == SelectionRequest) {
            HandleSelectionRequest(ctx, &ev.xselectionrequest);
        } else if (ev.type == SelectionNotify) {
            if (ev.xselection.selection == ctx->clipboard && ctx->readState != READ_IDLE) {
                if (ev.xselection.property == None) {
                    if (ctx->readState == READ_PWD_HINT && ctx->pendingDataTarget != None) {
                        Atom next = ctx->pendingDataTarget;
                        StartReadTarget(ctx, READ_DATA, next);
                    } else if (ctx->readState == READ_TARGETS) {
                        StartReadTarget(ctx, READ_DATA, ctx->utf8Atom);
                    } else {
                        ResetRead(ctx);
                    }
                } else if (ev.xselection.property == ctx->readProp) {
                    HandleReadProperty(ctx, false);
                }
            }
        } else if (ev.type == PropertyNotify) {
            if (ev.xproperty.window == ctx->win && ev.xproperty.atom == ctx->readProp &&
                ev.xproperty.state == PropertyNewValue && ctx->readState == READ_DATA_INCR) {
                HandleReadProperty(ctx, true);
            } else if (ev.xproperty.state == PropertyDelete && ctx->isOwner && ctx->ownedData) {
                for (int i = 0; i < MAX_INCR_TRANSFERS; i++) {
                    OutTransfer* tr = &ctx->outTransfers[i];
                    if (!tr->active || tr->requestor != ev.xproperty.window ||
                        tr->property != ev.xproperty.atom) {
                        continue;
                    }
                    if (tr->offset >= ctx->ownedLen) {
                        XChangeProperty(ctx->dpy, tr->requestor, tr->property, tr->target, 8, PropModeReplace,
                                        NULL, 0);
                        tr->active = false;
                    } else {
                        size_t remaining = ctx->ownedLen - tr->offset;
                        size_t n = remaining < tr->chunkSize ? remaining : tr->chunkSize;
                        XChangeProperty(ctx->dpy, tr->requestor, tr->property, tr->target, 8, PropModeReplace,
                                        ctx->ownedData + tr->offset, (int)n);
                        tr->offset += n;
                        tr->lastActivityMs = NowMs();
                    }
                    XFlush(ctx->dpy);
                    break;
                }
            }
        }
    }

    uint64_t now = NowMs();
    if (ctx->readState != READ_IDLE && now > ctx->readDeadlineMs) {
        ResetRead(ctx);
    }
    for (int i = 0; i < MAX_INCR_TRANSFERS; i++) {
        if (ctx->outTransfers[i].active && now - ctx->outTransfers[i].lastActivityMs > TRANSFER_TIMEOUT_MS) {
            ctx->outTransfers[i].active = false;
        }
    }
}

static bool IsTerminalClass(const char* name) {
    if (!name || !name[0]) {
        return false;
    }
    static const char* const exact[] = {
        "st", "st-256color", "foot", "rio", "zutty", "tilda", "guake", "yakuake", "sakura",
        "rxvt", "tabby", "hyper", "warp", "terminology", "qterminal", "lxterminal",
    };
    for (size_t i = 0; i < sizeof(exact) / sizeof(exact[0]); i++) {
        if (strcasecmp(name, exact[i]) == 0) {
            return true;
        }
    }
    static const char* const substr[] = {
        "terminal", "kitty", "alacritty", "wezterm", "konsole", "urxvt", "xterm", "ghostty", "tilix", "terminator",
    };
    for (size_t i = 0; i < sizeof(substr) / sizeof(substr[0]); i++) {
        if (strcasestr(name, substr[i]) != NULL) {
            return true;
        }
    }
    return false;
}

static bool WindowIsTerminal(Display* dpy, Window win) {
    XClassHint hint;
    memset(&hint, 0, sizeof(hint));
    if (!XGetClassHint(dpy, win, &hint)) {
        return false;
    }
    bool isTerm = IsTerminalClass(hint.res_class) || IsTerminalClass(hint.res_name);
    if (hint.res_name) {
        XFree(hint.res_name);
    }
    if (hint.res_class) {
        XFree(hint.res_class);
    }
    return isTerm;
}

Window XdeClip_GetActiveWindow(XdeClipCtx* ctx, Window excludeWin) {
    if (!ctx || !ctx->dpy) {
        return None;
    }
    Window root = DefaultRootWindow(ctx->dpy);
    Atom actualType = None;
    int actualFormat = 0;
    unsigned long nItems = 0, bytesAfter = 0;
    unsigned char* prop = NULL;

    if (ctx->activeWinAtom != None &&
        XGetWindowProperty(ctx->dpy, root, ctx->activeWinAtom, 0, 1, False, XA_WINDOW, &actualType, &actualFormat,
                           &nItems, &bytesAfter, &prop) == Success &&
        prop && actualType == XA_WINDOW && actualFormat == 32 && nItems == 1) {
        Window w = *(const Window*)prop;
        XFree(prop);
        if (w != None && w != root && w != ctx->win && w != excludeWin) {
            return w;
        }
    } else if (prop) {
        XFree(prop);
    }

    Window focused = None;
    int revert = RevertToNone;
    XGetInputFocus(ctx->dpy, &focused, &revert);
    if (focused == None || focused == PointerRoot || focused == root || focused == ctx->win ||
        focused == excludeWin) {
        return None;
    }
    return focused;
}

void XdeClip_RestoreFocus(XdeClipCtx* ctx, Window targetWin) {
    if (!ctx || !ctx->dpy || targetWin == None) {
        return;
    }
    Window root = DefaultRootWindow(ctx->dpy);
    if (ctx->activeWinAtom != None) {
        XEvent ev;
        memset(&ev, 0, sizeof(ev));
        ev.xclient.type = ClientMessage;
        ev.xclient.window = targetWin;
        ev.xclient.message_type = ctx->activeWinAtom;
        ev.xclient.format = 32;
        ev.xclient.data.l[0] = 2;
        ev.xclient.data.l[1] = CurrentTime;
        XSendEvent(ctx->dpy, root, False, SubstructureNotifyMask | SubstructureRedirectMask, &ev);
    }
    XSetInputFocus(ctx->dpy, targetWin, RevertToParent, CurrentTime);
    XFlush(ctx->dpy);
}

static bool FocusIsInsideWindow(Display* dpy, Window target) {
    Window focused;
    int revert;
    XGetInputFocus(dpy, &focused, &revert);
    while (focused != None && focused != PointerRoot && focused != DefaultRootWindow(dpy)) {
        if (focused == target) {
            return true;
        }
        Window root, parent, *children = NULL;
        unsigned int count;
        if (!XQueryTree(dpy, focused, &root, &parent, &children, &count)) {
            return false;
        }
        XFree(children);
        focused = parent;
    }
    return false;
}

bool XdeClip_SendPaste(XdeClipCtx* ctx, Window targetWin) {
    if (!ctx || !ctx->dpy || !ctx->hasXtest || targetWin == None) {
        return false;
    }
    XWindowAttributes attrs;
    if (!XGetWindowAttributes(ctx->dpy, targetWin, &attrs) || attrs.map_state != IsViewable) {
        return false;
    }

    KeyCode kcCtrl = XKeysymToKeycode(ctx->dpy, XK_Control_L);
    KeyCode kcShift = XKeysymToKeycode(ctx->dpy, XK_Shift_L);
    KeyCode kcV = XKeysymToKeycode(ctx->dpy, XK_v);
    if (kcCtrl == 0 || kcV == 0) {
        return false;
    }

    bool useShift = WindowIsTerminal(ctx->dpy, targetWin) && kcShift != 0;
    /* Keep other clients from switching focus between the check and the synthetic keystrokes. */
    XGrabServer(ctx->dpy);
    if (!FocusIsInsideWindow(ctx->dpy, targetWin)) {
        XUngrabServer(ctx->dpy);
        XFlush(ctx->dpy);
        return false;
    }
    XTestFakeKeyEvent(ctx->dpy, kcCtrl, True, CurrentTime);
    if (useShift) {
        XTestFakeKeyEvent(ctx->dpy, kcShift, True, CurrentTime);
    }
    XTestFakeKeyEvent(ctx->dpy, kcV, True, CurrentTime);
    XTestFakeKeyEvent(ctx->dpy, kcV, False, CurrentTime);
    if (useShift) {
        XTestFakeKeyEvent(ctx->dpy, kcShift, False, CurrentTime);
    }
    XTestFakeKeyEvent(ctx->dpy, kcCtrl, False, CurrentTime);
    XUngrabServer(ctx->dpy);
    XFlush(ctx->dpy);
    return true;
}
