#include "events.h"
#include "../client/client.h"
#include "../decor/decor.h"
#include "../ewmh/ewmh.h"
#include "../input/keybinds.h"
#include "../layout/layout.h"
#include <stdlib.h>
#include <xcb/xcb_icccm.h>

/*
 * Handle a MapRequest event: re-map existing clients, or add new ones.
 * Honors ICCCM size hints and EWMH window type for floating placement.
 */
static void Events_OnMapRequest(DesktopState* d, const xcb_map_request_event_t* ev) {
    DesktopClient* already = Client_Find(d, ev->window);
    if (already) {
        if (already->minimized) {
            Client_SetMinimized(d, already, false);
        } else {
            Client_Focus(d, already);
        }
        return;
    }

    xcb_get_window_attributes_cookie_t attrCookie = xcb_get_window_attributes(d->conn, ev->window);
    xcb_get_window_attributes_reply_t* attr = xcb_get_window_attributes_reply(d->conn, attrCookie, NULL);
    if (attr) {
        bool overrideRedirect = attr->override_redirect != 0;
        free(attr);
        if (overrideRedirect) {
            return;
        }
    }

    bool floating = true;
    if (!Ewmh_ShouldManageWindow(d, ev->window, &floating)) {
        bool isDesktop = Ewmh_IsDesktopWindow(d, ev->window);
        if (isDesktop && d->screen) {
            uint32_t cfg[4] = {0, 0, d->screen->width_in_pixels, d->screen->height_in_pixels};
            xcb_configure_window(d->conn, ev->window,
                                 XCB_CONFIG_WINDOW_X | XCB_CONFIG_WINDOW_Y | XCB_CONFIG_WINDOW_WIDTH |
                                     XCB_CONFIG_WINDOW_HEIGHT,
                                 cfg);
            uint32_t stackMode = XCB_STACK_MODE_BELOW;
            xcb_configure_window(d->conn, ev->window, XCB_CONFIG_WINDOW_STACK_MODE, &stackMode);
        }
        xcb_map_window(d->conn, ev->window);
        if (isDesktop) {
            uint32_t stackMode = XCB_STACK_MODE_BELOW;
            xcb_configure_window(d->conn, ev->window, XCB_CONFIG_WINDOW_STACK_MODE, &stackMode);
        }
        return;
    }

    DesktopRect geom = {0, 0, 720, 500};
    xcb_get_geometry_cookie_t geomCookie = xcb_get_geometry(d->conn, ev->window);
    xcb_get_geometry_reply_t* g = xcb_get_geometry_reply(d->conn, geomCookie, NULL);
    if (g) {
        geom = (DesktopRect){g->x, g->y, g->width, g->height};
        free(g);
    }

    xcb_size_hints_t hints;
    xcb_get_property_cookie_t hintsCookie = xcb_icccm_get_wm_normal_hints(d->conn, ev->window);
    if (xcb_icccm_get_wm_normal_hints_reply(d->conn, hintsCookie, &hints, NULL)) {
        if ((geom.width <= 16 || geom.height <= 16) &&
            (hints.flags & (XCB_ICCCM_SIZE_HINT_P_SIZE | XCB_ICCCM_SIZE_HINT_US_SIZE)) && hints.width > 0 &&
            hints.height > 0) {
            geom.width = (uint16_t)hints.width;
            geom.height = (uint16_t)hints.height;
        }
        if ((hints.flags & XCB_ICCCM_SIZE_HINT_P_MIN_SIZE) && hints.min_width > 0 && hints.min_height > 0) {
            if (geom.width < (uint16_t)hints.min_width)
                geom.width = (uint16_t)hints.min_width;
            if (geom.height < (uint16_t)hints.min_height)
                geom.height = (uint16_t)hints.min_height;
        }
    }

    DesktopClient* c = Client_Add(d, ev->window, geom, true);
    if (!c) {
        xcb_map_window(d->conn, ev->window);
        return;
    }

    Layout_Apply(d);
    Client_Focus(d, c);
}

/*
 * Handle ConfigureRequest: reposition/resize managed windows unless fullscreen
 * or maximized, in which case just send a synthetic ConfigureNotify.
 */
static void Events_OnConfigureRequest(DesktopState* d, const xcb_configure_request_event_t* ev) {
    DesktopClient* c = Client_Find(d, ev->window);
    if (c) {
        if (c->fullscreen || c->maximized) {
            Client_SendConfigureNotify(d, c);
            return;
        }

        DesktopRect next = c->rect;
        bool inStartupGrace = (!c->userPositioned && (Desktop_NowMs() - c->mappedAtMs) < 500);
        if (!inStartupGrace) {
            if (ev->value_mask & XCB_CONFIG_WINDOW_X)
                next.x = ev->x;
            if (ev->value_mask & XCB_CONFIG_WINDOW_Y)
                next.y = ev->y;
        }
        bool sizeRequested = (ev->value_mask & (XCB_CONFIG_WINDOW_WIDTH | XCB_CONFIG_WINDOW_HEIGHT)) != 0;
        DecorExtents frame = Decor_GetExtents(c);
        if (ev->value_mask & XCB_CONFIG_WINDOW_WIDTH) {
            uint32_t width = ev->width + frame.side * 2;
            next.width = width <= UINT16_MAX ? (uint16_t)width : UINT16_MAX;
        }
        if (ev->value_mask & XCB_CONFIG_WINDOW_HEIGHT) {
            uint32_t height = ev->height + frame.top + frame.side;
            next.height = height <= UINT16_MAX ? (uint16_t)height : UINT16_MAX;
        }
        if (inStartupGrace && sizeRequested) {
            DesktopClient tmp = *c;
            tmp.rect = next;
            Layout_PlaceWindow(d, &tmp, true);
            next = tmp.rect;
        }
        bool sameGeom = (next.x == c->rect.x && next.y == c->rect.y && next.width == c->rect.width &&
                         next.height == c->rect.height);
        Client_MoveResize(d, c, next);
        if (c->frame == XCB_NONE && sameGeom) {
            Client_SendConfigureNotify(d, c);
        }
        return;
    }

    uint32_t values[7];
    uint16_t mask = 0;
    int idx = 0;

    if (ev->value_mask & XCB_CONFIG_WINDOW_X) {
        mask |= XCB_CONFIG_WINDOW_X;
        values[idx++] = (uint32_t)(int32_t)ev->x;
    }
    if (ev->value_mask & XCB_CONFIG_WINDOW_Y) {
        mask |= XCB_CONFIG_WINDOW_Y;
        values[idx++] = (uint32_t)(int32_t)ev->y;
    }
    if (ev->value_mask & XCB_CONFIG_WINDOW_WIDTH) {
        mask |= XCB_CONFIG_WINDOW_WIDTH;
        values[idx++] = ev->width;
    }
    if (ev->value_mask & XCB_CONFIG_WINDOW_HEIGHT) {
        mask |= XCB_CONFIG_WINDOW_HEIGHT;
        values[idx++] = ev->height;
    }
    if (ev->value_mask & XCB_CONFIG_WINDOW_BORDER_WIDTH) {
        mask |= XCB_CONFIG_WINDOW_BORDER_WIDTH;
        values[idx++] = ev->border_width;
    }
    bool isDesktop = Ewmh_IsDesktopWindow(d, ev->window);
    if (!isDesktop) {
        if (ev->value_mask & XCB_CONFIG_WINDOW_SIBLING) {
            mask |= XCB_CONFIG_WINDOW_SIBLING;
            values[idx++] = ev->sibling;
        }
        if (ev->value_mask & XCB_CONFIG_WINDOW_STACK_MODE) {
            mask |= XCB_CONFIG_WINDOW_STACK_MODE;
            values[idx++] = ev->stack_mode;
        }
    }

    if (mask != 0) {
        xcb_configure_window(d->conn, ev->window, mask, values);
    }
    if (isDesktop) {
        uint32_t stackMode = XCB_STACK_MODE_BELOW;
        xcb_configure_window(d->conn, ev->window, XCB_CONFIG_WINDOW_STACK_MODE, &stackMode);
    }
}

static void Events_OnUnmapNotify(DesktopState* d, const xcb_unmap_notify_event_t* ev) {
    DesktopClient* c = Client_Find(d, ev->window);
    if (!c) {
        return;
    }
    bool synthetic = (ev->response_type & 0x80) != 0;
    if (!synthetic && c->ignoreUnmap > 0) {
        c->ignoreUnmap--;
        return;
    }
    if (c->mapped || synthetic) {
        Client_Remove(d, c, true);
    }
}

static void Events_OnDestroyNotify(DesktopState* d, const xcb_destroy_notify_event_t* ev) {
    DesktopClient* c = Client_Find(d, ev->window);
    if (c) {
        Client_Remove(d, c, false);
    }
}

static void Events_OnLeaveNotify(DesktopState* d, const xcb_leave_notify_event_t* ev) {
    DesktopClient* c = Client_FindByFrame(d, ev->event);
    if (c) {
        Decor_HandleLeave(d, c);
    }
}

static void Events_OnExpose(DesktopState* d, const xcb_expose_event_t* ev) {
    if (ev->count != 0) {
        return;
    }
    DesktopClient* c = Client_FindByFrame(d, ev->window);
    if (c) {
        Decor_Draw(d, c);
    }
}

static void Events_OnPropertyNotify(DesktopState* d, const xcb_property_notify_event_t* ev) {
    if (ev->window == d->root && d->atomXkbRulesNames != XCB_NONE && ev->atom == d->atomXkbRulesNames) {
        Desktop_EnsureXkbSwitchOption(d);
        return;
    }
    DesktopClient* c = Client_Find(d, ev->window);
    if (!c) {
        return;
    }
    if (ev->atom == XCB_ATOM_WM_NAME || (d->ewmhReady && ev->atom == d->ewmh._NET_WM_NAME)) {
        Decor_UpdateTitle(d, c);
    } else if (ev->atom == d->atomNetWmIcon || ev->atom == XCB_ATOM_WM_CLASS) {
        Decor_UpdateIcon(d, c);
    } else if (ev->atom == d->atomMotifWmHints || ev->atom == d->atomGtkFrameExtents) {
        Client_UpdateDecorations(d, c);
    }
}

static void Events_BeginPointerDrag(DesktopState* d, DesktopClient* c, int16_t rootX, int16_t rootY,
                                    DesktopDragMode mode, uint32_t resizeEdges) {
    uint32_t interaction = mode == DESKTOP_DRAG_MOVE ? DECOR_MOVE : DECOR_RESIZE;
    if (!d || !c || c->fullscreen || !(c->decorations & interaction)) {
        return;
    }

    d->drag.mode = mode;
    d->drag.client = c;
    c->userPositioned = true;
    d->drag.startX = rootX;
    d->drag.startY = rootY;
    d->drag.origRect = c->rect;
    d->drag.resizeEdges = resizeEdges;

    xcb_grab_pointer(d->conn, 0, d->root, XCB_EVENT_MASK_POINTER_MOTION | XCB_EVENT_MASK_BUTTON_RELEASE,
                     XCB_GRAB_MODE_ASYNC, XCB_GRAB_MODE_ASYNC, d->root, XCB_NONE, XCB_CURRENT_TIME);
}

static void Events_StartDrag(DesktopState* d, DesktopClient* c, const xcb_button_press_event_t* ev,
                             DesktopDragMode mode, uint32_t resizeEdges) {
    if (!ev) {
        return;
    }
    Events_BeginPointerDrag(d, c, ev->root_x, ev->root_y, mode, resizeEdges);
}

static uint32_t Events_HitTestFrameEdge(const DesktopClient* c, int16_t x, int16_t y) {
    if (!c || c->fullscreen || c->shaded ||
        (c->decorations & (DECOR_RESIZE_HANDLES | DECOR_RESIZE)) != (DECOR_RESIZE_HANDLES | DECOR_RESIZE)) {
        return DESKTOP_RESIZE_NONE;
    }
    int edgePad = Decor_GetExtents(c).side + 3;
    uint32_t edges = DESKTOP_RESIZE_NONE;
    if (x < edgePad)
        edges |= DESKTOP_RESIZE_LEFT;
    if (x >= (int16_t)c->rect.width - edgePad)
        edges |= DESKTOP_RESIZE_RIGHT;
    if (y >= (int16_t)c->rect.height - edgePad)
        edges |= DESKTOP_RESIZE_BOTTOM;
    return edges;
}

static void Events_OnButtonPress(DesktopState* d, const xcb_button_press_event_t* ev) {
    DesktopClient* frameClient = Client_FindByFrame(d, ev->event);
    if (frameClient) {
        Client_Focus(d, frameClient);
        int btn = Decor_HitTestButton(d, frameClient, ev->event_x, ev->event_y);
        if (btn == DECOR_BTN_CLOSE) {
            Client_Close(d, frameClient);
            return;
        }
        if (btn == DECOR_BTN_MAXIMIZE) {
            Client_ToggleMaximize(d, frameClient);
            return;
        }
        if (btn == DECOR_BTN_MINIMIZE) {
            Client_SetMinimized(d, frameClient, true);
            return;
        }

        bool inTitlebar = ev->event_y >= 0 && ev->event_y < Decor_TitlebarHeight(frameClient);
        if (ev->detail == XCB_BUTTON_INDEX_1) {
            uint32_t edges = Events_HitTestFrameEdge(frameClient, ev->event_x, ev->event_y);
            if (edges != DESKTOP_RESIZE_NONE) {
                Events_StartDrag(d, frameClient, ev, DESKTOP_DRAG_RESIZE, edges);
                return;
            }
            if (inTitlebar) {
                Events_StartDrag(d, frameClient, ev, DESKTOP_DRAG_MOVE, DESKTOP_RESIZE_NONE);
            }
        } else if (ev->detail == XCB_BUTTON_INDEX_3 && inTitlebar) {
            Events_StartDrag(d, frameClient, ev, DESKTOP_DRAG_RESIZE, DESKTOP_RESIZE_RIGHT | DESKTOP_RESIZE_BOTTOM);
        }
        return;
    }

    
    DesktopClient* clickClient = Client_Find(d, ev->event);
    if (clickClient) {
        Client_Focus(d, clickClient);
        xcb_allow_events(d->conn, XCB_ALLOW_REPLAY_POINTER, ev->time);
        return;
    }

    
    xcb_window_t target = (ev->child != XCB_NONE) ? ev->child : ev->event;
    DesktopClient* c = Client_FindAny(d, target);
    if (!c) {
        return;
    }

    Client_Focus(d, c);
    if (ev->detail == XCB_BUTTON_INDEX_1) {
        Events_StartDrag(d, c, ev, DESKTOP_DRAG_MOVE, DESKTOP_RESIZE_NONE);
    } else if (ev->detail == XCB_BUTTON_INDEX_3) {
        Events_StartDrag(d, c, ev, DESKTOP_DRAG_RESIZE, DESKTOP_RESIZE_RIGHT | DESKTOP_RESIZE_BOTTOM);
    }
}

static void Events_OnMotionNotify(DesktopState* d, const xcb_motion_notify_event_t* ev) {
    if (d->drag.mode == DESKTOP_DRAG_NONE || !d->drag.client) {
        DesktopClient* c = Client_FindByFrame(d, ev->event);
        if (c) {
            Decor_HandleMotion(d, c, ev->event_x, ev->event_y);
        }
        return;
    }

    int16_t dx = ev->root_x - d->drag.startX;
    int16_t dy = ev->root_y - d->drag.startY;
    DesktopRect next = d->drag.origRect;
    DesktopClient* c = d->drag.client;

    if (d->drag.mode == DESKTOP_DRAG_MOVE) {
        if (c->maximized) {
            c->maximized = false;
            c->maxHorz = false;
            c->maxVert = false;
            uint32_t bw = Decor_GetExtents(c).outerBorder;
            xcb_configure_window(d->conn, Client_TopWindow(c), XCB_CONFIG_WINDOW_BORDER_WIDTH, &bw);
            Decor_SetNetFrameExtents(d, c);
            Ewmh_UpdateClientState(d, c);
            Desktop_UpdateFullscreenState(d);
            if (c->savedRect.width > 0 && c->savedRect.height > 0) {
                next.width = c->savedRect.width;
                next.height = c->savedRect.height;
                next.x = (int16_t)(ev->root_x - (int16_t)(next.width / 2));
                next.y = (int16_t)(ev->root_y - Decor_TitlebarHeight(c) / 2);
                d->drag.origRect = next;
                d->drag.startX = ev->root_x;
                d->drag.startY = ev->root_y;
            }
        } else {
            next.x = (int16_t)(d->drag.origRect.x + dx);
            next.y = (int16_t)(d->drag.origRect.y + dy);
        }
    } else {
        uint32_t edges = d->drag.resizeEdges ? d->drag.resizeEdges : (DESKTOP_RESIZE_RIGHT | DESKTOP_RESIZE_BOTTOM);
        if (c->maximized) {
            c->maximized = false;
            c->maxHorz = false;
            c->maxVert = false;
            uint32_t bw = Decor_GetExtents(c).outerBorder;
            xcb_configure_window(d->conn, Client_TopWindow(c), XCB_CONFIG_WINDOW_BORDER_WIDTH, &bw);
            Decor_SetNetFrameExtents(d, c);
            Ewmh_UpdateClientState(d, c);
            Desktop_UpdateFullscreenState(d);
        }
        const int32_t minW = 120;
        const int32_t minH = Client_MinHeight(c);

        if (edges & DESKTOP_RESIZE_LEFT) {
            int32_t maxDelta = (int32_t)d->drag.origRect.width - minW;
            int32_t clampedDx = dx > maxDelta ? maxDelta : dx;
            next.x = (int16_t)(d->drag.origRect.x + clampedDx);
            next.width = (uint16_t)((int32_t)d->drag.origRect.width - clampedDx);
        } else if (edges & DESKTOP_RESIZE_RIGHT) {
            int32_t w = (int32_t)d->drag.origRect.width + dx;
            next.width = (uint16_t)(w > minW ? w : minW);
        }

        if (edges & DESKTOP_RESIZE_TOP) {
            int32_t maxDelta = (int32_t)d->drag.origRect.height - minH;
            int32_t clampedDy = dy > maxDelta ? maxDelta : dy;
            next.y = (int16_t)(d->drag.origRect.y + clampedDy);
            next.height = (uint16_t)((int32_t)d->drag.origRect.height - clampedDy);
        } else if (edges & DESKTOP_RESIZE_BOTTOM) {
            int32_t h = (int32_t)d->drag.origRect.height + dy;
            next.height = (uint16_t)(h > minH ? h : minH);
        }
    }

    Client_MoveResize(d, c, next);
}

static void Events_StopDrag(DesktopState* d) {
    if (!d || d->drag.mode == DESKTOP_DRAG_NONE) {
        return;
    }
    d->drag.mode = DESKTOP_DRAG_NONE;
    d->drag.client = NULL;
    d->drag.resizeEdges = DESKTOP_RESIZE_NONE;
    xcb_ungrab_pointer(d->conn, XCB_CURRENT_TIME);
}

static void Events_OnButtonRelease(DesktopState* d, const xcb_button_release_event_t* ev) {
    if (d->drag.mode == DESKTOP_DRAG_NONE) {
        return;
    }

    DesktopDragMode mode = d->drag.mode;
    DesktopClient* c = d->drag.client;
    DesktopRect origRect = d->drag.origRect;

    Events_StopDrag(d);

    if (mode == DESKTOP_DRAG_MOVE && c && !c->fullscreen && ev && d->settings.windowSnap) {
        DesktopRect snapRect;
        bool wantMax = false;
        if (Layout_SnapRect(d, ev->root_x, ev->root_y, &snapRect, &wantMax)) {
            c->rect = origRect;
            if (wantMax) {
                Client_ToggleMaximize(d, c);
            } else {
                c->savedRect = origRect;
                Client_MoveResize(d, c, snapRect);
            }
        }
    }
}

static void Events_HandleMoveResizeMessage(DesktopState* d, DesktopClient* c, const xcb_client_message_event_t* ev) {
    uint32_t direction = ev->data.data32[2];
    if (direction == XCB_EWMH_WM_MOVERESIZE_CANCEL) {
        if (d->drag.client == c) {
            Events_StopDrag(d);
        }
        return;
    }

    static const uint32_t RESIZE_EDGE_MAP[8] = {DESKTOP_RESIZE_TOP | DESKTOP_RESIZE_LEFT,     DESKTOP_RESIZE_TOP,
                                                DESKTOP_RESIZE_TOP | DESKTOP_RESIZE_RIGHT,    DESKTOP_RESIZE_RIGHT,
                                                DESKTOP_RESIZE_BOTTOM | DESKTOP_RESIZE_RIGHT, DESKTOP_RESIZE_BOTTOM,
                                                DESKTOP_RESIZE_BOTTOM | DESKTOP_RESIZE_LEFT,  DESKTOP_RESIZE_LEFT};

    int16_t rootX = (int16_t)ev->data.data32[0];
    int16_t rootY = (int16_t)ev->data.data32[1];
    Client_Focus(d, c);

    if (direction == XCB_EWMH_WM_MOVERESIZE_MOVE || direction == XCB_EWMH_WM_MOVERESIZE_MOVE_KEYBOARD) {
        Events_BeginPointerDrag(d, c, rootX, rootY, DESKTOP_DRAG_MOVE, DESKTOP_RESIZE_NONE);
    } else if (direction < 8) {
        Events_BeginPointerDrag(d, c, rootX, rootY, DESKTOP_DRAG_RESIZE, RESIZE_EDGE_MAP[direction]);
    }

    if (direction != XCB_EWMH_WM_MOVERESIZE_MOVE_KEYBOARD && direction != XCB_EWMH_WM_MOVERESIZE_SIZE_KEYBOARD &&
        d->drag.mode != DESKTOP_DRAG_NONE) {
        xcb_query_pointer_cookie_t pc = xcb_query_pointer(d->conn, d->root);
        xcb_query_pointer_reply_t* pr = xcb_query_pointer_reply(d->conn, pc, NULL);
        if (pr) {
            uint16_t btnMask = XCB_BUTTON_MASK_1 | XCB_BUTTON_MASK_2 | XCB_BUTTON_MASK_3;
            if ((pr->mask & btnMask) == 0) {
                Events_StopDrag(d);
            }
            free(pr);
        }
    }
}

static void Events_OnClientMessage(DesktopState* d, const xcb_client_message_event_t* ev) {
    if (!d->ewmhReady) {
        return;
    }

    DesktopClient* c = Client_Find(d, ev->window);
    if (!c) {
        return;
    }

    if (ev->type == d->wmChangeState) {
        if (ev->data.data32[0] == 3 ) {
            Client_SetMinimized(d, c, true);
        } else if (ev->data.data32[0] == 1 ) {
            Client_SetMinimized(d, c, false);
        }
        return;
    }

    if (ev->type == d->ewmh._NET_WM_STATE) {
        uint32_t action = ev->data.data32[0];
        bool nextHorz = c->maxHorz;
        bool nextVert = c->maxVert;
        bool maxChanged = false;
        for (int i = 1; i <= 2; i++) {
            xcb_atom_t prop = ev->data.data32[i];
            if (prop == XCB_NONE)
                continue;
            if (prop == d->ewmh._NET_WM_STATE_HIDDEN) {
                bool nextMin = (action == 1) ? true : (action == 0 ? false : !c->minimized);
                Client_SetMinimized(d, c, nextMin);
            } else if (prop == d->ewmh._NET_WM_STATE_FULLSCREEN) {
                bool nextFs = (action == 1) ? true : (action == 0 ? false : !c->fullscreen);
                Client_SetFullscreen(d, c, nextFs);
            } else if (prop == d->ewmh._NET_WM_STATE_MAXIMIZED_HORZ) {
                nextHorz = (action == 1) ? true : (action == 0 ? false : !c->maxHorz);
                maxChanged = true;
            } else if (prop == d->ewmh._NET_WM_STATE_MAXIMIZED_VERT) {
                nextVert = (action == 1) ? true : (action == 0 ? false : !c->maxVert);
                maxChanged = true;
            }
        }
        if (maxChanged) {
            Client_SetMaximizedAxes(d, c, nextHorz, nextVert);
        }
        return;
    }

    if (ev->type == d->ewmh._NET_WM_MOVERESIZE) {
        Events_HandleMoveResizeMessage(d, c, ev);
        return;
    }

    if (ev->type == d->ewmh._NET_ACTIVE_WINDOW) {
        if (c->minimized) {
            Client_SetMinimized(d, c, false);
            return;
        }
        Client_Focus(d, c);
    } else if (ev->type == d->ewmh._NET_CLOSE_WINDOW) {
        Client_Close(d, c);
    }
}

void Events_Dispatch(DesktopState* d, const xcb_generic_event_t* ev) {
    if (!ev) {
        return;
    }

    uint8_t type = ev->response_type & ~0x80;
    switch (type) {
    case XCB_MAP_REQUEST:
        Events_OnMapRequest(d, (const xcb_map_request_event_t*)ev);
        break;
    case XCB_CONFIGURE_REQUEST:
        Events_OnConfigureRequest(d, (const xcb_configure_request_event_t*)ev);
        break;
    case XCB_UNMAP_NOTIFY:
        Events_OnUnmapNotify(d, (const xcb_unmap_notify_event_t*)ev);
        break;
    case XCB_DESTROY_NOTIFY:
        Events_OnDestroyNotify(d, (const xcb_destroy_notify_event_t*)ev);
        break;
    case XCB_EXPOSE:
        Events_OnExpose(d, (const xcb_expose_event_t*)ev);
        break;
    case XCB_PROPERTY_NOTIFY:
        Events_OnPropertyNotify(d, (const xcb_property_notify_event_t*)ev);
        break;
    case XCB_LEAVE_NOTIFY:
        Events_OnLeaveNotify(d, (const xcb_leave_notify_event_t*)ev);
        break;
    case XCB_KEY_PRESS:
        Keybinds_HandleKeyPress(d, (const xcb_key_press_event_t*)ev);
        break;
    case XCB_KEY_RELEASE:
        Keybinds_HandleKeyRelease(d, (const xcb_key_release_event_t*)ev);
        break;
    case XCB_BUTTON_PRESS:
        Events_OnButtonPress(d, (const xcb_button_press_event_t*)ev);
        break;
    case XCB_MOTION_NOTIFY:
        Events_OnMotionNotify(d, (const xcb_motion_notify_event_t*)ev);
        break;
    case XCB_BUTTON_RELEASE:
        Events_OnButtonRelease(d, (const xcb_button_release_event_t*)ev);
        break;
    case XCB_CLIENT_MESSAGE:
        Events_OnClientMessage(d, (const xcb_client_message_event_t*)ev);
        break;
    case XCB_MAPPING_NOTIFY:
        if (d->keysyms) {
            xcb_refresh_keyboard_mapping(d->keysyms, (xcb_mapping_notify_event_t*)ev);
            Keybinds_GrabAll(d);
        }
        break;
    default:
        break;
    }
}
