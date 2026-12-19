#ifndef UI_SETTINGS_BACKEND_UTIL_H
#define UI_SETTINGS_BACKEND_UTIL_H

#include "../../common/xde_system_theme.h"
#include "../../common/xde_spawn.h"
#include <SDL3/SDL.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

static inline bool BackendUtil_RunCapture(const char* const* args, char* out, size_t outSize, int* outExit) {
    if (out && outSize > 0) {
        out[0] = '\0';
    }
    if (outExit) {
        *outExit = -1;
    }

    SDL_PropertiesID props = SDL_CreateProperties();
    if (props == 0) {
        return false;
    }
    SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, (void*)args);
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDIN_NUMBER, SDL_PROCESS_STDIO_NULL);
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_APP);
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDERR_NUMBER, SDL_PROCESS_STDIO_NULL);

    SDL_Process* proc = SDL_CreateProcessWithProperties(props);
    SDL_DestroyProperties(props);
    if (!proc) {
        return false;
    }

    size_t sz = 0;
    int code = -1;
    void* data = SDL_ReadProcess(proc, &sz, &code);
    SDL_DestroyProcess(proc);
    if (outExit) {
        *outExit = code;
    }
    if (data && out && outSize > 0) {
        size_t copy = sz < outSize - 1 ? sz : outSize - 1;
        memcpy(out, data, copy);
        out[copy] = '\0';
    }
    if (data) {
        SDL_free(data);
    }
    return code == 0;
}

static inline void BackendUtil_RunDetached(const char* const* args) {
    if (XdeSpawn_Detach() == 0) {
        execvp(args[0], (char* const*)args);
        _exit(127);
    }
}

static inline void BackendUtil_GetHome(char* out, size_t outSize) {
    const char* home = getenv("HOME");
    if (home && home[0]) {
        snprintf(out, outSize, "%s", home);
    } else {
        snprintf(out, outSize, "/tmp");
    }
}

static inline void BackendUtil_GetConfigDir(char* out, size_t outSize) {
    const char* xdg = getenv("XDG_CONFIG_HOME");
    if (xdg && xdg[0]) {
        snprintf(out, outSize, "%s", xdg);
        return;
    }
    char home[512];
    BackendUtil_GetHome(home, sizeof(home));
    snprintf(out, outSize, "%s/.config", home);
}

static inline void BackendUtil_EnsureParentDir(const char* path) {
    char tmp[768];
    snprintf(tmp, sizeof(tmp), "%s", path);
    for (char* p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            mkdir(tmp, 0755);
            *p = '/';
        }
    }
}

static inline bool BackendUtil_ReadLine(const char* path, char* out, size_t outSize) {
    FILE* f = fopen(path, "r");
    if (!f) {
        return false;
    }
    bool ok = fgets(out, (int)outSize, f) != NULL;
    fclose(f);
    if (!ok) {
        return false;
    }
    size_t len = strlen(out);
    while (len > 0 && (out[len - 1] == '\n' || out[len - 1] == '\r')) {
        out[--len] = '\0';
    }
    return true;
}

static inline void BackendUtil_TrimRight(char* s) {
    size_t len = strlen(s);
    while (len > 0 && (s[len - 1] == '\n' || s[len - 1] == '\r' || s[len - 1] == ' ' || s[len - 1] == '\t')) {
        s[--len] = '\0';
    }
}

#endif
