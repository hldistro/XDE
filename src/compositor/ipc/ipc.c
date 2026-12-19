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

static void process_json_line(vane_compositor_t* comp, const char* line) {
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
                close(fd);
                ipc->client_fds[i] = -1;
                ipc->client_buf_lens[i] = 0;
                break;
            }
            if (n == 0) {
                
                vane_debug("[vane-ipc] Client disconnected (slot=%d)\n", i);
                close(fd);
                ipc->client_fds[i] = -1;
                ipc->client_buf_lens[i] = 0;
                break;
            }

            for (ssize_t offset = 0; offset < n; ++offset) {
                char* line = ipc->client_buffers[i];
                if (XdeLineBuffer_Push(line, VANE_IPC_BUFFER_SIZE, &ipc->client_buf_lens[i], buf[offset])) {
                    process_json_line(comp, line);
                }
            }
        }
    }
}
