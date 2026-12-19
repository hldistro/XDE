#ifndef VANE_IPC_H
#define VANE_IPC_H

#include <stdbool.h>
#include <stdint.h>

typedef struct vane_compositor_s vane_compositor_t;

#define VANE_IPC_MAX_CLIENTS 8
#define VANE_IPC_BUFFER_SIZE 4096

typedef struct {
    int server_fd;
    int lock_fd;
    char socket_path[108];
    int client_fds[VANE_IPC_MAX_CLIENTS];
    char client_buffers[VANE_IPC_MAX_CLIENTS][VANE_IPC_BUFFER_SIZE];
    int client_buf_lens[VANE_IPC_MAX_CLIENTS];
} vane_ipc_server_t;


bool vane_ipc_server_init(vane_ipc_server_t* ipc, const char* custom_path);


void vane_ipc_server_destroy(vane_ipc_server_t* ipc);


void vane_ipc_server_poll(vane_ipc_server_t* ipc, vane_compositor_t* comp);

#endif 
