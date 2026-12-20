#include "notify.h"

#include <dbus/dbus.h>
#include <stdint.h>

bool Screenshot_SendNotification(const char* summary, const char* body) {
    if (!summary || !summary[0]) {
        return false;
    }
    const char* safeBody = body ? body : "";

    DBusError err;
    dbus_error_init(&err);
    DBusConnection* conn = dbus_bus_get(DBUS_BUS_SESSION, &err);
    if (!conn || dbus_error_is_set(&err)) {
        dbus_error_free(&err);
        return false;
    }

    DBusMessage* msg = dbus_message_new_method_call("org.freedesktop.Notifications",
                                                      "/org/freedesktop/Notifications",
                                                      "org.freedesktop.Notifications",
                                                      "Notify");
    if (!msg) {
        dbus_connection_unref(conn);
        return false;
    }

    const char* appName = "XDE Screenshot";
    const char* appIcon = "applets-screenshooter";
    dbus_uint32_t replacesId = 0;
    dbus_int32_t expireMs = 2500;

    DBusMessageIter args;
    dbus_message_iter_init_append(msg, &args);
    bool ok = dbus_message_iter_append_basic(&args, DBUS_TYPE_STRING, &appName) &&
              dbus_message_iter_append_basic(&args, DBUS_TYPE_UINT32, &replacesId) &&
              dbus_message_iter_append_basic(&args, DBUS_TYPE_STRING, &appIcon) &&
              dbus_message_iter_append_basic(&args, DBUS_TYPE_STRING, &summary) &&
              dbus_message_iter_append_basic(&args, DBUS_TYPE_STRING, &safeBody);

    DBusMessageIter actionsIter;
    DBusMessageIter hintsIter;
    if (ok && dbus_message_iter_open_container(&args, DBUS_TYPE_ARRAY, "s", &actionsIter)) {
        ok = dbus_message_iter_close_container(&args, &actionsIter);
    } else {
        ok = false;
    }
    if (ok && dbus_message_iter_open_container(&args, DBUS_TYPE_ARRAY, "{sv}", &hintsIter)) {
        ok = dbus_message_iter_close_container(&args, &hintsIter);
    } else {
        ok = false;
    }
    ok = ok && dbus_message_iter_append_basic(&args, DBUS_TYPE_INT32, &expireMs);

    bool sent = false;
    if (ok) {
        DBusMessage* reply = dbus_connection_send_with_reply_and_block(conn, msg, 300, &err);
        if (reply) {
            sent = true;
            dbus_message_unref(reply);
        }
        dbus_error_free(&err);
    }

    dbus_message_unref(msg);
    dbus_connection_unref(conn);
    return sent;
}
