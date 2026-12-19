#include "client.h"
#include "../decor/decor.h"
#include "../ewmh/ewmh.h"
#include "../layout/layout.h"
#include <stdlib.h>
#include <string.h>
#include <xcb/xcb_icccm.h>

static const uint16_t CLICK_FOCUS_MODS[] = {0, XCB_MOD_MASK_LOCK, XCB_MOD_MASK_2, XCB_MOD_MASK_LOCK | XCB_MOD_MASK_2};

static void Client_ConfigureGeometry(DesktopState* d, DesktopClient* c, DesktopRect rect, bool force);

static DesktopRect Client_RectWithoutFrame(DesktopRect rect, DecorExtents frame) {
    uint16_t extraWidth = 2 * frame.side;
    uint16_t extraHeight = frame.top + frame.side;
    return (DesktopRect){
        (int16_t)(rect.x + frame.side + frame.outerBorder),
        (int16_t)(rect.y + frame.top + frame.outerBorder),
        rect.width > extraWidth ? (uint16_t)(rect.width - extraWidth) : 1,
        rect.height > extraHeight ? (uint16_t)(rect.height - extraHeight) : 1,
    };
}

static DesktopRect Client_RectWithFrame(DesktopRect rect, DecorExtents frame) {
    uint32_t width = rect.width + 2 * frame.side;
    uint32_t height = rect.height + frame.top + frame.side;
    return (DesktopRect){
        (int16_t)(rect.x - frame.side - frame.outerBorder),
        (int16_t)(rect.y - frame.top - frame.outerBorder),
        width <= UINT16_MAX ? (uint16_t)width : UINT16_MAX,
        height <= UINT16_MAX ? (uint16_t)height : UINT16_MAX,
    };
}

xcb_window_t Client_TopWindow(const DesktopClient* c) {
    if (!c) {
        return XCB_NONE;
    }
    return (c->frame != XCB_NONE) ? c->frame : c->window;
}

static void Client_UpdateBorderColor(DesktopState* d, const DesktopClient* c, bool focused) {
    if (!c) {
        return;
    }
    uint32_t color;
    if (d->settings.darkTheme) {
        color = focused ? DESKTOP_BORDER_FOCUSED : DESKTOP_BORDER_UNFOCUSED;
    } else {
        color = focused ? DESKTOP_BORDER_FOCUSED_LIGHT : DESKTOP_BORDER_UNFOCUSED_LIGHT;
    }
    xcb_change_window_attributes(d->conn, Client_TopWindow(c), XCB_CW_BORDER_PIXEL, &color);
}

static void Client_SetIcccmWmState(DesktopState* d, xcb_window_t win, uint32_t stateVal) {
    if (!d || !d->conn || d->wmStateAtom == XCB_NONE) {
        return;
    }
    uint32_t vals[2] = {stateVal, XCB_NONE};
    xcb_change_property(d->conn, XCB_PROP_MODE_REPLACE, win, d->wmStateAtom, d->wmStateAtom, 32, 2, vals);
}

static void Client_UpdateClickFocusGrab(DesktopState* d, const DesktopClient* c, bool focused) {
    if (!c) {
        return;
    }
    xcb_ungrab_button(d->conn, XCB_BUTTON_INDEX_ANY, c->window, XCB_MOD_MASK_ANY);
    if (focused) {
        return;
    }

    const uint8_t btns[3] = {XCB_BUTTON_INDEX_1, XCB_BUTTON_INDEX_2, XCB_BUTTON_INDEX_3};
    for (size_t b = 0; b < 3; b++) {
        for (size_t m = 0; m < sizeof(CLICK_FOCUS_MODS) / sizeof(CLICK_FOCUS_MODS[0]); m++) {
            xcb_grab_button(d->conn, 0, c->window, XCB_EVENT_MASK_BUTTON_PRESS, XCB_GRAB_MODE_SYNC, XCB_GRAB_MODE_ASYNC,
                            XCB_NONE, XCB_NONE, btns[b], CLICK_FOCUS_MODS[m]);
        }
    }
}

static void Client_RaiseDockWindows(DesktopState* d) {
    if (!d->ewmhReady)
        return;
    xcb_query_tree_reply_t* tree = xcb_query_tree_reply(d->conn, xcb_query_tree(d->conn, d->root), NULL);
    if (!tree)
        return;
    int count = xcb_query_tree_children_length(tree);
    xcb_window_t* children = xcb_query_tree_children(tree);
    xcb_get_property_cookie_t* cookies = calloc((size_t)count, sizeof(*cookies));
    if (cookies) {
        for (int i = 0; i < count; i++) {
            cookies[i] = xcb_get_property(d->conn, 0, children[i], d->ewmh._NET_WM_WINDOW_TYPE,
                                          XCB_ATOM_ATOM, 0, 8);
        }
        for (int i = 0; i < count; i++) {
            xcb_get_property_reply_t* type = xcb_get_property_reply(d->conn, cookies[i], NULL);
            if (type && type->type == XCB_ATOM_ATOM) {
                const xcb_atom_t* atoms = xcb_get_property_value(type);
                int atomCount = xcb_get_property_value_length(type) / (int)sizeof(*atoms);
                for (int j = 0; j < atomCount; j++) {
                    if (atoms[j] == d->ewmh._NET_WM_WINDOW_TYPE_DOCK) {
                        uint32_t above = XCB_STACK_MODE_ABOVE;
                        xcb_configure_window(d->conn, children[i], XCB_CONFIG_WINDOW_STACK_MODE, &above);
                        break;
                    }
                }
            }
            free(type);
        }
        free(cookies);
    }
    free(tree);
}

void Client_SendConfigureNotify(DesktopState* d, const DesktopClient* c) {
    if (!d || !c) {
        return;
    }

    DesktopRect client = Client_RectWithoutFrame(c->rect, Decor_GetExtents(c));
    xcb_configure_notify_event_t notify;
    memset(&notify, 0, sizeof(notify));
    notify.response_type = XCB_CONFIGURE_NOTIFY;
    notify.event = c->window;
    notify.window = c->window;
    notify.above_sibling = XCB_NONE;
    notify.x = client.x;
    notify.y = client.y;
    notify.width = client.width;
    notify.height = client.height;
    notify.override_redirect = 0;

    xcb_send_event(d->conn, 0, c->window, XCB_EVENT_MASK_STRUCTURE_NOTIFY, (const char*)&notify);
}

DesktopClient* Client_Find(const DesktopState* d, xcb_window_t win) {
    if (win == XCB_NONE) {
        return NULL;
    }
    for (DesktopClient* c = d->clients; c; c = c->next) {
        if (c->window == win) {
            return c;
        }
    }
    return NULL;
}

DesktopClient* Client_FindByFrame(const DesktopState* d, xcb_window_t frame) {
    if (frame == XCB_NONE) {
        return NULL;
    }
    for (DesktopClient* c = d->clients; c; c = c->next) {
        if (c->frame == frame) {
            return c;
        }
    }
    return NULL;
}

DesktopClient* Client_FindAny(const DesktopState* d, xcb_window_t win) {
    DesktopClient* c = Client_Find(d, win);
    return c ? c : Client_FindByFrame(d, win);
}

static void Client_ApplyInitialEwmhState(DesktopState* d, DesktopClient* c) {
    if (!d || !d->ewmhReady || !c) {
        return;
    }

    bool initHorz = false;
    bool initVert = false;
    bool initFs = false;

    xcb_ewmh_get_atoms_reply_t states;
    xcb_get_property_cookie_t cookie = xcb_ewmh_get_wm_state(&d->ewmh, c->window);
    if (xcb_ewmh_get_wm_state_reply(&d->ewmh, cookie, &states, NULL)) {
        for (uint32_t i = 0; i < states.atoms_len; i++) {
            xcb_atom_t a = states.atoms[i];
            if (a == d->ewmh._NET_WM_STATE_MAXIMIZED_HORZ) {
                initHorz = true;
            } else if (a == d->ewmh._NET_WM_STATE_MAXIMIZED_VERT) {
                initVert = true;
            } else if (a == d->ewmh._NET_WM_STATE_FULLSCREEN) {
                initFs = true;
            }
        }
        xcb_ewmh_get_atoms_reply_wipe(&states);
    }

    if (initHorz || initVert) {
        Client_SetMaximizedAxes(d, c, initHorz, initVert);
    }
    if (initFs) {
        Client_SetFullscreen(d, c, true);
    }
    Ewmh_UpdateClientState(d, c);
}

DesktopClient* Client_Add(DesktopState* d, xcb_window_t win, DesktopRect geom, bool floating) {
    (void)floating;
    DesktopClient* existing = Client_Find(d, win);
    if (existing) {
        return existing;
    }

    bool alreadyViewable = false;
    xcb_get_window_attributes_cookie_t attrCookie = xcb_get_window_attributes(d->conn, win);
    xcb_get_window_attributes_reply_t* attr = xcb_get_window_attributes_reply(d->conn, attrCookie, NULL);
    if (attr) {
        alreadyViewable = (attr->map_state == XCB_MAP_STATE_VIEWABLE);
        free(attr);
    }

    DesktopClient* c = calloc(1, sizeof(DesktopClient));
    if (!c) {
        return NULL;
    }

    c->window = win;
    c->frame = XCB_NONE;
    c->decorations = Decor_ReadHints(d, win);
    c->rect = Client_RectWithFrame(geom, Decor_GetExtents(c));
    c->rect.x = geom.x;
    c->rect.y = geom.y;
    c->floating = true;
    c->fullscreen = false;
    c->maximized = false;
    c->shaded = false;
    c->mapped = true;
    c->userPositioned = false;
    c->mappedAtMs = Desktop_NowMs();
    c->focusSeq = ++d->focusSeqCounter;

    Layout_PlaceWindow(d, c, !alreadyViewable);
    c->savedRect = c->rect;

    c->next = d->clients;
    if (d->clients) {
        d->clients->prev = c;
    }
    d->clients = c;

    uint32_t mask = XCB_EVENT_MASK_FOCUS_CHANGE | XCB_EVENT_MASK_PROPERTY_CHANGE;
    xcb_change_window_attributes(d->conn, win, XCB_CW_EVENT_MASK, &mask);

    if (Decor_HasFrame(c)) {
        Decor_CreateFrame(d, c, alreadyViewable);
    }
    Client_ConfigureGeometry(d, c, c->rect, true);
    Decor_SetNetFrameExtents(d, c);
    Decor_UpdateIcon(d, c);
    Decor_UpdateTitle(d, c);
    Client_SetMapped(d, c, true);
    Client_UpdateClickFocusGrab(d, c, false);
    Client_SetIcccmWmState(d, win, 1 );

    Ewmh_SetClientDesktop(d, win, 0);
    Ewmh_SetClientAllowedActions(d, win);
    Client_ApplyInitialEwmhState(d, c);
    Ewmh_UpdateClientList(d);
    return c;
}

static void Client_FocusMostRecent(DesktopState* d) {
    if (!d) {
        return;
    }
    DesktopClient* best = NULL;
    for (DesktopClient* it = d->clients; it; it = it->next) {
        if (!it->mapped || it->minimized) {
            continue;
        }
        if (!best || it->focusSeq >= best->focusSeq) {
            best = it;
        }
    }
    Client_Focus(d, best);
}

void Client_Remove(DesktopState* d, DesktopClient* c, bool reparentToRoot) {
    if (!c) {
        return;
    }

    bool wasFocused = (d->focused == c);
    if (d->drag.client == c) {
        d->drag.mode = DESKTOP_DRAG_NONE;
        d->drag.client = NULL;
    }

    xcb_ungrab_button(d->conn, XCB_BUTTON_INDEX_ANY, c->window, XCB_MOD_MASK_ANY);

    if (c->frame != XCB_NONE) {
        Decor_DestroyFrame(d, c, reparentToRoot);
    }

    if (c->prev) {
        c->prev->next = c->next;
    } else {
        d->clients = c->next;
    }
    if (c->next) {
        c->next->prev = c->prev;
    }

    free(c);

    if (wasFocused) {
        d->focused = NULL;
        Client_FocusMostRecent(d);
    }

    Desktop_UpdateFullscreenState(d);
    Ewmh_UpdateClientList(d);
}

static xcb_window_t Client_SiblingAbove(DesktopState* d, xcb_window_t top) {
    xcb_query_tree_cookie_t cookie = xcb_query_tree(d->conn, d->root);
    xcb_query_tree_reply_t* tree = xcb_query_tree_reply(d->conn, cookie, NULL);
    if (!tree) {
        return XCB_NONE;
    }
    xcb_window_t sibling = XCB_NONE;
    const xcb_window_t* children = xcb_query_tree_children(tree);
    int count = xcb_query_tree_children_length(tree);
    for (int i = 0; i + 1 < count; i++) {
        if (children[i] == top) {
            sibling = children[i + 1];
            break;
        }
    }
    free(tree);
    return sibling;
}

void Client_UpdateDecorations(DesktopState* d, DesktopClient* c) {
    uint32_t decorations = Decor_ReadHints(d, c->window);
    uint32_t changed = c->decorations ^ decorations;
    if (changed == 0) {
        return;
    }
    if (!(changed & (DECOR_TITLE | DECOR_BORDER | DECOR_RESIZE_HANDLES))) {
        c->decorations = decorations;
        c->hoverButton = DECOR_BTN_NONE;
        Decor_Draw(d, c);
        return;
    }

    DesktopClient updated = *c;
    updated.decorations = decorations;
    bool reparent = Decor_HasFrame(c) != Decor_HasFrame(&updated);
    xcb_window_t siblingAbove = XCB_NONE;
    if (reparent) {
        /* Keep the map state and stacking order stable while changing the parent. */
        xcb_grab_server(d->conn);
        xcb_get_window_attributes_cookie_t cookie = xcb_get_window_attributes(d->conn, c->window);
        xcb_get_window_attributes_reply_t* attr = xcb_get_window_attributes_reply(d->conn, cookie, NULL);
        if (!attr) {
            xcb_ungrab_server(d->conn);
            return;
        }
        bool clientMapped = attr->map_state != XCB_MAP_STATE_UNMAPPED;
        free(attr);
        if (!clientMapped && c->mapped && !c->shaded) {
            xcb_ungrab_server(d->conn);
            return; /* The client has withdrawn and its UnmapNotify is pending. */
        }
        siblingAbove = Client_SiblingAbove(d, Client_TopWindow(c));
        if (clientMapped) {
            /* A child of a minimized frame can still be mapped. */
            c->ignoreUnmap++;
            xcb_unmap_window(d->conn, c->window);
        }
        if (c->frame != XCB_NONE) {
            Decor_DestroyFrame(d, c, true);
        }
    }

    DesktopRect rect = c->rect;
    if (!c->fullscreen && !c->maximized) {
        rect = Client_RectWithFrame(Client_RectWithoutFrame(rect, Decor_GetExtents(c)), Decor_GetExtents(&updated));
    }
    updated.fullscreen = false;
    updated.maximized = false;
    DecorExtents nextSavedFrame = Decor_GetExtents(&updated);
    updated.decorations = c->decorations;
    DecorExtents previousSavedFrame = Decor_GetExtents(&updated);
    c->savedRect = Client_RectWithFrame(Client_RectWithoutFrame(c->savedRect, previousSavedFrame), nextSavedFrame);

    c->decorations = decorations;
    c->hoverButton = DECOR_BTN_NONE;
    bool unshade = c->shaded && !(decorations & DECOR_TITLE);
    if (unshade) {
        c->shaded = false;
    }
    if (d->drag.client == c) {
        d->drag = (DesktopDragState){0};
        xcb_ungrab_pointer(d->conn, XCB_CURRENT_TIME);
    }
    if (reparent && Decor_HasFrame(c)) {
        c->rect = rect;
        Decor_CreateFrame(d, c, false);
    }
    Client_ConfigureGeometry(d, c, rect, true);
    if (siblingAbove != XCB_NONE) {
        uint32_t values[] = {siblingAbove, XCB_STACK_MODE_BELOW};
        xcb_configure_window(d->conn, Client_TopWindow(c), XCB_CONFIG_WINDOW_SIBLING | XCB_CONFIG_WINDOW_STACK_MODE,
                             values);
    }
    if ((reparent || unshade) && c->mapped) {
        Client_SetMapped(d, c, true);
        if (d->focused == c) {
            xcb_set_input_focus(d->conn, XCB_INPUT_FOCUS_POINTER_ROOT, c->window, XCB_CURRENT_TIME);
        }
    }
    if (reparent) {
        xcb_ungrab_server(d->conn);
    }
    Client_UpdateBorderColor(d, c, d->focused == c);
    Decor_SetNetFrameExtents(d, c);
    if (changed & DECOR_TITLE) {
        Decor_UpdateIcon(d, c);
    }
}

uint16_t Client_MinHeight(const DesktopClient* c) {
    DecorExtents frame = Decor_GetExtents(c);
    uint16_t minWithFrame = frame.top + frame.side + 24;
    return minWithFrame > 48 ? minWithFrame : 48;
}

void Client_MoveResize(DesktopState* d, DesktopClient* c, DesktopRect rect) {
    if (!c) {
        return;
    }
    if (rect.width < 120)
        rect.width = 120;
    uint16_t minH = Client_MinHeight(c);
    if (!c->shaded && rect.height < minH)
        rect.height = minH;
    Client_ConfigureGeometry(d, c, rect, false);
}

static void Client_ConfigureGeometry(DesktopState* d, DesktopClient* c, DesktopRect rect, bool force) {
    const uint16_t posMask = XCB_CONFIG_WINDOW_X | XCB_CONFIG_WINDOW_Y;
    const uint16_t geometryMask = posMask | XCB_CONFIG_WINDOW_WIDTH | XCB_CONFIG_WINDOW_HEIGHT;
    bool resize = force || c->rect.width != rect.width || c->rect.height != rect.height;
    c->rect = rect;

    DecorExtents frame = Decor_GetExtents(c);
    uint32_t topValues[] = {
        (uint32_t)(int32_t)rect.x, (uint32_t)(int32_t)rect.y, rect.width,
        c->shaded ? Decor_TitlebarHeight(c) : rect.height, frame.outerBorder,
    };
    uint16_t topMask = resize ? geometryMask | XCB_CONFIG_WINDOW_BORDER_WIDTH : posMask;
    xcb_configure_window(d->conn, Client_TopWindow(c), topMask, topValues);

    if (c->frame != XCB_NONE) {
        if (resize && !c->shaded) {
            DesktopRect client = Client_RectWithoutFrame(rect, frame);
            uint32_t clientValues[] = {frame.side, frame.top, client.width, client.height};
            xcb_configure_window(d->conn, c->window, geometryMask, clientValues);
        }
        if (resize) {
            Decor_Draw(d, c);
        }
        Client_SendConfigureNotify(d, c);
    }
}

void Client_SetMapped(DesktopState* d, DesktopClient* c, bool mapped) {
    if (!c) {
        return;
    }
    c->mapped = mapped;
    xcb_window_t top = Client_TopWindow(c);
    if (mapped) {
        xcb_map_window(d->conn, top);
        if (c->frame != XCB_NONE && !c->shaded) {
            xcb_map_window(d->conn, c->window);
            Decor_Draw(d, c);
        }
    } else {
        if (c->frame == XCB_NONE) {
            c->ignoreUnmap++;
        }
        xcb_unmap_window(d->conn, top);
    }
}

void Client_Focus(DesktopState* d, DesktopClient* c) {
    if (c && c->minimized) {
        Client_SetMinimized(d, c, false);
        return;
    }
    DesktopClient* prev = d->focused;
    if (prev && prev != c) {
        Client_UpdateBorderColor(d, prev, false);
        Client_UpdateClickFocusGrab(d, prev, false);
    }

    d->focused = c;
    if (prev && prev != c) {
        Decor_Draw(d, prev);
    }

    if (!c) {
        xcb_set_input_focus(d->conn, XCB_INPUT_FOCUS_POINTER_ROOT, d->root, XCB_CURRENT_TIME);
        Ewmh_UpdateActiveWindow(d, XCB_NONE);
        Desktop_UpdateFullscreenState(d);
        return;
    }

    c->focusSeq = ++d->focusSeqCounter;

    Client_UpdateClickFocusGrab(d, c, true);
    Client_UpdateBorderColor(d, c, true);
    Decor_Draw(d, c);

    xcb_window_t top = Client_TopWindow(c);
    uint32_t stackMode = XCB_STACK_MODE_ABOVE;
    xcb_configure_window(d->conn, top, XCB_CONFIG_WINDOW_STACK_MODE, &stackMode);
    Client_RaiseDockWindows(d);

    xcb_window_t focusTarget = (c->shaded && c->frame != XCB_NONE) ? c->frame : c->window;
    xcb_set_input_focus(d->conn, XCB_INPUT_FOCUS_POINTER_ROOT, focusTarget, XCB_CURRENT_TIME);
    Ewmh_UpdateActiveWindow(d, c->window);
    Desktop_UpdateFullscreenState(d);
}

void Client_FocusNext(DesktopState* d, int direction) {
    if (!d->clients) {
        return;
    }

    DesktopClient* visible[256];
    int count = 0;
    int focusedIdx = -1;
    for (DesktopClient* c = d->clients; c && count < 256; c = c->next) {
        if (c->mapped && !c->minimized) {
            if (c == d->focused) {
                focusedIdx = count;
            }
            visible[count++] = c;
        }
    }
    if (count == 0) {
        return;
    }

    int nextIdx = 0;
    if (focusedIdx >= 0) {
        nextIdx = (focusedIdx + (direction >= 0 ? 1 : count - 1)) % count;
    }
    Client_Focus(d, visible[nextIdx]);
}

static bool Client_SupportsDelete(DesktopState* d, xcb_window_t win) {
    xcb_icccm_get_wm_protocols_reply_t protocols;
    xcb_get_property_cookie_t cookie = xcb_icccm_get_wm_protocols(d->conn, win, d->wmProtocols);
    if (!xcb_icccm_get_wm_protocols_reply(d->conn, cookie, &protocols, NULL)) {
        return false;
    }

    bool supported = false;
    for (uint32_t i = 0; i < protocols.atoms_len; i++) {
        if (protocols.atoms[i] == d->wmDeleteWindow) {
            supported = true;
            break;
        }
    }
    xcb_icccm_get_wm_protocols_reply_wipe(&protocols);
    return supported;
}

void Client_Close(DesktopState* d, DesktopClient* c) {
    if (!c) {
        return;
    }

    if (Client_SupportsDelete(d, c->window)) {
        xcb_client_message_event_t ev;
        memset(&ev, 0, sizeof(ev));
        ev.response_type = XCB_CLIENT_MESSAGE;
        ev.window = c->window;
        ev.type = d->wmProtocols;
        ev.format = 32;
        ev.data.data32[0] = d->wmDeleteWindow;
        ev.data.data32[1] = XCB_CURRENT_TIME;
        xcb_send_event(d->conn, 0, c->window, XCB_EVENT_MASK_NO_EVENT, (const char*)&ev);
    } else {
        xcb_kill_client(d->conn, c->window);
    }
}

void Client_SetFullscreen(DesktopState* d, DesktopClient* c, bool fullscreen) {
    if (!c || c->fullscreen == fullscreen) {
        return;
    }
    c->fullscreen = fullscreen;
    if (fullscreen && c->shaded) {
        c->shaded = false;
        xcb_map_window(d->conn, c->window);
    }
    Ewmh_UpdateClientState(d, c);
    Decor_SetNetFrameExtents(d, c);

    if (fullscreen) {
        if (!c->maximized) {
            c->savedRect = c->rect;
        }
        DesktopRect screen = {.width = d->screen->width_in_pixels, .height = d->screen->height_in_pixels};
        Client_ConfigureGeometry(d, c, screen, true);
    } else {
        DesktopRect target = c->maximized ? Layout_GetWorkarea(d) : c->savedRect;
        Client_ConfigureGeometry(d, c, target, true);
    }
    Desktop_UpdateFullscreenState(d);
}

void Client_ToggleFloating(DesktopState* d, DesktopClient* c) {
    (void)d;
    if (!c || c->fullscreen) {
        return;
    }
    c->floating = !c->floating;
}

void Client_SetMaximizedAxes(DesktopState* d, DesktopClient* c, bool horz, bool vert) {
    if (!d || !c || c->fullscreen) {
        return;
    }
    bool maximized = (horz || vert);
    if (c->maxHorz == horz && c->maxVert == vert && c->maximized == maximized) {
        Ewmh_UpdateClientState(d, c);
        return;
    }

    c->maxHorz = horz;
    c->maxVert = vert;

    if (c->maximized == maximized) {
        Ewmh_UpdateClientState(d, c);
        return;
    }

    if (c->shaded) {
        c->shaded = false;
        xcb_map_window(d->conn, c->window);
    }

    if (maximized) {
        c->savedRect = c->rect;
        c->floating = true;
        c->maximized = true;
        Desktop_UpdateFullscreenState(d);
        Client_ConfigureGeometry(d, c, Layout_GetWorkarea(d), true);
    } else {
        c->maximized = false;
        Desktop_UpdateFullscreenState(d);
        Client_UpdateBorderColor(d, c, d->focused == c);
        Client_ConfigureGeometry(d, c, c->savedRect, true);
    }
    Decor_SetNetFrameExtents(d, c);
    Ewmh_UpdateClientState(d, c);
}

void Client_SetMaximized(DesktopState* d, DesktopClient* c, bool maximized) {
    Client_SetMaximizedAxes(d, c, maximized, maximized);
}

void Client_ToggleMaximize(DesktopState* d, DesktopClient* c) {
    if (!c) {
        return;
    }
    Client_SetMaximized(d, c, !c->maximized);
}

void Client_ToggleShade(DesktopState* d, DesktopClient* c) {
    if (!c || Decor_TitlebarHeight(c) == 0 || c->frame == XCB_NONE) {
        return;
    }

    if (!c->shaded) {
        if (!c->maximized) {
            c->savedRect = c->rect;
        }
        c->shaded = true;
        c->ignoreUnmap++;
        xcb_unmap_window(d->conn, c->window);
        Client_ConfigureGeometry(d, c, c->rect, true);
        if (d->focused == c) {
            xcb_set_input_focus(d->conn, XCB_INPUT_FOCUS_POINTER_ROOT, c->frame, XCB_CURRENT_TIME);
        }
    } else {
        c->shaded = false;
        xcb_map_window(d->conn, c->window);
        DesktopRect target = c->maximized ? c->rect : c->savedRect;
        Client_ConfigureGeometry(d, c, target, true);
        if (d->focused == c) {
            xcb_set_input_focus(d->conn, XCB_INPUT_FOCUS_POINTER_ROOT, c->window, XCB_CURRENT_TIME);
        }
    }
}

static void Client_ApplyMinimizedState(DesktopState* d, DesktopClient* c, bool minimized) {
    c->minimized = minimized;
    if (minimized) {
        Client_SetIcccmWmState(d, c->window, 3 );
        Ewmh_UpdateClientState(d, c);
        xcb_flush(d->conn);
        Client_SetMapped(d, c, false);
    } else {
        c->hiddenByShowDesktop = false;
        Client_SetIcccmWmState(d, c->window, 1 );
        Ewmh_UpdateClientState(d, c);
        xcb_flush(d->conn);
        Client_SetMapped(d, c, true);
    }
    Desktop_UpdateFullscreenState(d);
}

void Client_SetMinimized(DesktopState* d, DesktopClient* c, bool minimized) {
    if (!d || !c || c->minimized == minimized) {
        return;
    }

    bool wasFocused = (d->focused == c);
    Client_ApplyMinimizedState(d, c, minimized);
    if (minimized) {
        if (wasFocused) {
            d->focused = NULL;
            Client_FocusMostRecent(d);
        }
    } else {
        Client_Focus(d, c);
    }
}

void Client_ToggleShowDesktop(DesktopState* d) {
    if (!d) {
        return;
    }

    bool hasVisible = false;
    for (DesktopClient* c = d->clients; c; c = c->next) {
        if (c->mapped && !c->minimized) {
            hasVisible = true;
            break;
        }
    }

    if (hasVisible) {
        for (DesktopClient* c = d->clients; c; c = c->next) {
            c->hiddenByShowDesktop = false;
        }
        for (DesktopClient* c = d->clients; c; c = c->next) {
            if (c->mapped && !c->minimized) {
                c->hiddenByShowDesktop = true;
                Client_ApplyMinimizedState(d, c, true);
            }
        }
        Client_Focus(d, NULL);
        return;
    }

    bool restoredAny = false;
    for (DesktopClient* c = d->clients; c; c = c->next) {
        if (c->hiddenByShowDesktop && c->minimized) {
            Client_ApplyMinimizedState(d, c, false);
            restoredAny = true;
        }
    }
    if (restoredAny) {
        Client_FocusMostRecent(d);
    }
}

void Client_RefreshAllDecor(DesktopState* d) {
    if (!d || !d->conn) {
        return;
    }
    for (DesktopClient* c = d->clients; c; c = c->next) {
        if (!c->fullscreen && !c->maximized) {
            Client_UpdateBorderColor(d, c, d->focused == c);
        }
        if (c->frame != XCB_NONE && !c->fullscreen) {
            Decor_Draw(d, c);
        }
    }
    xcb_flush(d->conn);
}
