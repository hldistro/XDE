#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE

#include "xde_widget_ipc.h"
#include "xde_line_buffer.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

static unsigned long long WidgetIpc_NowMs(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (unsigned long long)ts.tv_sec * 1000ULL + (unsigned long long)ts.tv_nsec / 1000000ULL;
}

static void WidgetIpc_SetNonBlocking(int fd) {
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags >= 0) {
        fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    }
    int fdFlags = fcntl(fd, F_GETFD, 0);
    if (fdFlags >= 0) {
        fcntl(fd, F_SETFD, fdFlags | FD_CLOEXEC);
    }
}

void XdeWidgetIpc_GetSocketPath(char* out, size_t outSize) {
    if (!out || outSize == 0) {
        return;
    }
    const char* env = getenv("XDE_WIDGETS_SOCKET");
    if (env && env[0]) {
        snprintf(out, outSize, "%s", env);
        return;
    }
    const char* runtime = getenv("XDG_RUNTIME_DIR");
    if (runtime && runtime[0]) {
        snprintf(out, outSize, "%s/xde-widgets.sock", runtime);
        return;
    }
    snprintf(out, outSize, "/tmp/xde-widgets.sock");
}

static bool WidgetIpc_WriteAll(int fd, const char* data, size_t len) {
    if (fd < 0 || !data || len == 0) {
        return false;
    }
    size_t sent = 0;
    int retries = 0;
    while (sent < len) {
        ssize_t n = send(fd, data + sent, len - sent, MSG_NOSIGNAL);
        if (n > 0) {
            sent += (size_t)n;
            retries = 0;
        } else if (n < 0 && errno == EINTR) {
            continue;
        } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK) && retries < 20) {
            struct timespec ts = {0, 1000000L};
            nanosleep(&ts, NULL);
            retries++;
        } else {
            return false;
        }
    }
    return true;
}

static bool WidgetIpc_SendJsonLine(int fd, const cJSON* obj) {
    if (fd < 0 || !obj) {
        return false;
    }
    char* str = cJSON_PrintUnformatted(obj);
    if (!str) {
        return false;
    }
    size_t len = strlen(str);
    char* line = malloc(len + 2);
    if (!line) {
        cJSON_free(str);
        return false;
    }
    memcpy(line, str, len);
    line[len] = '\n';
    line[len + 1] = '\0';
    bool ok = WidgetIpc_WriteAll(fd, line, len + 1);
    free(line);
    cJSON_free(str);
    return ok;
}

static void WidgetBroker_SendAck(int fd, bool ok, const char* op, const char* id, const char* err) {
    cJSON* msg = cJSON_CreateObject();
    if (!msg) {
        return;
    }
    cJSON_AddBoolToObject(msg, "ok", ok);
    if (op) {
        cJSON_AddStringToObject(msg, "op", op);
    }
    if (id && id[0]) {
        cJSON_AddStringToObject(msg, "id", id);
    }
    if (!ok && err) {
        cJSON_AddStringToObject(msg, "error", err);
    }
    WidgetIpc_SendJsonLine(fd, msg);
    cJSON_Delete(msg);
}

static XdeWidgetTarget WidgetBroker_ParseTarget(const char* s) {
    if (!s) {
        return XDE_WIDGET_TARGET_NONE;
    }
    if (strcmp(s, "desktop") == 0) {
        return XDE_WIDGET_TARGET_DESKTOP;
    }
    if (strcmp(s, "panelbar") == 0) {
        return XDE_WIDGET_TARGET_PANELBAR;
    }
    return XDE_WIDGET_TARGET_NONE;
}

static XdeWidgetBrokerEntry* WidgetBroker_FindEntry(XdeWidgetBroker* b, const char* id) {
    if (!b || !id || !id[0]) {
        return NULL;
    }
    for (int i = 0; i < XDE_WIDGET_MAX_WIDGETS; i++) {
        if (b->widgets[i].active && strcmp(b->widgets[i].id, id) == 0) {
            return &b->widgets[i];
        }
    }
    return NULL;
}

static void WidgetBroker_ForwardToHosts(XdeWidgetBroker* b, XdeWidgetTarget target, const cJSON* obj) {
    XdeWidgetClientRole wantRole = (target == XDE_WIDGET_TARGET_DESKTOP) ? XDE_WIDGET_CLIENT_HOST_DESKTOP
                                                                         : XDE_WIDGET_CLIENT_HOST_PANELBAR;
    for (int i = 0; i < XDE_WIDGET_MAX_CLIENTS; i++) {
        if (b->clients[i].fd >= 0 && b->clients[i].role == wantRole) {
            WidgetIpc_SendJsonLine(b->clients[i].fd, obj);
        }
    }
}

static void WidgetBroker_ApplyPatchToNode(cJSON* node, const cJSON* patch) {
    if (!cJSON_IsObject(node) || !cJSON_IsObject(patch)) {
        return;
    }
    const cJSON* targetId = cJSON_GetObjectItemCaseSensitive(patch, "id");
    const cJSON* nodeId = cJSON_GetObjectItemCaseSensitive(node, "id");
    if (cJSON_IsString(targetId) && cJSON_IsString(nodeId) && strcmp(targetId->valuestring, nodeId->valuestring) == 0) {
        for (const cJSON* f = patch->child; f; f = f->next) {
            if (!f->string || strcmp(f->string, "id") == 0) {
                continue;
            }
            cJSON_DeleteItemFromObjectCaseSensitive(node, f->string);
            cJSON_AddItemToObject(node, f->string, cJSON_Duplicate(f, 1));
        }
    }

    cJSON* children = cJSON_GetObjectItemCaseSensitive(node, "children");
    if (cJSON_IsArray(children)) {
        cJSON* child = NULL;
        cJSON_ArrayForEach(child, children) {
            WidgetBroker_ApplyPatchToNode(child, patch);
        }
    }
}

static void WidgetBroker_ApplyUpdateSpec(cJSON* dstSpec, const cJSON* upd) {
    if (!cJSON_IsObject(dstSpec) || !cJSON_IsObject(upd)) {
        return;
    }
    const char* replaceKeys[] = {"root", "popup", "cols", "rows", "col", "row", "slot", "order", "draggable",
                                 "persist", "maxWidth"};
    for (size_t i = 0; i < sizeof(replaceKeys) / sizeof(replaceKeys[0]); i++) {
        const cJSON* val = cJSON_GetObjectItemCaseSensitive(upd, replaceKeys[i]);
        if (val) {
            cJSON_DeleteItemFromObjectCaseSensitive(dstSpec, replaceKeys[i]);
            cJSON_AddItemToObject(dstSpec, replaceKeys[i], cJSON_Duplicate(val, 1));
        }
    }

    const cJSON* patch = cJSON_GetObjectItemCaseSensitive(upd, "patch");
    if (cJSON_IsArray(patch)) {
        cJSON* root = cJSON_GetObjectItemCaseSensitive(dstSpec, "root");
        cJSON* popup = cJSON_GetObjectItemCaseSensitive(dstSpec, "popup");
        const cJSON* pItem = NULL;
        cJSON_ArrayForEach(pItem, patch) {
            if (root) {
                WidgetBroker_ApplyPatchToNode(root, pItem);
            }
            if (popup) {
                WidgetBroker_ApplyPatchToNode(popup, pItem);
            }
        }
    }
}

static void WidgetBroker_ReplayToHost(XdeWidgetBroker* b, int hostFd, XdeWidgetTarget target) {
    for (int i = 0; i < XDE_WIDGET_MAX_WIDGETS; i++) {
        if (!b->widgets[i].active || b->widgets[i].target != target || !b->widgets[i].spec) {
            continue;
        }
        cJSON* msg = cJSON_Duplicate(b->widgets[i].spec, 1);
        if (msg) {
            cJSON_DeleteItemFromObjectCaseSensitive(msg, "op");
            cJSON_AddStringToObject(msg, "op", "create");
            WidgetIpc_SendJsonLine(hostFd, msg);
            cJSON_Delete(msg);
        }
    }
}

static void WidgetBroker_RemoveWidget(XdeWidgetBroker* b, XdeWidgetBrokerEntry* e) {
    if (!e || !e->active) {
        return;
    }
    cJSON* rm = cJSON_CreateObject();
    if (rm) {
        cJSON_AddStringToObject(rm, "op", "remove");
        cJSON_AddStringToObject(rm, "id", e->id);
        WidgetBroker_ForwardToHosts(b, e->target, rm);
        cJSON_Delete(rm);
    }
    if (e->spec) {
        cJSON_Delete(e->spec);
        e->spec = NULL;
    }
    e->active = false;
    e->id[0] = '\0';
    e->ownerFd = -1;
}

static void WidgetBroker_CloseClient(XdeWidgetBroker* b, int idx) {
    if (idx < 0 || idx >= XDE_WIDGET_MAX_CLIENTS) {
        return;
    }
    int fd = b->clients[idx].fd;
    if (fd < 0) {
        return;
    }
    bool isApp = (b->clients[idx].role == XDE_WIDGET_CLIENT_APP);
    close(fd);
    b->clients[idx].fd = -1;
    b->clients[idx].bufLen = 0;
    b->clients[idx].role = XDE_WIDGET_CLIENT_APP;

    if (isApp) {
        for (int i = 0; i < XDE_WIDGET_MAX_WIDGETS; i++) {
            if (b->widgets[i].active && b->widgets[i].ownerFd == fd) {
                if (b->widgets[i].persist) {
                    b->widgets[i].ownerFd = -1;
                } else {
                    WidgetBroker_RemoveWidget(b, &b->widgets[i]);
                }
            }
        }
    }
}

static void WidgetBroker_HandleLine(XdeWidgetBroker* b, int clientIdx, const char* line) {
    int fd = b->clients[clientIdx].fd;
    cJSON* obj = cJSON_Parse(line);
    if (!obj || !cJSON_IsObject(obj)) {
        if (obj) {
            cJSON_Delete(obj);
        }
        WidgetBroker_SendAck(fd, false, NULL, NULL, "invalid json");
        return;
    }

    const cJSON* opItem = cJSON_GetObjectItemCaseSensitive(obj, "op");
    const char* op = cJSON_IsString(opItem) ? opItem->valuestring : "";

    if (strcmp(op, "register_host") == 0) {
        const cJSON* tItem = cJSON_GetObjectItemCaseSensitive(obj, "target");
        XdeWidgetTarget target = WidgetBroker_ParseTarget(cJSON_IsString(tItem) ? tItem->valuestring : NULL);
        if (target == XDE_WIDGET_TARGET_DESKTOP) {
            b->clients[clientIdx].role = XDE_WIDGET_CLIENT_HOST_DESKTOP;
            WidgetBroker_SendAck(fd, true, "register_host", "desktop", NULL);
            WidgetBroker_ReplayToHost(b, fd, XDE_WIDGET_TARGET_DESKTOP);
        } else if (target == XDE_WIDGET_TARGET_PANELBAR) {
            b->clients[clientIdx].role = XDE_WIDGET_CLIENT_HOST_PANELBAR;
            WidgetBroker_SendAck(fd, true, "register_host", "panelbar", NULL);
            WidgetBroker_ReplayToHost(b, fd, XDE_WIDGET_TARGET_PANELBAR);
        } else {
            WidgetBroker_SendAck(fd, false, "register_host", NULL, "unknown host target");
        }
        cJSON_Delete(obj);
        return;
    }

    if (strcmp(op, "create") == 0) {
        const cJSON* idItem = cJSON_GetObjectItemCaseSensitive(obj, "id");
        const cJSON* targetItem = cJSON_GetObjectItemCaseSensitive(obj, "target");
        const char* id = cJSON_IsString(idItem) ? idItem->valuestring : "";
        XdeWidgetTarget target = WidgetBroker_ParseTarget(cJSON_IsString(targetItem) ? targetItem->valuestring : NULL);
        if (!id[0] || target == XDE_WIDGET_TARGET_NONE) {
            WidgetBroker_SendAck(fd, false, "create", id, "missing id or invalid target");
            cJSON_Delete(obj);
            return;
        }

        XdeWidgetBrokerEntry* e = WidgetBroker_FindEntry(b, id);
        if (e && e->target != target) {
            WidgetBroker_RemoveWidget(b, e);
            e = NULL;
        }
        if (!e) {
            for (int i = 0; i < XDE_WIDGET_MAX_WIDGETS; i++) {
                if (!b->widgets[i].active) {
                    e = &b->widgets[i];
                    break;
                }
            }
        }
        if (!e) {
            WidgetBroker_SendAck(fd, false, "create", id, "widget limit reached");
            cJSON_Delete(obj);
            return;
        }

        if (e->spec) {
            cJSON_Delete(e->spec);
        }
        e->active = true;
        snprintf(e->id, sizeof(e->id), "%s", id);
        e->target = target;
        e->ownerFd = fd;
        const cJSON* persistItem = cJSON_GetObjectItemCaseSensitive(obj, "persist");
        e->persist = cJSON_IsBool(persistItem) && cJSON_IsTrue(persistItem);
        e->spec = cJSON_Duplicate(obj, 1);

        WidgetBroker_ForwardToHosts(b, target, obj);
        WidgetBroker_SendAck(fd, true, "create", id, NULL);
        cJSON_Delete(obj);
        return;
    }

    if (strcmp(op, "update") == 0) {
        const cJSON* idItem = cJSON_GetObjectItemCaseSensitive(obj, "id");
        const char* id = cJSON_IsString(idItem) ? idItem->valuestring : "";
        XdeWidgetBrokerEntry* e = WidgetBroker_FindEntry(b, id);
        if (!e) {
            WidgetBroker_SendAck(fd, false, "update", id, "widget not found");
            cJSON_Delete(obj);
            return;
        }
        WidgetBroker_ApplyUpdateSpec(e->spec, obj);
        WidgetBroker_ForwardToHosts(b, e->target, obj);
        WidgetBroker_SendAck(fd, true, "update", id, NULL);
        cJSON_Delete(obj);
        return;
    }

    if (strcmp(op, "remove") == 0) {
        const cJSON* idItem = cJSON_GetObjectItemCaseSensitive(obj, "id");
        const char* id = cJSON_IsString(idItem) ? idItem->valuestring : "";
        XdeWidgetBrokerEntry* e = WidgetBroker_FindEntry(b, id);
        if (!e) {
            WidgetBroker_SendAck(fd, false, "remove", id, "widget not found");
            cJSON_Delete(obj);
            return;
        }
        WidgetBroker_RemoveWidget(b, e);
        WidgetBroker_SendAck(fd, true, "remove", id, NULL);
        cJSON_Delete(obj);
        return;
    }

    if (strcmp(op, "list") == 0) {
        cJSON* resp = cJSON_CreateObject();
        cJSON* arr = cJSON_CreateArray();
        if (resp && arr) {
            cJSON_AddBoolToObject(resp, "ok", 1);
            cJSON_AddStringToObject(resp, "op", "list");
            for (int i = 0; i < XDE_WIDGET_MAX_WIDGETS; i++) {
                if (b->widgets[i].active && b->widgets[i].spec) {
                    cJSON* item = cJSON_CreateObject();
                    if (item) {
                        cJSON_AddStringToObject(item, "id", b->widgets[i].id);
                        cJSON_AddStringToObject(
                            item, "target",
                            b->widgets[i].target == XDE_WIDGET_TARGET_DESKTOP ? "desktop" : "panelbar");
                        cJSON_AddBoolToObject(item, "persist", b->widgets[i].persist);
                        cJSON_AddItemToArray(arr, item);
                    }
                }
            }
            cJSON_AddItemToObject(resp, "widgets", arr);
            WidgetIpc_SendJsonLine(fd, resp);
            cJSON_Delete(resp);
        } else {
            cJSON_Delete(resp);
            cJSON_Delete(arr);
        }
        cJSON_Delete(obj);
        return;
    }

    if (strcmp(op, "event") == 0) {
        const cJSON* idItem = cJSON_GetObjectItemCaseSensitive(obj, "id");
        const cJSON* evItem = cJSON_GetObjectItemCaseSensitive(obj, "event");
        const char* id = cJSON_IsString(idItem) ? idItem->valuestring : "";
        const char* evName = cJSON_IsString(evItem) ? evItem->valuestring : "";
        XdeWidgetBrokerEntry* e = WidgetBroker_FindEntry(b, id);
        if (e) {
            if (e->ownerFd >= 0) {
                WidgetIpc_SendJsonLine(e->ownerFd, obj);
            }
            if (strcmp(evName, "removed") == 0) {
                if (e->spec) {
                    cJSON_Delete(e->spec);
                    e->spec = NULL;
                }
                e->active = false;
                e->id[0] = '\0';
                e->ownerFd = -1;
            }
        }
        cJSON_Delete(obj);
        return;
    }

    WidgetBroker_SendAck(fd, false, op, NULL, "unknown op");
    cJSON_Delete(obj);
}

bool XdeWidgetBroker_Init(XdeWidgetBroker* b) {
    if (!b) {
        return false;
    }
    memset(b, 0, sizeof(*b));
    b->serverFd = -1;
    for (int i = 0; i < XDE_WIDGET_MAX_CLIENTS; i++) {
        b->clients[i].fd = -1;
        b->clients[i].bufCap = XDE_WIDGET_LINE_BUF;
        b->clients[i].buf = malloc((size_t)b->clients[i].bufCap);
    }

    XdeWidgetIpc_GetSocketPath(b->socketPath, sizeof(b->socketPath));
    unlink(b->socketPath);

    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) {
        return false;
    }
    WidgetIpc_SetNonBlocking(fd);

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", b->socketPath);

    if (bind(fd, (struct sockaddr*)&addr, sizeof(addr)) < 0 || listen(fd, XDE_WIDGET_MAX_CLIENTS) < 0) {
        close(fd);
        return false;
    }
    b->serverFd = fd;
    return true;
}

void XdeWidgetBroker_Destroy(XdeWidgetBroker* b) {
    if (!b) {
        return;
    }
    for (int i = 0; i < XDE_WIDGET_MAX_CLIENTS; i++) {
        if (b->clients[i].fd >= 0) {
            close(b->clients[i].fd);
            b->clients[i].fd = -1;
        }
        free(b->clients[i].buf);
        b->clients[i].buf = NULL;
    }
    for (int i = 0; i < XDE_WIDGET_MAX_WIDGETS; i++) {
        if (b->widgets[i].spec) {
            cJSON_Delete(b->widgets[i].spec);
            b->widgets[i].spec = NULL;
        }
        b->widgets[i].active = false;
    }
    if (b->serverFd >= 0) {
        close(b->serverFd);
        b->serverFd = -1;
        if (b->socketPath[0]) {
            unlink(b->socketPath);
        }
    }
}

void XdeWidgetBroker_Accept(XdeWidgetBroker* b) {
    if (!b || b->serverFd < 0) {
        return;
    }
    for (;;) {
        int cfd = accept(b->serverFd, NULL, NULL);
        if (cfd < 0) {
            break;
        }
        WidgetIpc_SetNonBlocking(cfd);
        int slot = -1;
        for (int i = 0; i < XDE_WIDGET_MAX_CLIENTS; i++) {
            if (b->clients[i].fd < 0) {
                slot = i;
                break;
            }
        }
        if (slot < 0) {
            close(cfd);
            continue;
        }
        b->clients[slot].fd = cfd;
        b->clients[slot].role = XDE_WIDGET_CLIENT_APP;
        b->clients[slot].bufLen = 0;
    }
}

void XdeWidgetBroker_Poll(XdeWidgetBroker* b) {
    if (!b) {
        return;
    }
    char tmp[2048];
    for (int i = 0; i < XDE_WIDGET_MAX_CLIENTS; i++) {
        XdeWidgetBrokerClient* cl = &b->clients[i];
        if (cl->fd < 0 || !cl->buf) {
            continue;
        }
        for (;;) {
            ssize_t n = recv(cl->fd, tmp, sizeof(tmp), 0);
            if (n < 0) {
                if (errno == EAGAIN || errno == EWOULDBLOCK) {
                    break;
                }
                WidgetBroker_CloseClient(b, i);
                break;
            }
            if (n == 0) {
                WidgetBroker_CloseClient(b, i);
                break;
            }
            for (ssize_t offset = 0; offset < n && cl->fd >= 0; ++offset) {
                if (XdeLineBuffer_Push(cl->buf, cl->bufCap, &cl->bufLen, tmp[offset])) {
                    WidgetBroker_HandleLine(b, i, cl->buf);
                }
            }
            if (cl->fd < 0) {
                break;
            }
        }
    }
}

void XdeWidgetLink_Init(XdeWidgetLink* link, const char* hostTarget) {
    if (!link) {
        return;
    }
    memset(link, 0, sizeof(*link));
    link->fd = -1;
    link->bufCap = XDE_WIDGET_LINE_BUF;
    link->buf = malloc((size_t)link->bufCap);
    snprintf(link->hostTarget, sizeof(link->hostTarget), "%s", hostTarget ? hostTarget : "desktop");
    XdeWidgetIpc_GetSocketPath(link->socketPath, sizeof(link->socketPath));
}

void XdeWidgetLink_Destroy(XdeWidgetLink* link) {
    if (!link) {
        return;
    }
    if (link->fd >= 0) {
        close(link->fd);
        link->fd = -1;
    }
    free(link->buf);
    link->buf = NULL;
    link->bufLen = 0;
}

bool XdeWidgetLink_EnsureConnected(XdeWidgetLink* link) {
    if (!link) {
        return false;
    }
    if (link->fd >= 0) {
        return true;
    }
    unsigned long long now = WidgetIpc_NowMs();
    if (link->lastConnectAttemptMs != 0 && (now - link->lastConnectAttemptMs) < 500ULL) {
        return false;
    }
    link->lastConnectAttemptMs = now;

    if (!link->socketPath[0]) {
        XdeWidgetIpc_GetSocketPath(link->socketPath, sizeof(link->socketPath));
    }
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) {
        return false;
    }

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", link->socketPath);
    if (connect(fd, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
        close(fd);
        return false;
    }

    WidgetIpc_SetNonBlocking(fd);
    link->fd = fd;
    link->bufLen = 0;

    cJSON* reg = cJSON_CreateObject();
    if (reg) {
        cJSON_AddStringToObject(reg, "op", "register_host");
        cJSON_AddStringToObject(reg, "target", link->hostTarget);
        WidgetIpc_SendJsonLine(link->fd, reg);
        cJSON_Delete(reg);
    }
    return true;
}

bool XdeWidgetLink_SendJson(XdeWidgetLink* link, const cJSON* obj) {
    if (!link || !obj || !XdeWidgetLink_EnsureConnected(link)) {
        return false;
    }
    if (WidgetIpc_SendJsonLine(link->fd, obj)) {
        return true;
    }
    close(link->fd);
    link->fd = -1;
    link->bufLen = 0;
    return false;
}

bool XdeWidgetLink_SendEvent(XdeWidgetLink* link, const char* widgetId, const char* eventName, const char* controlId,
                             const cJSON* valueOpt) {
    if (!link || !widgetId || !eventName) {
        return false;
    }
    cJSON* ev = cJSON_CreateObject();
    if (!ev) {
        return false;
    }
    cJSON_AddStringToObject(ev, "op", "event");
    cJSON_AddStringToObject(ev, "id", widgetId);
    cJSON_AddStringToObject(ev, "event", eventName);
    if (controlId && controlId[0]) {
        cJSON_AddStringToObject(ev, "control", controlId);
    }
    if (valueOpt) {
        cJSON_AddItemToObject(ev, "value", cJSON_Duplicate(valueOpt, 1));
    }
    bool ok = XdeWidgetLink_SendJson(link, ev);
    cJSON_Delete(ev);
    return ok;
}

bool XdeWidgetLink_Poll(XdeWidgetLink* link, XdeWidgetLinkMsgFn onMsg, void* userdata) {
    if (!link || !link->buf || !XdeWidgetLink_EnsureConnected(link)) {
        return false;
    }
    bool any = false;
    char tmp[2048];
    while (link->fd >= 0) {
        ssize_t n = recv(link->fd, tmp, sizeof(tmp), 0);
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                break;
            }
            close(link->fd);
            link->fd = -1;
            link->bufLen = 0;
            break;
        }
        if (n == 0) {
            close(link->fd);
            link->fd = -1;
            link->bufLen = 0;
            break;
        }
        for (ssize_t offset = 0; offset < n && link->fd >= 0; ++offset) {
            if (XdeLineBuffer_Push(link->buf, link->bufCap, &link->bufLen, tmp[offset])) {
                cJSON* obj = cJSON_Parse(link->buf);
                if (obj) {
                    if (onMsg) {
                        onMsg(link->buf, obj, userdata);
                    }
                    cJSON_Delete(obj);
                    any = true;
                }
            }
        }
    }
    return any;
}
