#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/file.h>
#include <sys/un.h>
#include <unistd.h>

#include <cjson/cJSON.h>

#include "../core/compositor.h"
#include "ipc.h"
#include "socket_path.h"
#include "../../common/xde_line_buffer.h"

bool vane_ipc_server_init(vane_ipc_server_t* ipc, const char* custom_path) {
    memset(ipc, 0, sizeof(*ipc));
    ipc->server_fd = -1;
    ipc->lock_fd = -1;
    for (int i = 0; i < VANE_IPC_MAX_CLIENTS; ++i) {
        ipc->client_fds[i] = -1;
    }

    if (!vane_socket_path(ipc->socket_path, sizeof(ipc->socket_path), custom_path)) {
        fprintf(stderr, "[vane-ipc] No usable runtime socket path\n");
        ipc->socket_path[0] = '\0';
        return false;
    }
    const char* env_path = getenv(VANE_SOCKET_PATH_ENV);
    bool default_path = (!custom_path || !*custom_path) && (!env_path || !*env_path);
    struct sockaddr_un addr = {.sun_family = AF_UNIX};
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", ipc->socket_path);
    if (default_path) {
        char lock_path[sizeof(ipc->socket_path) + sizeof(".lock")];
        snprintf(lock_path, sizeof(lock_path), "%s.lock", ipc->socket_path);
        ipc->lock_fd = open(lock_path, O_CREAT | O_NOFOLLOW | O_RDONLY | O_NONBLOCK | O_CLOEXEC, 0600);
        struct stat lock;
        if (ipc->lock_fd < 0 || fstat(ipc->lock_fd, &lock) != 0) {
            goto fail;
        }
        if (!S_ISREG(lock.st_mode) || lock.st_uid != geteuid()) {
            errno = EACCES;
            goto fail;
        }
        if (flock(ipc->lock_fd, LOCK_EX | LOCK_NB) != 0) {
            goto fail;
        }
        struct stat stale;
        if (lstat(ipc->socket_path, &stale) == 0) {
            if (!S_ISSOCK(stale.st_mode) || stale.st_uid != geteuid()) {
                errno = EADDRINUSE;
                goto fail;
            }
            int probe = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
            if (probe < 0) {
                goto fail;
            }
            bool abandoned = connect(probe, (struct sockaddr*)&addr, sizeof(addr)) < 0 && errno == ECONNREFUSED;
            close(probe);
            if (!abandoned) {
                errno = EADDRINUSE;
                goto fail;
            }
            if (unlink(ipc->socket_path) != 0) {
                goto fail;
            }
        }
    }

    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        goto fail;
    }
    if (bind(fd, (struct sockaddr*)&addr, sizeof(addr)) != 0) {
        close(fd);
        goto fail;
    }
    ipc->server_fd = fd;
    if (listen(fd, VANE_IPC_MAX_CLIENTS) != 0) {
        goto fail;
    }

    vane_debug("[vane-ipc] Listening on %s\n", ipc->socket_path);
    return true;

fail:
    perror("[vane-ipc] Cannot open socket");
    vane_ipc_server_destroy(ipc);
    ipc->socket_path[0] = '\0';
    return false;
}

void vane_ipc_server_destroy(vane_ipc_server_t* ipc) {
    if (!ipc)
        return;

    for (int i = 0; i < VANE_IPC_MAX_CLIENTS; ++i) {
        if (ipc->client_fds[i] >= 0) {
            close(ipc->client_fds[i]);
            ipc->client_fds[i] = -1;
        }
    }

    if (ipc->server_fd >= 0) {
        close(ipc->server_fd);
        ipc->server_fd = -1;
        unlink(ipc->socket_path);
    }
    if (ipc->lock_fd >= 0) {
        close(ipc->lock_fd);
        ipc->lock_fd = -1;
    }
}

static const char* blur_method_to_str(vane_blur_method_t method) {
    switch (method) {
    case VANE_BLUR_METHOD_NONE:
        return "none";
    case VANE_BLUR_METHOD_GAUSSIAN:
        return "gaussian";
    case VANE_BLUR_METHOD_BOX:
        return "box";
    case VANE_BLUR_METHOD_PROGRESSIVE:
        return "progressive";
    case VANE_BLUR_METHOD_LIQUID_GLASS:
        return "liquid_glass";
    case VANE_BLUR_METHOD_DUAL_KAWASE:
    default:
        return "dual_kawase";
    }
}

static bool parse_blur_method(const char* name, vane_blur_method_t* out) {
    if (!name || !out)
        return false;
    if (strcmp(name, "none") == 0) {
        *out = VANE_BLUR_METHOD_NONE;
        return true;
    }
    if (strcmp(name, "dual_kawase") == 0 || strcmp(name, "kawase") == 0) {
        *out = VANE_BLUR_METHOD_DUAL_KAWASE;
        return true;
    }
    if (strcmp(name, "gaussian") == 0) {
        *out = VANE_BLUR_METHOD_GAUSSIAN;
        return true;
    }
    if (strcmp(name, "box") == 0) {
        *out = VANE_BLUR_METHOD_BOX;
        return true;
    }
    if (strcmp(name, "progressive") == 0) {
        *out = VANE_BLUR_METHOD_PROGRESSIVE;
        return true;
    }
    if (strcmp(name, "liquid_glass") == 0 || strcmp(name, "glass") == 0) {
        *out = VANE_BLUR_METHOD_LIQUID_GLASS;
        return true;
    }
    return false;
}

static int clamp_int(int v, int lo, int hi) {
    if (v < lo)
        return lo;
    if (v > hi)
        return hi;
    return v;
}

static float clamp_float(float v, float lo, float hi) {
    if (v < lo)
        return lo;
    if (v > hi)
        return hi;
    return v;
}

static void apply_blur_json_fields(const cJSON* obj, vane_blur_config_t* cfg) {
    const cJSON* method_item = cJSON_GetObjectItemCaseSensitive(obj, "method");
    if (cJSON_IsString(method_item) && method_item->valuestring) {
        vane_blur_method_t parsed = cfg->method;
        if (parse_blur_method(method_item->valuestring, &parsed)) {
            cfg->method = parsed;
        }
    }

    const cJSON* enabled_item = cJSON_GetObjectItemCaseSensitive(obj, "enabled");
    if (cJSON_IsBool(enabled_item) && !cJSON_IsTrue(enabled_item)) {
        cfg->method = VANE_BLUR_METHOD_NONE;
    }

    const cJSON* item = cJSON_GetObjectItemCaseSensitive(obj, "iterations");
    if (cJSON_IsNumber(item))
        cfg->iterations = clamp_int(item->valueint, 1, 6);

    item = cJSON_GetObjectItemCaseSensitive(obj, "offset");
    if (cJSON_IsNumber(item))
        cfg->offset = clamp_float((float)item->valuedouble, 0.1f, 10.0f);

    item = cJSON_GetObjectItemCaseSensitive(obj, "radius");
    if (cJSON_IsNumber(item))
        cfg->radius = clamp_int(item->valueint, 1, 40);

    item = cJSON_GetObjectItemCaseSensitive(obj, "deviation");
    if (cJSON_IsNumber(item))
        cfg->deviation = clamp_float((float)item->valuedouble, 0.1f, 30.0f);

    item = cJSON_GetObjectItemCaseSensitive(obj, "passes");
    if (cJSON_IsNumber(item))
        cfg->passes = clamp_int(item->valueint, 1, 5);

    item = cJSON_GetObjectItemCaseSensitive(obj, "downsample");
    if (cJSON_IsNumber(item))
        cfg->downsample = clamp_int(item->valueint, 1, 4);

    item = cJSON_GetObjectItemCaseSensitive(obj, "strength");
    if (cJSON_IsNumber(item))
        cfg->strength = clamp_int(item->valueint, 1, 20);

    item = cJSON_GetObjectItemCaseSensitive(obj, "prog_angle");
    if (cJSON_IsNumber(item))
        cfg->prog_angle = clamp_float((float)item->valuedouble, 0.0f, 360.0f);
    item = cJSON_GetObjectItemCaseSensitive(obj, "prog_start");
    if (cJSON_IsNumber(item))
        cfg->prog_start = clamp_float((float)item->valuedouble, 0.0f, 1.0f);
    item = cJSON_GetObjectItemCaseSensitive(obj, "prog_end");
    if (cJSON_IsNumber(item))
        cfg->prog_end = clamp_float((float)item->valuedouble, 0.0f, 1.0f);
    item = cJSON_GetObjectItemCaseSensitive(obj, "prog_sigma_min");
    if (cJSON_IsNumber(item))
        cfg->prog_sigma_min = clamp_float((float)item->valuedouble, 0.0f, 54.0f);
    item = cJSON_GetObjectItemCaseSensitive(obj, "prog_sigma_max");
    if (cJSON_IsNumber(item))
        cfg->prog_sigma_max = clamp_float((float)item->valuedouble, 0.0f, 54.0f);
    item = cJSON_GetObjectItemCaseSensitive(obj, "prog_curve");
    if (cJSON_IsNumber(item))
        cfg->prog_curve = clamp_float((float)item->valuedouble, 0.2f, 4.0f);

    item = cJSON_GetObjectItemCaseSensitive(obj, "glass_ior");
    if (cJSON_IsNumber(item))
        cfg->glass_ior = clamp_float((float)item->valuedouble, 1.01f, 2.50f);
    item = cJSON_GetObjectItemCaseSensitive(obj, "glass_thickness");
    if (cJSON_IsNumber(item))
        cfg->glass_thickness = clamp_float((float)item->valuedouble, 0.0f, 80.0f);
    item = cJSON_GetObjectItemCaseSensitive(obj, "glass_bevel");
    if (cJSON_IsNumber(item))
        cfg->glass_bevel = clamp_float((float)item->valuedouble, 1.0f, 120.0f);
    item = cJSON_GetObjectItemCaseSensitive(obj, "glass_profile");
    if (cJSON_IsString(item) && item->valuestring) {
        cfg->glass_profile = (strcmp(item->valuestring, "circle") == 0) ? VANE_GLASS_PROFILE_CIRCLE
                                                                        : VANE_GLASS_PROFILE_SQUIRCLE;
    } else if (cJSON_IsNumber(item)) {
        cfg->glass_profile = (item->valueint == 1) ? VANE_GLASS_PROFILE_CIRCLE : VANE_GLASS_PROFILE_SQUIRCLE;
    }
    item = cJSON_GetObjectItemCaseSensitive(obj, "glass_dispersion");
    if (cJSON_IsNumber(item))
        cfg->glass_dispersion = clamp_float((float)item->valuedouble, 0.0f, 0.25f);
    item = cJSON_GetObjectItemCaseSensitive(obj, "glass_frost");
    if (cJSON_IsNumber(item))
        cfg->glass_frost = clamp_float((float)item->valuedouble, 0.0f, 54.0f);
    item = cJSON_GetObjectItemCaseSensitive(obj, "glass_specular");
    if (cJSON_IsNumber(item))
        cfg->glass_specular = clamp_float((float)item->valuedouble, 0.0f, 2.0f);
    item = cJSON_GetObjectItemCaseSensitive(obj, "glass_saturation");
    if (cJSON_IsNumber(item))
        cfg->glass_saturation = clamp_float((float)item->valuedouble, 0.0f, 2.5f);
}

static void clear_client_blur_regions(vane_compositor_t* comp, int client_fd) {
    bool changed = false;
    for (int i = 0; i < comp->window_count; ++i) {
        if (comp->windows[i].blur_owner_fd == client_fd) {
            comp->windows[i].blur_region_count = 0;
            comp->windows[i].blur_owner_fd = -1;
            changed = true;
        }
    }
    if (changed) {
        comp->needs_redraw = true;
    }
}

static void send_blur_state(vane_compositor_t* comp, int client_fd) {
    const vane_blur_config_t* bc = &comp->blur.config;
    char resp[1024];
    int n = snprintf(resp, sizeof(resp),
                     "{\"event\":\"blur_state\",\"enabled\":%s,\"method\":\"%s\",\"iterations\":%d,\"offset\":%.2f,"
                     "\"radius\":%d,\"deviation\":%.2f,\"passes\":%d,\"downsample\":%d,\"strength\":%d,"
                     "\"prog_angle\":%.1f,\"prog_start\":%.2f,\"prog_end\":%.2f,\"prog_sigma_min\":%.1f,"
                     "\"prog_sigma_max\":%.1f,\"prog_curve\":%.2f,"
                     "\"glass_ior\":%.2f,\"glass_thickness\":%.1f,\"glass_bevel\":%.1f,\"glass_profile\":\"%s\","
                     "\"glass_dispersion\":%.3f,\"glass_frost\":%.1f,\"glass_specular\":%.2f,\"glass_saturation\":%.2f}\n",
                     bc->method != VANE_BLUR_METHOD_NONE ? "true" : "false", blur_method_to_str(bc->method),
                     bc->iterations, bc->offset, bc->radius, bc->deviation, bc->passes, bc->downsample, bc->strength,
                     bc->prog_angle, bc->prog_start, bc->prog_end, bc->prog_sigma_min, bc->prog_sigma_max,
                     bc->prog_curve, bc->glass_ior, bc->glass_thickness, bc->glass_bevel,
                     bc->glass_profile == VANE_GLASS_PROFILE_CIRCLE ? "circle" : "squircle", bc->glass_dispersion,
                     bc->glass_frost, bc->glass_specular, bc->glass_saturation);
    if (n > 0 && (size_t)n < sizeof(resp)) {
        (void)send(client_fd, resp, (size_t)n, MSG_DONTWAIT | MSG_NOSIGNAL);
    }
}

static void process_json_line(vane_compositor_t* comp, int client_fd, const char* line) {
    if (!line || !line[0])
        return;

    cJSON* root = cJSON_Parse(line);
    if (!root) {
        vane_debug("[vane-ipc] Invalid JSON received: %s\n", line);
        return;
    }

    cJSON* event_item = cJSON_GetObjectItemCaseSensitive(root, VANE_JSON_EVENT);
    if (cJSON_IsString(event_item) && (event_item->valuestring != NULL)) {
        const char* ev_type = event_item->valuestring;

        if (strcmp(ev_type, "workspace_switch") == 0) {
            cJSON* from_item = cJSON_GetObjectItemCaseSensitive(root, VANE_JSON_FROM);
            cJSON* to_item = cJSON_GetObjectItemCaseSensitive(root, VANE_JSON_TO);

            const char* from_str = (cJSON_IsString(from_item) && from_item->valuestring) ? from_item->valuestring : "1";
            const char* to_str = (cJSON_IsString(to_item) && to_item->valuestring) ? to_item->valuestring : "2";

            const cJSON* direction = cJSON_GetObjectItemCaseSensitive(root, VANE_JSON_DIRECTION);
            const char* name = cJSON_IsString(direction) ? direction->valuestring : "";
            int delta = 0;
            char* from_end;
            char* to_end;
            long from_val = strtol(from_str, &from_end, 10);
            long to_val = strtol(to_str, &to_end, 10);
            if (from_end != from_str && to_end != to_str && !*from_end && !*to_end &&
                from_val >= INT_MIN && from_val <= INT_MAX && to_val >= INT_MIN && to_val <= INT_MAX) {
                int64_t distance = (int64_t)from_val - to_val;
                delta = distance > INT_MAX ? INT_MAX : (distance < INT_MIN ? INT_MIN : (int)distance);
            }
            if (strcmp(name, "left") == 0 && delta <= 0) {
                delta = 1;
            } else if (strcmp(name, "right") == 0 && delta >= 0) {
                delta = -1;
            }

            vane_debug("[vane-ipc] Workspace switch: %s -> %s (delta=%d: %s)\n", from_str, to_str, delta,
                       delta > 0 ? "slide windows LEFT" : (delta < 0 ? "slide windows RIGHT" : "crossfade"));

            vane_compositor_handle_workspace_switch(comp, from_str, to_str, delta);
        } else if (strcmp(ev_type, "profile_toggle") == 0) {
            comp->profile.enabled = !comp->profile.enabled;
            vane_debug("[vane-ipc] Frame profiling %s\n", comp->profile.enabled ? "ENABLED" : "DISABLED");
        } else if (strcmp(ev_type, "profile_enable") == 0) {
            comp->profile.enabled = true;
            vane_debug("[vane-ipc] Frame profiling ENABLED\n");
        } else if (strcmp(ev_type, "profile_disable") == 0) {
            comp->profile.enabled = false;
            vane_debug("[vane-ipc] Frame profiling DISABLED\n");
        } else if (strcmp(ev_type, "get_timings") == 0) {
            vane_profile_print_timings(comp, &comp->profile.current, 0.0, 1);
        } else if (strcmp(ev_type, "blur_get") == 0) {
            send_blur_state(comp, client_fd);
        } else if (strcmp(ev_type, "blur_set") == 0) {
            vane_blur_config_t next = comp->blur.config;
            const cJSON* enabled_item = cJSON_GetObjectItemCaseSensitive(root, "enabled");
            const cJSON* method_item = cJSON_GetObjectItemCaseSensitive(root, "method");
            if (cJSON_IsBool(enabled_item) && cJSON_IsTrue(enabled_item) && !cJSON_IsString(method_item) &&
                next.method == VANE_BLUR_METHOD_NONE) {
                vane_blur_method_t fallback = VANE_BLUR_METHOD_DUAL_KAWASE;
                if (parse_blur_method(comp->config.blur.method, &fallback) && fallback != VANE_BLUR_METHOD_NONE) {
                    next.method = fallback;
                } else {
                    next.method = VANE_BLUR_METHOD_DUAL_KAWASE;
                }
            }
            apply_blur_json_fields(root, &next);
            comp->blur.config = next;
            comp->config.blur.enabled = (next.method != VANE_BLUR_METHOD_NONE);
            if (next.method != VANE_BLUR_METHOD_NONE) {
                snprintf(comp->config.blur.method, sizeof(comp->config.blur.method), "%s",
                         blur_method_to_str(next.method));
            } else if (cJSON_IsString(method_item) && method_item->valuestring) {
                snprintf(comp->config.blur.method, sizeof(comp->config.blur.method), "%s", method_item->valuestring);
            }
            comp->config.blur.iterations = next.iterations;
            comp->config.blur.offset = next.offset;
            comp->config.blur.radius = next.radius;
            comp->config.blur.deviation = next.deviation;
            comp->config.blur.passes = next.passes;
            comp->config.blur.downsample = next.downsample;
            comp->config.blur.strength = next.strength;
            comp->config.blur.prog_angle = next.prog_angle;
            comp->config.blur.prog_start = next.prog_start;
            comp->config.blur.prog_end = next.prog_end;
            comp->config.blur.prog_sigma_min = next.prog_sigma_min;
            comp->config.blur.prog_sigma_max = next.prog_sigma_max;
            comp->config.blur.prog_curve = next.prog_curve;
            comp->config.blur.glass_ior = next.glass_ior;
            comp->config.blur.glass_thickness = next.glass_thickness;
            comp->config.blur.glass_bevel = next.glass_bevel;
            comp->config.blur.glass_profile = next.glass_profile;
            comp->config.blur.glass_dispersion = next.glass_dispersion;
            comp->config.blur.glass_frost = next.glass_frost;
            comp->config.blur.glass_specular = next.glass_specular;
            comp->config.blur.glass_saturation = next.glass_saturation;
            comp->needs_redraw = true;
            vane_debug("[vane-ipc] blur_set method=%s iter=%d offset=%.2f radius=%d sigma=%.2f passes=%d ds=%d\n",
                       blur_method_to_str(next.method), next.iterations, next.offset, next.radius, next.deviation,
                       next.passes, next.downsample);
        } else if (strcmp(ev_type, "blur_regions") == 0) {
            const cJSON* win_item = cJSON_GetObjectItemCaseSensitive(root, VANE_JSON_WINDOW_ID);
            const cJSON* regs_item = cJSON_GetObjectItemCaseSensitive(root, "regions");
            if (cJSON_IsNumber(win_item) && win_item->valuedouble > 0.0 && cJSON_IsArray(regs_item)) {
                xcb_window_t win_id = (xcb_window_t)(uint32_t)win_item->valuedouble;
                vane_win_t* w = vane_win_find(comp, win_id);
                if (w) {
                    int count = 0;
                    const cJSON* reg = NULL;
                    cJSON_ArrayForEach(reg, regs_item) {
                        if (count >= VANE_MAX_BLUR_REGIONS)
                            break;
                        if (!cJSON_IsObject(reg))
                            continue;
                        const cJSON* x_item = cJSON_GetObjectItemCaseSensitive(reg, "x");
                        const cJSON* y_item = cJSON_GetObjectItemCaseSensitive(reg, "y");
                        const cJSON* w_item = cJSON_GetObjectItemCaseSensitive(reg, "w");
                        const cJSON* h_item = cJSON_GetObjectItemCaseSensitive(reg, "h");
                        if (!cJSON_IsNumber(x_item) || !cJSON_IsNumber(y_item) || !cJSON_IsNumber(w_item) ||
                            !cJSON_IsNumber(h_item)) {
                            continue;
                        }
                        int rx = clamp_int(x_item->valueint, -32768, 32767);
                        int ry = clamp_int(y_item->valueint, -32768, 32767);
                        int rw = clamp_int(w_item->valueint, 0, 65535);
                        int rh = clamp_int(h_item->valueint, 0, 65535);
                        if (rw <= 0 || rh <= 0)
                            continue;
                        vane_blur_region_t* dst = &w->blur_regions[count];
                        dst->x = (int16_t)rx;
                        dst->y = (int16_t)ry;
                        dst->width = (uint16_t)rw;
                        dst->height = (uint16_t)rh;
                        dst->corner_radius = 0;
                        const cJSON* cr_item = cJSON_GetObjectItemCaseSensitive(reg, "corner_radius");
                        if (cJSON_IsNumber(cr_item))
                            dst->corner_radius = (uint16_t)clamp_int(cr_item->valueint, 0, 256);
                        dst->config = comp->blur.config;
                        if (dst->config.radius <= 0)
                            dst->config.radius = 12;
                        if (dst->config.deviation < 0.1f)
                            dst->config.deviation = 6.0f;
                        if (dst->config.downsample <= 0)
                            dst->config.downsample = 1;
                        if (dst->config.passes <= 0)
                            dst->config.passes = 1;
                        if (dst->config.iterations <= 0)
                            dst->config.iterations = 3;
                        if (dst->config.offset < 0.1f)
                            dst->config.offset = 2.0f;
                        if (dst->config.prog_curve < 0.1f)
                            dst->config.prog_curve = 1.5f;
                        if (dst->config.glass_ior < 1.01f)
                            dst->config.glass_ior = 1.50f;
                        if (dst->config.glass_bevel < 1.0f)
                            dst->config.glass_bevel = 28.0f;
                        if (dst->config.glass_saturation < 0.0f)
                            dst->config.glass_saturation = 1.20f;
                        apply_blur_json_fields(reg, &dst->config);
                        count++;
                    }
                    w->blur_region_count = count;
                    w->blur_owner_fd = (count > 0) ? client_fd : -1;
                    comp->needs_redraw = true;
                }
            }
        } else if (strcmp(ev_type, "blur_regions_clear") == 0) {
            const cJSON* win_item = cJSON_GetObjectItemCaseSensitive(root, VANE_JSON_WINDOW_ID);
            if (cJSON_IsNumber(win_item) && win_item->valuedouble > 0.0) {
                vane_win_t* w = vane_win_find(comp, (xcb_window_t)(uint32_t)win_item->valuedouble);
                if (w) {
                    w->blur_region_count = 0;
                    w->blur_owner_fd = -1;
                    comp->needs_redraw = true;
                }
            } else {
                clear_client_blur_regions(comp, client_fd);
            }
        }
    }

    cJSON_Delete(root);
}

void vane_ipc_server_poll(vane_ipc_server_t* ipc, vane_compositor_t* comp) {
    if (!ipc || ipc->server_fd < 0)
        return;

    
    while (1) {
        int client_fd = accept4(ipc->server_fd, NULL, NULL, SOCK_CLOEXEC | SOCK_NONBLOCK);
        if (client_fd < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK)
                break;
            perror("[vane-ipc] accept");
            break;
        }


        int slot = -1;
        for (int i = 0; i < VANE_IPC_MAX_CLIENTS; ++i) {
            if (ipc->client_fds[i] < 0) {
                slot = i;
                break;
            }
        }

        if (slot >= 0) {
            ipc->client_fds[slot] = client_fd;
            ipc->client_buf_lens[slot] = 0;
            vane_debug("[vane-ipc] Adapter client connected (slot=%d, fd=%d)\n", slot, client_fd);
        } else {
            vane_debug("[vane-ipc] Max clients reached, rejecting connection\n");
            close(client_fd);
        }
    }

    
    for (int i = 0; i < VANE_IPC_MAX_CLIENTS; ++i) {
        int fd = ipc->client_fds[i];
        if (fd < 0)
            continue;

        char buf[1024];
        while (1) {
            ssize_t n = recv(fd, buf, sizeof(buf) - 1, 0);
            if (n < 0) {
                if (errno == EAGAIN || errno == EWOULDBLOCK)
                    break;
                
                vane_debug("[vane-ipc] Client disconnected (slot=%d)\n", i);
                clear_client_blur_regions(comp, fd);
                close(fd);
                ipc->client_fds[i] = -1;
                ipc->client_buf_lens[i] = 0;
                break;
            }
            if (n == 0) {
                
                vane_debug("[vane-ipc] Client disconnected (slot=%d)\n", i);
                clear_client_blur_regions(comp, fd);
                close(fd);
                ipc->client_fds[i] = -1;
                ipc->client_buf_lens[i] = 0;
                break;
            }

            for (ssize_t offset = 0; offset < n; ++offset) {
                char* line = ipc->client_buffers[i];
                if (XdeLineBuffer_Push(line, VANE_IPC_BUFFER_SIZE, &ipc->client_buf_lens[i], buf[offset])) {
                    process_json_line(comp, fd, line);
                }
            }
        }
    }
}
