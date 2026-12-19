#include "ewmh.h"
#include <stdlib.h>

/*
 * Initialize EWMH atoms and advertise supported atoms to clients.
 * Creates the _NET_SUPPORTING_WM_CHECK window and sets WM name.
 */
bool Ewmh_Init(DesktopState* d) {
    xcb_intern_atom_cookie_t* cookies = xcb_ewmh_init_atoms(d->conn, &d->ewmh);
    if (!cookies) {
        return false;
    }
    if (!xcb_ewmh_init_atoms_replies(&d->ewmh, cookies, NULL)) {
        return false;
    }
    d->ewmhReady = true;

    xcb_atom_t supported[] = {d->ewmh._NET_SUPPORTED,
                              d->ewmh._NET_SUPPORTING_WM_CHECK,
                              d->ewmh._NET_WM_NAME,
                              d->ewmh._NET_CLIENT_LIST,
                              d->ewmh._NET_ACTIVE_WINDOW,
                              d->ewmh._NET_NUMBER_OF_DESKTOPS,
                              d->ewmh._NET_CURRENT_DESKTOP,
                              d->ewmh._NET_WORKAREA,
                              d->ewmh._NET_WM_DESKTOP,
                              d->ewmh._NET_WM_WINDOW_TYPE,
                              d->ewmh._NET_WM_WINDOW_TYPE_DOCK,
                              d->ewmh._NET_WM_WINDOW_TYPE_DESKTOP,
                              d->ewmh._NET_WM_WINDOW_TYPE_UTILITY,
                              d->ewmh._NET_WM_WINDOW_TYPE_DIALOG,
                              d->ewmh._NET_WM_STATE,
                              d->ewmh._NET_WM_STATE_FULLSCREEN,
                              d->ewmh._NET_WM_STATE_HIDDEN,
                              d->ewmh._NET_WM_STATE_MAXIMIZED_HORZ,
                              d->ewmh._NET_WM_STATE_MAXIMIZED_VERT,
                              d->ewmh._NET_WM_MOVERESIZE,
                              d->ewmh._NET_WM_ALLOWED_ACTIONS,
                              d->ewmh._NET_WM_ACTION_MOVE,
                              d->ewmh._NET_WM_ACTION_RESIZE,
                              d->ewmh._NET_WM_ACTION_MINIMIZE,
                              d->ewmh._NET_WM_ACTION_MAXIMIZE_HORZ,
                              d->ewmh._NET_WM_ACTION_MAXIMIZE_VERT,
                              d->ewmh._NET_WM_ACTION_FULLSCREEN,
                              d->ewmh._NET_WM_ACTION_CLOSE,
                              d->ewmh._NET_CLOSE_WINDOW};
    xcb_ewmh_set_supported(&d->ewmh, d->screenIdx, sizeof(supported) / sizeof(supported[0]), supported);

    d->wmCheckWin = xcb_generate_id(d->conn);
    xcb_create_window(d->conn, XCB_COPY_FROM_PARENT, d->wmCheckWin, d->root, -1, -1, 1, 1, 0,
                      XCB_WINDOW_CLASS_INPUT_ONLY, XCB_COPY_FROM_PARENT, 0, NULL);

    xcb_ewmh_set_supporting_wm_check(&d->ewmh, d->root, d->wmCheckWin);
    xcb_ewmh_set_supporting_wm_check(&d->ewmh, d->wmCheckWin, d->wmCheckWin);
    xcb_ewmh_set_wm_name(&d->ewmh, d->wmCheckWin, 6, "xde-wm");

    xcb_ewmh_set_number_of_desktops(&d->ewmh, d->screenIdx, 1);
    xcb_ewmh_set_current_desktop(&d->ewmh, d->screenIdx, 0);
    return true;
}

/*
 * Destroy the WM check window and wipe EWMH connection state.
 */
void Ewmh_Cleanup(DesktopState* d) {
    if (d->wmCheckWin != XCB_NONE) {
        xcb_destroy_window(d->conn, d->wmCheckWin);
        d->wmCheckWin = XCB_NONE;
    }
    if (d->ewmhReady) {
        xcb_ewmh_connection_wipe(&d->ewmh);
        d->ewmhReady = false;
    }
}

/*
 * Determine whether the WM should manage a window based on its _NET_WM_WINDOW_TYPE.
 * Dock, desktop, and splash windows are not managed; dialogs and utility windows float.
 */
bool Ewmh_ShouldManageWindow(DesktopState* d, xcb_window_t win, bool* outFloating) {
    if (outFloating) {
        *outFloating = false;
    }
    if (!d->ewmhReady) {
        return true;
    }

    xcb_ewmh_get_atoms_reply_t wtypes;
    xcb_get_property_cookie_t cookie = xcb_ewmh_get_wm_window_type(&d->ewmh, win);
    if (!xcb_ewmh_get_wm_window_type_reply(&d->ewmh, cookie, &wtypes, NULL)) {
        return true;
    }

    bool manage = true;
    for (uint32_t i = 0; i < wtypes.atoms_len; i++) {
        xcb_atom_t t = wtypes.atoms[i];
        if (t == d->ewmh._NET_WM_WINDOW_TYPE_DOCK || t == d->ewmh._NET_WM_WINDOW_TYPE_DESKTOP ||
            t == d->ewmh._NET_WM_WINDOW_TYPE_SPLASH || t == d->ewmh._NET_WM_WINDOW_TYPE_NOTIFICATION ||
            t == d->ewmh._NET_WM_WINDOW_TYPE_TOOLTIP || t == d->ewmh._NET_WM_WINDOW_TYPE_POPUP_MENU ||
            t == d->ewmh._NET_WM_WINDOW_TYPE_UTILITY) {
            manage = false;
            break;
        }
        if (t == d->ewmh._NET_WM_WINDOW_TYPE_DIALOG && outFloating) {
            *outFloating = true;
        }
    }

    xcb_ewmh_get_atoms_reply_wipe(&wtypes);
    return manage;
}

bool Ewmh_IsDesktopWindow(DesktopState* d, xcb_window_t win) {
    if (!d || !d->ewmhReady || win == XCB_NONE) {
        return false;
    }
    xcb_ewmh_get_atoms_reply_t wtypes;
    xcb_get_property_cookie_t cookie = xcb_ewmh_get_wm_window_type(&d->ewmh, win);
    if (!xcb_ewmh_get_wm_window_type_reply(&d->ewmh, cookie, &wtypes, NULL)) {
        return false;
    }
    bool isDesktop = false;
    for (uint32_t i = 0; i < wtypes.atoms_len; i++) {
        if (wtypes.atoms[i] == d->ewmh._NET_WM_WINDOW_TYPE_DESKTOP) {
            isDesktop = true;
            break;
        }
    }
    xcb_ewmh_get_atoms_reply_wipe(&wtypes);
    return isDesktop;
}

void Ewmh_UpdateClientList(DesktopState* d) {
    if (!d->ewmhReady) {
        return;
    }

    uint32_t count = 0;
    for (DesktopClient* c = d->clients; c; c = c->next) {
        count++;
    }

    if (count == 0) {
        xcb_ewmh_set_client_list(&d->ewmh, d->screenIdx, 0, NULL);
        return;
    }

    xcb_window_t* wins = malloc(sizeof(xcb_window_t) * count);
    if (!wins) {
        return;
    }
    uint32_t i = 0;
    for (DesktopClient* c = d->clients; c; c = c->next) {
        wins[i++] = c->window;
    }
    xcb_ewmh_set_client_list(&d->ewmh, d->screenIdx, count, wins);
    free(wins);
}

void Ewmh_UpdateActiveWindow(DesktopState* d, xcb_window_t win) {
    if (d->ewmhReady) {
        xcb_ewmh_set_active_window(&d->ewmh, d->screenIdx, win);
    }
}

void Ewmh_UpdateWorkarea(DesktopState* d, DesktopRect area) {
    if (!d->ewmhReady) {
        return;
    }
    xcb_ewmh_geometry_t workarea = {.x = (uint32_t)(area.x > 0 ? area.x : 0),
                                    .y = (uint32_t)(area.y > 0 ? area.y : 0),
                                    .width = area.width,
                                    .height = area.height};
    xcb_ewmh_set_workarea(&d->ewmh, d->screenIdx, 1, &workarea);
}

void Ewmh_SetClientDesktop(DesktopState* d, xcb_window_t win, uint32_t desktop) {
    if (d->ewmhReady) {
        xcb_ewmh_set_wm_desktop(&d->ewmh, win, desktop);
    }
}

void Ewmh_SetClientFullscreen(DesktopState* d, xcb_window_t win, bool fullscreen) {
    if (!d->ewmhReady) {
        return;
    }
    if (fullscreen) {
        xcb_ewmh_set_wm_state(&d->ewmh, win, 1, &d->ewmh._NET_WM_STATE_FULLSCREEN);
    } else {
        xcb_ewmh_set_wm_state(&d->ewmh, win, 0, NULL);
    }
}

void Ewmh_SetClientAllowedActions(DesktopState* d, xcb_window_t win) {
    if (!d || !d->ewmhReady || win == XCB_NONE) {
        return;
    }
    xcb_atom_t actions[] = {d->ewmh._NET_WM_ACTION_MOVE,          d->ewmh._NET_WM_ACTION_RESIZE,
                            d->ewmh._NET_WM_ACTION_MINIMIZE,      d->ewmh._NET_WM_ACTION_MAXIMIZE_HORZ,
                            d->ewmh._NET_WM_ACTION_MAXIMIZE_VERT, d->ewmh._NET_WM_ACTION_FULLSCREEN,
                            d->ewmh._NET_WM_ACTION_CLOSE};
    xcb_ewmh_set_wm_allowed_actions(&d->ewmh, win, (uint32_t)(sizeof(actions) / sizeof(actions[0])), actions);
}

void Ewmh_UpdateClientState(DesktopState* d, const DesktopClient* c) {
    if (!d || !d->ewmhReady || !c) {
        return;
    }
    xcb_atom_t states[4];
    uint32_t count = 0;
    if (c->fullscreen) {
        states[count++] = d->ewmh._NET_WM_STATE_FULLSCREEN;
    }
    if (c->minimized) {
        states[count++] = d->ewmh._NET_WM_STATE_HIDDEN;
    }
    if (c->maxHorz) {
        states[count++] = d->ewmh._NET_WM_STATE_MAXIMIZED_HORZ;
    }
    if (c->maxVert) {
        states[count++] = d->ewmh._NET_WM_STATE_MAXIMIZED_VERT;
    }
    xcb_ewmh_set_wm_state(&d->ewmh, c->window, count, count ? states : NULL);
}
