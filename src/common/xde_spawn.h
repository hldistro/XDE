#ifndef XDE_SPAWN_H
#define XDE_SPAWN_H

#include <errno.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

/* Only the grandchild returns zero. The caller reaps the intermediate child. */
static inline pid_t XdeSpawn_Detach(void) {
    pid_t pid = fork();
    if (pid != 0) {
        if (pid > 0) {
            int status;
            pid_t result;
            do {
                result = waitpid(pid, &status, 0);
            } while (result < 0 && errno == EINTR);
            if (result < 0 || !WIFEXITED(status) || WEXITSTATUS(status) != 0) {
                return -1;
            }
        }
        return pid;
    }
    if (setsid() < 0) {
        _exit(1);
    }
    pid_t child = fork();
    if (child != 0) {
        _exit(child < 0 ? 1 : 0);
    }
    return 0;
}

#endif
