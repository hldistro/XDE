

#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE

#include "../../common/xde_ipc.h"
#include "compositor.h"
#include "../ipc/vane_protocol.h"

#include <errno.h>
#include <libgen.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

int larp(void){
    while(true){
        printf("Hello World");
    }
    return 0;
}
static bool check_xcb_error(vane_compositor_t* comp, xcb_void_cookie_t cookie, const char* what) {
    xcb_generic_error_t* err = xcb_request_check(comp->xcb, cookie);
    if (!err)
        return true;

    vane_debug("[vane] X11 error during %s: code=%u major=%u minor=%u\n", what, err->error_code, err->major_code,
               err->minor_code);
    free(err);
    return false;
}

static xcb_screen_t* screen_for_display(xcb_connection_t* xcb, int screen_no) {
    xcb_screen_iterator_t it = xcb_setup_roots_iterator(xcb_get_setup(xcb));
    for (int i = 0; it.rem && i < screen_no; ++i) {
        xcb_screen_next(&it);
    }
    return it.data;
}

static void handle_x_error(vane_compositor_t* comp, xcb_generic_event_t* event) {
    xcb_generic_error_t* err = (xcb_generic_error_t*)event;
    vane_debug("[vane] Async X11 error: code=%u major=%u minor=%u\n", err->error_code, err->major_code,
               err->minor_code);
    comp->needs_redraw = true;
}

/*
 * Reorder windows by stacking type: normal first, then floating, then docks.
 * Uses a cycle-following permutation to rearrange the window array in place.
 */
static int sync_stacking_order(vane_compositor_t* comp) {
    xcb_query_tree_cookie_t tree_cookie = xcb_query_tree(comp->xcb, comp->root);
    xcb_query_tree_reply_t* tree = xcb_query_tree_reply(comp->xcb, tree_cookie, NULL);
    if (!tree)
        return comp->window_count;

    int len = xcb_query_tree_children_length(tree);
    xcb_window_t* children = xcb_query_tree_children(tree);

    int desktop_idx[VANE_MAX_WINDOWS];
    int desktop_count = 0;
    int normal_idx[VANE_MAX_WINDOWS];
    int normal_count = 0;
    int floating_idx[VANE_MAX_WINDOWS];
    int floating_count = 0;
    int dock_idx[VANE_MAX_WINDOWS];
    int dock_count = 0;
    int order[VANE_MAX_WINDOWS];
    int order_count = 0;
    bool visited[VANE_MAX_WINDOWS] = {0};

    
    for (int i = 0; i < len; ++i) {
        xcb_window_t win_id = children[i];
        for (int j = 0; j < comp->window_count; ++j) {
            if (comp->windows[j].id == win_id && !visited[j]) {
                visited[j] = true;
                const vane_win_t* w = &comp->windows[j];
                if (w->is_desktop) {
                    if (desktop_count < VANE_MAX_WINDOWS)
                        desktop_idx[desktop_count++] = j;
                } else if (w->is_dock) {
                    if (dock_count < VANE_MAX_WINDOWS)
                        dock_idx[dock_count++] = j;
                } else if (w->is_floating) {
                    if (floating_count < VANE_MAX_WINDOWS)
                        floating_idx[floating_count++] = j;
                } else {
                    if (normal_count < VANE_MAX_WINDOWS)
                        normal_idx[normal_count++] = j;
                }
                break;
            }
        }
    }

    for (int i = 0; i < desktop_count && order_count < VANE_MAX_WINDOWS; ++i) {
        order[order_count++] = desktop_idx[i];
    }
    for (int i = 0; i < normal_count && order_count < VANE_MAX_WINDOWS; ++i) {
        order[order_count++] = normal_idx[i];
    }
    for (int i = 0; i < floating_count && order_count < VANE_MAX_WINDOWS; ++i) {
        order[order_count++] = floating_idx[i];
    }
    for (int i = 0; i < dock_count && order_count < VANE_MAX_WINDOWS; ++i) {
        order[order_count++] = dock_idx[i];
    }
    for (int j = 0; j < comp->window_count && order_count < VANE_MAX_WINDOWS; ++j) {
        if (!visited[j]) {
            order[order_count++] = j;
        }
    }

    
    bool placed[VANE_MAX_WINDOWS] = {0};
    for (int i = 0; i < order_count; ++i) {
        if (placed[i] || order[i] == i) {
            placed[i] = true;
            continue;
        }
        vane_win_t tmp = comp->windows[i];
        int cur = i;
        while (!placed[cur]) {
            int next = order[cur];
            placed[cur] = true;
            if (next == i) {
                comp->windows[cur] = tmp;
                break;
            }
            comp->windows[cur] = comp->windows[next];
            cur = next;
        }
    }

    comp->window_count = order_count;
    free(tree);
    return order_count;
}

/*
 * Query and initialize required X11 extensions: Composite, Damage, XFixes.
 * Returns false if any required extension is missing.
 */
static bool init_extensions(vane_compositor_t* comp) {
    const xcb_query_extension_reply_t* composite = xcb_get_extension_data(comp->xcb, &xcb_composite_id);
    if (!composite || !composite->present) {
        fprintf(stderr, "[vane] XComposite extension is not available\n");
        return false;
    }

    const xcb_query_extension_reply_t* damage = xcb_get_extension_data(comp->xcb, &xcb_damage_id);
    if (!damage || !damage->present) {
        fprintf(stderr, "[vane] XDamage extension is not available\n");
        return false;
    }
    comp->damage_event = damage->first_event;

    const xcb_query_extension_reply_t* xfixes = xcb_get_extension_data(comp->xcb, &xcb_xfixes_id);
    if (!xfixes || !xfixes->present) {
        fprintf(stderr, "[vane] XFixes extension is not available\n");
        return false;
    }

    
    xcb_composite_query_version_cookie_t composite_cookie = xcb_composite_query_version(comp->xcb, 0, 4);
    xcb_composite_query_version_reply_t* composite_reply =
        xcb_composite_query_version_reply(comp->xcb, composite_cookie, NULL);
    if (!composite_reply) {
        fprintf(stderr, "[vane] Failed to query XComposite version\n");
        return false;
    }
    vane_debug("[vane] XComposite %u.%u\n", composite_reply->major_version, composite_reply->minor_version);
    free(composite_reply);

    
    xcb_damage_query_version_cookie_t damage_cookie = xcb_damage_query_version(comp->xcb, 1, 1);
    xcb_damage_query_version_reply_t* damage_reply = xcb_damage_query_version_reply(comp->xcb, damage_cookie, NULL);
    if (!damage_reply) {
        fprintf(stderr, "[vane] Failed to query XDamage version\n");
        return false;
    }
    vane_debug("[vane] XDamage %u.%u\n", damage_reply->major_version, damage_reply->minor_version);
    free(damage_reply);

    
    xcb_xfixes_query_version_cookie_t xfixes_cookie = xcb_xfixes_query_version(comp->xcb, 5, 0);
    xcb_xfixes_query_version_reply_t* xfixes_reply = xcb_xfixes_query_version_reply(comp->xcb, xfixes_cookie, NULL);
    if (!xfixes_reply) {
        fprintf(stderr, "[vane] Failed to query XFixes version\n");
        return false;
    }
    vane_debug("[vane] XFixes %u.%u\n", xfixes_reply->major_version, xfixes_reply->minor_version);
    free(xfixes_reply);

    return true;
}

/*
 * Set up the Composite redirect overlay window.  Redirects all subwindows
 * so the compositor can composite them, creates an input-only overlay window,
 * and selects root event masks for structure notification.
 */
static bool setup_overlay(vane_compositor_t* comp) {
    
    xcb_void_cookie_t redirect =
        xcb_composite_redirect_subwindows_checked(comp->xcb, comp->root, XCB_COMPOSITE_REDIRECT_MANUAL);
    if (!check_xcb_error(comp, redirect, "xcb_composite_redirect_subwindows")) {
        fprintf(stderr, "[vane] Is another compositor already running?\n");
        return false;
    }

    
    xcb_composite_get_overlay_window_cookie_t overlay_cookie = xcb_composite_get_overlay_window(comp->xcb, comp->root);
    xcb_composite_get_overlay_window_reply_t* overlay_reply =
        xcb_composite_get_overlay_window_reply(comp->xcb, overlay_cookie, NULL);
    if (!overlay_reply) {
        fprintf(stderr, "[vane] Failed to acquire composite overlay window\n");
        return false;
    }
    comp->overlay = overlay_reply->overlay_win;
    free(overlay_reply);

    uint32_t values[] = {XCB_EVENT_MASK_EXPOSURE | XCB_EVENT_MASK_STRUCTURE_NOTIFY};
    xcb_change_window_attributes(comp->xcb, comp->overlay, XCB_CW_EVENT_MASK, values);
    xcb_map_window(comp->xcb, comp->overlay);

    xcb_xfixes_region_t empty_region = xcb_generate_id(comp->xcb);
    
    xcb_void_cookie_t create_region = xcb_xfixes_create_region_checked(comp->xcb, empty_region, 0, NULL);
    if (!check_xcb_error(comp, create_region, "xcb_xfixes_create_region")) {
        return false;
    }
    
    xcb_void_cookie_t input_shape =
        xcb_xfixes_set_window_shape_region_checked(comp->xcb, comp->overlay, XCB_SHAPE_SK_INPUT, 0, 0, empty_region);
    if (!check_xcb_error(comp, input_shape, "xcb_xfixes_set_window_shape_region")) {
        
        xcb_xfixes_destroy_region(comp->xcb, empty_region);
        return false;
    }
    
    xcb_xfixes_destroy_region(comp->xcb, empty_region);

    uint32_t root_values[] = {XCB_EVENT_MASK_SUBSTRUCTURE_NOTIFY | XCB_EVENT_MASK_STRUCTURE_NOTIFY |
                              XCB_EVENT_MASK_PROPERTY_CHANGE};
    xcb_change_window_attributes(comp->xcb, comp->root, XCB_CW_EVENT_MASK, root_values);
    xcb_flush(comp->xcb);
    return true;
}

static void vane_win_start_open_anim(vane_compositor_t* comp, vane_win_t* w, bool preserve_current);

/*
 * Query window geometry and attributes, and if the window is compositable,
 * add it to the window list and acquire its pixmap for texturing.
 * Handles re-mapping of previously destroyed windows.
 */
static void add_and_acquire_if_compositable(vane_compositor_t* comp, xcb_window_t id, bool suppress_open_anim) {
    
    xcb_get_geometry_cookie_t geo_cookie = xcb_get_geometry(comp->xcb, id);
    xcb_translate_coordinates_cookie_t trans_cookie = xcb_translate_coordinates(comp->xcb, id, comp->root, 0, 0);
    xcb_get_window_attributes_cookie_t attr_cookie = xcb_get_window_attributes(comp->xcb, id);

    xcb_get_geometry_reply_t* geo = xcb_get_geometry_reply(comp->xcb, geo_cookie, NULL);
    xcb_translate_coordinates_reply_t* trans = xcb_translate_coordinates_reply(comp->xcb, trans_cookie, NULL);
    xcb_get_window_attributes_reply_t* attr = xcb_get_window_attributes_reply(comp->xcb, attr_cookie, NULL);

    bool ok = geo && attr && geo->depth > 0 && geo->width > 0 && geo->height > 0 &&
              attr->map_state == XCB_MAP_STATE_VIEWABLE && attr->_class == XCB_WINDOW_CLASS_INPUT_OUTPUT;

    if (!ok) {
        if (geo)
            free(geo);
        if (trans)
            free(trans);
        if (attr)
            free(attr);
        return;
    }

    vane_win_t* existing = vane_win_find(comp, id);
    bool was_unmapped = (!existing || existing->destroying || !existing->mapped);
    bool was_closing = (existing && existing->destroying);

    vane_win_t* w = vane_win_add(comp, id);
    if (w) {
        w->x = trans ? trans->dst_x : geo->x;
        w->y = trans ? trans->dst_y : geo->y;
        w->width = geo->width;
        w->height = geo->height;
        w->border_width = geo->border_width;
        w->depth = geo->depth;
        w->visual = attr->visual;
        w->mapped = true;
        w->destroying = false;

        w->target_x = w->x;
        w->target_y = w->y;
        w->target_w = w->width;
        w->target_h = w->height;
        if (suppress_open_anim || was_unmapped || w->curr_w <= 0.1f || w->curr_h <= 0.1f) {
            w->curr_x = (float)w->x;
            w->curr_y = (float)w->y;
            w->curr_w = (float)w->width;
            w->curr_h = (float)w->height;
            w->geom_animating = false;
        }

        if (existing && was_unmapped) {
            vane_win_release_pixmap(comp, w);
        }
        vane_win_update_type(comp, w);
        vane_win_acquire_pixmap(comp, w);
        if (suppress_open_anim) {
            vane_anim_queue_clear(&w->anim_queue);
            w->ws_out_anim = false;
            w->opacity = w->target_opacity > 0.01f ? w->target_opacity : 1.0f;
            w->anim_offset_x = 0.0f;
            w->anim_offset_y = 0.0f;
            w->anim_scale_x = 1.0f;
            w->anim_scale_y = 1.0f;
        } else {
            uint64_t now_ms = monotonic_ms();
            bool in_ws_switch = (comp->last_ws_in_queue.step_count > 0) && (now_ms >= comp->last_ws_switch_ms) &&
                                ((now_ms - comp->last_ws_switch_ms) < (comp->last_ws_duration_ms + 150));
            if (was_unmapped || (in_ws_switch && !w->is_dock && !w->is_desktop)) {
                vane_win_start_open_anim(comp, w, was_closing);
            }
        }
    }

    free(geo);
    if (trans)
        free(trans);
    free(attr);
}

static void scan_existing_windows(vane_compositor_t* comp) {
    xcb_query_tree_cookie_t tree_cookie = xcb_query_tree(comp->xcb, comp->root);
    xcb_query_tree_reply_t* tree = xcb_query_tree_reply(comp->xcb, tree_cookie, NULL);
    if (!tree)
        return;

    int len = xcb_query_tree_children_length(tree);
    xcb_window_t* children = xcb_query_tree_children(tree);
    for (int i = 0; i < len; ++i) {
        if (children[i] == comp->overlay)
            continue;
        add_and_acquire_if_compositable(comp, children[i], true);
    }

    free(tree);
    comp->needs_redraw = true;
}

static void handle_configure(vane_compositor_t* comp, const xcb_configure_notify_event_t* ev) {
    if (ev->window == comp->root) {
        comp->screen_width = ev->width;
        comp->screen_height = ev->height;
        vane_renderer_update_projection(comp);
        comp->needs_redraw = true;
        return;
    }

    vane_win_t* w = vane_win_find(comp, ev->window);
    if (!w || w->destroying)
        return;

    bool size_changed = w->width != ev->width || w->height != ev->height;
    bool pos_changed = w->x != ev->x || w->y != ev->y;

    w->border_width = ev->border_width;

    if (size_changed || pos_changed) {
        uint64_t now_us = monotonic_us();
        bool is_continuous = (w->last_configure_us > 0) && ((now_us - w->last_configure_us) < 180000ULL);
        w->last_configure_us = now_us;

        bool is_discrete_resize =
            size_changed && (abs((int)ev->width - (int)w->width) >= 24 || abs((int)ev->height - (int)w->height) >= 24);
        bool is_discrete_move =
            pos_changed && (abs((int)ev->x - (int)w->x) >= 48 || abs((int)ev->y - (int)w->y) >= 48);
        bool is_notif_stack_change =
            w->is_notification &&
            (abs((int)ev->height - (int)w->height) >= 16 || abs((int)ev->y - (int)w->y) >= 16);
        bool is_large_jump =
            size_changed && (abs((int)ev->width - (int)w->width) >= 96 || abs((int)ev->height - (int)w->height) >= 96);

        bool allow_geom_anim =
            (!w->is_dock && !w->is_desktop && (is_discrete_resize || is_discrete_move)) || is_notif_stack_change;
        if (comp->config.animations.geometry_change.enabled && allow_geom_anim &&
            (!is_continuous || is_large_jump || is_notif_stack_change) && w->mapped && !w->destroying &&
            w->width > 0 && w->height > 0) {
            bool has_curr = (w->curr_w > 0.1f && w->curr_h > 0.1f);
            w->geom_start_x = has_curr ? w->curr_x : (float)w->x;
            w->geom_start_y = has_curr ? w->curr_y : (float)w->y;
            w->geom_start_w = has_curr ? w->curr_w : (float)w->width;
            w->geom_start_h = has_curr ? w->curr_h : (float)w->height;
            w->target_x = ev->x;
            w->target_y = ev->y;
            w->target_w = ev->width;
            w->target_h = ev->height;
            uint32_t dur = comp->config.animations.geometry_change.duration_ms > 0 ?
                               comp->config.animations.geometry_change.duration_ms :
                               220;
            w->geom_anim_duration_ms = dur;
            w->geom_anim_start_us = now_us;
            w->geom_animating = true;
        } else {
            w->curr_x = (float)ev->x;
            w->curr_y = (float)ev->y;
            w->curr_w = (float)ev->width;
            w->curr_h = (float)ev->height;
            w->target_x = ev->x;
            w->target_y = ev->y;
            w->target_w = ev->width;
            w->target_h = ev->height;
            w->geom_animating = false;
        }

        w->x = ev->x;
        w->y = ev->y;
        w->width = ev->width;
        w->height = ev->height;
    }

    if (size_changed) {
        w->bind_failures = 0;
        
        w->pixmap_stale = true;
        w->resize_pending = false;
    }
    if (ev->above_sibling != XCB_NONE) {
        comp->stacking_dirty = true;
    }
    comp->needs_redraw = true;
}

/*
 * Dispatch X11 events: map/unmap/destroy/reparent/configure/expose/damage/property.
 * Updates window state and triggers redraws as needed.
 */
static bool read_flag(vane_compositor_t* comp, xcb_window_t window, xcb_atom_t atom) {
    if (!atom)
        return false;
    xcb_get_property_cookie_t cookie = xcb_get_property(comp->xcb, 0, window, atom, XCB_ATOM_CARDINAL, 0, 1);
    xcb_get_property_reply_t* reply = xcb_get_property_reply(comp->xcb, cookie, NULL);
    bool enabled = reply && reply->format == 32 && xcb_get_property_value_length(reply) >= 4 &&
                   *(const uint32_t*)xcb_get_property_value(reply) != 0;
    free(reply);
    return enabled;
}

static void update_transparency(vane_compositor_t* comp) {
    comp->reduce_transparency = read_flag(comp, comp->root, comp->atom_reduce_transparency);
    comp->panel_glass_enabled = read_flag(comp, comp->root, comp->atom_panel_glass);
    comp->needs_redraw = true;
}

static void handle_event(vane_compositor_t* comp, xcb_generic_event_t* event) {
    uint8_t type = event->response_type & 0x7f;
    if (type == 0) {
        handle_x_error(comp, event);
        return;
    }

    if (type == XCB_MAP_NOTIFY) {
        xcb_map_notify_event_t* ev = (xcb_map_notify_event_t*)event;
        if (ev->window != comp->overlay && ev->window != comp->render_window) {
            add_and_acquire_if_compositable(comp, ev->window, false);
        }
        comp->stacking_dirty = true;
        comp->needs_redraw = true;
    } else if (type == XCB_UNMAP_NOTIFY) {
        xcb_unmap_notify_event_t* ev = (xcb_unmap_notify_event_t*)event;
        if (ev->window != comp->overlay && ev->window != comp->render_window) {
            vane_win_t* w = vane_win_find(comp, ev->window);
            if (w) {
                if (w->ws_out_anim) {
                    w->mapped = false;
                } else if (!w->destroying) {
                    vane_win_remove(comp, ev->window);
                }
            }
        }
        comp->stacking_dirty = true;
        comp->needs_redraw = true;
    } else if (type == XCB_DESTROY_NOTIFY) {
        xcb_destroy_notify_event_t* ev = (xcb_destroy_notify_event_t*)event;
        vane_win_remove(comp, ev->window);
        comp->stacking_dirty = true;
        comp->needs_redraw = true;
    } else if (type == XCB_REPARENT_NOTIFY) {
        xcb_reparent_notify_event_t* ev = (xcb_reparent_notify_event_t*)event;
        if (ev->window == comp->overlay || ev->window == comp->render_window) {
            return;
        }
        if (ev->parent == comp->root) {
            add_and_acquire_if_compositable(comp, ev->window, false);
        } else {
            vane_win_remove(comp, ev->window);
        }
        comp->stacking_dirty = true;
        comp->needs_redraw = true;
    } else if (type == XCB_CIRCULATE_NOTIFY) {
        comp->stacking_dirty = true;
        comp->needs_redraw = true;
    } else if (type == XCB_CONFIGURE_NOTIFY) {
        handle_configure(comp, (xcb_configure_notify_event_t*)event);
    } else if (type == XCB_EXPOSE) {
        comp->needs_redraw = true;
    } else if (type == comp->damage_event + XCB_DAMAGE_NOTIFY) {
        xcb_damage_notify_event_t* ev = (xcb_damage_notify_event_t*)event;
        vane_win_t* w = vane_win_find(comp, ev->drawable);
        if (w) {
            w->damaged = true;
            
            comp->needs_redraw = true;
        }
    } else if (type == XCB_PROPERTY_NOTIFY) {
        xcb_property_notify_event_t* ev = (xcb_property_notify_event_t*)event;
        if (ev->window == comp->root) {
            if (ev->atom == comp->atom_root_pixmap || ev->atom == comp->atom_esetroot_pixmap) {
                vane_compositor_update_root_pixmap(comp);
            } else if (ev->atom == comp->atom_reduce_transparency || ev->atom == comp->atom_panel_glass) {
                update_transparency(comp);
            } else if (ev->atom == comp->atom_net_client_list_stacking || ev->atom == comp->atom_net_active_window) {
                comp->stacking_dirty = true;
                comp->needs_redraw = true;
            }
        }
    }
}

void vane_compositor_update_root_pixmap(vane_compositor_t* comp) {
    if (!comp || !comp->xcb || !comp->root)
        return;

    xcb_atom_t atoms[] = {comp->atom_root_pixmap, comp->atom_esetroot_pixmap};
    xcb_pixmap_t new_pixmap = XCB_NONE;

    for (size_t i = 0; i < sizeof(atoms) / sizeof(atoms[0]); ++i) {
        if (atoms[i] == XCB_NONE)
            continue;
        xcb_get_property_cookie_t pc = xcb_get_property(comp->xcb, 0, comp->root, atoms[i], XCB_ATOM_PIXMAP, 0, 1);
        xcb_get_property_reply_t* pr = xcb_get_property_reply(comp->xcb, pc, NULL);
        if (pr) {
            if (pr->type == XCB_ATOM_PIXMAP && xcb_get_property_value_length(pr) >= (int)sizeof(xcb_pixmap_t)) {
                new_pixmap = *(xcb_pixmap_t*)xcb_get_property_value(pr);
                free(pr);
                break;
            }
            free(pr);
        }
    }

    if (new_pixmap == comp->root_pixmap && comp->root_texture_bound) {
        return;
    }

    vane_renderer_release_root_texture(comp);
    comp->root_pixmap = new_pixmap;

    if (comp->root_pixmap != XCB_NONE) {
        vane_renderer_bind_root_texture(comp);
    }
    comp->needs_redraw = true;
}


static int vane_x_error_handler(Display* dpy, XErrorEvent* ev) {
    char msg[256];
    XGetErrorText(dpy, ev->error_code, msg, sizeof(msg));
    vane_debug("[vane] X11 error (non-fatal): %s (code=%d major=%d minor=%d "
               "resourceid=0x%lx serial=%lu)\n",
               msg, ev->error_code, ev->request_code, ev->minor_code, ev->resourceid, ev->serial);
    return 0;
}

/*
 * Detect the running window manager by checking _NET_SUPPORTING_WM_CHECK,
 * then fall back to environment variables (I3SOCK, SWAYSOCK, etc.).
 */
static void detect_wm(vane_compositor_t* comp) {
    comp->detected_wm[0] = '\0';

    
    xcb_intern_atom_cookie_t ac_check =
        xcb_intern_atom(comp->xcb, 0, strlen("_NET_SUPPORTING_WM_CHECK"), "_NET_SUPPORTING_WM_CHECK");
    xcb_intern_atom_cookie_t ac_name = xcb_intern_atom(comp->xcb, 0, strlen("_NET_WM_NAME"), "_NET_WM_NAME");
    xcb_intern_atom_cookie_t ac_utf8 = xcb_intern_atom(comp->xcb, 0, strlen("UTF8_STRING"), "UTF8_STRING");

    xcb_intern_atom_reply_t* ar_check = xcb_intern_atom_reply(comp->xcb, ac_check, NULL);
    xcb_intern_atom_reply_t* ar_name = xcb_intern_atom_reply(comp->xcb, ac_name, NULL);
    xcb_intern_atom_reply_t* ar_utf8 = xcb_intern_atom_reply(comp->xcb, ac_utf8, NULL);

    if (ar_check && ar_name && ar_utf8 && ar_check->atom != XCB_NONE) {
        xcb_get_property_cookie_t pc =
            xcb_get_property(comp->xcb, 0, comp->root, ar_check->atom, XCB_ATOM_WINDOW, 0, 1);
        xcb_get_property_reply_t* pr = xcb_get_property_reply(comp->xcb, pc, NULL);
        if (pr) {
            if (pr->type == XCB_ATOM_WINDOW && xcb_get_property_value_length(pr) >= (int)sizeof(xcb_window_t)) {
                xcb_window_t wm_win = *(xcb_window_t*)xcb_get_property_value(pr);
                if (wm_win != XCB_NONE) {
                    xcb_get_property_cookie_t name_pc =
                        xcb_get_property(comp->xcb, 0, wm_win, ar_name->atom, ar_utf8->atom, 0, 64);
                    xcb_get_property_reply_t* name_pr = xcb_get_property_reply(comp->xcb, name_pc, NULL);
                    if (name_pr) {
                        int len = xcb_get_property_value_length(name_pr);
                        if (len > 0) {
                            snprintf(comp->detected_wm, sizeof(comp->detected_wm), "%.*s", len,
                                     (char*)xcb_get_property_value(name_pr));
                        }
                        free(name_pr);
                    }
                }
            }
            free(pr);
        }
    }

    if (ar_check)
        free(ar_check);
    if (ar_name)
        free(ar_name);
    if (ar_utf8)
        free(ar_utf8);

    
    if (comp->detected_wm[0] == '\0') {
        const char* i3sock = getenv("I3SOCK");
        const char* swaysock = getenv("SWAYSOCK");
        const char* desktop = getenv("XDG_CURRENT_DESKTOP");
        const char* session = getenv("DESKTOP_SESSION");

        if (i3sock && i3sock[0]) {
            snprintf(comp->detected_wm, sizeof(comp->detected_wm), "i3");
        } else if (swaysock && swaysock[0]) {
            snprintf(comp->detected_wm, sizeof(comp->detected_wm), "sway");
        } else if (desktop && desktop[0]) {
            snprintf(comp->detected_wm, sizeof(comp->detected_wm), "%s", desktop);
        } else if (session && session[0]) {
            snprintf(comp->detected_wm, sizeof(comp->detected_wm), "%s", session);
        } else {
            FILE* fp = popen("i3 --get-socketpath 2>/dev/null", "r");
            if (fp) {
                char buf[256];
                if (fgets(buf, sizeof(buf), fp) && buf[0] == '/') {
                    snprintf(comp->detected_wm, sizeof(comp->detected_wm), "i3");
                }
                pclose(fp);
            }
        }
    }

    if (comp->detected_wm[0] == '\0') {
        snprintf(comp->detected_wm, sizeof(comp->detected_wm), "unknown");
    }

    vane_debug("[vane] Window Manager detected: %s\n", comp->detected_wm);
}

/*
 * Locate and launch a WM adapter binary (vane-adapter-<name>).  Searches
 * alongside the executable, in build/, adapters/<name>/, and /home/3plz/.local/bin:/home/3plz/.npm-global/bin:/home/3plz/.spicetify:/home/3plz/.cargo/bin:/usr/local/sbin:/usr/local/bin:/usr/bin:/usr/lib/jvm/default/bin:/usr/bin/site_perl:/usr/bin/vendor_perl:/usr/bin/core_perl.
 * Forks and execs the adapter, or runs standalone if not found.
 */
static void find_and_launch_adapter(vane_compositor_t* comp, const char* adapter_choice) {
    comp->adapter_pid = -1;

    const char* target = NULL;
    if (!adapter_choice || !adapter_choice[0] || strcasecmp(adapter_choice, "auto") == 0) {
        if (strcasestr(comp->detected_wm, "i3") || strcasestr(comp->detected_wm, "sway")) {
            target = "i3";
        } else {
            vane_debug("[vane] WM '%s' has no built-in adapter; running in standalone mode.\n", comp->detected_wm);
            return;
        }
    } else if (strcasecmp(adapter_choice, "none") == 0 || strcasecmp(adapter_choice, "off") == 0 ||
               strcasecmp(adapter_choice, "disable") == 0) {
        vane_debug("[vane] Adapter disabled by user (--adapter %s).\n", adapter_choice);
        return;
    } else {
        target = adapter_choice;
    }

    char binary_name[128];
    snprintf(binary_name, sizeof(binary_name), "vane-adapter-%s", target);

    char binary_path[512] = {0};

    
    char exe_path[512];
    ssize_t len = readlink("/proc/self/exe", exe_path, sizeof(exe_path) - 1);
    if (len > 0) {
        exe_path[len] = '\0';
        char* dir = dirname(exe_path);
        char test_path[512];
        snprintf(test_path, sizeof(test_path), "%s/%s", dir, binary_name);
        if (access(test_path, X_OK) == 0) {
            snprintf(binary_path, sizeof(binary_path), "%s", test_path);
        }
    }

    
    if (binary_path[0] == '\0') {
        char test_path[512];
        snprintf(test_path, sizeof(test_path), "build/%s", binary_name);
        if (access(test_path, X_OK) == 0) {
            snprintf(binary_path, sizeof(binary_path), "%s", test_path);
        }
    }
    if (binary_path[0] == '\0') {
        char test_path[512];
        snprintf(test_path, sizeof(test_path), "adapters/%s/%s", target, binary_name);
        if (access(test_path, X_OK) == 0) {
            snprintf(binary_path, sizeof(binary_path), "%s", test_path);
        }
    }

    
    if (binary_path[0] == '\0') {
        if (access(binary_name, X_OK) == 0) {
            snprintf(binary_path, sizeof(binary_path), "%s", binary_name);
        } else {
            const char* path_env = getenv("PATH");
            if (path_env) {
                char path_copy[2048];
                strncpy(path_copy, path_env, sizeof(path_copy) - 1);
                path_copy[sizeof(path_copy) - 1] = '\0';
                char* token = strtok(path_copy, ":");
                while (token) {
                    char test_path[512];
                    snprintf(test_path, sizeof(test_path), "%s/%s", token, binary_name);
                    if (access(test_path, X_OK) == 0) {
                        snprintf(binary_path, sizeof(binary_path), "%s", test_path);
                        break;
                    }
                    token = strtok(NULL, ":");
                }
            }
        }
    }

    if (binary_path[0] == '\0') {
        vane_debug("[vane] Warning: Adapter executable '%s' not found. Running in standalone mode.\n", binary_name);
        return;
    }

    vane_debug("[vane] Starting adapter '%s' (%s)...\n", target, binary_path);

    pid_t pid = fork();
    if (pid < 0) {
        perror("[vane] fork adapter");
        return;
    }

    if (pid == 0) {
        
        if (comp->ipc.socket_path[0]) {
            setenv(VANE_SOCKET_PATH_ENV, comp->ipc.socket_path, 1);
        }
        if (vane_debug_mode) {
            setenv("VANE_DEBUG", "1", 1);
        }
        execl(binary_path, binary_path, NULL);
        perror("[vane] execl adapter");
        _exit(1);
    }

    comp->adapter_pid = pid;
    vane_debug("[vane] Adapter '%s' started with PID %d\n", target, pid);
}

/*
 * Initialize the compositor: open X display, acquire XCB connection,
 * initialize Composite/Damage/XFixes extensions, set up overlay window,
 * initialize renderer, intern atoms, load config, start IPC server,
 * scan existing windows, and launch WM adapter.
 */
bool vane_compositor_init(vane_compositor_t* comp, const char* adapter_arg, const char* custom_config) {
    memset(comp, 0, sizeof(*comp));
    comp->running = true;
    comp->needs_redraw = true;
    comp->adapter_pid = -1;
    if (adapter_arg) {
        snprintf(comp->adapter_choice, sizeof(comp->adapter_choice), "%s", adapter_arg);
    } else {
        snprintf(comp->adapter_choice, sizeof(comp->adapter_choice), "auto");
    }

    XSetErrorHandler(vane_x_error_handler);

    XInitThreads();
    comp->dpy = XOpenDisplay(NULL);
    if (!comp->dpy) {
        fprintf(stderr, "[vane] Failed to open X display\n");
        return false;
    }

    comp->xlib_screen = DefaultScreen(comp->dpy);
    comp->xcb = XGetXCBConnection(comp->dpy);
    if (!comp->xcb || xcb_connection_has_error(comp->xcb)) {
        fprintf(stderr, "[vane] Failed to acquire XCB connection\n");
        return false;
    }
    XSetEventQueueOwner(comp->dpy, XCBOwnsEventQueue);

    comp->screen = screen_for_display(comp->xcb, comp->xlib_screen);
    if (!comp->screen) {
        fprintf(stderr, "[vane] Failed to find X screen\n");
        return false;
    }
    comp->root = comp->screen->root;
    comp->screen_width = comp->screen->width_in_pixels;
    comp->screen_height = comp->screen->height_in_pixels;

    if (!init_extensions(comp))
        return false;
    if (!setup_overlay(comp))
        return false;
    if (!vane_renderer_init(comp))
        return false;

    
    xcb_intern_atom_cookie_t root_cookie = xcb_intern_atom(comp->xcb, 0, strlen("_XROOTPMAP_ID"), "_XROOTPMAP_ID");
    xcb_intern_atom_cookie_t eset_cookie =
        xcb_intern_atom(comp->xcb, 0, strlen("ESETROOT_PMAP_ID"), "ESETROOT_PMAP_ID");
    xcb_intern_atom_cookie_t type_cookie =
        xcb_intern_atom(comp->xcb, 0, strlen("_NET_WM_WINDOW_TYPE"), "_NET_WM_WINDOW_TYPE");
    xcb_intern_atom_cookie_t dock_cookie =
        xcb_intern_atom(comp->xcb, 0, strlen("_NET_WM_WINDOW_TYPE_DOCK"), "_NET_WM_WINDOW_TYPE_DOCK");
    xcb_intern_atom_cookie_t desk_cookie =
        xcb_intern_atom(comp->xcb, 0, strlen("_NET_WM_WINDOW_TYPE_DESKTOP"), "_NET_WM_WINDOW_TYPE_DESKTOP");
    xcb_intern_atom_cookie_t notif_cookie =
        xcb_intern_atom(comp->xcb, 0, strlen("_NET_WM_WINDOW_TYPE_NOTIFICATION"), "_NET_WM_WINDOW_TYPE_NOTIFICATION");
    xcb_intern_atom_cookie_t stack_cookie =
        xcb_intern_atom(comp->xcb, 0, strlen("_NET_CLIENT_LIST_STACKING"), "_NET_CLIENT_LIST_STACKING");
    xcb_intern_atom_cookie_t active_cookie =
        xcb_intern_atom(comp->xcb, 0, strlen("_NET_ACTIVE_WINDOW"), "_NET_ACTIVE_WINDOW");
    xcb_intern_atom_cookie_t glass_cookie =
        xcb_intern_atom(comp->xcb, 0, sizeof(XDE_PANEL_GLASS_ATOM) - 1, XDE_PANEL_GLASS_ATOM);
    xcb_intern_atom_cookie_t transparency_cookie =
        xcb_intern_atom(comp->xcb, 0, sizeof(XDE_REDUCE_TRANSPARENCY_ATOM) - 1, XDE_REDUCE_TRANSPARENCY_ATOM);
    xcb_intern_atom_cookie_t state_cookie = xcb_intern_atom(comp->xcb, 0, strlen("_NET_WM_STATE"), "_NET_WM_STATE");
    xcb_intern_atom_cookie_t above_cookie =
        xcb_intern_atom(comp->xcb, 0, strlen("_NET_WM_STATE_ABOVE"), "_NET_WM_STATE_ABOVE");
    xcb_intern_atom_cookie_t modal_cookie =
        xcb_intern_atom(comp->xcb, 0, strlen("_NET_WM_STATE_MODAL"), "_NET_WM_STATE_MODAL");
    xcb_intern_atom_cookie_t hidden_cookie =
        xcb_intern_atom(comp->xcb, 0, strlen("_NET_WM_STATE_HIDDEN"), "_NET_WM_STATE_HIDDEN");
    xcb_intern_atom_cookie_t dialog_cookie =
        xcb_intern_atom(comp->xcb, 0, strlen("_NET_WM_WINDOW_TYPE_DIALOG"), "_NET_WM_WINDOW_TYPE_DIALOG");
    xcb_intern_atom_cookie_t util_cookie =
        xcb_intern_atom(comp->xcb, 0, strlen("_NET_WM_WINDOW_TYPE_UTILITY"), "_NET_WM_WINDOW_TYPE_UTILITY");
    xcb_intern_atom_cookie_t splash_cookie =
        xcb_intern_atom(comp->xcb, 0, strlen("_NET_WM_WINDOW_TYPE_SPLASH"), "_NET_WM_WINDOW_TYPE_SPLASH");
    xcb_intern_atom_cookie_t i3_float_cookie =
        xcb_intern_atom(comp->xcb, 0, strlen("I3_FLOATING_WINDOW"), "I3_FLOATING_WINDOW");
    xcb_intern_atom_cookie_t net_name_cookie = xcb_intern_atom(comp->xcb, 0, strlen("_NET_WM_NAME"), "_NET_WM_NAME");
    xcb_intern_atom_cookie_t utf8_cookie = xcb_intern_atom(comp->xcb, 0, strlen("UTF8_STRING"), "UTF8_STRING");

    xcb_intern_atom_reply_t* root_reply = xcb_intern_atom_reply(comp->xcb, root_cookie, NULL);
    xcb_intern_atom_reply_t* eset_reply = xcb_intern_atom_reply(comp->xcb, eset_cookie, NULL);
    xcb_intern_atom_reply_t* type_reply = xcb_intern_atom_reply(comp->xcb, type_cookie, NULL);
    xcb_intern_atom_reply_t* dock_reply = xcb_intern_atom_reply(comp->xcb, dock_cookie, NULL);
    xcb_intern_atom_reply_t* desk_reply = xcb_intern_atom_reply(comp->xcb, desk_cookie, NULL);
    xcb_intern_atom_reply_t* notif_reply = xcb_intern_atom_reply(comp->xcb, notif_cookie, NULL);
    xcb_intern_atom_reply_t* stack_reply = xcb_intern_atom_reply(comp->xcb, stack_cookie, NULL);
    xcb_intern_atom_reply_t* active_reply = xcb_intern_atom_reply(comp->xcb, active_cookie, NULL);
    xcb_intern_atom_reply_t* state_reply = xcb_intern_atom_reply(comp->xcb, state_cookie, NULL);
    xcb_intern_atom_reply_t* above_reply = xcb_intern_atom_reply(comp->xcb, above_cookie, NULL);
    xcb_intern_atom_reply_t* modal_reply = xcb_intern_atom_reply(comp->xcb, modal_cookie, NULL);
    xcb_intern_atom_reply_t* hidden_reply = xcb_intern_atom_reply(comp->xcb, hidden_cookie, NULL);
    xcb_intern_atom_reply_t* dialog_reply = xcb_intern_atom_reply(comp->xcb, dialog_cookie, NULL);
    xcb_intern_atom_reply_t* util_reply = xcb_intern_atom_reply(comp->xcb, util_cookie, NULL);
    xcb_intern_atom_reply_t* splash_reply = xcb_intern_atom_reply(comp->xcb, splash_cookie, NULL);
    xcb_intern_atom_reply_t* i3_float_reply = xcb_intern_atom_reply(comp->xcb, i3_float_cookie, NULL);
    xcb_intern_atom_reply_t* net_name_reply = xcb_intern_atom_reply(comp->xcb, net_name_cookie, NULL);
    xcb_intern_atom_reply_t* utf8_reply = xcb_intern_atom_reply(comp->xcb, utf8_cookie, NULL);

    if (root_reply) {
        comp->atom_root_pixmap = root_reply->atom;
        free(root_reply);
    }
    if (eset_reply) {
        comp->atom_esetroot_pixmap = eset_reply->atom;
        free(eset_reply);
    }
    if (type_reply) {
        comp->atom_net_wm_window_type = type_reply->atom;
        free(type_reply);
    }
    if (dock_reply) {
        comp->atom_net_wm_window_type_dock = dock_reply->atom;
        free(dock_reply);
    }
    if (desk_reply) {
        comp->atom_net_wm_window_type_desktop = desk_reply->atom;
        free(desk_reply);
    }
    if (notif_reply) {
        comp->atom_net_wm_window_type_notification = notif_reply->atom;
        free(notif_reply);
    }
    if (stack_reply) {
        comp->atom_net_client_list_stacking = stack_reply->atom;
        free(stack_reply);
    }
    if (active_reply) {
        comp->atom_net_active_window = active_reply->atom;
        free(active_reply);
    }
    xcb_intern_atom_reply_t* glass_reply = xcb_intern_atom_reply(comp->xcb, glass_cookie, NULL);
    if (glass_reply) {
        comp->atom_panel_glass = glass_reply->atom;
        free(glass_reply);
    }
    xcb_intern_atom_reply_t* transparency_reply = xcb_intern_atom_reply(comp->xcb, transparency_cookie, NULL);
    if (transparency_reply) {
        comp->atom_reduce_transparency = transparency_reply->atom;
        free(transparency_reply);
    }
    update_transparency(comp);
    if (state_reply) {
        comp->atom_net_wm_state = state_reply->atom;
        free(state_reply);
    }
    if (above_reply) {
        comp->atom_net_wm_state_above = above_reply->atom;
        free(above_reply);
    }
    if (modal_reply) {
        comp->atom_net_wm_state_modal = modal_reply->atom;
        free(modal_reply);
    }
    if (hidden_reply) {
        comp->atom_net_wm_state_hidden = hidden_reply->atom;
        free(hidden_reply);
    }
    if (dialog_reply) {
        comp->atom_net_wm_window_type_dialog = dialog_reply->atom;
        free(dialog_reply);
    }
    if (util_reply) {
        comp->atom_net_wm_window_type_utility = util_reply->atom;
        free(util_reply);
    }
    if (splash_reply) {
        comp->atom_net_wm_window_type_splash = splash_reply->atom;
        free(splash_reply);
    }
    if (i3_float_reply) {
        comp->atom_i3_floating = i3_float_reply->atom;
        free(i3_float_reply);
    }
    if (net_name_reply) {
        comp->atom_net_wm_name = net_name_reply->atom;
        free(net_name_reply);
    }
    if (utf8_reply) {
        comp->atom_utf8_string = utf8_reply->atom;
        free(utf8_reply);
    }

    
    vane_profile_init(&comp->profile);

    
    vane_config_init(&comp->config, custom_config);
    vane_config_apply(&comp->config, comp);

    
    bool ipc_ready = vane_ipc_server_init(&comp->ipc, NULL);

    vane_compositor_update_root_pixmap(comp);
    scan_existing_windows(comp);

    
    if (ipc_ready && strcasecmp(comp->adapter_choice, "none") != 0 && strcasecmp(comp->adapter_choice, "off") != 0 &&
        strcasecmp(comp->adapter_choice, "disable") != 0) {
        detect_wm(comp);
        find_and_launch_adapter(comp, comp->adapter_choice);
    } else {
        vane_debug("[vane] Adapter disabled by user (--adapter %s).\n", comp->adapter_choice);
    }

    xcb_flush(comp->xcb);
    return true;
}

/*
 * Shut down the compositor: stop adapter, destroy IPC, release textures,
 * unredirect windows, release overlay, close X display.
 */
void vane_compositor_destroy(vane_compositor_t* comp) {
    if (!comp)
        return;

    
    if (comp->adapter_pid > 0) {
        vane_debug("[vane] Stopping adapter process (PID %d)...\n", comp->adapter_pid);
        kill(comp->adapter_pid, SIGTERM);
        usleep(30000); 
        waitpid(comp->adapter_pid, NULL, WNOHANG);
        comp->adapter_pid = -1;
    }

    vane_ipc_server_destroy(&comp->ipc);
    vane_config_destroy(&comp->config);

    for (int i = comp->window_count - 1; i >= 0; --i) {
        vane_win_release_pixmap(comp, &comp->windows[i]);
    }
    comp->window_count = 0;

    vane_renderer_release_root_texture(comp);
    vane_renderer_destroy(comp);

    if (comp->xcb && comp->root) {
        
        xcb_composite_unredirect_subwindows(comp->xcb, comp->root, XCB_COMPOSITE_REDIRECT_MANUAL);
        if (comp->overlay) {
            
            xcb_composite_release_overlay_window(comp->xcb, comp->root);
        }
        xcb_flush(comp->xcb);
    }

    if (comp->dpy) {
        XCloseDisplay(comp->dpy);
    }
    memset(comp, 0, sizeof(*comp));
}

void vane_compositor_handle_workspace_switch(vane_compositor_t* comp, const char* from, const char* to, int delta) {
    if (!comp)
        return;

    vane_anim_queue_t out_queue;
    vane_anim_queue_t in_queue;
    vane_anim_queue_clear(&out_queue);
    vane_anim_queue_clear(&in_queue);

    bool handled = vane_config_call_ws_switch_hook(&comp->config, comp, from, to, delta, &out_queue, &in_queue);

    if (!handled) {
        if (!comp->config.animations.workspace_switch.enabled) {
            return;
        }

        uint32_t duration = comp->config.animations.workspace_switch.duration_ms > 0 ?
                                comp->config.animations.workspace_switch.duration_ms :
                                250;
        const char* easing_str = comp->config.animations.workspace_switch.easing;

        float slide_target = 0.0f;
        if (delta > 0)
            slide_target = -(float)comp->screen_width;
        else if (delta < 0)
            slide_target = (float)comp->screen_width;

        
        vane_anim_step_t step_out = {0};
        step_out.duration_ms = duration;
        snprintf(step_out.easing, sizeof(step_out.easing), "%s", easing_str);
        step_out.has_offset = true;
        step_out.start_offset_x = 0.0f;
        step_out.target_offset_x = slide_target;
        step_out.has_explicit_start_offset = true;
        step_out.has_opacity = true;
        step_out.start_opacity = 1.0f;
        step_out.target_opacity = (slide_target != 0.0f) ? 0.65f : 0.0f;
        step_out.has_explicit_start_opacity = true;
        vane_anim_queue_add_step(&out_queue, &step_out);

        
        vane_anim_step_t step_in = {0};
        step_in.duration_ms = duration;
        snprintf(step_in.easing, sizeof(step_in.easing), "%s", easing_str);
        step_in.has_offset = true;
        step_in.start_offset_x = -slide_target;
        step_in.target_offset_x = 0.0f;
        step_in.has_explicit_start_offset = true;
        step_in.has_opacity = true;
        step_in.start_opacity = 0.0f;
        step_in.target_opacity = 1.0f;
        step_in.has_explicit_start_opacity = true;
        vane_anim_queue_add_step(&in_queue, &step_in);
    }

    uint64_t now_us = monotonic_us();
    uint64_t now_ms = monotonic_ms();

    
    for (int i = 0; i < comp->window_count; ++i) {
        vane_win_t* w = &comp->windows[i];
        if (!w->mapped || w->destroying || w->is_dock || w->is_desktop)
            continue;
        w->mapped = false;
        w->ws_out_anim = true;
        vane_anim_queue_start(w, &out_queue, now_us);
    }

    
    comp->last_ws_in_queue = in_queue;
    comp->last_ws_switch_ms = now_ms;
    uint32_t total_in_dur = 0;
    for (int i = 0; i < in_queue.step_count; ++i) {
        total_in_dur += in_queue.steps[i].duration_ms;
    }
    comp->last_ws_duration_ms = total_in_dur > 0 ? total_in_dur : 250;

    comp->needs_redraw = true;
}

/*
 * Main compositor event loop: polls X11, IPC, and inotify fds, dispatches
 * events, runs animations, and renders frames at the target frame rate.
 */
void vane_compositor_run(vane_compositor_t* comp) {
    int xfd = xcb_get_file_descriptor(comp->xcb);
    uint64_t last_frame_us = 0;
    int fast_vsync_frames = 0;

    while (comp->running) {
        xcb_generic_event_t* qev;
        while ((qev = xcb_poll_for_queued_event(comp->xcb)) != NULL) {
            handle_event(comp, qev);
            free(qev);
        }
        int fps = comp->config.target_fps > 0 ? comp->config.target_fps : 120;
        uint64_t frame_interval_us = 1000000ULL / (uint64_t)fps;
        uint64_t now_us = monotonic_us();
        bool use_hw_vsync = comp->config.vsync && comp->vsync_active;

        int timeout = -1;
        if (comp->needs_redraw) {
            if (use_hw_vsync) {
                timeout = 0;
            } else {
                uint64_t elapsed_us = (last_frame_us > 0) ? (now_us - last_frame_us) : frame_interval_us;
                if (elapsed_us < frame_interval_us) {
                    uint64_t rem_us = frame_interval_us - elapsed_us;
                    timeout = (int)((rem_us + 999) / 1000);
                } else {
                    timeout = 0;
                }
            }
        }

        
        for (int i = 0; i < comp->window_count; ++i) {
            vane_win_t* w = &comp->windows[i];
            if (w->resize_pending) {
                uint64_t elapsed = (now_us > w->last_configure_us) ? (now_us - w->last_configure_us) : 0;
                if (elapsed >= VANE_RESIZE_DEBOUNCE_US) {
                    w->pixmap_stale = true;
                    w->resize_pending = false;
                    comp->needs_redraw = true;
                    timeout = 0;
                } else {
                    uint64_t rem = VANE_RESIZE_DEBOUNCE_US - elapsed;
                    int rem_ms = (int)((rem + 999) / 1000);
                    if (timeout < 0 || rem_ms < timeout) {
                        timeout = rem_ms;
                    }
                }
            }
        }

        struct pollfd pfds[4 + VANE_IPC_MAX_CLIENTS];
        int max_pfds = (int)(sizeof(pfds) / sizeof(pfds[0]));
        int nfds = 0;

        
        pfds[nfds].fd = xfd;
        pfds[nfds].events = POLLIN;
        pfds[nfds].revents = 0;
        nfds++;

        
        if (comp->config.inotify_fd >= 0 && nfds < max_pfds) {
            pfds[nfds].fd = comp->config.inotify_fd;
            pfds[nfds].events = POLLIN;
            pfds[nfds].revents = 0;
            nfds++;
        }

        
        if (comp->ipc.server_fd >= 0 && nfds < max_pfds) {
            pfds[nfds].fd = comp->ipc.server_fd;
            pfds[nfds].events = POLLIN;
            pfds[nfds].revents = 0;
            nfds++;
        }

        
        for (int i = 0; i < VANE_IPC_MAX_CLIENTS && nfds < max_pfds; ++i) {
            if (comp->ipc.client_fds[i] >= 0) {
                pfds[nfds].fd = comp->ipc.client_fds[i];
                pfds[nfds].events = POLLIN;
                pfds[nfds].revents = 0;
                nfds++;
            }
        }

        xcb_flush(comp->xcb);
        int ret = poll(pfds, nfds, timeout);
        if (ret < 0) {
            if (errno == EINTR)
                continue;
            perror("[vane] poll");
            break;
        }

        
        vane_profile_x11_begin(comp);
        vane_ipc_server_poll(&comp->ipc, comp);
        vane_config_check_reload(&comp->config, comp);

        xcb_generic_event_t* ev;
        while ((ev = xcb_poll_for_event(comp->xcb)) != NULL) {
            handle_event(comp, ev);
            free(ev);
        }
        vane_profile_x11_end(comp);

        
        if (xcb_connection_has_error(comp->xcb)) {
            fprintf(stderr, "[vane] Fatal X11 connection error\n");
            comp->running = false;
            break;
        }

        
        if (comp->needs_redraw) {
            now_us = monotonic_us();
            use_hw_vsync = comp->config.vsync && comp->vsync_active;
            bool should_draw = use_hw_vsync;

            if (!use_hw_vsync) {
                uint64_t elapsed_us = (last_frame_us > 0) ? (now_us - last_frame_us) : frame_interval_us;
                if (elapsed_us < frame_interval_us && (frame_interval_us - elapsed_us) <= 1500) {
                    struct timespec ts = {.tv_sec = 0, .tv_nsec = (long)((frame_interval_us - elapsed_us) * 1000ULL)};
                    nanosleep(&ts, NULL);
                    now_us = monotonic_us();
                    elapsed_us = now_us - last_frame_us;
                }
                if (elapsed_us >= frame_interval_us || last_frame_us == 0) {
                    should_draw = true;
                    if (last_frame_us == 0 || elapsed_us >= 2 * frame_interval_us) {
                        last_frame_us = now_us;
                    } else {
                        last_frame_us += frame_interval_us;
                    }
                }
            }

            if (should_draw) {
                comp->needs_redraw = false;
                uint64_t draw_start_us = monotonic_us();
                vane_profile_frame_begin(comp);

                if (comp->stacking_dirty) {
                    vane_profile_update_begin(comp);
                    sync_stacking_order(comp);
                    comp->stacking_dirty = false;
                    vane_profile_update_end(comp);
                }

                vane_renderer_draw_frame(comp);
                vane_profile_frame_end(comp);

                uint64_t draw_end_us = monotonic_us();
                if (use_hw_vsync) {
                    last_frame_us = draw_end_us;
                    uint64_t frame_dur = (draw_end_us > draw_start_us) ? (draw_end_us - draw_start_us) : 0;
                    if (frame_dur < 2000ULL) {
                        fast_vsync_frames++;
                        if (fast_vsync_frames >= 6) {
                            comp->vsync_active = false;
                            vane_debug("[vane] VSync did not block; falling back to target_fps pacing\n");
                        }
                    } else {
                        fast_vsync_frames = 0;
                    }
                }
            }
        }
    }
}

vane_win_t* vane_win_find(vane_compositor_t* comp, xcb_window_t id) {
    for (int i = 0; i < comp->window_count; ++i) {
        if (comp->windows[i].id == id)
            return &comp->windows[i];
    }
    return NULL;
}

int vane_compositor_get_bottom_panel_y(const vane_compositor_t* comp, const vane_win_t* ignore) {
    if (!comp)
        return 0;
    int best_y = comp->screen_height;
    for (int i = 0; i < comp->window_count; ++i) {
        const vane_win_t* w = &comp->windows[i];
        if (w == ignore || !w->mapped || w->destroying || !w->is_panel_anchor)
            continue;
        int wy = w->geom_animating ? (int)w->curr_y : (int)w->y;
        if (wy > comp->screen_height / 2 && wy < best_y) {
            best_y = wy;
        }
    }
    return best_y;
}

static void vane_build_taskbar_slide_step(const vane_compositor_t* comp, const vane_win_t* w, bool is_open,
                                          bool preserve_current, const vane_anim_cfg_t* cfg,
                                          vane_anim_step_t* out_step) {
    memset(out_step, 0, sizeof(*out_step));
    out_step->duration_ms = cfg->duration_ms > 0 ? cfg->duration_ms : (is_open ? 230 : 170);
    snprintf(out_step->easing, sizeof(out_step->easing), "%s",
             cfg->easing[0] ? cfg->easing : (is_open ? "ease_out_quint" : "ease_in_cubic"));

    int panel_y = vane_compositor_get_bottom_panel_y(comp, w);
    bool popup_above_panel =
        (!w->is_panel_anchor && panel_y < comp->screen_height && (w->y + (int)w->height) <= panel_y);

    float dist = 0.0f;
    if (popup_above_panel) {
        dist = (float)(panel_y - w->y);
    } else if (comp->screen_height > 0 && w->y < comp->screen_height) {
        dist = (float)(comp->screen_height - w->y);
    } else {
        dist = (float)(w->height > 0 ? w->height : 48);
    }
    if (dist < 24.0f)
        dist = 24.0f;
    if (comp->screen_height > 0 && dist > (float)comp->screen_height) {
        dist = (float)comp->screen_height;
    }

    float target_op = w->target_opacity > 0.01f ? w->target_opacity : 1.0f;

    out_step->has_offset = true;
    out_step->has_explicit_start_offset = true;
    out_step->has_opacity = true;
    out_step->has_explicit_start_opacity = true;

    if (is_open) {
        out_step->start_offset_y = preserve_current ? w->anim_offset_y : dist;
        out_step->target_offset_y = 0.0f;
        out_step->start_opacity = preserve_current ? w->opacity : 0.0f;
        out_step->target_opacity = target_op;
    } else {
        out_step->start_offset_y = w->anim_offset_y;
        out_step->target_offset_y = dist;
        out_step->start_opacity = w->opacity > 0.05f ? w->opacity : target_op;
        out_step->target_opacity = 0.0f;
    }

    if (popup_above_panel) {
        out_step->has_scale = true;
        out_step->has_explicit_start_scale = true;
        if (is_open) {
            out_step->start_scale_x = (preserve_current && w->anim_scale_x > 0.01f) ? w->anim_scale_x : 0.96f;
            out_step->start_scale_y = (preserve_current && w->anim_scale_y > 0.01f) ? w->anim_scale_y : 0.96f;
            out_step->target_scale_x = 1.0f;
            out_step->target_scale_y = 1.0f;
        } else {
            out_step->start_scale_x = w->anim_scale_x > 0.01f ? w->anim_scale_x : 1.0f;
            out_step->start_scale_y = w->anim_scale_y > 0.01f ? w->anim_scale_y : 1.0f;
            out_step->target_scale_x = 0.96f;
            out_step->target_scale_y = 0.96f;
        }
    }
}

static void vane_build_notification_anim_step(const vane_compositor_t* comp, const vane_win_t* w, bool is_open,
                                              bool preserve_current, const vane_anim_cfg_t* cfg,
                                              vane_anim_step_t* out_step) {
    (void)comp;
    memset(out_step, 0, sizeof(*out_step));
    out_step->duration_ms = cfg->duration_ms > 0 ? cfg->duration_ms : (is_open ? 270 : 200);
    snprintf(out_step->easing, sizeof(out_step->easing), "%s",
             cfg->easing[0] ? cfg->easing : (is_open ? "smooth_out" : "smooth_close"));

    float slide_dist = is_open ? 44.0f : 36.0f;
    float target_op = w->target_opacity > 0.01f ? w->target_opacity : 1.0f;

    out_step->has_offset = true;
    out_step->has_explicit_start_offset = true;
    out_step->has_opacity = true;
    out_step->has_explicit_start_opacity = true;
    out_step->has_scale = true;
    out_step->has_explicit_start_scale = true;

    if (is_open) {
        out_step->start_offset_x = preserve_current ? w->anim_offset_x : slide_dist;
        out_step->target_offset_x = 0.0f;
        out_step->start_opacity = preserve_current ? w->opacity : 0.0f;
        out_step->target_opacity = target_op;
        out_step->start_scale_x = (preserve_current && w->anim_scale_x > 0.01f) ? w->anim_scale_x : 0.96f;
        out_step->start_scale_y = (preserve_current && w->anim_scale_y > 0.01f) ? w->anim_scale_y : 0.96f;
        out_step->target_scale_x = 1.0f;
        out_step->target_scale_y = 1.0f;
    } else {
        out_step->start_offset_x = w->anim_offset_x;
        out_step->target_offset_x = slide_dist;
        out_step->start_opacity = w->opacity > 0.05f ? w->opacity : target_op;
        out_step->target_opacity = 0.0f;
        out_step->start_scale_x = w->anim_scale_x > 0.01f ? w->anim_scale_x : 1.0f;
        out_step->start_scale_y = w->anim_scale_y > 0.01f ? w->anim_scale_y : 1.0f;
        out_step->target_scale_x = 0.96f;
        out_step->target_scale_y = 0.96f;
    }
}

static bool vane_prop_has_atom(vane_compositor_t* comp, xcb_window_t win, xcb_atom_t prop, xcb_atom_t target) {
    if (!comp || !comp->xcb || !win || !prop || !target)
        return false;
    xcb_get_property_cookie_t c = xcb_get_property(comp->xcb, 0, win, prop, XCB_ATOM_ATOM, 0, 32);
    xcb_get_property_reply_t* r = xcb_get_property_reply(comp->xcb, c, NULL);
    if (!r)
        return false;

    bool found = false;
    if (r->type == XCB_ATOM_ATOM && r->format == 32) {
        int n = xcb_get_property_value_length(r) / 4;
        xcb_atom_t* atoms = (xcb_atom_t*)xcb_get_property_value(r);
        for (int i = 0; i < n; i++) {
            if (atoms[i] == target) {
                found = true;
                break;
            }
        }
    }
    free(r);
    return found;
}

static bool vane_window_has_hidden_state(vane_compositor_t* comp, xcb_window_t win) {
    if (!comp || !win || !comp->atom_net_wm_state || !comp->atom_net_wm_state_hidden) {
        return false;
    }
    if (vane_prop_has_atom(comp, win, comp->atom_net_wm_state, comp->atom_net_wm_state_hidden)) {
        return true;
    }

    
    xcb_query_tree_cookie_t tc = xcb_query_tree(comp->xcb, win);
    xcb_query_tree_reply_t* tr = xcb_query_tree_reply(comp->xcb, tc, NULL);
    if (!tr)
        return false;

    bool found = false;
    int len = xcb_query_tree_children_length(tr);
    xcb_window_t* children = xcb_query_tree_children(tr);
    for (int i = 0; i < len; i++) {
        if (vane_prop_has_atom(comp, children[i], comp->atom_net_wm_state, comp->atom_net_wm_state_hidden)) {
            found = true;
            break;
        }
    }
    free(tr);
    return found;
}

static void vane_record_minimized(vane_compositor_t* comp, xcb_window_t win) {
    if (!comp || !win)
        return;
    for (int i = 0; i < comp->minimized_count; i++) {
        if (comp->minimized_windows[i] == win)
            return;
    }
    int cap = (int)(sizeof(comp->minimized_windows) / sizeof(comp->minimized_windows[0]));
    if (comp->minimized_count < cap) {
        comp->minimized_windows[comp->minimized_count++] = win;
    }
}

static bool vane_consume_minimized(vane_compositor_t* comp, xcb_window_t win) {
    if (!comp || !win)
        return false;
    for (int i = 0; i < comp->minimized_count; i++) {
        if (comp->minimized_windows[i] == win) {
            comp->minimized_windows[i] = comp->minimized_windows[--comp->minimized_count];
            return true;
        }
    }
    return false;
}

static void vane_build_window_anim_step(vane_compositor_t* comp, vane_win_t* w, bool is_open, bool is_minimize,
                                        bool preserve_current, const vane_anim_cfg_t* cfg, vane_anim_step_t* out_step) {
    memset(out_step, 0, sizeof(*out_step));
    uint32_t default_dur = is_minimize ? (is_open ? 260 : 240) : (is_open ? 240 : 190);
    out_step->duration_ms = cfg->duration_ms > 0 ? cfg->duration_ms : default_dur;
    snprintf(out_step->easing, sizeof(out_step->easing), "%s",
             cfg->easing[0] ? cfg->easing : (is_open ? "smooth_out" : "smooth_close"));

    float target_op = w->target_opacity > 0.01f ? w->target_opacity : 1.0f;
    float edge_scale = is_minimize ? 0.78f : 0.94f;

    out_step->has_opacity = true;
    out_step->has_explicit_start_opacity = true;
    out_step->has_scale = true;
    out_step->has_explicit_start_scale = true;

    if (is_open) {
        out_step->start_opacity = preserve_current ? w->opacity : 0.0f;
        out_step->target_opacity = target_op;
        out_step->start_scale_x = (preserve_current && w->anim_scale_x > 0.01f) ? w->anim_scale_x : edge_scale;
        out_step->start_scale_y = (preserve_current && w->anim_scale_y > 0.01f) ? w->anim_scale_y : edge_scale;
        out_step->target_scale_x = 1.0f;
        out_step->target_scale_y = 1.0f;
    } else {
        out_step->start_opacity = w->opacity > 0.05f ? w->opacity : target_op;
        out_step->target_opacity = 0.0f;
        out_step->start_scale_x = w->anim_scale_x > 0.01f ? w->anim_scale_x : 1.0f;
        out_step->start_scale_y = w->anim_scale_y > 0.01f ? w->anim_scale_y : 1.0f;
        out_step->target_scale_x = edge_scale;
        out_step->target_scale_y = edge_scale;
    }

    if (is_minimize) {
        float dist = 120.0f;
        if (comp->screen_height > 0 && w->y < comp->screen_height) {
            dist = (float)(comp->screen_height - w->y) * 0.35f;
        }
        if (dist < 48.0f)
            dist = 48.0f;
        if (dist > 220.0f)
            dist = 220.0f;

        out_step->has_offset = true;
        out_step->has_explicit_start_offset = true;
        if (is_open) {
            out_step->start_offset_y = preserve_current ? w->anim_offset_y : dist;
            out_step->target_offset_y = 0.0f;
        } else {
            out_step->start_offset_y = w->anim_offset_y;
            out_step->target_offset_y = dist;
        }
    }
}

static void vane_win_start_open_anim(vane_compositor_t* comp, vane_win_t* w, bool preserve_current) {
    if (!comp || !w)
        return;

    uint64_t now_ms = monotonic_ms();
    uint64_t now_us = monotonic_us();
    bool in_ws_switch = (comp->last_ws_in_queue.step_count > 0) && (now_ms >= comp->last_ws_switch_ms) &&
                        ((now_ms - comp->last_ws_switch_ms) < (comp->last_ws_duration_ms + 150));

    w->ws_out_anim = false;
    float target_op = w->target_opacity > 0.01f ? w->target_opacity : 1.0f;
    bool was_minimized = vane_consume_minimized(comp, w->id);

    if (in_ws_switch && !w->is_dock && !w->is_desktop) {
        vane_anim_queue_start(w, &comp->last_ws_in_queue, now_us);
    } else {
        vane_anim_queue_t queue;
        if (w->is_desktop) {
            vane_anim_queue_clear(&w->anim_queue);
            w->opacity = target_op;
            w->anim_offset_x = 0.0f;
            w->anim_offset_y = 0.0f;
            w->anim_scale_x = 1.0f;
            w->anim_scale_y = 1.0f;
        } else if (vane_config_call_window_hook(&comp->config, comp, w, "on_window_open", &queue)) {
            vane_anim_queue_start(w, &queue, now_us);
        } else if (w->is_notification && comp->config.animations.notification_open.enabled) {
            vane_anim_queue_clear(&queue);
            vane_anim_step_t step;
            vane_build_notification_anim_step(comp, w, true, preserve_current,
                                              &comp->config.animations.notification_open, &step);
            vane_anim_queue_add_step(&queue, &step);
            vane_anim_queue_start(w, &queue, now_us);
        } else if (w->is_taskbar_ui && comp->config.animations.taskbar_open.enabled) {
            vane_anim_queue_clear(&queue);
            vane_anim_step_t step;
            vane_build_taskbar_slide_step(comp, w, true, preserve_current, &comp->config.animations.taskbar_open,
                                          &step);
            vane_anim_queue_add_step(&queue, &step);
            vane_anim_queue_start(w, &queue, now_us);
        } else if (!w->is_dock && was_minimized && comp->config.animations.window_unminimize.enabled) {
            vane_anim_queue_clear(&queue);
            vane_anim_step_t step;
            vane_build_window_anim_step(comp, w, true, true, preserve_current,
                                        &comp->config.animations.window_unminimize, &step);
            vane_anim_queue_add_step(&queue, &step);
            vane_anim_queue_start(w, &queue, now_us);
        } else if (!w->is_dock && comp->config.animations.window_open.enabled) {
            vane_anim_queue_clear(&queue);
            vane_anim_step_t step;
            vane_build_window_anim_step(comp, w, true, false, preserve_current, &comp->config.animations.window_open,
                                        &step);
            vane_anim_queue_add_step(&queue, &step);
            vane_anim_queue_start(w, &queue, now_us);
        } else {
            vane_anim_queue_clear(&w->anim_queue);
            w->opacity = target_op;
            w->anim_offset_x = 0.0f;
            w->anim_offset_y = 0.0f;
            w->anim_scale_x = 1.0f;
            w->anim_scale_y = 1.0f;
        }
    }

    comp->needs_redraw = true;
}

vane_win_t* vane_win_add(vane_compositor_t* comp, xcb_window_t id) {
    vane_win_t* existing = vane_win_find(comp, id);
    if (existing) {
        if (existing->destroying || !existing->mapped) {
            existing->destroying = false;
            existing->mapped = true;
            existing->pixmap_stale = true;
            existing->ws_out_anim = false;
            comp->needs_redraw = true;
        }
        return existing;
    }

    if (comp->window_count >= VANE_MAX_WINDOWS) {
        fprintf(stderr, "[vane] Window limit reached, ignoring 0x%x\n", id);
        return NULL;
    }

    vane_win_t* w = &comp->windows[comp->window_count++];
    memset(w, 0, sizeof(*w));
    w->id = id;
    w->mapped = true;
    w->destroying = false;
    w->pixmap_stale = true;
    w->anim_scale_x = 1.0f;
    w->anim_scale_y = 1.0f;
    w->target_opacity = comp->config.default_opacity > 0.01f ? comp->config.default_opacity : 1.0f;
    w->opacity = w->target_opacity;
    w->blur_region_count = 0;
    w->blur_owner_fd = -1;

    comp->needs_redraw = true;
    vane_debug("[vane] Managing window 0x%x\n", id);
    return w;
}

void vane_win_remove(vane_compositor_t* comp, xcb_window_t id) {
    uint64_t now_us = monotonic_us();

    for (int i = 0; i < comp->window_count; ++i) {
        vane_win_t* w = &comp->windows[i];
        if (w->id != id)
            continue;

        
        if (w->destroying) {
            w->mapped = false;
            comp->needs_redraw = true;
            return;
        }

        bool is_minimize = !w->is_dock && !w->is_desktop && vane_window_has_hidden_state(comp, w->id);
        if (is_minimize) {
            vane_record_minimized(comp, w->id);
        }

        if ((w->texture || w->pixmap_valid) && !w->destroying && !w->is_desktop) {
            vane_anim_queue_t queue;
            bool started_anim = false;
            if (vane_config_call_window_hook(&comp->config, comp, w, "on_window_close", &queue)) {
                started_anim = true;
            } else if (w->is_notification && comp->config.animations.notification_close.enabled) {
                vane_anim_queue_clear(&queue);
                vane_anim_step_t step;
                vane_build_notification_anim_step(comp, w, false, true, &comp->config.animations.notification_close,
                                                  &step);
                vane_anim_queue_add_step(&queue, &step);
                started_anim = true;
            } else if (w->is_taskbar_ui && comp->config.animations.taskbar_close.enabled) {
                vane_anim_queue_clear(&queue);
                vane_anim_step_t step;
                vane_build_taskbar_slide_step(comp, w, false, true, &comp->config.animations.taskbar_close, &step);
                vane_anim_queue_add_step(&queue, &step);
                started_anim = true;
            } else if (is_minimize && comp->config.animations.window_minimize.enabled) {
                vane_anim_queue_clear(&queue);
                vane_anim_step_t step;
                vane_build_window_anim_step(comp, w, false, true, true, &comp->config.animations.window_minimize,
                                            &step);
                vane_anim_queue_add_step(&queue, &step);
                started_anim = true;
            } else if (!w->is_dock && !is_minimize && comp->config.animations.window_close.enabled) {
                vane_anim_queue_clear(&queue);
                vane_anim_step_t step;
                vane_build_window_anim_step(comp, w, false, false, true, &comp->config.animations.window_close, &step);
                vane_anim_queue_add_step(&queue, &step);
                started_anim = true;
            }

            if (started_anim) {
                w->destroying = true;
                w->mapped = false;
                w->ws_out_anim = false;
                vane_anim_queue_start(w, &queue, now_us);
                comp->needs_redraw = true;
                return;
            }
        }

        vane_debug("[vane] Unmanaging window 0x%x\n", id);
        if (w->damage_id) {
            xcb_damage_destroy(comp->xcb, w->damage_id);
            w->damage_id = XCB_NONE;
        }
        if (w->texture) {
            glDeleteTextures(1, &w->texture);
            w->texture = 0;
        }
        vane_win_release_pixmap(comp, w);
        w->blur_region_count = 0;
        w->blur_owner_fd = -1;
        if (i != comp->window_count - 1) {
            comp->windows[i] = comp->windows[comp->window_count - 1];
            comp->stacking_dirty = true;
        }
        comp->window_count--;
        comp->needs_redraw = true;
        return;
    }

    vane_debug("[vane-diag] vane_win_remove(0x%x): NOT FOUND in managed list (managed=%d)\n", id, comp->window_count);
}

void vane_win_update_type(vane_compositor_t* comp, vane_win_t* w) {
    if (!comp || !w)
        return;

    w->is_dock = false;
    w->is_desktop = false;
    w->is_taskbar_ui = false;
    w->is_notification = false;
    w->is_panel_anchor = false;
    w->is_floating = false;
    w->target_opacity = comp->config.default_opacity > 0.01f ? comp->config.default_opacity : 1.0f;
    w->force_blur = false;
    w->corner_radius = comp->config.corner_radius;
    w->border_width = comp->config.border_width;
    w->win_class[0] = '\0';
    w->win_instance[0] = '\0';
    w->win_title[0] = '\0';

    
    xcb_get_property_cookie_t pc_type = {0};
    xcb_get_property_cookie_t pc_state = {0};
    xcb_get_property_cookie_t pc_i3 = {0};
    xcb_get_property_cookie_t pc_trans = {0};
    xcb_get_property_cookie_t pc_class = {0};
    xcb_get_property_cookie_t pc_net_name = {0};
    xcb_get_property_cookie_t pc_name = {0};

    if (comp->atom_net_wm_window_type != XCB_NONE) {
        pc_type = xcb_get_property(comp->xcb, 0, w->id, comp->atom_net_wm_window_type, XCB_ATOM_ATOM, 0, 8);
    }
    if (comp->atom_net_wm_state != XCB_NONE) {
        pc_state = xcb_get_property(comp->xcb, 0, w->id, comp->atom_net_wm_state, XCB_ATOM_ATOM, 0, 16);
    }
    if (comp->atom_i3_floating != XCB_NONE) {
        pc_i3 = xcb_get_property(comp->xcb, 0, w->id, comp->atom_i3_floating, XCB_GET_PROPERTY_TYPE_ANY, 0, 1);
    }
    pc_trans = xcb_get_property(comp->xcb, 0, w->id, XCB_ATOM_WM_TRANSIENT_FOR, XCB_ATOM_WINDOW, 0, 1);
    pc_class = xcb_get_property(comp->xcb, 0, w->id, XCB_ATOM_WM_CLASS, XCB_ATOM_STRING, 0, 64);
    if (comp->atom_net_wm_name != XCB_NONE && comp->atom_utf8_string != XCB_NONE) {
        pc_net_name = xcb_get_property(comp->xcb, 0, w->id, comp->atom_net_wm_name, comp->atom_utf8_string, 0, 64);
    }
    pc_name = xcb_get_property(comp->xcb, 0, w->id, XCB_ATOM_WM_NAME, XCB_ATOM_STRING, 0, 64);

    
    if (pc_type.sequence != 0) {
        xcb_get_property_reply_t* pr = xcb_get_property_reply(comp->xcb, pc_type, NULL);
        if (pr) {
            if (pr->type == XCB_ATOM_ATOM) {
                xcb_atom_t* atoms = (xcb_atom_t*)xcb_get_property_value(pr);
                int num_atoms = xcb_get_property_value_length(pr) / (int)sizeof(xcb_atom_t);
                for (int i = 0; i < num_atoms; ++i) {
                    if (atoms[i] == comp->atom_net_wm_window_type_notification) {
                        w->is_dock = true;
                        w->is_notification = true;
                        break;
                    }
                    if (atoms[i] == comp->atom_net_wm_window_type_dock) {
                        w->is_dock = true;
                        break;
                    }
                    if (atoms[i] == comp->atom_net_wm_window_type_desktop) {
                        w->is_desktop = true;
                        w->corner_radius = 0;
                        w->border_width = 0;
                        break;
                    }
                    if (atoms[i] == comp->atom_net_wm_window_type_dialog ||
                        atoms[i] == comp->atom_net_wm_window_type_utility ||
                        atoms[i] == comp->atom_net_wm_window_type_splash) {
                        w->is_floating = true;
                    }
                }
            }
            free(pr);
        }
    }

    
    if (pc_state.sequence != 0) {
        xcb_get_property_reply_t* pr = xcb_get_property_reply(comp->xcb, pc_state, NULL);
        if (pr) {
            if (pr->type == XCB_ATOM_ATOM) {
                xcb_atom_t* atoms = (xcb_atom_t*)xcb_get_property_value(pr);
                int num_atoms = xcb_get_property_value_length(pr) / (int)sizeof(xcb_atom_t);
                for (int i = 0; i < num_atoms; ++i) {
                    if (atoms[i] == comp->atom_net_wm_state_above || atoms[i] == comp->atom_net_wm_state_modal) {
                        w->is_floating = true;
                        break;
                    }
                }
            }
            free(pr);
        }
    }

    
    if (pc_i3.sequence != 0) {
        xcb_get_property_reply_t* pr = xcb_get_property_reply(comp->xcb, pc_i3, NULL);
        if (pr) {
            if (pr->format == 32 && xcb_get_property_value_length(pr) >= 4) {
                uint32_t val = *(uint32_t*)xcb_get_property_value(pr);
                if (val != 0)
                    w->is_floating = true;
            }
            free(pr);
        }
    }

    
    {
        xcb_get_property_reply_t* pr = xcb_get_property_reply(comp->xcb, pc_trans, NULL);
        if (pr) {
            if (pr->type == XCB_ATOM_WINDOW && xcb_get_property_value_length(pr) >= (int)sizeof(xcb_window_t)) {
                w->is_floating = true;
            }
            free(pr);
        }
    }

    
    {
        xcb_get_property_reply_t* pr = xcb_get_property_reply(comp->xcb, pc_class, NULL);
        if (pr) {
            char* cls = (char*)xcb_get_property_value(pr);
            int len = xcb_get_property_value_length(pr);
            if (cls && len > 0) {
                int inst_len = (int)strnlen(cls, len);
                snprintf(w->win_instance, sizeof(w->win_instance), "%.*s", inst_len, cls);
                if (inst_len + 1 < len) {
                    int cls_len = (int)strnlen(cls + inst_len + 1, len - (inst_len + 1));
                    snprintf(w->win_class, sizeof(w->win_class), "%.*s", cls_len, cls + inst_len + 1);
                } else {
                    snprintf(w->win_class, sizeof(w->win_class), "%s", w->win_instance);
                }

                if (strcasestr(w->win_class, "polybar") || strcasestr(w->win_class, "i3bar") ||
                    strcasestr(w->win_class, "panel") || strcasestr(w->win_class, "dock") ||
                    strcasestr(w->win_instance, "polybar") || strcasestr(w->win_instance, "i3bar") ||
                    strcasestr(w->win_instance, "panel") || strcasestr(w->win_instance, "dock")) {
                    w->is_dock = true;
                }

                if (strcasecmp(w->win_class, "xde-desktop") == 0 ||
                    strcasecmp(w->win_instance, "xde-desktop") == 0) {
                    w->is_desktop = true;
                    w->corner_radius = 0;
                    w->border_width = 0;
                }

                if (w->is_dock || w->is_desktop) {
                    w->corner_radius = 0;
                }
            }
            free(pr);
        }
    }

    
    w->win_title[0] = '\0';
    if (pc_net_name.sequence != 0) {
        xcb_get_property_reply_t* net_pr = xcb_get_property_reply(comp->xcb, pc_net_name, NULL);
        if (net_pr) {
            char* title = (char*)xcb_get_property_value(net_pr);
            int len = xcb_get_property_value_length(net_pr);
            if (title && len > 0) {
                snprintf(w->win_title, sizeof(w->win_title), "%.*s", len, title);
            }
            free(net_pr);
        }
    }
    {
        xcb_get_property_reply_t* name_pr = xcb_get_property_reply(comp->xcb, pc_name, NULL);
        if (name_pr) {
            if (w->win_title[0] == '\0') {
                char* title = (char*)xcb_get_property_value(name_pr);
                int len = xcb_get_property_value_length(name_pr);
                if (title && len > 0) {
                    snprintf(w->win_title, sizeof(w->win_title), "%.*s", len, title);
                }
            }
            free(name_pr);
        }
    }

    
    int rule_taskbar_slide = -1;
    for (int r = 0; r < comp->config.rule_count; ++r) {
        const vane_rule_t* rule = &comp->config.rules[r];
        if (!rule->match_class[0] && !rule->match_title[0]) {
            continue;
        }
        bool class_ok = !rule->match_class[0] || strcasestr(w->win_class, rule->match_class) ||
                        strcasestr(w->win_instance, rule->match_class);
        bool title_ok = !rule->match_title[0] || strcasestr(w->win_title, rule->match_title);
        if (class_ok && title_ok) {
            if (rule->is_dock != -1)
                w->is_dock = (rule->is_dock == 1);
            if (rule->taskbar_slide != -1)
                rule_taskbar_slide = rule->taskbar_slide;
            if (rule->opacity > 0.0f)
                w->target_opacity = rule->opacity;
            if (rule->blur != -1)
                w->force_blur = (rule->blur == 1);
            if (rule->corner_radius != -1)
                w->corner_radius = rule->corner_radius;
            if (rule->border_width != -1)
                w->border_width = rule->border_width;
        }
    }

    bool is_screenshot_overlay = (strcasecmp(w->win_class, "xde-screenshot") == 0 ||
                                  strcasecmp(w->win_instance, "xde-screenshot") == 0);
    if (is_screenshot_overlay) {
        w->is_dock = true;
        w->is_panel_anchor = false;
        w->is_taskbar_ui = false;
        w->panel_glass_surface = false;
        w->force_blur = false;
        w->corner_radius = 0;
        w->border_width = 0;
    } else if (strcasecmp(w->win_title, "Clipboard") == 0) {
        w->is_dock = true;
        w->is_panel_anchor = false;
        w->is_taskbar_ui = true;
        w->panel_glass_surface = false;
        w->force_blur = true;
        w->corner_radius = 18;
        w->border_width = 0;
    } else {
        w->panel_glass_surface = w->is_dock && read_flag(comp, w->id, comp->atom_panel_glass);
        w->is_panel_anchor = w->is_dock && (strcasecmp(w->win_title, "Panelbar") == 0 ||
                                            (comp->screen_width > 0 && (int)w->width >= comp->screen_width / 2 &&
                                             w->y + (int)w->height >= comp->screen_height - 8));

        if (rule_taskbar_slide != -1) {
            w->is_taskbar_ui = (rule_taskbar_slide == 1);
        } else {
            w->is_taskbar_ui = w->is_panel_anchor;
        }
    }

    if (w->is_dock) {
        vane_debug("[vane] Window 0x%x detected as DOCK/PANEL (class=%s, title=%s, taskbar_ui=%d)\n", w->id,
                   w->win_class, w->win_title, w->is_taskbar_ui ? 1 : 0);
    }
}

bool vane_win_update_geometry(vane_compositor_t* comp, vane_win_t* w) {
    
    xcb_get_geometry_cookie_t geo_cookie = xcb_get_geometry(comp->xcb, w->id);
    xcb_translate_coordinates_cookie_t trans_cookie = xcb_translate_coordinates(comp->xcb, w->id, comp->root, 0, 0);
    xcb_get_window_attributes_cookie_t attr_cookie = xcb_get_window_attributes(comp->xcb, w->id);

    xcb_get_geometry_reply_t* geo = xcb_get_geometry_reply(comp->xcb, geo_cookie, NULL);
    if (!geo)
        return false;

    xcb_translate_coordinates_reply_t* trans = xcb_translate_coordinates_reply(comp->xcb, trans_cookie, NULL);
    xcb_get_window_attributes_reply_t* attr = xcb_get_window_attributes_reply(comp->xcb, attr_cookie, NULL);

    w->x = trans ? trans->dst_x : geo->x;
    w->y = trans ? trans->dst_y : geo->y;
    w->width = geo->width;
    w->height = geo->height;
    w->border_width = geo->border_width;
    w->depth = geo->depth;

    w->target_x = w->x;
    w->target_y = w->y;
    w->target_w = w->width;
    w->target_h = w->height;
    if (w->curr_w <= 0.1f || w->curr_h <= 0.1f) {
        w->curr_x = (float)w->x;
        w->curr_y = (float)w->y;
        w->curr_w = (float)w->width;
        w->curr_h = (float)w->height;
        w->geom_animating = false;
    }

    if (trans)
        free(trans);
    free(geo);

    if (attr) {
        w->visual = attr->visual;
        w->mapped = attr->map_state == XCB_MAP_STATE_VIEWABLE;
        free(attr);
    }

    vane_win_update_type(comp, w);
    return w->width > 0 && w->height > 0;
}

void vane_win_acquire_pixmap(vane_compositor_t* comp, vane_win_t* w) {
    if (!w || w->pixmap_valid || w->width == 0 || w->height == 0)
        return;

    w->pixmap = xcb_generate_id(comp->xcb);
    
    xcb_void_cookie_t pix_cookie = xcb_composite_name_window_pixmap_checked(comp->xcb, w->id, w->pixmap);
    xcb_generic_error_t* err = xcb_request_check(comp->xcb, pix_cookie);
    if (err) {
        vane_debug("[vane] NameWindowPixmap failed for 0x%x (code=%u)\n", w->id, err->error_code);
        free(err);
        w->pixmap = XCB_NONE;
        w->pixmap_valid = false;
        w->pixmap_stale = false;
        return;
    }

    w->pixmap_valid = true;
    w->damaged = true;
    w->pixmap_stale = false;

    if (!w->damage_id) {
        w->damage_id = xcb_generate_id(comp->xcb);
        
        xcb_damage_create(comp->xcb, w->damage_id, w->id, XCB_DAMAGE_REPORT_LEVEL_NON_EMPTY);
    }
}

void vane_win_release_pixmap(vane_compositor_t* comp, vane_win_t* w) {
    if (!w)
        return;

    vane_renderer_release_texture(comp, w);

    if (w->pixmap_valid && w->pixmap) {
        xcb_free_pixmap(comp->xcb, w->pixmap);
    }
    w->pixmap = XCB_NONE;
    w->pixmap_valid = false;
    w->damaged = false;
}
