#include "decor.h"
#include "decor_icon.h"
#include <cairo/cairo-xcb.h>
#include <ctype.h>
#include <pango/pangocairo.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <xcb/xcb_icccm.h>

static void Decor_SetColor(cairo_t* cr, uint32_t rgb, double alpha) {
    cairo_set_source_rgba(cr, XDE_RED(rgb) / 255.0, XDE_GREEN(rgb) / 255.0, XDE_BLUE(rgb) / 255.0, alpha);
}

#define DECOR_BTN_W 28
#define DECOR_BTN_H 22
#define DECOR_BTN_GAP 4
#define DECOR_BTN_MARGIN_RIGHT 8
#define DECOR_ICON_SIZE 18
#define DECOR_ICON_MARGIN_LEFT 10
#define DECOR_ICON_TITLE_GAP 8

typedef struct {
    int id;
    uint32_t decoration;
} DecorButtonSpec;

static const DecorButtonSpec DECOR_BUTTONS[] = {
    {DECOR_BTN_CLOSE, DECOR_CLOSE},
    {DECOR_BTN_MAXIMIZE, DECOR_MAXIMIZE},
    {DECOR_BTN_MINIMIZE, DECOR_MINIMIZE},
};

enum {
    MWM_HINTS_FUNCTIONS = 1u << 0,
    MWM_HINTS_DECORATIONS = 1u << 1,
    MWM_DECOR_ALL = 1u << 0,
    MWM_DECOR_BORDER = 1u << 1,
    MWM_DECOR_RESIZEH = 1u << 2,
    MWM_DECOR_TITLE = 1u << 3,
    MWM_DECOR_MENU = 1u << 4,
    MWM_DECOR_MINIMIZE = 1u << 5,
    MWM_DECOR_MAXIMIZE = 1u << 6,
    MWM_FUNC_ALL = 1u << 0,
    MWM_FUNC_RESIZE = 1u << 1,
    MWM_FUNC_MOVE = 1u << 2,
    MWM_FUNC_MINIMIZE = 1u << 3,
    MWM_FUNC_MAXIMIZE = 1u << 4,
    MWM_FUNC_CLOSE = 1u << 5,
};

static xcb_atom_t Decor_InternAtom(xcb_connection_t* conn, const char* name) {
    xcb_intern_atom_cookie_t cookie = xcb_intern_atom(conn, 0, (uint16_t)strlen(name), name);
    xcb_intern_atom_reply_t* reply = xcb_intern_atom_reply(conn, cookie, NULL);
    if (!reply) {
        return XCB_NONE;
    }
    xcb_atom_t atom = reply->atom;
    free(reply);
    return atom;
}

static xcb_visualtype_t* Decor_FindRootVisual(const xcb_screen_t* screen) {
    if (!screen) {
        return NULL;
    }
    xcb_depth_iterator_t depthIter = xcb_screen_allowed_depths_iterator(screen);
    for (; depthIter.rem; xcb_depth_next(&depthIter)) {
        xcb_visualtype_iterator_t visIter = xcb_depth_visuals_iterator(depthIter.data);
        for (; visIter.rem; xcb_visualtype_next(&visIter)) {
            if (visIter.data->visual_id == screen->root_visual) {
                return visIter.data;
            }
        }
    }
    return NULL;
}

static void Decor_ButtonRect(uint16_t frameW, int indexFromRight, bool leftSide, int* outX, int* outY) {
    int x = leftSide ? (DECOR_BTN_MARGIN_RIGHT + indexFromRight * (DECOR_BTN_W + DECOR_BTN_GAP))
                     : ((int)frameW - DECOR_BTN_MARGIN_RIGHT - (indexFromRight + 1) * DECOR_BTN_W -
                        indexFromRight * DECOR_BTN_GAP);
    int y = (DESKTOP_TITLEBAR_HEIGHT - DECOR_BTN_H) / 2;
    *outX = x;
    *outY = y;
}

static bool Decor_PropertyExists(xcb_connection_t* conn, xcb_window_t win, xcb_atom_t prop) {
    if (prop == XCB_NONE) {
        return false;
    }
    xcb_get_property_cookie_t cookie = xcb_get_property(conn, 0, win, prop, XCB_GET_PROPERTY_TYPE_ANY, 0, 16);
    xcb_get_property_reply_t* reply = xcb_get_property_reply(conn, cookie, NULL);
    if (!reply) {
        return false;
    }
    bool exists = (reply->type != XCB_NONE && xcb_get_property_value_length(reply) > 0);
    free(reply);
    return exists;
}

void Decor_Init(DesktopState* d) {
    d->visualType = Decor_FindRootVisual(d->screen);
    d->atomMotifWmHints = Decor_InternAtom(d->conn, "_MOTIF_WM_HINTS");
    d->atomGtkFrameExtents = Decor_InternAtom(d->conn, "_GTK_FRAME_EXTENTS");
    d->atomNetFrameExtents = Decor_InternAtom(d->conn, "_NET_FRAME_EXTENTS");
    d->atomNetWmIcon = Decor_InternAtom(d->conn, "_NET_WM_ICON");
    d->atomGtkAppId = Decor_InternAtom(d->conn, "_GTK_APPLICATION_ID");
    d->atomUtf8String = Decor_InternAtom(d->conn, "UTF8_STRING");
}

void Decor_Cleanup(void) {
    DecorIcon_Cleanup();
}

uint32_t Decor_ReadHints(DesktopState* d, xcb_window_t win) {
    uint32_t decorations = MWM_DECOR_ALL;
    uint32_t functions = MWM_FUNC_ALL;
    if (d->atomMotifWmHints != XCB_NONE) {
        xcb_get_property_cookie_t cookie =
            xcb_get_property(d->conn, 0, win, d->atomMotifWmHints, XCB_GET_PROPERTY_TYPE_ANY, 0, 5);
        xcb_get_property_reply_t* reply = xcb_get_property_reply(d->conn, cookie, NULL);
        if (reply && reply->format == 32 && reply->value_len >= 3) {
            const uint32_t* hints = xcb_get_property_value(reply);
            if (hints[0] & MWM_HINTS_FUNCTIONS) {
                functions = hints[1];
            }
            if (hints[0] & MWM_HINTS_DECORATIONS) {
                decorations = hints[2];
            }
        }
        free(reply);
    }

    /* With ALL set, the remaining bits are exclusions. */
    if (decorations & MWM_DECOR_ALL) {
        decorations = ~decorations;
    }
    if (functions & MWM_FUNC_ALL) {
        functions = ~functions;
    }
    if (Decor_PropertyExists(d->conn, win, d->atomGtkFrameExtents)) {
        decorations = 0;
    }

    uint32_t result = 0;
    if (decorations & MWM_DECOR_BORDER)
        result |= DECOR_BORDER;
    if (decorations & MWM_DECOR_RESIZEH)
        result |= DECOR_RESIZE_HANDLES;
    if (decorations & MWM_DECOR_TITLE) {
        result |= DECOR_TITLE;
        if ((decorations & MWM_DECOR_MENU) && (functions & MWM_FUNC_CLOSE))
            result |= DECOR_CLOSE;
        if ((decorations & MWM_DECOR_MINIMIZE) && (functions & MWM_FUNC_MINIMIZE))
            result |= DECOR_MINIMIZE;
        if ((decorations & MWM_DECOR_MAXIMIZE) && (functions & MWM_FUNC_MAXIMIZE))
            result |= DECOR_MAXIMIZE;
    }
    if (functions & MWM_FUNC_MOVE)
        result |= DECOR_MOVE;
    if (functions & MWM_FUNC_RESIZE)
        result |= DECOR_RESIZE;
    return result;
}

bool Decor_HasFrame(const DesktopClient* c) {
    return (c->decorations & (DECOR_TITLE | DECOR_BORDER | DECOR_RESIZE_HANDLES)) != 0;
}

uint16_t Decor_TitlebarHeight(const DesktopClient* c) {
    return !c->fullscreen && (c->decorations & DECOR_TITLE) ? DESKTOP_TITLEBAR_HEIGHT : 0;
}

DecorExtents Decor_GetExtents(const DesktopClient* c) {
    bool hasBorder = !c->fullscreen && (c->decorations & (DECOR_BORDER | DECOR_RESIZE_HANDLES));
    uint16_t side = hasBorder ? DESKTOP_FRAME_BORDER : 0;
    uint16_t title = Decor_TitlebarHeight(c);
    uint16_t outerBorder = hasBorder && !c->maximized ? DESKTOP_BORDER_WIDTH : 0;
    return (DecorExtents){side, title ? title : side, outerBorder};
}

void Decor_SetNetFrameExtents(DesktopState* d, const DesktopClient* c) {
    if (!c || d->atomNetFrameExtents == XCB_NONE) {
        return;
    }
    DecorExtents frame = Decor_GetExtents(c);
    uint32_t side = frame.side + frame.outerBorder;
    uint32_t top = frame.top + frame.outerBorder;
    uint32_t extents[4] = {side, side, top, side};
    xcb_change_property(d->conn, XCB_PROP_MODE_REPLACE, c->window, d->atomNetFrameExtents, XCB_ATOM_CARDINAL, 32, 4,
                        extents);
}

void Decor_CreateFrame(DesktopState* d, DesktopClient* c, bool alreadyViewable) {
    if (!c || !Decor_HasFrame(c) || c->frame != XCB_NONE) {
        return;
    }

    uint32_t bgPx = d->settings.darkTheme ? XDE_DARK_SURFACE : 0xF0F0F5;
    uint32_t borderPx = d->settings.darkTheme ? DESKTOP_BORDER_UNFOCUSED : DESKTOP_BORDER_UNFOCUSED_LIGHT;
    uint32_t cwMask = XCB_CW_BACK_PIXEL | XCB_CW_BORDER_PIXEL | XCB_CW_EVENT_MASK;
    uint32_t cwVals[3] = {bgPx, borderPx,
                          XCB_EVENT_MASK_EXPOSURE | XCB_EVENT_MASK_BUTTON_PRESS | XCB_EVENT_MASK_BUTTON_RELEASE |
                              XCB_EVENT_MASK_POINTER_MOTION | XCB_EVENT_MASK_LEAVE_WINDOW |
                              XCB_EVENT_MASK_SUBSTRUCTURE_REDIRECT | XCB_EVENT_MASK_SUBSTRUCTURE_NOTIFY};

    DecorExtents frame = Decor_GetExtents(c);
    c->frame = xcb_generate_id(d->conn);
    xcb_create_window(d->conn, XCB_COPY_FROM_PARENT, c->frame, d->root, c->rect.x, c->rect.y, c->rect.width,
                      c->rect.height, frame.outerBorder, XCB_WINDOW_CLASS_INPUT_OUTPUT, XCB_COPY_FROM_PARENT, cwMask,
                      cwVals);

    xcb_change_save_set(d->conn, XCB_SET_MODE_INSERT, c->window);

    uint32_t clientBw = 0;
    xcb_configure_window(d->conn, c->window, XCB_CONFIG_WINDOW_BORDER_WIDTH, &clientBw);

    if (alreadyViewable) {
        c->ignoreUnmap++;
    }
    xcb_reparent_window(d->conn, c->window, c->frame, frame.side, frame.top);
}

void Decor_DestroyFrame(DesktopState* d, DesktopClient* c, bool reparentToRoot) {
    if (!c) {
        return;
    }
    if (c->iconSurface) {
        cairo_surface_destroy((cairo_surface_t*)c->iconSurface);
        c->iconSurface = NULL;
    }
    if (c->frame == XCB_NONE) {
        return;
    }

    if (reparentToRoot) {
        DecorExtents frame = Decor_GetExtents(c);
        xcb_unmap_window(d->conn, c->frame);
        int16_t cx = (int16_t)(c->rect.x + frame.side + frame.outerBorder);
        int16_t cy = (int16_t)(c->rect.y + frame.top + frame.outerBorder);
        xcb_reparent_window(d->conn, c->window, d->root, cx, cy);
        xcb_change_save_set(d->conn, XCB_SET_MODE_DELETE, c->window);
    }

    xcb_destroy_window(d->conn, c->frame);
    c->frame = XCB_NONE;
}

void Decor_UpdateTitle(DesktopState* d, DesktopClient* c) {
    if (!c) {
        return;
    }

    bool loaded = false;
    if (d->ewmhReady) {
        xcb_ewmh_get_utf8_strings_reply_t utf8;
        xcb_get_property_cookie_t cookie = xcb_ewmh_get_wm_name(&d->ewmh, c->window);
        if (xcb_ewmh_get_wm_name_reply(&d->ewmh, cookie, &utf8, NULL)) {
            size_t len = utf8.strings_len < sizeof(c->title) - 1 ? utf8.strings_len : sizeof(c->title) - 1;
            memcpy(c->title, utf8.strings, len);
            c->title[len] = '\0';
            xcb_ewmh_get_utf8_strings_reply_wipe(&utf8);
            loaded = (len > 0);
        }
    }

    if (!loaded) {
        xcb_icccm_get_text_property_reply_t prop;
        xcb_get_property_cookie_t cookie = xcb_icccm_get_wm_name(d->conn, c->window);
        if (xcb_icccm_get_wm_name_reply(d->conn, cookie, &prop, NULL)) {
            size_t len = prop.name_len < sizeof(c->title) - 1 ? prop.name_len : sizeof(c->title) - 1;
            memcpy(c->title, prop.name, len);
            c->title[len] = '\0';
            xcb_icccm_get_text_property_reply_wipe(&prop);
            loaded = (len > 0);
        }
    }

    if (!loaded) {
        snprintf(c->title, sizeof(c->title), "Window");
    }

    Decor_Draw(d, c);
}

void Decor_UpdateIcon(DesktopState* d, DesktopClient* c) {
    if (!d || !c) {
        return;
    }
    if (c->iconSurface) {
        cairo_surface_destroy((cairo_surface_t*)c->iconSurface);
        c->iconSurface = NULL;
    }
    if (c->decorations & DECOR_TITLE) {
        c->iconSurface = DecorIcon_LoadForWindow(d, c, DECOR_ICON_SIZE);
        Decor_Draw(d, c);
    }
}

static void Decor_DrawButton(cairo_t* cr, int btnId, int x, int y, bool hovered, bool active, bool shaded, bool dark) {
    if (hovered) {
        double r = 5.0;
        double w = (double)DECOR_BTN_W;
        double h = (double)DECOR_BTN_H;
        if (dark) {
            Decor_SetColor(cr, btnId == DECOR_BTN_CLOSE ? XDE_DARK_DANGER : XDE_DARK_BORDER, 1);
        } else if (btnId == DECOR_BTN_CLOSE) {
            cairo_set_source_rgb(cr, 0.88, 0.32, 0.32);
        } else {
            cairo_set_source_rgb(cr, 0.82, 0.82, 0.88);
        }
        cairo_new_sub_path(cr);
        cairo_arc(cr, x + w - r, y + r, r, -1.5707963, 0.0);
        cairo_arc(cr, x + w - r, y + h - r, r, 0.0, 1.5707963);
        cairo_arc(cr, x + r, y + h - r, r, 1.5707963, 3.1415926);
        cairo_arc(cr, x + r, y + r, r, 3.1415926, 4.7123889);
        cairo_close_path(cr);
        cairo_fill(cr);
    }

    if (hovered && btnId == DECOR_BTN_CLOSE) {
        Decor_SetColor(cr, dark ? XDE_DARK_ON_ACCENT : 0xFFFFFF, 1);
    } else if (dark) {
        Decor_SetColor(cr, active ? XDE_DARK_TEXT : XDE_DARK_MUTED, 1);
    } else {
        if (active) {
            cairo_set_source_rgb(cr, 0.16, 0.16, 0.22);
        } else {
            cairo_set_source_rgb(cr, 0.48, 0.48, 0.55);
        }
    }

    double cx = x + DECOR_BTN_W * 0.5;
    double cy = y + DECOR_BTN_H * 0.5;
    cairo_set_line_width(cr, 1.4);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);

    if (btnId == DECOR_BTN_CLOSE) {
        cairo_move_to(cr, cx - 4.0, cy - 4.0);
        cairo_line_to(cr, cx + 4.0, cy + 4.0);
        cairo_move_to(cr, cx + 4.0, cy - 4.0);
        cairo_line_to(cr, cx - 4.0, cy + 4.0);
        cairo_stroke(cr);
    } else if (btnId == DECOR_BTN_MAXIMIZE) {
        cairo_rectangle(cr, cx - 4.5, cy - 4.5, 9.0, 9.0);
        cairo_stroke(cr);
    } else if (btnId == DECOR_BTN_MINIMIZE) {
        if (shaded) {
            cairo_move_to(cr, cx - 4.0, cy - 1.5);
            cairo_line_to(cr, cx, cy + 2.5);
            cairo_line_to(cr, cx + 4.0, cy - 1.5);
        } else {
            cairo_move_to(cr, cx - 4.5, cy + 2.0);
            cairo_line_to(cr, cx + 4.5, cy + 2.0);
        }
        cairo_stroke(cr);
    }
}

void Decor_Draw(DesktopState* d, const DesktopClient* c) {
    if (!c || c->frame == XCB_NONE || c->fullscreen || !d->visualType) {
        return;
    }

    int w = c->rect.width > 0 ? c->rect.width : 1;
    int h = Decor_TitlebarHeight(c);
    int hTotal = c->shaded ? h : (c->rect.height > h ? c->rect.height : h);
    bool focused = (d->focused == c);
    bool dark = d->settings.darkTheme;

    uint32_t frameBgPx;
    if (dark) {
        frameBgPx = focused ? XDE_DARK_SURFACE : XDE_DARK_BACKGROUND;
    } else {
        frameBgPx = focused ? 0xF0F0F5 : 0xE2E2EA;
    }
    xcb_change_window_attributes(d->conn, c->frame, XCB_CW_BACK_PIXEL, &frameBgPx);
    if (h == 0) {
        xcb_clear_area(d->conn, 0, c->frame, 0, 0, 0, 0);
        return;
    }

    cairo_surface_t* surface = cairo_xcb_surface_create(d->conn, c->frame, d->visualType, w, hTotal);
    if (!surface || cairo_surface_status(surface) != CAIRO_STATUS_SUCCESS) {
        if (surface)
            cairo_surface_destroy(surface);
        return;
    }

    cairo_t* cr = cairo_create(surface);
    Decor_SetColor(cr, frameBgPx, 1);
    cairo_rectangle(cr, 0.0, 0.0, (double)w, (double)h);
    if (!c->shaded && hTotal > h) {
        double fb = Decor_GetExtents(c).side;
        cairo_rectangle(cr, 0.0, (double)h, fb, (double)(hTotal - h));
        cairo_rectangle(cr, (double)w - fb, (double)h, fb, (double)(hTotal - h));
        cairo_rectangle(cr, 0.0, (double)hTotal - fb, (double)w, fb);
    }
    cairo_fill(cr);

    
    if (!c->shaded) {
        if (dark) {
            Decor_SetColor(cr, XDE_DARK_BORDER, 1);
        } else {
            cairo_set_source_rgb(cr, 206.0 / 255.0, 206.0 / 255.0, 218.0 / 255.0);
        }
        cairo_set_line_width(cr, 1.0);
        cairo_move_to(cr, 0.0, h - 0.5);
        cairo_line_to(cr, w, h - 0.5);
        cairo_stroke(cr);
    }

    
    bool leftBtns = (d->settings.windowButtonPos == 1);
    int leftmostBtnX = w;
    int rightmostBtnX = 0;
    int buttonIndex = 0;
    for (size_t i = 0; i < sizeof(DECOR_BUTTONS) / sizeof(DECOR_BUTTONS[0]); i++) {
        if (!(c->decorations & DECOR_BUTTONS[i].decoration)) {
            continue;
        }
        int bx = 0, by = 0;
        Decor_ButtonRect((uint16_t)w, buttonIndex++, leftBtns, &bx, &by);
        if (bx < leftmostBtnX) {
            leftmostBtnX = bx;
        }
        if (bx + DECOR_BTN_W > rightmostBtnX) {
            rightmostBtnX = bx + DECOR_BTN_W;
        }
        bool hovered = (c->hoverButton == DECOR_BUTTONS[i].id);
        Decor_DrawButton(cr, DECOR_BUTTONS[i].id, bx, by, hovered, focused, c->shaded, dark);
    }

    int iconStartX = leftBtns ? (rightmostBtnX + 10) : DECOR_ICON_MARGIN_LEFT;
    int titleLimitX = leftBtns ? (w - 10) : leftmostBtnX;
    int titleStartX = iconStartX;
    if (titleLimitX > iconStartX + DECOR_ICON_SIZE + 12) {
        double ix = (double)iconStartX;
        double iy = (double)(h - DECOR_ICON_SIZE) * 0.5;
        double iconAlpha = focused ? 1.0 : 0.78;
        cairo_surface_t* iconSurf = (cairo_surface_t*)c->iconSurface;

        if (iconSurf && cairo_surface_status(iconSurf) == CAIRO_STATUS_SUCCESS) {
            cairo_save(cr);
            cairo_set_source_surface(cr, iconSurf, ix, iy);
            cairo_paint_with_alpha(cr, iconAlpha);
            cairo_restore(cr);
        } else {
            double r = 4.5;
            double sz = (double)DECOR_ICON_SIZE;
            if (dark) {
                Decor_SetColor(cr, XDE_DARK_TEXT, 0.14 * iconAlpha);
            } else {
                cairo_set_source_rgba(cr, 0.12, 0.12, 0.18, 0.12 * iconAlpha);
            }
            cairo_new_sub_path(cr);
            cairo_arc(cr, ix + sz - r, iy + r, r, -1.5707963, 0.0);
            cairo_arc(cr, ix + sz - r, iy + sz - r, r, 0.0, 1.5707963);
            cairo_arc(cr, ix + r, iy + sz - r, r, 1.5707963, 3.1415926);
            cairo_arc(cr, ix + r, iy + r, r, 3.1415926, 4.7123889);
            cairo_close_path(cr);
            cairo_fill(cr);

            char ch[2] = {'A', '\0'};
            const char* src = c->resClass[0] ? c->resClass : c->title;
            if (src[0]) {
                ch[0] = (char)toupper((unsigned char)src[0]);
            }
            PangoLayout* badgeLayout = pango_cairo_create_layout(cr);
            PangoFontDescription* bdesc = pango_font_description_from_string("Sans Bold 8");
            pango_layout_set_font_description(badgeLayout, bdesc);
            pango_font_description_free(bdesc);
            pango_layout_set_text(badgeLayout, ch, 1);
            int bw = 0, bh = 0;
            pango_layout_get_pixel_size(badgeLayout, &bw, &bh);
            if (dark) {
                Decor_SetColor(cr, XDE_DARK_TEXT, iconAlpha);
            } else {
                cairo_set_source_rgba(cr, 0.15, 0.15, 0.20, iconAlpha);
            }
            cairo_move_to(cr, ix + (sz - (double)bw) * 0.5, iy + (sz - (double)bh) * 0.5);
            pango_cairo_show_layout(cr, badgeLayout);
            g_object_unref(badgeLayout);
        }
        titleStartX = iconStartX + DECOR_ICON_SIZE + DECOR_ICON_TITLE_GAP;
    }

    int textMaxW = titleLimitX - titleStartX - 10;
    if (textMaxW > 16) {
        PangoLayout* layout = pango_cairo_create_layout(cr);
        PangoFontDescription* desc = pango_font_description_from_string("Sans Medium 9.5");
        pango_layout_set_font_description(layout, desc);
        pango_font_description_free(desc);

        pango_layout_set_text(layout, c->title[0] ? c->title : "Window", -1);
        pango_layout_set_width(layout, textMaxW * PANGO_SCALE);
        pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);

        int tw = 0, th = 0;
        pango_layout_get_pixel_size(layout, &tw, &th);
        int ty = (h - th) / 2;

        if (dark) {
            Decor_SetColor(cr, focused ? XDE_DARK_TEXT : XDE_DARK_MUTED, 1);
        } else {
            if (focused) {
                cairo_set_source_rgb(cr, 24.0 / 255.0, 24.0 / 255.0, 32.0 / 255.0);
            } else {
                cairo_set_source_rgb(cr, 118.0 / 255.0, 118.0 / 255.0, 132.0 / 255.0);
            }
        }
        cairo_move_to(cr, (double)titleStartX, (double)ty);
        pango_cairo_show_layout(cr, layout);
        g_object_unref(layout);
    }

    cairo_destroy(cr);
    cairo_surface_flush(surface);
    cairo_surface_destroy(surface);
}

int Decor_HitTestButton(const DesktopState* d, const DesktopClient* c, int16_t x, int16_t y) {
    if (!c || y < 0 || y >= Decor_TitlebarHeight(c)) {
        return DECOR_BTN_NONE;
    }

    bool leftBtns = (d && d->settings.windowButtonPos == 1);
    int buttonIndex = 0;
    for (size_t i = 0; i < sizeof(DECOR_BUTTONS) / sizeof(DECOR_BUTTONS[0]); i++) {
        if (!(c->decorations & DECOR_BUTTONS[i].decoration)) {
            continue;
        }
        int bx = 0, by = 0;
        Decor_ButtonRect(c->rect.width, buttonIndex++, leftBtns, &bx, &by);
        if (x >= bx && x < bx + DECOR_BTN_W && y >= by && y < by + DECOR_BTN_H) {
            return DECOR_BUTTONS[i].id;
        }
    }
    return DECOR_BTN_NONE;
}

void Decor_HandleMotion(DesktopState* d, DesktopClient* c, int16_t x, int16_t y) {
    if (!c) {
        return;
    }
    int btn = Decor_HitTestButton(d, c, x, y);
    if (btn != c->hoverButton) {
        c->hoverButton = btn;
        Decor_Draw(d, c);
    }
}

void Decor_HandleLeave(DesktopState* d, DesktopClient* c) {
    if (!c || c->hoverButton == DECOR_BTN_NONE) {
        return;
    }
    c->hoverButton = DECOR_BTN_NONE;
    Decor_Draw(d, c);
}
