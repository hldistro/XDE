#ifndef VANE_SOCKET_PATH_H
#define VANE_SOCKET_PATH_H

#include "vane_protocol.h"
#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

static inline bool vane_socket_path(char* path, size_t capacity, const char* override) {
    const char* configured = override && *override ? override : getenv(VANE_SOCKET_PATH_ENV);
    if (configured && *configured) {
        int length = snprintf(path, capacity, "%s", configured);
        return length >= 0 && (size_t)length < capacity;
    }

    char fallback[64];
    const char* runtime = getenv("XDG_RUNTIME_DIR");
    if (!runtime || !*runtime) {
        snprintf(fallback, sizeof(fallback), "/tmp/xde-runtime-%lu", (unsigned long)geteuid());
        if (mkdir(fallback, 0700) != 0 && errno != EEXIST) {
            return false;
        }
        runtime = fallback;
    }
    struct stat dir;
    if (runtime[0] != '/' || lstat(runtime, &dir) != 0 || !S_ISDIR(dir.st_mode) ||
        dir.st_uid != geteuid() || (dir.st_mode & 0077) != 0) {
        return false;
    }

    const char* display = getenv("DISPLAY");
    if (!display || !*display) {
        display = "default";
    }
    char session[48];
    size_t index = 0;
    for (; display[index] && index + 1 < sizeof(session); ++index) {
        unsigned char ch = (unsigned char)display[index];
        session[index] = (isalnum(ch) || ch == '.' || ch == ':' || ch == '-') ? (char)ch : '_';
    }
    if (display[index]) {
        return false;
    }
    session[index] = '\0';
    int length = snprintf(path, capacity, "%s/vane-%s.sock", runtime, session);
    return length >= 0 && (size_t)length < capacity;
}

#endif
