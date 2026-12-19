

#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE

#include "../ipc/socket_path.h"
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include <cjson/cJSON.h>

#include "../ipc/vane_protocol.h"

static bool adapter_debug_mode = false;

#define adapter_debug(...)                                                                                             \
    do {                                                                                                               \
        if (adapter_debug_mode) {                                                                                      \
            fprintf(stderr, __VA_ARGS__);                                                                              \
        }                                                                                                              \
    } while (0)



#define I3_IPC_MAGIC "i3-ipc"
#define I3_IPC_MAGIC_LEN 6
#define I3_IPC_HEADER_SIZE (I3_IPC_MAGIC_LEN + sizeof(uint32_t) * 2)


#define I3_IPC_MSG_SUBSCRIBE 2
#define I3_IPC_MSG_GET_WORKSPACES 1


#define I3_IPC_EVENT_WORKSPACE 0
#define I3_IPC_EVENT_WINDOW 3
#define I3_IPC_EVENT_SHUTDOWN 6


#define I3_IPC_EVENT_FLAG (1u << 31)



typedef struct {
    int i3_fd;                         
    bool running;                      
    char current_ws[VANE_WS_NAME_MAX]; 
    int current_ws_num;                
    
    uint8_t* read_buf;
    size_t read_buf_size;
    size_t read_buf_used;
} adapter_ctx_t;




static uint64_t now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000 + (uint64_t)ts.tv_nsec / 1000000;
}


static void safe_strncpy(char* dst, const char* src, size_t dst_size) {
    if (!src) {
        dst[0] = '\0';
        return;
    }
    snprintf(dst, dst_size, "%s", src);
}


static void emit_event(const vane_event_t* ev) {
    cJSON* root = cJSON_CreateObject();
    if (!root)
        return;

    cJSON_AddStringToObject(root, VANE_JSON_EVENT, vane_event_type_str(ev->type));
    
    cJSON_AddNumberToObject(root, VANE_JSON_TIMESTAMP, (double)ev->timestamp_ms);

    switch (ev->type) {
    case VANE_EVENT_WORKSPACE_SWITCH:
        cJSON_AddStringToObject(root, VANE_JSON_FROM, ev->data.ws_switch.from);
        cJSON_AddStringToObject(root, VANE_JSON_TO, ev->data.ws_switch.to);
        if (ev->data.ws_switch.direction != VANE_DIR_UNKNOWN) {
            cJSON_AddStringToObject(root, VANE_JSON_DIRECTION, vane_direction_str(ev->data.ws_switch.direction));
        } else {
            cJSON_AddNullToObject(root, VANE_JSON_DIRECTION);
        }
        break;

    case VANE_EVENT_WORKSPACE_INIT:
    case VANE_EVENT_WORKSPACE_EMPTY:
        cJSON_AddStringToObject(root, VANE_JSON_NAME, ev->data.ws_generic.name);
        break;

    case VANE_EVENT_WORKSPACE_URGENT:
        cJSON_AddStringToObject(root, VANE_JSON_NAME, ev->data.ws_generic.name);
        cJSON_AddBoolToObject(root, VANE_JSON_URGENT, ev->data.ws_generic.urgent);
        break;

    case VANE_EVENT_WORKSPACE_RENAME:
        cJSON_AddStringToObject(root, VANE_JSON_NAME, ev->data.ws_generic.name);
        cJSON_AddStringToObject(root, VANE_JSON_OLD_NAME, ev->data.ws_generic.old_name);
        break;

    case VANE_EVENT_WINDOW_NEW:
    case VANE_EVENT_WINDOW_CLOSE:
    case VANE_EVENT_WINDOW_FOCUS:
    case VANE_EVENT_WINDOW_MOVE:
    case VANE_EVENT_WINDOW_TITLE:
        
        {
            char hex[12];
            snprintf(hex, sizeof(hex), "0x%x", ev->data.window.window_id);
            cJSON_AddStringToObject(root, VANE_JSON_WINDOW_ID, hex);
        }
        if (ev->data.window.workspace[0] != '\0') {
            cJSON_AddStringToObject(root, VANE_JSON_WORKSPACE, ev->data.window.workspace);
        }
        break;

    case VANE_EVENT_WINDOW_FULLSCREEN:
    case VANE_EVENT_WINDOW_FLOATING:
    case VANE_EVENT_WINDOW_URGENT: {
        char hex[12];
        snprintf(hex, sizeof(hex), "0x%x", ev->data.window.window_id);
        cJSON_AddStringToObject(root, VANE_JSON_WINDOW_ID, hex);
        cJSON_AddBoolToObject(root, VANE_JSON_STATE, ev->data.window.state);
    } break;

    case VANE_EVENT_WM_SHUTDOWN:
    case VANE_EVENT_WM_RELOAD:
        
        break;

    default:
        break;
    }

    static int vane_fd = -1;

    char* json_str = cJSON_PrintUnformatted(root);
    if (json_str) {
        
        printf("%s\n", json_str);
        fflush(stdout);

        
        if (vane_fd < 0) {
            int fd = socket(AF_UNIX, SOCK_STREAM, 0);
            if (fd >= 0) {
                struct sockaddr_un addr;
                memset(&addr, 0, sizeof(addr));
                addr.sun_family = AF_UNIX;
                if (vane_socket_path(addr.sun_path, sizeof(addr.sun_path), NULL) &&
                    connect(fd, (struct sockaddr*)&addr, sizeof(addr)) == 0) {
                    vane_fd = fd;
                    fprintf(stderr, "[vane-i3] Connected to Vane compositor at %s\n", addr.sun_path);
                } else {
                    close(fd);
                }
            }
        }

        
        if (vane_fd >= 0) {
            char line_buf[1024];
            int len = snprintf(line_buf, sizeof(line_buf), "%s\n", json_str);
            if (len > 0 && (size_t)len < sizeof(line_buf)) {
                size_t offset = 0;
                while (offset < (size_t)len) {
                    ssize_t sent = send(vane_fd, line_buf + offset, (size_t)len - offset, MSG_NOSIGNAL);
                    if (sent > 0) {
                        offset += (size_t)sent;
                    } else if (sent == 0 || errno != EINTR) {
                        close(vane_fd);
                        vane_fd = -1;
                        break;
                    }
                }
            }
        }

        free(json_str);
    }
    cJSON_Delete(root);
}




static const char* find_socket_path(void) {
    const char* path;

    path = getenv("I3SOCK");
    if (path && path[0])
        return path;

    path = getenv("SWAYSOCK");
    if (path && path[0])
        return path;

    
    static char buf[256];
    FILE* fp = popen("i3 --get-socketpath 2>/dev/null", "r");
    if (fp) {
        if (fgets(buf, sizeof(buf), fp)) {
            
            size_t len = strlen(buf);
            if (len > 0 && buf[len - 1] == '\n')
                buf[len - 1] = '\0';
            pclose(fp);
            if (buf[0])
                return buf;
        } else {
            pclose(fp);
        }
    }

    fprintf(stderr, "[vane-i3] ERROR: Cannot find i3/sway socket. "
                    "Set $I3SOCK or $SWAYSOCK.\n");
    return NULL;
}


static int connect_to_i3(const char* socket_path) {
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) {
        perror("[vane-i3] socket");
        return -1;
    }

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    safe_strncpy(addr.sun_path, socket_path, sizeof(addr.sun_path));

    if (connect(fd, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
        fprintf(stderr, "[vane-i3] connect(%s): %s\n", socket_path, strerror(errno));
        close(fd);
        return -1;
    }

    adapter_debug("[vane-i3] Connected to %s\n", socket_path);
    return fd;
}


static bool i3_send_message(int fd, uint32_t msg_type, const char* payload, uint32_t payload_len) {
    
    uint8_t header[I3_IPC_HEADER_SIZE];
    memcpy(header, I3_IPC_MAGIC, I3_IPC_MAGIC_LEN);
    memcpy(header + I3_IPC_MAGIC_LEN, &payload_len, sizeof(uint32_t));
    memcpy(header + I3_IPC_MAGIC_LEN + sizeof(uint32_t), &msg_type, sizeof(uint32_t));

    
    ssize_t n = write(fd, header, I3_IPC_HEADER_SIZE);
    if (n != I3_IPC_HEADER_SIZE) {
        perror("[vane-i3] write header");
        return false;
    }

    
    if (payload_len > 0 && payload) {
        n = write(fd, payload, payload_len);
        if (n != (ssize_t)payload_len) {
            perror("[vane-i3] write payload");
            return false;
        }
    }

    return true;
}


static bool i3_subscribe(int fd) {
    const char* payload = "[\"workspace\",\"window\",\"shutdown\"]";
    uint32_t len = (uint32_t)strlen(payload);

    if (!i3_send_message(fd, I3_IPC_MSG_SUBSCRIBE, payload, len)) {
        fprintf(stderr, "[vane-i3] Failed to send SUBSCRIBE\n");
        return false;
    }

    adapter_debug("[vane-i3] Subscribed to workspace+window+shutdown\n");
    return true;
}


static bool i3_get_workspaces(int fd) {
    return i3_send_message(fd, I3_IPC_MSG_GET_WORKSPACES, NULL, 0);
}


static bool read_exact(int fd, void* buf, size_t count) {
    uint8_t* p = (uint8_t*)buf;
    size_t remaining = count;
    while (remaining > 0) {
        ssize_t n = read(fd, p, remaining);
        if (n <= 0) {
            if (n == 0) {
                fprintf(stderr, "[vane-i3] Connection closed by i3\n");
            } else if (errno != EINTR) {
                perror("[vane-i3] read");
            }
            return false;
        }
        p += n;
        remaining -= (size_t)n;
    }
    return true;
}


static bool i3_read_message(int fd, uint32_t* out_type, char** out_payload, uint32_t* out_len) {
    
    uint8_t header[I3_IPC_HEADER_SIZE];
    if (!read_exact(fd, header, I3_IPC_HEADER_SIZE))
        return false;

    
    if (memcmp(header, I3_IPC_MAGIC, I3_IPC_MAGIC_LEN) != 0) {
        fprintf(stderr, "[vane-i3] Bad magic in i3 IPC message\n");
        return false;
    }

    
    uint32_t payload_len, msg_type;
    memcpy(&payload_len, header + I3_IPC_MAGIC_LEN, sizeof(uint32_t));
    memcpy(&msg_type, header + I3_IPC_MAGIC_LEN + sizeof(uint32_t), sizeof(uint32_t));

    
    if (payload_len > 16 * 1024 * 1024) {
        fprintf(stderr, "[vane-i3] Absurd payload size: %u\n", payload_len);
        return false;
    }

    
    char* payload = malloc(payload_len + 1);
    if (!payload) {
        perror("[vane-i3] malloc");
        return false;
    }

    if (payload_len > 0) {
        if (!read_exact(fd, payload, payload_len)) {
            free(payload);
            return false;
        }
    }
    payload[payload_len] = '\0'; 

    *out_type = msg_type;
    *out_payload = payload;
    *out_len = payload_len;
    return true;
}




static vane_direction_t compute_direction(int from_num, int to_num) {
    if (from_num < 0 || to_num < 0) {
        
        return VANE_DIR_UNKNOWN;
    }
    if (from_num == to_num) {
        return VANE_DIR_UNKNOWN;
    }
    
    return (to_num > from_num) ? VANE_DIR_RIGHT : VANE_DIR_LEFT;
}




static uint32_t extract_window_id(const cJSON* container) {
    if (!container)
        return 0;
    const cJSON* window = cJSON_GetObjectItemCaseSensitive(container, "window");
    if (cJSON_IsNumber(window)) {
        return (uint32_t)window->valuedouble;
    }
    return 0;
}


static const char* extract_ws_name(const cJSON* ws) {
    if (!ws)
        return "";
    const cJSON* name = cJSON_GetObjectItemCaseSensitive(ws, "name");
    if (cJSON_IsString(name) && name->valuestring) {
        return name->valuestring;
    }
    return "";
}


static int extract_ws_num(const cJSON* ws) {
    if (!ws)
        return -1;
    const cJSON* num = cJSON_GetObjectItemCaseSensitive(ws, "num");
    if (cJSON_IsNumber(num)) {
        return (int)num->valuedouble;
    }
    return -1;
}


static void handle_workspace_event(adapter_ctx_t* ctx, const cJSON* root) {
    const cJSON* change = cJSON_GetObjectItemCaseSensitive(root, "change");
    if (!cJSON_IsString(change) || !change->valuestring)
        return;

    const char* change_str = change->valuestring;
    const cJSON* current = cJSON_GetObjectItemCaseSensitive(root, "current");
    const cJSON* old = cJSON_GetObjectItemCaseSensitive(root, "old");

    vane_event_t ev;
    memset(&ev, 0, sizeof(ev));
    ev.timestamp_ms = now_ms();

    if (strcmp(change_str, "focus") == 0) {
        
        ev.type = VANE_EVENT_WORKSPACE_SWITCH;

        const char* to_name = extract_ws_name(current);
        const char* from_name = "";
        int to_num = extract_ws_num(current);
        int from_num = ctx->current_ws_num;

        if (cJSON_IsObject(old)) {
            from_name = extract_ws_name(old);
            from_num = extract_ws_num(old);
        } else {
            
            from_name = ctx->current_ws;
        }

        safe_strncpy(ev.data.ws_switch.from, from_name, VANE_WS_NAME_MAX);
        safe_strncpy(ev.data.ws_switch.to, to_name, VANE_WS_NAME_MAX);
        ev.data.ws_switch.direction = compute_direction(from_num, to_num);

        
        safe_strncpy(ctx->current_ws, to_name, VANE_WS_NAME_MAX);
        ctx->current_ws_num = to_num;

        emit_event(&ev);

    } else if (strcmp(change_str, "init") == 0) {
        ev.type = VANE_EVENT_WORKSPACE_INIT;
        safe_strncpy(ev.data.ws_generic.name, extract_ws_name(current), VANE_WS_NAME_MAX);
        emit_event(&ev);

    } else if (strcmp(change_str, "empty") == 0) {
        ev.type = VANE_EVENT_WORKSPACE_EMPTY;
        safe_strncpy(ev.data.ws_generic.name, extract_ws_name(current), VANE_WS_NAME_MAX);
        emit_event(&ev);

    } else if (strcmp(change_str, "urgent") == 0) {
        ev.type = VANE_EVENT_WORKSPACE_URGENT;
        safe_strncpy(ev.data.ws_generic.name, extract_ws_name(current), VANE_WS_NAME_MAX);
        
        const cJSON* urg = cJSON_GetObjectItemCaseSensitive(current, "urgent");
        ev.data.ws_generic.urgent = cJSON_IsTrue(urg);
        emit_event(&ev);

    } else if (strcmp(change_str, "rename") == 0) {
        ev.type = VANE_EVENT_WORKSPACE_RENAME;
        safe_strncpy(ev.data.ws_generic.name, extract_ws_name(current), VANE_WS_NAME_MAX);
        
        if (cJSON_IsObject(old)) {
            safe_strncpy(ev.data.ws_generic.old_name, extract_ws_name(old), VANE_WS_NAME_MAX);
        }
        emit_event(&ev);

    } else if (strcmp(change_str, "reload") == 0) {
        ev.type = VANE_EVENT_WM_RELOAD;
        emit_event(&ev);

    } else {
        fprintf(stderr, "[vane-i3] Unhandled workspace change: %s\n", change_str);
    }
}


static void handle_window_event(adapter_ctx_t* ctx, const cJSON* root) {
    (void)ctx; 

    const cJSON* change = cJSON_GetObjectItemCaseSensitive(root, "change");
    if (!cJSON_IsString(change) || !change->valuestring)
        return;

    const char* change_str = change->valuestring;
    const cJSON* container = cJSON_GetObjectItemCaseSensitive(root, "container");

    vane_event_t ev;
    memset(&ev, 0, sizeof(ev));
    ev.timestamp_ms = now_ms();

    
    if (strcmp(change_str, "new") == 0) {
        ev.type = VANE_EVENT_WINDOW_NEW;
    } else if (strcmp(change_str, "close") == 0) {
        ev.type = VANE_EVENT_WINDOW_CLOSE;
    } else if (strcmp(change_str, "focus") == 0) {
        ev.type = VANE_EVENT_WINDOW_FOCUS;
    } else if (strcmp(change_str, "move") == 0) {
        ev.type = VANE_EVENT_WINDOW_MOVE;
    } else if (strcmp(change_str, "title") == 0) {
        ev.type = VANE_EVENT_WINDOW_TITLE;
    } else if (strcmp(change_str, "fullscreen_mode") == 0) {
        ev.type = VANE_EVENT_WINDOW_FULLSCREEN;
        
        const cJSON* fs = cJSON_GetObjectItemCaseSensitive(container, "fullscreen_mode");
        ev.data.window.state = (cJSON_IsNumber(fs) && fs->valuedouble > 0);
    } else if (strcmp(change_str, "floating") == 0) {
        ev.type = VANE_EVENT_WINDOW_FLOATING;
        
        const cJSON* type = cJSON_GetObjectItemCaseSensitive(container, "type");
        ev.data.window.state =
            (cJSON_IsString(type) && type->valuestring && strcmp(type->valuestring, "floating_con") == 0);
    } else if (strcmp(change_str, "urgent") == 0) {
        ev.type = VANE_EVENT_WINDOW_URGENT;
        const cJSON* urg = cJSON_GetObjectItemCaseSensitive(container, "urgent");
        ev.data.window.state = cJSON_IsTrue(urg);
    } else if (strcmp(change_str, "mark") == 0) {
        
        return;
    } else {
        fprintf(stderr, "[vane-i3] Unhandled window change: %s\n", change_str);
        return;
    }

    
    ev.data.window.window_id = extract_window_id(container);

    emit_event(&ev);
}


static void handle_shutdown_event(adapter_ctx_t* ctx, const cJSON* root) {
    (void)root;
    vane_event_t ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = VANE_EVENT_WM_SHUTDOWN;
    ev.timestamp_ms = now_ms();
    emit_event(&ev);
    ctx->running = false;
}




static void handle_workspaces_reply(adapter_ctx_t* ctx, const char* payload) {
    cJSON* root = cJSON_Parse(payload);
    if (!root || !cJSON_IsArray(root)) {
        fprintf(stderr, "[vane-i3] Failed to parse GET_WORKSPACES reply\n");
        cJSON_Delete(root);
        return;
    }

    const cJSON* ws;
    cJSON_ArrayForEach(ws, root) {
        const cJSON* focused = cJSON_GetObjectItemCaseSensitive(ws, "focused");
        if (cJSON_IsTrue(focused)) {
            const char* name = extract_ws_name(ws);
            int num = extract_ws_num(ws);
            safe_strncpy(ctx->current_ws, name, VANE_WS_NAME_MAX);
            ctx->current_ws_num = num;
            adapter_debug("[vane-i3] Initial workspace: \"%s\" (num=%d)\n", name, num);
            break;
        }
    }

    cJSON_Delete(root);
}


static void dispatch_message(adapter_ctx_t* ctx, uint32_t msg_type, const char* payload) {
    bool is_event = (msg_type & I3_IPC_EVENT_FLAG) != 0;
    uint32_t event_type = msg_type & 0x7F;

    if (!is_event) {
        
        if (event_type == I3_IPC_MSG_GET_WORKSPACES) {
            handle_workspaces_reply(ctx, payload);
        } else if (event_type == I3_IPC_MSG_SUBSCRIBE) {
            
            cJSON* root = cJSON_Parse(payload);
            if (root) {
                const cJSON* success = cJSON_GetObjectItemCaseSensitive(root, "success");
                if (!cJSON_IsTrue(success)) {
                    fprintf(stderr, "[vane-i3] SUBSCRIBE failed!\n");
                }
                cJSON_Delete(root);
            }
        }
        return;
    }

    
    cJSON* root = cJSON_Parse(payload);
    if (!root) {
        adapter_debug("[vane-i3] Failed to parse event JSON (type=0x%x)\n", event_type);
        return;
    }

    switch (event_type) {
    case I3_IPC_EVENT_WORKSPACE:
        handle_workspace_event(ctx, root);
        break;
    case I3_IPC_EVENT_WINDOW:
        handle_window_event(ctx, root);
        break;
    case I3_IPC_EVENT_SHUTDOWN:
        handle_shutdown_event(ctx, root);
        break;
    default:
        adapter_debug("[vane-i3] Unknown event type: 0x%x\n", event_type);
        break;
    }

    cJSON_Delete(root);
}



static volatile sig_atomic_t g_signal_received = 0;

static void signal_handler(int sig) {
    (void)sig;
    g_signal_received = 1;
}



int main(int argc, char* argv[]) {
    const char* env_debug = getenv("VANE_DEBUG");
    if (env_debug && env_debug[0] && strcmp(env_debug, "0") != 0) {
        adapter_debug_mode = true;
    }

    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "-d") == 0 || strcmp(argv[i], "--debug") == 0) {
            adapter_debug_mode = true;
        }
    }

    
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = signal_handler;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    
    signal(SIGPIPE, SIG_IGN);

    if (adapter_debug_mode) {
        fprintf(stderr,
                "╔══════════════════════════════════════════════╗\n"
                "║  Vane Compositor — i3/sway Adapter v%d.0     ║\n"
                "╚══════════════════════════════════════════════╝\n",
                VANE_IPC_VERSION);
    }

    
    const char* socket_path = find_socket_path();
    if (!socket_path)
        return 1;

    
    adapter_ctx_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.current_ws_num = -1;
    ctx.running = true;

    
    ctx.i3_fd = connect_to_i3(socket_path);
    if (ctx.i3_fd < 0)
        return 1;

    if (!i3_subscribe(ctx.i3_fd)) {
        close(ctx.i3_fd);
        return 1;
    }

    if (!i3_get_workspaces(ctx.i3_fd)) {
        close(ctx.i3_fd);
        return 1;
    }

    
    struct pollfd pfd;
    pfd.fd = ctx.i3_fd;
    pfd.events = POLLIN;

    adapter_debug("[vane-i3] Entering event loop...\n");

    while (ctx.running && !g_signal_received) {
        int ret = poll(&pfd, 1, 1000 );

        if (ret < 0) {
            if (errno == EINTR)
                continue;
            perror("[vane-i3] poll");
            break;
        }

        if (ret == 0)
            continue; 

        if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) {
            adapter_debug("[vane-i3] Socket error/hangup\n");
            break;
        }

        if (pfd.revents & POLLIN) {
            uint32_t msg_type;
            char* payload = NULL;
            uint32_t payload_len;

            if (!i3_read_message(ctx.i3_fd, &msg_type, &payload, &payload_len)) {
                break; 
            }

            dispatch_message(&ctx, msg_type, payload);
            free(payload);
        }
    }

    
    adapter_debug("[vane-i3] Shutting down\n");
    close(ctx.i3_fd);

    return 0;
}
