#define _POSIX_C_SOURCE 200809L
#include "core/desktop.h"
#include <stdio.h>
#include <string.h>
#include <unistd.h>

/* Entry point: initialize the desktop (WM), run the event loop, handle restart. */
int main(int argc, char** argv) {
    (void)argc;
    DesktopState desktop;
    if (!Desktop_Init(&desktop)) {
        return 1;
    }
    Desktop_Run(&desktop);
    bool restart = desktop.restartRequested;
    Desktop_Cleanup(&desktop);
    if (restart) {
        char exePath[512];
        char* origArgv0 = argv[0];
        ssize_t len = readlink("/proc/self/exe", exePath, sizeof(exePath) - 1);
        if (len > 0) {
            exePath[len] = '\0';
            static const char deletedSuffix[] = " (deleted)";
            size_t slen = sizeof(deletedSuffix) - 1;
            if ((size_t)len > slen && strcmp(exePath + (size_t)len - slen, deletedSuffix) == 0) {
                exePath[(size_t)len - slen] = '\0';
            }
            if (access(exePath, X_OK) == 0) {
                argv[0] = exePath;
            }
        }
        execvp(argv[0], argv);
        if (argv[0] != origArgv0 && origArgv0) {
            argv[0] = origArgv0;
            execvp(argv[0], argv);
        }
        perror("xde-wm: exec restart");
        return 1;
    }
    return 0;
}
