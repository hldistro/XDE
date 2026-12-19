

#ifndef VANE_PROTOCOL_H
#define VANE_PROTOCOL_H

#include <stdbool.h>
#include <stdint.h>



#define VANE_IPC_MAGIC "VANE" 
#define VANE_IPC_MAGIC_LEN 4
#define VANE_IPC_VERSION 1 


#define VANE_WS_NAME_MAX 64 


#define VANE_SOCKET_PATH_ENV "VANE_SOCKET"




typedef enum {
    
    VANE_EVENT_WORKSPACE_SWITCH = 0x01, 
    VANE_EVENT_WORKSPACE_INIT = 0x02,   
    VANE_EVENT_WORKSPACE_EMPTY = 0x03,  
    VANE_EVENT_WORKSPACE_URGENT = 0x04, 
    VANE_EVENT_WORKSPACE_RENAME = 0x05, 

    
    VANE_EVENT_WINDOW_NEW = 0x10,        
    VANE_EVENT_WINDOW_CLOSE = 0x11,      
    VANE_EVENT_WINDOW_FOCUS = 0x12,      
    VANE_EVENT_WINDOW_MOVE = 0x13,       
    VANE_EVENT_WINDOW_FULLSCREEN = 0x14, 
    VANE_EVENT_WINDOW_FLOATING = 0x15,   
    VANE_EVENT_WINDOW_URGENT = 0x16,     
    VANE_EVENT_WINDOW_TITLE = 0x17,      

    
    VANE_EVENT_WM_SHUTDOWN = 0xF0, 
    VANE_EVENT_WM_RELOAD = 0xF1,   

    
    VANE_EVENT_UNKNOWN = 0xFF,
} vane_event_type_t;



typedef enum {
    VANE_DIR_UNKNOWN = 0, 
    VANE_DIR_LEFT = 1,    
    VANE_DIR_RIGHT = 2,   
    VANE_DIR_UP = 3,      
    VANE_DIR_DOWN = 4,    
} vane_direction_t;




typedef struct {
    char from[VANE_WS_NAME_MAX]; 
    char to[VANE_WS_NAME_MAX];   
    vane_direction_t direction;  
} vane_ws_switch_t;


typedef struct {
    char name[VANE_WS_NAME_MAX];     
    bool urgent;                     
    char old_name[VANE_WS_NAME_MAX]; 
} vane_ws_generic_t;


typedef struct {
    uint32_t window_id;               
    bool state;                       
    char workspace[VANE_WS_NAME_MAX]; 
} vane_window_event_t;


typedef struct {
    vane_event_type_t type; 
    uint64_t timestamp_ms;  
    union {
        vane_ws_switch_t ws_switch;   
        vane_ws_generic_t ws_generic; 
        vane_window_event_t window;   
    } data;
} vane_event_t;





#define VANE_WIRE_HEADER_SIZE 10

typedef struct __attribute__((packed)) {
    char magic[VANE_IPC_MAGIC_LEN]; 
    uint8_t version;                
    uint8_t event_type;             
    uint32_t payload_len;           
} vane_wire_header_t;

_Static_assert(sizeof(vane_wire_header_t) == VANE_WIRE_HEADER_SIZE, "wire header must be exactly 10 bytes");



#define VANE_JSON_EVENT "event"
#define VANE_JSON_TIMESTAMP "timestamp_ms"
#define VANE_JSON_FROM "from"
#define VANE_JSON_TO "to"
#define VANE_JSON_DIRECTION "direction"
#define VANE_JSON_WINDOW_ID "window_id"
#define VANE_JSON_WORKSPACE "workspace"
#define VANE_JSON_NAME "name"
#define VANE_JSON_OLD_NAME "old_name"
#define VANE_JSON_STATE "state"
#define VANE_JSON_URGENT "urgent"



static inline const char* vane_event_type_str(vane_event_type_t t) {
    switch (t) {
    case VANE_EVENT_WORKSPACE_SWITCH:
        return "workspace_switch";
    case VANE_EVENT_WORKSPACE_INIT:
        return "workspace_init";
    case VANE_EVENT_WORKSPACE_EMPTY:
        return "workspace_empty";
    case VANE_EVENT_WORKSPACE_URGENT:
        return "workspace_urgent";
    case VANE_EVENT_WORKSPACE_RENAME:
        return "workspace_rename";
    case VANE_EVENT_WINDOW_NEW:
        return "window_new";
    case VANE_EVENT_WINDOW_CLOSE:
        return "window_close";
    case VANE_EVENT_WINDOW_FOCUS:
        return "window_focus";
    case VANE_EVENT_WINDOW_MOVE:
        return "window_move";
    case VANE_EVENT_WINDOW_FULLSCREEN:
        return "window_fullscreen";
    case VANE_EVENT_WINDOW_FLOATING:
        return "window_floating";
    case VANE_EVENT_WINDOW_URGENT:
        return "window_urgent";
    case VANE_EVENT_WINDOW_TITLE:
        return "window_title";
    case VANE_EVENT_WM_SHUTDOWN:
        return "wm_shutdown";
    case VANE_EVENT_WM_RELOAD:
        return "wm_reload";
    default:
        return "unknown";
    }
}

static inline const char* vane_direction_str(vane_direction_t d) {
    switch (d) {
    case VANE_DIR_LEFT:
        return "left";
    case VANE_DIR_RIGHT:
        return "right";
    case VANE_DIR_UP:
        return "up";
    case VANE_DIR_DOWN:
        return "down";
    case VANE_DIR_UNKNOWN: 
    default:
        return "unknown";
    }
}

static inline vane_direction_t vane_direction_from_str(const char* s) {
    if (!s)
        return VANE_DIR_UNKNOWN;
    if (s[0] == 'l')
        return VANE_DIR_LEFT;
    if (s[0] == 'r')
        return VANE_DIR_RIGHT;
    if (s[0] == 'u')
        return VANE_DIR_UP;
    if (s[0] == 'd')
        return VANE_DIR_DOWN;
    return VANE_DIR_UNKNOWN;
}

#endif 
