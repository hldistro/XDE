#ifndef XDE_ATOMIC_FILE_H
#define XDE_ATOMIC_FILE_H

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

static inline FILE* XdeAtomicFile_Open(const char* path, char* temporary, size_t capacity) {
    int length = snprintf(temporary, capacity, "%s.XXXXXX", path);
    if (length < 0 || (size_t)length >= capacity) {
        return NULL;
    }
    int fd = mkstemp(temporary);
    if (fd < 0) {
        return NULL;
    }
    struct stat previous;
    if (stat(path, &previous) == 0 && fchmod(fd, previous.st_mode & 0777) != 0) {
        close(fd);
        unlink(temporary);
        return NULL;
    }
    FILE* file = fdopen(fd, "w");
    if (!file) {
        close(fd);
        unlink(temporary);
    }
    return file;
}

static inline bool XdeAtomicFile_Commit(FILE* file, const char* temporary, const char* path, bool complete) {
    bool written = !ferror(file);
    bool closed = fclose(file) == 0;
    if (complete && written && closed && rename(temporary, path) == 0) {
        return true;
    }
    unlink(temporary);
    return false;
}

#endif
