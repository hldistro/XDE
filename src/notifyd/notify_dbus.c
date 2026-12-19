#define _POSIX_C_SOURCE 200809L
#include "notify_dbus.h"

#include <dbus/dbus.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define NOTIFY_DBUS_NAME "org.freedesktop.Notifications"
#define NOTIFY_DBUS_PATH "/org/freedesktop/Notifications"
#define NOTIFY_DBUS_IFACE "org.freedesktop.Notifications"

static const char *g_introspectXml =
    "<!DOCTYPE node PUBLIC \"-//freedesktop//DTD D-BUS Object Introspection 1.0//EN\"\n"
    " \"http://www.freedesktop.org/standards/dbus/1.0/introspect.dtd\">\n"
    "<node>\n"
    "<interface name='org.xde.History'><method name='List'><arg type='a(sss)' direction='out'/>"
    "</method><method name='Unread'><arg type='a(uxsssss)' direction='out'/></method>"
    "<method name='UnreadWithImages'><arg type='a(uxsssssuay)' direction='out'/></method>"
    "<method name='Visible'><arg type='b' direction='in'/></method>"
    "<method name='Activate'><arg type='u' direction='in'/></method>"
    "<method name='Read'><arg type='u' direction='in'/></method><method name='ReadAll'/><signal name='Open'/><method name='Clear'/><signal "
    "name='Changed'/></interface>"
    "  <interface name=\"org.freedesktop.DBus.Introspectable\">\n"
    "    <method name=\"Introspect\">\n"
    "      <arg name=\"xml_data\" type=\"s\" direction=\"out\"/>\n"
    "    </method>\n"
    "  </interface>\n"
    "  <interface name=\"org.freedesktop.Notifications\">\n"
    "    <method name=\"GetCapabilities\">\n"
    "      <arg name=\"capabilities\" type=\"as\" direction=\"out\"/>\n"
    "    </method>\n"
    "    <method name=\"Notify\">\n"
    "      <arg name=\"app_name\" type=\"s\" direction=\"in\"/>\n"
    "      <arg name=\"replaces_id\" type=\"u\" direction=\"in\"/>\n"
    "      <arg name=\"app_icon\" type=\"s\" direction=\"in\"/>\n"
    "      <arg name=\"summary\" type=\"s\" direction=\"in\"/>\n"
    "      <arg name=\"body\" type=\"s\" direction=\"in\"/>\n"
    "      <arg name=\"actions\" type=\"as\" direction=\"in\"/>\n"
    "      <arg name=\"hints\" type=\"a{sv}\" direction=\"in\"/>\n"
    "      <arg name=\"expire_timeout\" type=\"i\" direction=\"in\"/>\n"
    "      <arg name=\"id\" type=\"u\" direction=\"out\"/>\n"
    "    </method>\n"
    "    <method name=\"CloseNotification\">\n"
    "      <arg name=\"id\" type=\"u\" direction=\"in\"/>\n"
    "    </method>\n"
    "    <method name=\"GetServerInformation\">\n"
    "      <arg name=\"name\" type=\"s\" direction=\"out\"/>\n"
    "      <arg name=\"vendor\" type=\"s\" direction=\"out\"/>\n"
    "      <arg name=\"version\" type=\"s\" direction=\"out\"/>\n"
    "      <arg name=\"spec_version\" type=\"s\" direction=\"out\"/>\n"
    "    </method>\n"
    "    <signal name=\"NotificationClosed\">\n"
    "      <arg name=\"id\" type=\"u\"/>\n"
    "      <arg name=\"reason\" type=\"u\"/>\n"
    "    </signal>\n"
    "    <signal name=\"ActionInvoked\">\n"
    "      <arg name=\"id\" type=\"u\"/>\n"
    "      <arg name=\"action_key\" type=\"s\"/>\n"
    "    </signal>\n"
    "  </interface>\n"
    "</node>\n";

static uint64_t Notify_NowMs(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000ULL);
}

static void Notify_CopyStr(char *dst, size_t dstSize, const char *src) {
    if (!dst || dstSize == 0) {
        return;
    }
    if (!src) {
        dst[0] = '\0';
        return;
    }
    snprintf(dst, dstSize, "%s", src);
}

/* Strip basic HTML/Pango markup tags and decode common XML entities for clean rendering. */
static void Notify_StripMarkup(char *dst, size_t dstSize, const char *src) {
    if (!dst || dstSize == 0) {
        return;
    }
    if (!src) {
        dst[0] = '\0';
        return;
    }

    size_t out = 0;
    size_t i = 0;
    while (src[i] != '\0' && out + 1 < dstSize) {
        if (src[i] == '<') {
            if (strncmp(&src[i], "<br>", 4) == 0 || strncmp(&src[i], "<br/>", 5) == 0 ||
                strncmp(&src[i], "<br />", 6) == 0) {
                dst[out++] = '\n';
            }
            const char *close = strchr(&src[i], '>');
            if (close) {
                i = (size_t)(close - src) + 1;
                continue;
            }
        } else if (src[i] == '&') {
            if (strncmp(&src[i], "&amp;", 5) == 0) {
                dst[out++] = '&';
                i += 5;
                continue;
            }
            if (strncmp(&src[i], "&lt;", 4) == 0) {
                dst[out++] = '<';
                i += 4;
                continue;
            }
            if (strncmp(&src[i], "&gt;", 4) == 0) {
                dst[out++] = '>';
                i += 4;
                continue;
            }
            if (strncmp(&src[i], "&quot;", 6) == 0) {
                dst[out++] = '"';
                i += 6;
                continue;
            }
            if (strncmp(&src[i], "&apos;", 6) == 0) {
                dst[out++] = '\'';
                i += 6;
                continue;
            }
        }
        dst[out++] = src[i++];
    }
    dst[out] = '\0';
}

static void Notify_EmitClosed(NotifyDaemon *d, uint32_t id, NotifyCloseReason reason) {
    DBusConnection *conn = (DBusConnection *)d->dbusConn;
    if (!conn || id == 0) {
        return;
    }
    DBusMessage *sig = dbus_message_new_signal(NOTIFY_DBUS_PATH, NOTIFY_DBUS_IFACE, "NotificationClosed");
    if (!sig) {
        return;
    }
    dbus_uint32_t dId = id;
    dbus_uint32_t dReason = (dbus_uint32_t)reason;
    dbus_message_append_args(sig, DBUS_TYPE_UINT32, &dId, DBUS_TYPE_UINT32, &dReason, DBUS_TYPE_INVALID);
    dbus_connection_send(conn, sig, NULL);
    dbus_connection_flush(conn);
    dbus_message_unref(sig);
}

static void Notify_EmitAction(NotifyDaemon *d, uint32_t id, const char *actionKey) {
    DBusConnection *conn = (DBusConnection *)d->dbusConn;
    if (!conn || id == 0 || !actionKey) {
        return;
    }
    DBusMessage *sig = dbus_message_new_signal(NOTIFY_DBUS_PATH, NOTIFY_DBUS_IFACE, "ActionInvoked");
    if (!sig) {
        return;
    }
    dbus_uint32_t dId = id;
    dbus_message_append_args(sig, DBUS_TYPE_UINT32, &dId, DBUS_TYPE_STRING, &actionKey, DBUS_TYPE_INVALID);
    dbus_connection_send(conn, sig, NULL);
    dbus_connection_flush(conn);
    dbus_message_unref(sig);
}

static int Notify_FindById(const NotifyDaemon *d, uint32_t id) {
    if (!d || id == 0) {
        return -1;
    }
    for (int i = 0; i < d->count; i++) {
        if (d->items[i].id == id) {
            return i;
        }
    }
    return -1;
}

static void Notify_RemoveAt(NotifyDaemon *d, int index) {
    if (!d || index < 0 || index >= d->count) {
        return;
    }
    for (int i = index; i + 1 < d->count; i++) {
        d->items[i] = d->items[i + 1];
    }
    d->count--;
}

static void HistorySignal(NotifyDaemon *d, const char *name) {
    if (!d->dbusConn)
        return;
    DBusMessage *signal = dbus_message_new_signal(NOTIFY_DBUS_PATH, "org.xde.History", name);
    if (signal) {
        dbus_connection_send(d->dbusConn, signal, NULL);
        dbus_message_unref(signal);
    }
}

static void HistoryChanged(NotifyDaemon *d) { HistorySignal(d, "Changed"); }
void NotifyDbus_OpenCenter(NotifyDaemon *d) { HistorySignal(d, "Open"); }

static void Forget(NotifyDaemon *d, uint32_t id) {
    for (int i = 0; i < d->historyCount; ++i) {
        if (d->history[i].id != id)
            continue;
        --d->historyCount;
        memmove(d->history + i, d->history + i + 1, (d->historyCount - i) * sizeof(NotifyItem));
        return;
    }
}

bool NotifyDbus_CenterVisible(NotifyDaemon *d) { return d->centerUntil > Notify_NowMs(); }

static DBusHandlerResult HistoryReply(NotifyDaemon *d, DBusMessage *msg, bool clear) {
    DBusMessage *reply = dbus_message_new_method_return(msg);
    if (!reply)
        return DBUS_HANDLER_RESULT_NEED_MEMORY;
    bool images = dbus_message_is_method_call(msg, "org.xde.History", "UnreadWithImages");
    bool detailed = images || dbus_message_is_method_call(msg, "org.xde.History", "Unread");
    bool activate = dbus_message_is_method_call(msg, "org.xde.History", "Activate");
    if (dbus_message_is_method_call(msg, "org.xde.History", "Visible")) {
        dbus_bool_t visible;
        if (dbus_message_get_args(msg, NULL, DBUS_TYPE_BOOLEAN, &visible, DBUS_TYPE_INVALID))
            d->centerUntil = visible ? Notify_NowMs() + 3000 : 0;
    } else if (activate || dbus_message_is_method_call(msg, "org.xde.History", "Read")) {
        uint32_t id;
        if (dbus_message_get_args(msg, NULL, DBUS_TYPE_UINT32, &id, DBUS_TYPE_INVALID)) {
            for (int i = 0; i < d->historyCount; ++i) {
                NotifyItem *item = &d->history[i];
                if (item->id != id)
                    continue;
                if (activate && item->hasDefaultAction)
                    Notify_EmitAction(d, id, "default");
                item->viewed = true;
                break;
            }
            int idx = Notify_FindById(d, id);
            if (idx >= 0) {
                Notify_RemoveAt(d, idx);
                Notify_EmitClosed(d, id, NOTIFY_CLOSE_DISMISSED);
            }
            HistoryChanged(d);
        }
    } else if (dbus_message_is_method_call(msg, "org.xde.History", "ReadAll")) {
        bool changed = false;
        for (int i = 0; i < d->historyCount; ++i) {
            NotifyItem *item = &d->history[i];
            if (item->viewed)
                continue;
            item->viewed = true;
            int idx = Notify_FindById(d, item->id);
            if (idx >= 0) {
                Notify_RemoveAt(d, idx);
                Notify_EmitClosed(d, item->id, NOTIFY_CLOSE_DISMISSED);
            }
            changed = true;
        }
        if (changed)
            HistoryChanged(d);
    } else if (clear) {
        d->historyCount = 0;
        HistoryChanged(d);
    } else {
        DBusMessageIter root, array, row;
        dbus_message_iter_init_append(reply, &root);
        dbus_message_iter_open_container(&root, DBUS_TYPE_ARRAY,
                                         images     ? "(uxsssssuay)"
                                         : detailed ? "(uxsssss)"
                                                    : "(sss)",
                                         &array);
        for (int i = d->historyCount - 1; i >= 0; --i) {
            NotifyItem *n = &d->history[i];
            if (detailed && n->viewed)
                continue;
            const char *fields[] = {n->appName, n->summary, n->body, n->appIcon, n->imagePath};
            dbus_message_iter_open_container(&array, DBUS_TYPE_STRUCT, NULL, &row);
            if (detailed) {
                dbus_message_iter_append_basic(&row, DBUS_TYPE_UINT32, &n->id);
                dbus_message_iter_append_basic(&row, DBUS_TYPE_INT64, &n->timestamp);
            }
            for (int j = 0; j < (detailed ? 5 : 3); ++j) {
                const char *value = dbus_validate_utf8(fields[j], NULL) ? fields[j] : "";
                dbus_message_iter_append_basic(&row, DBUS_TYPE_STRING, &value);
            }
            if (images) {
                DBusMessageIter bytes;
                dbus_message_iter_append_basic(&row, DBUS_TYPE_UINT32, &n->revision);
                dbus_message_iter_open_container(&row, DBUS_TYPE_ARRAY, "y", &bytes);
                if (n->hasAvatar) {
                    const uint8_t *pixels = n->avatar;
                    dbus_message_iter_append_fixed_array(&bytes, DBUS_TYPE_BYTE, &pixels, NOTIFY_AVATAR_BYTES);
                }
                dbus_message_iter_close_container(&row, &bytes);
            }
            dbus_message_iter_close_container(&array, &row);
        }
        dbus_message_iter_close_container(&root, &array);
    }
    dbus_connection_send(d->dbusConn, reply, NULL);
    dbus_message_unref(reply);
    return DBUS_HANDLER_RESULT_HANDLED;
}

static bool Notify_HasHistoryId(const NotifyDaemon* d, uint32_t id) {
    for (int i = 0; i < d->historyCount; ++i) {
        if (d->history[i].id == id) {
            return true;
        }
    }
    return false;
}

static uint32_t Notify_InsertOrReplace(NotifyDaemon *d, uint32_t replacesId, const NotifyItem *incoming) {
    if (!d || !incoming) {
        return 0;
    }
    NotifyItem prepared = *incoming;
    prepared.timestamp = time(NULL);
    prepared.revision = ++d->revision;
    if (!prepared.appIcon[0])
        Notify_CopyStr(prepared.appIcon, sizeof prepared.appIcon,
                       prepared.desktopEntry[0] ? prepared.desktopEntry : prepared.appName);
    incoming = &prepared;
    uint32_t assignedId = replacesId;
    int existingIdx = Notify_FindById(d, replacesId);
    if (existingIdx < 0 && !Notify_HasHistoryId(d, replacesId)) {
        do {
            if (d->nextId == 0) {
                d->nextId = 1;
            }
            assignedId = d->nextId++;
        } while (Notify_FindById(d, assignedId) >= 0 || Notify_HasHistoryId(d, assignedId));
    }
    Forget(d, assignedId);
    if (!incoming->transient) {
        if (d->historyCount == sizeof(d->history) / sizeof(d->history[0]))
            Forget(d, d->history[0].id);
        NotifyItem *entry = &d->history[d->historyCount++];
        *entry = *incoming;
        entry->id = assignedId;
    }
    HistoryChanged(d);
    if (d->dndEnabled && incoming->urgency != NOTIFY_URGENCY_CRITICAL) {
        if (existingIdx >= 0)
            Notify_RemoveAt(d, existingIdx);
        return assignedId;
    }
    if (existingIdx >= 0) {
        d->items[existingIdx] = *incoming;
        d->items[existingIdx].id = assignedId;
        d->items[existingIdx].animProgress = 1.0f;
        return assignedId;
    }

    if (d->count >= NOTIFY_MAX_ITEMS) {
        Notify_EmitClosed(d, d->items[0].id, NOTIFY_CLOSE_UNDEFINED);
        Notify_RemoveAt(d, 0);
    }

    d->items[d->count] = *incoming;
    d->items[d->count].id = assignedId;
    d->count++;
    return assignedId;
}

static DBusHandlerResult Notify_HandleIntrospect(DBusConnection *conn, DBusMessage *msg) {
    DBusMessage *reply = dbus_message_new_method_return(msg);
    if (!reply) {
        return DBUS_HANDLER_RESULT_NEED_MEMORY;
    }
    dbus_message_append_args(reply, DBUS_TYPE_STRING, &g_introspectXml, DBUS_TYPE_INVALID);
    dbus_connection_send(conn, reply, NULL);
    dbus_message_unref(reply);
    return DBUS_HANDLER_RESULT_HANDLED;
}

static DBusHandlerResult Notify_HandleGetServerInfo(DBusConnection *conn, DBusMessage *msg) {
    DBusMessage *reply = dbus_message_new_method_return(msg);
    if (!reply) {
        return DBUS_HANDLER_RESULT_NEED_MEMORY;
    }
    const char *name = "xde-notifyd";
    const char *vendor = "xde";
    const char *version = "1.0";
    const char *spec = "1.2";
    dbus_message_append_args(reply, DBUS_TYPE_STRING, &name, DBUS_TYPE_STRING, &vendor, DBUS_TYPE_STRING, &version,
                             DBUS_TYPE_STRING, &spec, DBUS_TYPE_INVALID);
    dbus_connection_send(conn, reply, NULL);
    dbus_message_unref(reply);
    return DBUS_HANDLER_RESULT_HANDLED;
}

static DBusHandlerResult Notify_HandleGetCapabilities(DBusConnection *conn, DBusMessage *msg) {
    DBusMessage *reply = dbus_message_new_method_return(msg);
    if (!reply) {
        return DBUS_HANDLER_RESULT_NEED_MEMORY;
    }
    static const char *caps[] = {"body", "actions", "icon-static", "persistence"};
    DBusMessageIter iter, arr;
    dbus_message_iter_init_append(reply, &iter);
    dbus_message_iter_open_container(&iter, DBUS_TYPE_ARRAY, "s", &arr);
    for (size_t i = 0; i < sizeof(caps) / sizeof(caps[0]); i++) {
        dbus_message_iter_append_basic(&arr, DBUS_TYPE_STRING, &caps[i]);
    }
    dbus_message_iter_close_container(&iter, &arr);
    dbus_connection_send(conn, reply, NULL);
    dbus_message_unref(reply);
    return DBUS_HANDLER_RESULT_HANDLED;
}

// Copy a bounded, square RGBA thumbnail before the D-Bus message is released.
static bool Notify_DecodeAvatar(DBusMessageIter *value, uint8_t *dest) {
    char *signature = dbus_message_iter_get_signature(value);
    if (!signature)
        return false;
    bool valid = strcmp(signature, "(iiibiiay)") == 0;
    dbus_free(signature);
    if (!valid)
        return false;

    DBusMessageIter fields, bytes;
    dbus_message_iter_recurse(value, &fields);
    dbus_int32_t width, height, stride, bits, channels;
    dbus_bool_t alpha;
    void *args[] = {&width, &height, &stride, &alpha, &bits, &channels};
    for (size_t i = 0; i < sizeof(args) / sizeof(args[0]); i++) {
        dbus_message_iter_get_basic(&fields, args[i]);
        dbus_message_iter_next(&fields);
    }
    if (width <= 0 || height <= 0 || stride <= 0 || bits != 8 || channels != (alpha ? 4 : 3))
        return false;

    const uint8_t *data = NULL;
    int length = 0;
    dbus_message_iter_recurse(&fields, &bytes);
    dbus_message_iter_get_fixed_array(&bytes, &data, &length);
    // The last row may omit padding. Use wide arithmetic for untrusted dimensions.
    int64_t rowBytes = (int64_t)width * channels;
    if (!data || stride < rowBytes || (int64_t)(height - 1) * stride + rowBytes > length)
        return false;

    int side = width < height ? width : height;
    for (int y = 0; y < NOTIFY_AVATAR_SIZE; y++) {
        int sy = (height - side) / 2 + (int64_t)(2 * y + 1) * side / (2 * NOTIFY_AVATAR_SIZE);
        const uint8_t *row = data + (size_t)sy * stride;
        for (int x = 0; x < NOTIFY_AVATAR_SIZE; x++) {
            int sx = (width - side) / 2 + (int64_t)(2 * x + 1) * side / (2 * NOTIFY_AVATAR_SIZE);
            const uint8_t *src = row + (size_t)sx * channels;
            memcpy(dest, src, 3);
            dest[3] = alpha ? src[3] : 255;
            dest += 4;
        }
    }
    return true;
}

static void Notify_ParseHints(DBusMessageIter *hintsDict, NotifyItem *item) {
    int imagePriority = 0;
    DBusMessageIter entry;
    dbus_message_iter_recurse(hintsDict, &entry);
    while (dbus_message_iter_get_arg_type(&entry) == DBUS_TYPE_DICT_ENTRY) {
        DBusMessageIter kv, var;
        const char *key = NULL;
        dbus_message_iter_recurse(&entry, &kv);
        if (dbus_message_iter_get_arg_type(&kv) == DBUS_TYPE_STRING) {
            dbus_message_iter_get_basic(&kv, &key);
            if (dbus_message_iter_next(&kv) && dbus_message_iter_get_arg_type(&kv) == DBUS_TYPE_VARIANT) {
                dbus_message_iter_recurse(&kv, &var);
                int vtype = dbus_message_iter_get_arg_type(&var);
                int priority = !key                         ? 0
                               : !strcmp(key, "image-data") ? 3
                               : !strcmp(key, "image_data") ? 2
                               : !strcmp(key, "icon_data")  ? 1
                                                            : 0;
                if (priority) {
                    if (priority > imagePriority && vtype == DBUS_TYPE_STRUCT &&
                        Notify_DecodeAvatar(&var, item->avatar))
                        imagePriority = priority;
                } else if (key && strcmp(key, "urgency") == 0) {
                    if (vtype == DBUS_TYPE_BYTE) {
                        unsigned char u = 1;
                        dbus_message_iter_get_basic(&var, &u);
                        if (u <= 2) {
                            item->urgency = (NotifyUrgency)u;
                        }
                    } else if (vtype == DBUS_TYPE_INT32 || vtype == DBUS_TYPE_UINT32) {
                        dbus_int32_t u = 1;
                        dbus_message_iter_get_basic(&var, &u);
                        if (u >= 0 && u <= 2) {
                            item->urgency = (NotifyUrgency)u;
                        }
                    }
                } else if (key && strcmp(key, "transient") == 0 && vtype == DBUS_TYPE_BOOLEAN) {
                    dbus_bool_t transient;
                    dbus_message_iter_get_basic(&var, &transient);
                    item->transient = transient;
                } else if (key && strcmp(key, "desktop-entry") == 0 && vtype == DBUS_TYPE_STRING) {
                    const char *s = NULL;
                    dbus_message_iter_get_basic(&var, &s);
                    Notify_CopyStr(item->desktopEntry, sizeof(item->desktopEntry), s);
                } else if (key && (strcmp(key, "image-path") == 0 || strcmp(key, "image_path") == 0) &&
                           vtype == DBUS_TYPE_STRING) {
                    const char *s = NULL;
                    dbus_message_iter_get_basic(&var, &s);
                    if (s && strncmp(s, "file://", 7) == 0) {
                        s += 7;
                    }
                    Notify_CopyStr(item->imagePath, sizeof(item->imagePath), s);
                }
            }
        }
        dbus_message_iter_next(&entry);
    }
    item->hasAvatar = imagePriority > 1 || (imagePriority == 1 && !item->imagePath[0]);
}

static DBusHandlerResult Notify_HandleNotify(NotifyDaemon *d, DBusConnection *conn, DBusMessage *msg) {
    DBusMessageIter iter;
    if (!dbus_message_iter_init(msg, &iter)) {
        return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    }

    NotifyItem item;
    memset(&item, 0, sizeof(item));
    item.urgency = NOTIFY_URGENCY_NORMAL;
    item.timeoutMs = NOTIFY_DEFAULT_TIMEOUT_MS;
    item.active = true;

    const char *appName = NULL;
    dbus_uint32_t replacesId = 0;
    const char *appIcon = NULL;
    const char *summary = NULL;
    const char *body = NULL;
    dbus_int32_t expireTimeout = -1;

    if (dbus_message_iter_get_arg_type(&iter) != DBUS_TYPE_STRING)
        return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    dbus_message_iter_get_basic(&iter, &appName);
    Notify_CopyStr(item.appName, sizeof(item.appName), appName);

    if (!dbus_message_iter_next(&iter) || dbus_message_iter_get_arg_type(&iter) != DBUS_TYPE_UINT32)
        return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    dbus_message_iter_get_basic(&iter, &replacesId);

    if (!dbus_message_iter_next(&iter) || dbus_message_iter_get_arg_type(&iter) != DBUS_TYPE_STRING)
        return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    dbus_message_iter_get_basic(&iter, &appIcon);
    Notify_CopyStr(item.appIcon, sizeof(item.appIcon), appIcon);

    if (!dbus_message_iter_next(&iter) || dbus_message_iter_get_arg_type(&iter) != DBUS_TYPE_STRING)
        return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    dbus_message_iter_get_basic(&iter, &summary);
    Notify_CopyStr(item.summary, sizeof(item.summary), summary);

    if (!dbus_message_iter_next(&iter) || dbus_message_iter_get_arg_type(&iter) != DBUS_TYPE_STRING)
        return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    dbus_message_iter_get_basic(&iter, &body);
    Notify_StripMarkup(item.body, sizeof(item.body), body);

    if (dbus_message_iter_next(&iter) && dbus_message_iter_get_arg_type(&iter) == DBUS_TYPE_ARRAY) {
        DBusMessageIter actIter;
        dbus_message_iter_recurse(&iter, &actIter);
        while (dbus_message_iter_get_arg_type(&actIter) == DBUS_TYPE_STRING) {
            const char *key = NULL;
            dbus_message_iter_get_basic(&actIter, &key);
            if (!dbus_message_iter_next(&actIter) || dbus_message_iter_get_arg_type(&actIter) != DBUS_TYPE_STRING) {
                break;
            }
            const char *label = NULL;
            dbus_message_iter_get_basic(&actIter, &label);
            if (key && strcmp(key, "default") == 0) {
                item.hasDefaultAction = true;
            } else if (item.actionCount < NOTIFY_MAX_ACTIONS && key && label && label[0] != '\0') {
                Notify_CopyStr(item.actions[item.actionCount].key, sizeof(item.actions[0].key), key);
                Notify_CopyStr(item.actions[item.actionCount].label, sizeof(item.actions[0].label), label);
                item.actionCount++;
            }
            dbus_message_iter_next(&actIter);
        }
    }

    if (dbus_message_iter_next(&iter) && dbus_message_iter_get_arg_type(&iter) == DBUS_TYPE_ARRAY) {
        Notify_ParseHints(&iter, &item);
    }

    if (dbus_message_iter_next(&iter) && dbus_message_iter_get_arg_type(&iter) == DBUS_TYPE_INT32) {
        dbus_message_iter_get_basic(&iter, &expireTimeout);
    }

    if (expireTimeout == 0) {
        item.timeoutMs = 0;
    } else if (expireTimeout > 0) {
        item.timeoutMs = expireTimeout;
    } else {
        int32_t defMs = (d->defaultTimeoutMs > 0) ? d->defaultTimeoutMs : NOTIFY_DEFAULT_TIMEOUT_MS;
        item.timeoutMs = (item.urgency == NOTIFY_URGENCY_CRITICAL) ? 0 : defMs;
    }

    uint32_t outId = Notify_InsertOrReplace(d, replacesId, &item);
    DBusMessage *reply = dbus_message_new_method_return(msg);
    if (!reply) {
        return DBUS_HANDLER_RESULT_NEED_MEMORY;
    }
    dbus_uint32_t retId = outId;
    dbus_message_append_args(reply, DBUS_TYPE_UINT32, &retId, DBUS_TYPE_INVALID);
    dbus_connection_send(conn, reply, NULL);
    dbus_message_unref(reply);
    return DBUS_HANDLER_RESULT_HANDLED;
}

static DBusHandlerResult Notify_HandleClose(NotifyDaemon *d, DBusConnection *conn, DBusMessage *msg) {
    dbus_uint32_t id = 0;
    DBusError err;
    dbus_error_init(&err);
    if (!dbus_message_get_args(msg, &err, DBUS_TYPE_UINT32, &id, DBUS_TYPE_INVALID)) {
        dbus_error_free(&err);
        return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    }
    Forget(d, id);
    HistoryChanged(d);
    int idx = Notify_FindById(d, id);
    if (idx >= 0) {
        Notify_RemoveAt(d, idx);
        Notify_EmitClosed(d, id, NOTIFY_CLOSE_CALL);
    }
    DBusMessage *reply = dbus_message_new_method_return(msg);
    if (reply) {
        dbus_connection_send(conn, reply, NULL);
        dbus_message_unref(reply);
    }
    return DBUS_HANDLER_RESULT_HANDLED;
}

static DBusHandlerResult Notify_MessageHandler(DBusConnection *conn, DBusMessage *msg, void *userdata) {
    NotifyDaemon *d = (NotifyDaemon *)userdata;
    if (dbus_message_is_method_call(msg, "org.xde.History", "Visible") ||
        dbus_message_is_method_call(msg, "org.xde.History", "Activate") ||
        dbus_message_is_method_call(msg, "org.xde.History", "Read") ||
        dbus_message_is_method_call(msg, "org.xde.History", "ReadAll") ||
        dbus_message_is_method_call(msg, "org.xde.History", "UnreadWithImages") ||
        dbus_message_is_method_call(msg, "org.xde.History", "Unread"))
        return HistoryReply(d, msg, false);
    if (dbus_message_is_method_call(msg, "org.xde.History", "List"))
        return HistoryReply(d, msg, false);
    if (dbus_message_is_method_call(msg, "org.xde.History", "Clear"))
        return HistoryReply(d, msg, true);
    if (dbus_message_is_method_call(msg, "org.freedesktop.DBus.Introspectable", "Introspect")) {
        return Notify_HandleIntrospect(conn, msg);
    }
    if (dbus_message_is_method_call(msg, NOTIFY_DBUS_IFACE, "GetServerInformation")) {
        return Notify_HandleGetServerInfo(conn, msg);
    }
    if (dbus_message_is_method_call(msg, NOTIFY_DBUS_IFACE, "GetCapabilities")) {
        return Notify_HandleGetCapabilities(conn, msg);
    }
    if (dbus_message_is_method_call(msg, NOTIFY_DBUS_IFACE, "Notify")) {
        return Notify_HandleNotify(d, conn, msg);
    }
    if (dbus_message_is_method_call(msg, NOTIFY_DBUS_IFACE, "CloseNotification")) {
        return Notify_HandleClose(d, conn, msg);
    }
    return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
}

static const DBusObjectPathVTable g_notifyVTable = {
    .unregister_function = NULL,
    .message_function = Notify_MessageHandler,
};

bool NotifyDbus_Init(NotifyDaemon *d) {
    if (!d) {
        return false;
    }
    memset(d, 0, sizeof(*d));
    d->nextId = 1;

    DBusError err;
    dbus_error_init(&err);
    DBusConnection *conn = dbus_bus_get(DBUS_BUS_SESSION, &err);
    if (dbus_error_is_set(&err) || !conn) {
        fprintf(stderr, "xde-notifyd: dbus_bus_get failed: %s\n", err.message ? err.message : "unknown");
        dbus_error_free(&err);
        return false;
    }

    int ret = dbus_bus_request_name(conn, NOTIFY_DBUS_NAME,
                                    DBUS_NAME_FLAG_REPLACE_EXISTING | DBUS_NAME_FLAG_ALLOW_REPLACEMENT | DBUS_NAME_FLAG_DO_NOT_QUEUE, &err);
    if (dbus_error_is_set(&err)) {
        fprintf(stderr, "xde-notifyd: dbus_bus_request_name failed: %s\n", err.message);
        dbus_error_free(&err);
        dbus_connection_unref(conn);
        return false;
    }
    if (ret != DBUS_REQUEST_NAME_REPLY_PRIMARY_OWNER && ret != DBUS_REQUEST_NAME_REPLY_ALREADY_OWNER) {
        fprintf(stderr, "xde-notifyd: failed to acquire %s (reply=%d)\n", NOTIFY_DBUS_NAME, ret);
        dbus_connection_unref(conn);
        return false;
    }

    if (!dbus_connection_register_object_path(conn, NOTIFY_DBUS_PATH, &g_notifyVTable, d)) {
        fprintf(stderr, "xde-notifyd: failed to register D-Bus object path\n");
        if (ret == DBUS_REQUEST_NAME_REPLY_PRIMARY_OWNER) {
            dbus_bus_release_name(conn, NOTIFY_DBUS_NAME, NULL);
        }
        dbus_connection_unref(conn);
        return false;
    }

    dbus_connection_flush(conn);
    d->dbusConn = conn;
    return true;
}

void NotifyDbus_Destroy(NotifyDaemon *d) {
    if (!d) {
        return;
    }
    DBusConnection *conn = (DBusConnection *)d->dbusConn;
    if (conn) {
        dbus_connection_unregister_object_path(conn, NOTIFY_DBUS_PATH);
        dbus_bus_release_name(conn, NOTIFY_DBUS_NAME, NULL);
        dbus_connection_unref(conn);
        d->dbusConn = NULL;
    }
}

void NotifyDbus_Poll(NotifyDaemon *d) {
    if (!d || !d->dbusConn) {
        return;
    }
    DBusConnection *conn = (DBusConnection *)d->dbusConn;
    while (dbus_connection_read_write_dispatch(conn, 0)) {
        if (dbus_connection_get_dispatch_status(conn) == DBUS_DISPATCH_COMPLETE) {
            break;
        }
    }
}

void NotifyDbus_CloseItem(NotifyDaemon *d, int index, NotifyCloseReason reason) {
    if (!d || index < 0 || index >= d->count) {
        return;
    }
    uint32_t id = d->items[index].id;
    if (reason == NOTIFY_CLOSE_DISMISSED) {
        Forget(d, id);
        HistoryChanged(d);
    }
    Notify_RemoveAt(d, index);
    Notify_EmitClosed(d, id, reason);
}

void NotifyDbus_InvokeAction(NotifyDaemon *d, int index, const char *actionKey) {
    if (!d || index < 0 || index >= d->count || !actionKey) {
        return;
    }
    uint32_t id = d->items[index].id;
    Forget(d, id);
    HistoryChanged(d);
    Notify_EmitAction(d, id, actionKey);
    Notify_RemoveAt(d, index);
    Notify_EmitClosed(d, id, NOTIFY_CLOSE_DISMISSED);
}

void NotifyDbus_PushLocal(NotifyDaemon *d, const char *appName, const char *summary, const char *body,
                          NotifyUrgency urgency, int32_t timeoutMs) {
    if (!d) {
        return;
    }
    NotifyItem item;
    memset(&item, 0, sizeof(item));
    Notify_CopyStr(item.appName, sizeof(item.appName), appName ? appName : "xde");
    Notify_CopyStr(item.summary, sizeof(item.summary), summary ? summary : "Notification");
    Notify_CopyStr(item.body, sizeof(item.body), body ? body : "");
    item.urgency = urgency;
    item.timeoutMs = timeoutMs;
    item.active = true;
    Notify_InsertOrReplace(d, 0, &item);
}
