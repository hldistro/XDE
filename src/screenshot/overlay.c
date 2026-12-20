#define _POSIX_C_SOURCE 200809L
#include "overlay.h"

#include "../common/xde_ipc.h"
#include "../common/xde_palette.h"

#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/cursorfont.h>
#include <X11/keysym.h>
#include <cairo/cairo-xlib.h>
#include <cairo/cairo.h>
#include <errno.h>
#include <math.h>
#include <poll.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#define MIN_SELECTION_PX 4
#define PI_VAL 3.14159265358979323846
#define FRAME_STEP_MS 8ULL /* ~125 Hz pacing while animating */

#define ENTER_DUR_MS 180.0
#define CANCEL_DUR_MS 140.0
#define FLASH_DUR_MS 240.0
#define FULL_FLASH_DUR_MS 210.0
#define DIM_TARGET_ALPHA 0.44

typedef enum {
    PHASE_ENTER = 0,
    PHASE_SELECT,
    PHASE_FLASH,
    PHASE_CANCEL,
} OverlayPhase;

typedef struct {
    Display* dpy;
    Window win;
    Pixmap frozenPix;
    Pixmap backbuf;
    GC gc;
    cairo_surface_t* frozenSurf;
    cairo_surface_t* backSurf;
    cairo_t* cr;
    int width;
    int height;
    double accentR;
    double accentG;
    double accentB;

    OverlayPhase phase;
    uint64_t phaseStartMs;
    uint64_t lastFrameMs;

    bool dragging;
    bool hasPointer;
    int ptrX;
    int ptrY;
    int startX;
    int startY;
    int currX;
    int currY;
    ScreenshotRect flashRect;

    double hintVis;
    double selVis;
    double guideVis;
} OverlayCtx;

static uint64_t NowMs(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000ULL);
}

static double Clamp01(double t) {
    if (t <= 0.0) {
        return 0.0;
    }
    if (t >= 1.0) {
        return 1.0;
    }
    return t;
}

static double EaseOutCubic(double t) {
    double x = 1.0 - Clamp01(t);
    return 1.0 - x * x * x;
}

static double EaseInOutCubic(double t) {
    double x = Clamp01(t);
    return x < 0.5 ? 4.0 * x * x * x : 1.0 - pow(-2.0 * x + 2.0, 3.0) * 0.5;
}

static double DampVal(double cur, double target, double speed, double dtSec) {
    if (fabs(target - cur) < 0.002) {
        return target;
    }
    double alpha = 1.0 - exp(-speed * dtSec);
    double next = cur + (target - cur) * alpha;
    return fabs(target - next) < 0.002 ? target : next;
}

static void Overlay_AddRoundedRect(cairo_t* cr, double x, double y, double w, double h, double r) {
    if (r > w * 0.5) {
        r = w * 0.5;
    }
    if (r > h * 0.5) {
        r = h * 0.5;
    }
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -PI_VAL * 0.5, 0.0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0.0, PI_VAL * 0.5);
    cairo_arc(cr, x + r, y + h - r, r, PI_VAL * 0.5, PI_VAL);
    cairo_arc(cr, x + r, y + r, r, PI_VAL, PI_VAL * 1.5);
    cairo_close_path(cr);
}

static void Overlay_SetWindowHints(Display* dpy, Window win) {
    XClassHint* classHint = XAllocClassHint();
    if (classHint) {
        classHint->res_name = "xde-screenshot";
        classHint->res_class = "xde-screenshot";
        XSetClassHint(dpy, win, classHint);
        XFree(classHint);
    }
    XStoreName(dpy, win, "Screenshot");

    Atom winTypeAtom = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE", False);
    Atom dockAtom = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_DOCK", False);
    XChangeProperty(dpy, win, winTypeAtom, XA_ATOM, 32, PropModeReplace, (const unsigned char*)&dockAtom, 1);
}

static ScreenshotRect Overlay_CurrentRect(const OverlayCtx* ctx) {
    ScreenshotRect r = {0, 0, 0, 0};
    int x0 = ctx->startX < ctx->currX ? ctx->startX : ctx->currX;
    int y0 = ctx->startY < ctx->currY ? ctx->startY : ctx->currY;
    int x1 = ctx->startX > ctx->currX ? ctx->startX : ctx->currX;
    int y1 = ctx->startY > ctx->currY ? ctx->startY : ctx->currY;
    if (x0 < 0) {
        x0 = 0;
    }
    if (y0 < 0) {
        y0 = 0;
    }
    if (x1 > ctx->width) {
        x1 = ctx->width;
    }
    if (y1 > ctx->height) {
        y1 = ctx->height;
    }
    r.x = x0;
    r.y = y0;
    r.width = x1 - x0;
    r.height = y1 - y0;
    return r;
}

static void Overlay_DrawCornerBrackets(cairo_t* cr, double x, double y, double w, double h, double arm,
                                       double thickness, double r, double g, double b, double alpha) {
    if (alpha <= 0.002 || w < 2.0 || h < 2.0) {
        return;
    }
    double len = arm;
    if (len > w * 0.4) {
        len = w * 0.4;
    }
    if (len > h * 0.4) {
        len = h * 0.4;
    }
    if (len < 2.0) {
        return;
    }

    cairo_save(cr);
    cairo_set_line_width(cr, thickness);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    cairo_set_source_rgba(cr, r, g, b, alpha);

    /* Top-left */
    cairo_new_path(cr);
    cairo_move_to(cr, x, y + len);
    cairo_line_to(cr, x, y);
    cairo_line_to(cr, x + len, y);
    /* Top-right */
    cairo_move_to(cr, x + w - len, y);
    cairo_line_to(cr, x + w, y);
    cairo_line_to(cr, x + w, y + len);
    /* Bottom-right */
    cairo_move_to(cr, x + w, y + h - len);
    cairo_line_to(cr, x + w, y + h);
    cairo_line_to(cr, x + w - len, y + h);
    /* Bottom-left */
    cairo_move_to(cr, x + len, y + h);
    cairo_line_to(cr, x, y + h);
    cairo_line_to(cr, x, y + h - len);
    cairo_stroke(cr);
    cairo_restore(cr);
}

static void Overlay_DrawPill(cairo_t* cr, const char* text, double x, double y, double fontSize, double padX,
                             double padY, double alpha) {
    if (alpha <= 0.002) {
        return;
    }
    cairo_select_font_face(cr, "sans-serif", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(cr, fontSize);

    cairo_text_extents_t ext;
    cairo_text_extents(cr, text, &ext);
    double boxW = ext.width + padX * 2.0;
    double boxH = ext.height + padY * 2.0;

    /* Subtle layered shadow for separation on bright backgrounds. */
    Overlay_AddRoundedRect(cr, x - 1.0, y + 3.0, boxW + 2.0, boxH + 1.0, 9.0);
    cairo_set_source_rgba(cr, 0.0, 0.0, 0.0, 0.16 * alpha);
    cairo_fill(cr);

    Overlay_AddRoundedRect(cr, x, y + 1.5, boxW, boxH, 8.0);
    cairo_set_source_rgba(cr, 0.0, 0.0, 0.0, 0.24 * alpha);
    cairo_fill(cr);

    Overlay_AddRoundedRect(cr, x, y, boxW, boxH, 8.0);
    cairo_set_source_rgba(cr, 0.07, 0.08, 0.10, 0.88 * alpha);
    cairo_fill_preserve(cr);
    cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.20 * alpha);
    cairo_set_line_width(cr, 1.0);
    cairo_stroke(cr);

    cairo_set_source_rgba(cr, 0.95, 0.96, 0.98, alpha);
    cairo_move_to(cr, x + padX - ext.x_bearing, y + padY - ext.y_bearing);
    cairo_show_text(cr, text);
}

static void Overlay_Render(OverlayCtx* ctx, uint64_t nowMs, bool copyToWindow) {
    double dimAlpha = DIM_TARGET_ALPHA;
    double hintAlpha = ctx->hintVis;
    double hintOffsetY = (1.0 - ctx->hintVis) * 10.0;
    double guideAlpha = ctx->guideVis;
    double selAlpha = ctx->selVis;
    double selExpand = 0.0;
    double flashAlpha = 0.0;
    double badgeOffsetY = 0.0;
    bool drawSel = false;
    ScreenshotRect sel = {0, 0, 0, 0};

    if (ctx->phase == PHASE_ENTER) {
        double p = EaseOutCubic((double)(nowMs - ctx->phaseStartMs) / ENTER_DUR_MS);
        dimAlpha = DIM_TARGET_ALPHA * p;
        hintAlpha = p * ctx->hintVis;
        hintOffsetY = (1.0 - p) * 14.0;
        guideAlpha = p * ctx->guideVis;
    } else if (ctx->phase == PHASE_CANCEL) {
        double p = 1.0 - EaseOutCubic((double)(nowMs - ctx->phaseStartMs) / CANCEL_DUR_MS);
        dimAlpha = DIM_TARGET_ALPHA * p;
        hintAlpha = p * ctx->hintVis;
        hintOffsetY = (1.0 - p) * 8.0;
        guideAlpha = p * ctx->guideVis;
        selAlpha = p * ctx->selVis;
    } else if (ctx->phase == PHASE_FLASH) {
        double raw = Clamp01((double)(nowMs - ctx->phaseStartMs) / FLASH_DUR_MS);
        double fade = 1.0 - EaseInOutCubic(raw);
        if (raw < 0.14) {
            flashAlpha = 0.72 * EaseOutCubic(raw / 0.14);
        } else {
            double ft = (raw - 0.14) / 0.86;
            flashAlpha = 0.72 * (1.0 - EaseOutCubic(ft));
        }
        dimAlpha = DIM_TARGET_ALPHA * fade;
        hintAlpha = 0.0;
        guideAlpha = 0.0;
        selAlpha = fade;
        selExpand = EaseOutCubic(raw) * 8.0;
        badgeOffsetY = -EaseOutCubic(raw) * 6.0;
        sel = ctx->flashRect;
        drawSel = (sel.width >= 1 && sel.height >= 1);
    }

    if (ctx->phase == PHASE_SELECT && ctx->dragging) {
        sel = Overlay_CurrentRect(ctx);
        drawSel = (sel.width >= 1 && sel.height >= 1);
    }

    cairo_t* cr = ctx->cr;
    cairo_save(cr);

    /* Fast server-to-server copy of the frozen screenshot. */
    cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
    cairo_set_source_surface(cr, ctx->frozenSurf, 0.0, 0.0);
    cairo_paint(cr);

    cairo_set_operator(cr, CAIRO_OPERATOR_OVER);

    /* Dim layer with crisp cutout inside the selection rectangle. */
    if (dimAlpha > 0.002) {
        cairo_set_source_rgba(cr, 0.0, 0.0, 0.0, dimAlpha);
        if (drawSel) {
            cairo_set_fill_rule(cr, CAIRO_FILL_RULE_EVEN_ODD);
            cairo_new_path(cr);
            cairo_rectangle(cr, 0.0, 0.0, (double)ctx->width, (double)ctx->height);
            cairo_rectangle(cr, (double)sel.x, (double)sel.y, (double)sel.width, (double)sel.height);
            cairo_fill(cr);
            cairo_set_fill_rule(cr, CAIRO_FILL_RULE_WINDING);
        } else {
            cairo_rectangle(cr, 0.0, 0.0, (double)ctx->width, (double)ctx->height);
            cairo_fill(cr);
        }
    }

    /* Subtle viewfinder guides tracking the pointer before dragging starts. */
    if (ctx->hasPointer && guideAlpha > 0.002 && !ctx->dragging && ctx->phase != PHASE_FLASH) {
        double px = (double)ctx->ptrX + 0.5;
        double py = (double)ctx->ptrY + 0.5;
        cairo_set_line_width(cr, 1.0);
        cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.14 * guideAlpha);
        cairo_new_path(cr);
        cairo_move_to(cr, px, 0.0);
        cairo_line_to(cr, px, (double)ctx->height);
        cairo_move_to(cr, 0.0, py);
        cairo_line_to(cr, (double)ctx->width, py);
        cairo_stroke(cr);
    }

    /* Shutter flash inside the captured region. */
    if (drawSel && flashAlpha > 0.002) {
        cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, flashAlpha);
        cairo_rectangle(cr, (double)sel.x, (double)sel.y, (double)sel.width, (double)sel.height);
        cairo_fill(cr);
    }

    /* Selection border, corner L-brackets, and dimension badge. */
    if (drawSel && selAlpha > 0.002) {
        double sx = (double)sel.x - selExpand;
        double sy = (double)sel.y - selExpand;
        double sw = (double)sel.width + selExpand * 2.0;
        double sh = (double)sel.height + selExpand * 2.0;

        /* Outer dark hairline ensures crisp separation on bright wallpapers. */
        cairo_set_line_width(cr, 1.0);
        cairo_set_source_rgba(cr, 0.0, 0.0, 0.0, 0.48 * selAlpha);
        cairo_rectangle(cr, sx - 1.5, sy - 1.5, sw + 3.0, sh + 3.0);
        cairo_stroke(cr);

        /* Primary accent border. */
        cairo_set_line_width(cr, 1.5);
        cairo_set_source_rgba(cr, ctx->accentR, ctx->accentG, ctx->accentB, 0.96 * selAlpha);
        cairo_rectangle(cr, sx - 0.5, sy - 0.5, sw + 1.0, sh + 1.0);
        cairo_stroke(cr);

        /* Corner viewfinder L-brackets. */
        Overlay_DrawCornerBrackets(cr, sx - 1.0, sy - 1.0, sw + 2.0, sh + 2.0, 18.0, 3.0,
                                   1.0, 1.0, 1.0, 0.96 * selAlpha);

        char label[64];
        snprintf(label, sizeof(label), "%d \xC3\x97 %d", sel.width, sel.height);
        double fontSize = 13.0;
        double padX = 10.0;
        double padY = 5.0;
        cairo_select_font_face(cr, "sans-serif", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
        cairo_set_font_size(cr, fontSize);
        cairo_text_extents_t ext;
        cairo_text_extents(cr, label, &ext);
        double pillW = ext.width + padX * 2.0;
        double pillH = ext.height + padY * 2.0;

        double bx = (double)sel.x;
        double by = (double)sel.y - pillH - 10.0 + badgeOffsetY;
        if (by < 8.0) {
            by = (double)sel.y + (double)sel.height + 10.0 + badgeOffsetY;
        }
        if (by + pillH > (double)ctx->height - 8.0) {
            by = (double)sel.y + 10.0 + badgeOffsetY;
        }
        if (bx + pillW > (double)ctx->width - 8.0) {
            bx = (double)ctx->width - pillW - 8.0;
        }
        if (bx < 8.0) {
            bx = 8.0;
        }
        Overlay_DrawPill(cr, label, bx, by, fontSize, padX, padY, selAlpha);
    }

    /* Bottom hint pill. */
    if (hintAlpha > 0.002) {
        const char* hint = "Drag to select  \xE2\x80\xA2  Enter for full screen  \xE2\x80\xA2  Esc to cancel";
        double fontSize = 14.0;
        double padX = 15.0;
        double padY = 8.0;
        cairo_select_font_face(cr, "sans-serif", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
        cairo_set_font_size(cr, fontSize);
        cairo_text_extents_t ext;
        cairo_text_extents(cr, hint, &ext);
        double pillW = ext.width + padX * 2.0;
        double pillH = ext.height + padY * 2.0;
        double hx = ((double)ctx->width - pillW) * 0.5;
        double hy = (double)ctx->height - pillH - 36.0 + hintOffsetY;
        if (hx < 8.0) {
            hx = 8.0;
        }
        if (hy < 8.0) {
            hy = 8.0;
        }
        Overlay_DrawPill(cr, hint, hx, hy, fontSize, padX, padY, hintAlpha);
    }

    cairo_restore(cr);
    cairo_surface_flush(ctx->backSurf);

    if (copyToWindow) {
        XCopyArea(ctx->dpy, ctx->backbuf, ctx->win, ctx->gc, 0, 0, (unsigned int)ctx->width,
                  (unsigned int)ctx->height, 0, 0);
        XFlush(ctx->dpy);
    }
}

static bool Overlay_AcquireGrabs(Display* dpy, Window win, Cursor cursor) {
    bool ptrGrabbed = false;
    bool kbdGrabbed = false;
    struct timespec pause = {0, 10000000L};

    for (int attempt = 0; attempt < 10; attempt++) {
        if (!ptrGrabbed) {
            int res = XGrabPointer(dpy, win, False,
                                   ButtonPressMask | ButtonReleaseMask | PointerMotionMask,
                                   GrabModeAsync, GrabModeAsync, win, cursor, CurrentTime);
            if (res == GrabSuccess) {
                ptrGrabbed = true;
            }
        }
        if (!kbdGrabbed) {
            int res = XGrabKeyboard(dpy, win, False, GrabModeAsync, GrabModeAsync, CurrentTime);
            if (res == GrabSuccess) {
                kbdGrabbed = true;
            }
        }
        if (ptrGrabbed && kbdGrabbed) {
            return true;
        }
        nanosleep(&pause, NULL);
    }

    if (ptrGrabbed) {
        XUngrabPointer(dpy, CurrentTime);
    }
    if (kbdGrabbed) {
        XUngrabKeyboard(dpy, CurrentTime);
    }
    return false;
}

static bool Overlay_IsAnimating(const OverlayCtx* ctx) {
    if (ctx->phase == PHASE_ENTER || ctx->phase == PHASE_FLASH || ctx->phase == PHASE_CANCEL) {
        return true;
    }
    double hintTarget = ctx->dragging ? 0.0 : 1.0;
    double selTarget = ctx->dragging ? 1.0 : 0.0;
    double guideTarget = ctx->dragging ? 0.0 : 1.0;
    return fabs(ctx->hintVis - hintTarget) > 0.002 || fabs(ctx->selVis - selTarget) > 0.002 ||
           fabs(ctx->guideVis - guideTarget) > 0.002;
}

static void Overlay_LoadAccent(double* outR, double* outG, double* outB) {
    XdeSettingsState settings;
    unsigned char accR = XDE_RED(XDE_DARK_ACCENT);
    unsigned char accG = XDE_GREEN(XDE_DARK_ACCENT);
    unsigned char accB = XDE_BLUE(XDE_DARK_ACCENT);
    if (XdeIpc_LoadState(&settings)) {
        XdeIpc_GetAccentRgb(settings.accentColor, &accR, &accG, &accB);
    }
    *outR = (double)accR / 255.0;
    *outG = (double)accG / 255.0;
    *outB = (double)accB / 255.0;
}

ScreenshotSelectResult Screenshot_SelectRegion(Display* dpy, int screen, const ScreenshotImage* captured,
                                               ScreenshotRect* outRect) {
    if (!dpy || !captured || !captured->pixels || !outRect) {
        return SCREENSHOT_SELECT_ERROR;
    }
    memset(outRect, 0, sizeof(*outRect));

    Window root = RootWindow(dpy, screen);
    Visual* visual = DefaultVisual(dpy, screen);
    int depth = DefaultDepth(dpy, screen);

    OverlayCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.dpy = dpy;
    ctx.width = captured->width;
    ctx.height = captured->height;
    Overlay_LoadAccent(&ctx.accentR, &ctx.accentG, &ctx.accentB);

    cairo_surface_t* srcImg = cairo_image_surface_create_for_data(captured->pixels, CAIRO_FORMAT_ARGB32,
                                                                  captured->width, captured->height,
                                                                  captured->stride);
    if (cairo_surface_status(srcImg) != CAIRO_STATUS_SUCCESS) {
        cairo_surface_destroy(srcImg);
        return SCREENSHOT_SELECT_ERROR;
    }

    ctx.frozenPix = XCreatePixmap(dpy, root, (unsigned int)ctx.width, (unsigned int)ctx.height, (unsigned int)depth);
    ctx.frozenSurf = cairo_xlib_surface_create(dpy, ctx.frozenPix, visual, ctx.width, ctx.height);
    ctx.backbuf = XCreatePixmap(dpy, root, (unsigned int)ctx.width, (unsigned int)ctx.height, (unsigned int)depth);
    ctx.backSurf = cairo_xlib_surface_create(dpy, ctx.backbuf, visual, ctx.width, ctx.height);
    ctx.cr = cairo_create(ctx.backSurf);

    if (cairo_surface_status(ctx.frozenSurf) != CAIRO_STATUS_SUCCESS ||
        cairo_surface_status(ctx.backSurf) != CAIRO_STATUS_SUCCESS || cairo_status(ctx.cr) != CAIRO_STATUS_SUCCESS) {
        cairo_destroy(ctx.cr);
        cairo_surface_destroy(ctx.backSurf);
        XFreePixmap(dpy, ctx.backbuf);
        cairo_surface_destroy(ctx.frozenSurf);
        XFreePixmap(dpy, ctx.frozenPix);
        cairo_surface_destroy(srcImg);
        return SCREENSHOT_SELECT_ERROR;
    }

    /* Upload captured image once to the X server Pixmap for 120fps local redraws. */
    cairo_t* uploadCr = cairo_create(ctx.frozenSurf);
    cairo_set_operator(uploadCr, CAIRO_OPERATOR_SOURCE);
    cairo_set_source_surface(uploadCr, srcImg, 0.0, 0.0);
    cairo_paint(uploadCr);
    cairo_destroy(uploadCr);
    cairo_surface_flush(ctx.frozenSurf);
    cairo_surface_destroy(srcImg);

    /* Query initial pointer position so crosshair guides appear right under cursor. */
    Window qRoot = None, qChild = None;
    int rx = 0, ry = 0, wx = 0, wy = 0;
    unsigned int qMask = 0;
    if (XQueryPointer(dpy, root, &qRoot, &qChild, &rx, &ry, &wx, &wy, &qMask)) {
        ctx.hasPointer = true;
        ctx.ptrX = rx;
        ctx.ptrY = ry;
    }

    XSetWindowAttributes swa;
    memset(&swa, 0, sizeof(swa));
    swa.override_redirect = True;
    swa.event_mask = ExposureMask | KeyPressMask | ButtonPressMask | ButtonReleaseMask | PointerMotionMask;
    swa.save_under = True;

    ctx.win = XCreateWindow(dpy, root, 0, 0, (unsigned int)ctx.width, (unsigned int)ctx.height, 0, depth,
                            InputOutput, visual, CWOverrideRedirect | CWEventMask | CWSaveUnder, &swa);
    ctx.gc = XCreateGC(dpy, ctx.win, 0, NULL);
    Overlay_SetWindowHints(dpy, ctx.win);

    Cursor cursor = XCreateFontCursor(dpy, XC_crosshair);
    XDefineCursor(dpy, ctx.win, cursor);

    uint64_t startMs = NowMs();
    ctx.phase = PHASE_ENTER;
    ctx.phaseStartMs = startMs;
    ctx.lastFrameMs = startMs;
    ctx.hintVis = 1.0;
    ctx.guideVis = 1.0;
    ctx.selVis = 0.0;

    /* Initial frame matches live screen 1:1 so the dim animates in seamlessly. */
    Overlay_Render(&ctx, startMs, false);
    XSetWindowBackgroundPixmap(dpy, ctx.win, ctx.backbuf);
    XClearWindow(dpy, ctx.win);

    XMapRaised(dpy, ctx.win);
    XSync(dpy, False);

    ScreenshotSelectResult result = SCREENSHOT_SELECT_CANCEL;
    if (!Overlay_AcquireGrabs(dpy, ctx.win, cursor)) {
        fprintf(stderr, "xde-screenshot: failed to grab keyboard/pointer\n");
        result = SCREENSHOT_SELECT_ERROR;
    } else {
        struct pollfd pfd = {.fd = ConnectionNumber(dpy), .events = POLLIN, .revents = 0};
        bool done = false;
        while (!done) {
            bool dirty = false;

            while (XPending(dpy) > 0) {
                XEvent ev;
                XNextEvent(dpy, &ev);

                if (ev.type == Expose) {
                    if (ev.xexpose.count == 0) {
                        XCopyArea(dpy, ctx.backbuf, ctx.win, ctx.gc, 0, 0, (unsigned int)ctx.width,
                                  (unsigned int)ctx.height, 0, 0);
                        XFlush(dpy);
                    }
                    continue;
                }

                /* Ignore further input while shutter flash or cancel fade completes. */
                if (ctx.phase == PHASE_FLASH || ctx.phase == PHASE_CANCEL) {
                    continue;
                }

                if (ev.type == KeyPress) {
                    KeySym sym = XLookupKeysym(&ev.xkey, 0);
                    if (sym == XK_Escape) {
                        result = SCREENSHOT_SELECT_CANCEL;
                        ctx.phase = PHASE_CANCEL;
                        ctx.phaseStartMs = NowMs();
                        dirty = true;
                    } else if (sym == XK_Return || sym == XK_KP_Enter) {
                        result = SCREENSHOT_SELECT_FULL;
                        ctx.flashRect = (ScreenshotRect){0, 0, ctx.width, ctx.height};
                        ctx.phase = PHASE_FLASH;
                        ctx.phaseStartMs = NowMs();
                        ctx.dragging = false;
                        dirty = true;
                    }
                } else if (ev.type == ButtonPress) {
                    if (ev.xbutton.button == Button3) {
                        result = SCREENSHOT_SELECT_CANCEL;
                        ctx.phase = PHASE_CANCEL;
                        ctx.phaseStartMs = NowMs();
                        dirty = true;
                    } else if (ev.xbutton.button == Button1) {
                        ctx.phase = PHASE_SELECT;
                        ctx.dragging = true;
                        ctx.hasPointer = true;
                        ctx.ptrX = ev.xbutton.x_root;
                        ctx.ptrY = ev.xbutton.y_root;
                        ctx.startX = ev.xbutton.x_root;
                        ctx.startY = ev.xbutton.y_root;
                        ctx.currX = ev.xbutton.x_root;
                        ctx.currY = ev.xbutton.y_root;
                        dirty = true;
                    }
                } else if (ev.type == MotionNotify) {
                    ctx.hasPointer = true;
                    ctx.ptrX = ev.xmotion.x_root;
                    ctx.ptrY = ev.xmotion.y_root;
                    if (ctx.dragging) {
                        ctx.currX = ev.xmotion.x_root;
                        ctx.currY = ev.xmotion.y_root;
                    }
                    while (XPending(dpy) > 0) {
                        XEvent next;
                        XPeekEvent(dpy, &next);
                        if (next.type == MotionNotify) {
                            XNextEvent(dpy, &next);
                            ctx.ptrX = next.xmotion.x_root;
                            ctx.ptrY = next.xmotion.y_root;
                            if (ctx.dragging) {
                                ctx.currX = next.xmotion.x_root;
                                ctx.currY = next.xmotion.y_root;
                            }
                        } else {
                            break;
                        }
                    }
                    dirty = true;
                } else if (ev.type == ButtonRelease && ev.xbutton.button == Button1 && ctx.dragging) {
                    ctx.currX = ev.xbutton.x_root;
                    ctx.currY = ev.xbutton.y_root;
                    ScreenshotRect sel = Overlay_CurrentRect(&ctx);
                    ctx.dragging = false;
                    if (sel.width >= MIN_SELECTION_PX && sel.height >= MIN_SELECTION_PX) {
                        *outRect = sel;
                        ctx.flashRect = sel;
                        result = SCREENSHOT_SELECT_RECT;
                        ctx.phase = PHASE_FLASH;
                        ctx.phaseStartMs = NowMs();
                    }
                    dirty = true;
                }
            }

            uint64_t nowMs = NowMs();
            double dtSec = (double)(nowMs - ctx.lastFrameMs) / 1000.0;
            if (dtSec > 0.05) {
                dtSec = 0.05;
            }
            ctx.lastFrameMs = nowMs;

            if (ctx.phase == PHASE_ENTER && (double)(nowMs - ctx.phaseStartMs) >= ENTER_DUR_MS) {
                ctx.phase = PHASE_SELECT;
                dirty = true;
            } else if (ctx.phase == PHASE_FLASH && (double)(nowMs - ctx.phaseStartMs) >= FLASH_DUR_MS) {
                done = true;
                break;
            } else if (ctx.phase == PHASE_CANCEL && (double)(nowMs - ctx.phaseStartMs) >= CANCEL_DUR_MS) {
                done = true;
                break;
            }

            if (ctx.phase == PHASE_SELECT) {
                double hintTarget = ctx.dragging ? 0.0 : 1.0;
                double selTarget = ctx.dragging ? 1.0 : 0.0;
                double guideTarget = ctx.dragging ? 0.0 : 1.0;
                double nextHint = DampVal(ctx.hintVis, hintTarget, 22.0, dtSec);
                double nextSel = DampVal(ctx.selVis, selTarget, 26.0, dtSec);
                double nextGuide = DampVal(ctx.guideVis, guideTarget, 24.0, dtSec);
                if (nextHint != ctx.hintVis || nextSel != ctx.selVis || nextGuide != ctx.guideVis) {
                    ctx.hintVis = nextHint;
                    ctx.selVis = nextSel;
                    ctx.guideVis = nextGuide;
                    dirty = true;
                }
            }

            if (dirty || Overlay_IsAnimating(&ctx)) {
                Overlay_Render(&ctx, nowMs, true);
            }

            if (!done && XPending(dpy) == 0) {
                int timeoutMs = -1;
                if (Overlay_IsAnimating(&ctx)) {
                    uint64_t elapsed = NowMs() - nowMs;
                    timeoutMs = (elapsed < FRAME_STEP_MS) ? (int)(FRAME_STEP_MS - elapsed) : 1;
                }
                int pr = poll(&pfd, 1, timeoutMs);
                if (pr < 0 && errno != EINTR) {
                    break;
                }
            }
        }

        XUngrabPointer(dpy, CurrentTime);
        XUngrabKeyboard(dpy, CurrentTime);
    }

    XUnmapWindow(dpy, ctx.win);
    XFreeCursor(dpy, cursor);
    XFreeGC(dpy, ctx.gc);
    XDestroyWindow(dpy, ctx.win);
    cairo_destroy(ctx.cr);
    cairo_surface_destroy(ctx.backSurf);
    XFreePixmap(dpy, ctx.backbuf);
    cairo_surface_destroy(ctx.frozenSurf);
    XFreePixmap(dpy, ctx.frozenPix);
    XSync(dpy, False);

    return result;
}

void Screenshot_PlayFullFlash(void) {
    Display* dpy = XOpenDisplay(NULL);
    if (!dpy) {
        return;
    }

    int screen = DefaultScreen(dpy);
    Window root = RootWindow(dpy, screen);
    XVisualInfo vinfo;
    if (!XMatchVisualInfo(dpy, screen, 32, TrueColor, &vinfo)) {
        XCloseDisplay(dpy);
        return;
    }

    int w = DisplayWidth(dpy, screen);
    int h = DisplayHeight(dpy, screen);
    if (w <= 0 || h <= 0) {
        XCloseDisplay(dpy);
        return;
    }

    double accR = 0.0, accG = 0.0, accB = 0.0;
    Overlay_LoadAccent(&accR, &accG, &accB);

    Colormap cmap = XCreateColormap(dpy, root, vinfo.visual, AllocNone);
    XSetWindowAttributes swa;
    memset(&swa, 0, sizeof(swa));
    swa.override_redirect = True;
    swa.colormap = cmap;
    swa.background_pixel = 0;
    swa.border_pixel = 0;

    Window win = XCreateWindow(dpy, root, 0, 0, (unsigned int)w, (unsigned int)h, 0, 32, InputOutput, vinfo.visual,
                               CWOverrideRedirect | CWColormap | CWBackPixel | CWBorderPixel, &swa);
    Overlay_SetWindowHints(dpy, win);

    Pixmap backbuf = XCreatePixmap(dpy, win, (unsigned int)w, (unsigned int)h, 32);
    cairo_surface_t* surf = cairo_xlib_surface_create(dpy, backbuf, vinfo.visual, w, h);
    cairo_t* cr = cairo_create(surf);
    GC gc = XCreateGC(dpy, win, 0, NULL);

    if (cairo_surface_status(surf) == CAIRO_STATUS_SUCCESS && cairo_status(cr) == CAIRO_STATUS_SUCCESS) {
        /* Render initial frame before mapping so the very first composited frame is crisp. */
        cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
        cairo_paint(cr);
        cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
        cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.50);
        cairo_paint(cr);
        Overlay_DrawCornerBrackets(cr, 22.0, 22.0, (double)w - 44.0, (double)h - 44.0, 34.0,
                                   3.5, accR, accG, accB, 0.95);
        cairo_surface_flush(surf);
        XSetWindowBackgroundPixmap(dpy, win, backbuf);
        XClearWindow(dpy, win);

        XMapRaised(dpy, win);
        XSync(dpy, False);

        uint64_t startMs = NowMs();
        for (;;) {
            uint64_t nowMs = NowMs();
            double raw = (double)(nowMs - startMs) / FULL_FLASH_DUR_MS;
            if (raw >= 1.0) {
                break;
            }
            double fade = 1.0 - EaseOutCubic(raw);
            double inset = 22.0 - 16.0 * EaseOutCubic(raw);
            double flashAlpha = 0.50 * fade;

            cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
            cairo_paint(cr);

            cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
            cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, flashAlpha);
            cairo_paint(cr);

            Overlay_DrawCornerBrackets(cr, inset, inset, (double)w - inset * 2.0, (double)h - inset * 2.0, 34.0,
                                       3.5, accR, accG, accB, 0.95 * fade);

            cairo_surface_flush(surf);
            XCopyArea(dpy, backbuf, win, gc, 0, 0, (unsigned int)w, (unsigned int)h, 0, 0);
            XFlush(dpy);

            struct timespec ts = {0, (long)(FRAME_STEP_MS * 1000000ULL)};
            nanosleep(&ts, NULL);
        }
        XUnmapWindow(dpy, win);
    }

    XFreeGC(dpy, gc);
    cairo_destroy(cr);
    cairo_surface_destroy(surf);
    XFreePixmap(dpy, backbuf);
    XDestroyWindow(dpy, win);
    XFreeColormap(dpy, cmap);
    XSync(dpy, False);
    XCloseDisplay(dpy);
}
