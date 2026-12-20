

#ifndef VANE_COMPOSITOR_H
#define VANE_COMPOSITOR_H

#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include <stdbool.h>
#include <stdint.h>
#include <time.h>

static inline uint64_t monotonic_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000 + (uint64_t)ts.tv_nsec / 1000000;
}

static inline uint64_t monotonic_us(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000 + (uint64_t)ts.tv_nsec / 1000;
}


#include <xcb/composite.h>
#include <xcb/damage.h>
#include <xcb/shape.h>
#include <xcb/xcb.h>
#include <xcb/xfixes.h>


#include <X11/Xlib-xcb.h>
#include <X11/Xlib.h>


#define GL_GLEXT_PROTOTYPES
#include <GL/gl.h>
#include <GL/glext.h>
#include <GL/glx.h>
#include <GL/glxext.h>

#include "../config/config.h"
#include "../ipc/ipc.h"
#include "../profile/profile.h"
#include "../render/blur.h"


extern bool vane_debug_mode;

#define vane_debug(...)                                                                                                \
    do {                                                                                                               \
        if (vane_debug_mode) {                                                                                         \
            fprintf(stderr, __VA_ARGS__);                                                                              \
        }                                                                                                              \
    } while (0)



#define VANE_MAX_WINDOWS 512 
#define VANE_MAX_BLUR_REGIONS 8
#define VANE_TARGET_FPS 60   
#define VANE_FRAME_TIME_MS (1000 / VANE_TARGET_FPS)
#define VANE_MAX_BIND_FAILURES 3         
#define VANE_RESIZE_DEBOUNCE_US 16000ULL 

typedef struct {
    int16_t x;
    int16_t y;
    uint16_t width;
    uint16_t height;
    uint16_t corner_radius;
    vane_blur_config_t config;
} vane_blur_region_t;



typedef enum {
    VANE_ANIM_NONE = 0,
    VANE_ANIM_FADE_IN,
    VANE_ANIM_FADE_OUT,
    VANE_ANIM_SLIDE_IN,
    VANE_ANIM_SLIDE_OUT,
    VANE_ANIM_POP_CENTER_IN,
    VANE_ANIM_POP_CENTER_OUT,
} vane_anim_type_t;



struct vane_win_s {
    xcb_window_t id;                /* X11 window ID */
    xcb_pixmap_t pixmap;            /* X pixmap holding window contents */
    xcb_damage_damage_t damage_id;  /* XDamage damage region ID */

    GLXPixmap glx_pixmap;   /* GLX pixmap for texture-from-pixmap */
    GLuint texture;         /* OpenGL texture ID */
    GLenum texture_target;  /* GL texture target */
    GLenum tex_filter;      /* Texture filtering mode */
    uint16_t tex_width;     /* Texture width in pixels */
    uint16_t tex_height;    /* Texture height in pixels */
    bool texture_y_inverted;

    int16_t x, y;           /* Window position */
    uint16_t width, height; /* Window size */
    uint16_t border_width;

    uint8_t depth;          /* Window visual depth */
    xcb_visualid_t visual;  /* X visual ID */

    char win_class[64];     /* WM_CLASS class */
    char win_instance[64];  /* WM_CLASS instance */
    char win_title[128];    /* Window title */

    bool is_dock;          /* Dock/panel window */
    bool is_desktop;       /* Desktop background/icons window */
    bool is_taskbar_ui;    /* Taskbar UI window */
    bool is_notification;  /* Notification overlay window */
    bool is_panel_anchor;  /* Panel anchor window */
    bool is_floating;      /* Floating window */
    bool panel_glass_surface;
    bool force_blur;       /* Force blur behind this window */
    bool mapped;           /* Window is mapped */
    bool damaged;          /* Window needs redraw */
    bool pixmap_valid;     /* Pixmap contents are valid */
    bool pixmap_stale;     /* Pixmap needs reacquisition */
    bool texture_bound;    /* Texture is bound to GL */
    int bind_failures;     /* Consecutive texture bind failures */

    vane_anim_queue_t anim_queue;
    bool ws_out_anim;  /* Window is animating out on workspace switch */
    float anim_offset_x;
    float anim_offset_y;
    float anim_scale_x;
    float anim_scale_y;
    float target_opacity;  /* Target opacity (0-1) */
    float opacity;         /* Current opacity (0-1) */
    int corner_radius;     /* Corner rounding radius in pixels */
    bool destroying;       /* Window is being destroyed */

    float curr_x;          /* Current animated X position */
    float curr_y;          /* Current animated Y position */
    float curr_w;          /* Current animated width */
    float curr_h;          /* Current animated height */
    float geom_start_x;    /* Geometry animation start X */
    float geom_start_y;    /* Geometry animation start Y */
    float geom_start_w;    /* Geometry animation start width */
    float geom_start_h;    /* Geometry animation start height */
    int16_t target_x;      /* Target X position */
    int16_t target_y;      /* Target Y position */
    uint16_t target_w;     /* Target width */
    uint16_t target_h;     /* Target height */
    bool geom_animating;   /* Geometry animation in progress */
    uint64_t geom_anim_start_us;
    uint32_t geom_anim_duration_ms;

    uint64_t last_configure_us; /* Timestamp of last ConfigureNotify */
    bool resize_pending;   /* Resize debounce pending */

    vane_blur_region_t blur_regions[VANE_MAX_BLUR_REGIONS];
    int blur_region_count;
    int blur_owner_fd;
};




typedef GLXContext (*pfn_glXCreateContextAttribsARB)(Display*, GLXFBConfig, GLXContext, Bool, const int*);
typedef void (*pfn_glXBindTexImageEXT)(Display*, GLXDrawable, int, const int*);
typedef void (*pfn_glXReleaseTexImageEXT)(Display*, GLXDrawable, int);
typedef void (*pfn_glXSwapIntervalEXT)(Display*, GLXDrawable, int);
typedef int (*pfn_glXSwapIntervalMESA)(unsigned int);
typedef int (*pfn_glXSwapIntervalSGI)(int);



typedef struct vane_compositor_s {
    
    Display* dpy;                 /* X11 display connection */
    int xlib_screen;              /* Xlib screen number */

    
    xcb_connection_t* xcb;        /* XCB connection */
    xcb_screen_t* screen;         /* XCB screen */
    xcb_window_t root;            /* Root window */
    xcb_window_t overlay;         /* Composite overlay window */

    
    uint8_t damage_event;         /* XDamage first event number */

    
    GLXFBConfig render_fbconfig;  /* Framebuffer config for rendering */
    GLXFBConfig tex_fbconfig_24;  /* FBConfig for 24-bit textures */
    GLXFBConfig tex_fbconfig_32;  /* FBConfig for 32-bit textures */
    GLenum tex_target_24;         /* GL texture target (24-bit) */
    GLenum tex_target_32;         /* GL texture target (32-bit) */
    GLXContext glx_ctx;           /* GLX rendering context */
    GLuint scene_fbo;             /* Scene framebuffer object */
    GLuint scene_tex;             /* Scene texture */
    int scene_fbo_w;              /* Scene FBO width */
    int scene_fbo_h;              /* Scene FBO height */
    xcb_colormap_t render_colormap; /* X colormap */
    xcb_window_t render_window;   /* X window for rendering */
    GLXWindow glx_win;            /* GLX window */

    
    pfn_glXCreateContextAttribsARB CreateContextAttribsARB;  /* glXCreateContextAttribsARB function pointer */
    pfn_glXBindTexImageEXT BindTexImageEXT;            /* glXBindTexImageEXT function pointer */
    pfn_glXReleaseTexImageEXT ReleaseTexImageEXT;    /* glXReleaseTexImageEXT function pointer */
    pfn_glXSwapIntervalEXT SwapIntervalEXT;            /* glXSwapIntervalEXT function pointer */
    pfn_glXSwapIntervalMESA SwapIntervalMESA;        /* glXSwapIntervalMESA function pointer */
    pfn_glXSwapIntervalSGI SwapIntervalSGI;            /* glXSwapIntervalSGI function pointer */

    
    GLuint shader_prog;
    GLuint shader_prog_rect;
    GLuint shader_prog_simple;
    GLuint shader_prog_rect_simple;
    GLint u_projection;   
    GLint u_model;        
    GLint u_opacity;      
    GLint u_tex;          
    GLint u_size;         
    GLint u_radius;       
    GLint u_border_width; 
    GLint u_y_inverted;
    GLint u_premultiplied;
    GLint u_uv_scale;
    GLint u_projection_rect;
    GLint u_model_rect;
    GLint u_opacity_rect;
    GLint u_tex_rect;
    GLint u_tex_size_rect;
    GLint u_size_rect;
    GLint u_radius_rect;       
    GLint u_border_width_rect; 
    GLint u_y_inverted_rect;
    GLint u_premultiplied_rect;
    GLint u_projection_simple;
    GLint u_model_simple;
    GLint u_opacity_simple;
    GLint u_tex_simple;
    GLint u_y_inverted_simple;
    GLint u_premultiplied_simple;
    GLint u_projection_rect_simple;
    GLint u_model_rect_simple;
    GLint u_opacity_rect_simple;
    GLint u_tex_rect_simple;
    GLint u_size_rect_simple;
    GLint u_y_inverted_rect_simple;
    GLint u_premultiplied_rect_simple;
    GLuint vao; 
    GLuint vbo; 

    
    float projection[16];                        /* Projection matrix */

    
    xcb_atom_t atom_root_pixmap;            /* _XROOTPMAP_ID atom */
    xcb_atom_t atom_esetroot_pixmap;      /* ESETROOT_PMAP_ID atom */
    xcb_pixmap_t root_pixmap;                 /* Root window pixmap */
    GLXPixmap root_glx_pixmap;              /* GLX pixmap for root */
    GLuint root_texture;                    /* Root window texture */
    bool root_texture_bound;
    bool root_texture_y_inverted;

    
    xcb_atom_t atom_net_wm_window_type;
    xcb_atom_t atom_net_wm_window_type_dock;
    xcb_atom_t atom_net_wm_window_type_desktop;
    xcb_atom_t atom_net_wm_window_type_notification;
    xcb_atom_t atom_net_wm_window_type_dialog;
    xcb_atom_t atom_net_wm_window_type_utility;
    xcb_atom_t atom_net_wm_window_type_splash;
    xcb_atom_t atom_net_wm_state;
    xcb_atom_t atom_net_wm_state_above;
    xcb_atom_t atom_net_wm_state_modal;
    xcb_atom_t atom_net_wm_state_hidden;
    xcb_atom_t atom_i3_floating;
    xcb_atom_t atom_net_client_list_stacking;
    xcb_atom_t atom_net_active_window;
    xcb_atom_t atom_reduce_transparency;
    bool reduce_transparency;
    xcb_atom_t atom_panel_glass;
    bool panel_glass_enabled;
    xcb_atom_t atom_net_wm_name;
    xcb_atom_t atom_utf8_string;

    
    vane_win_t windows[VANE_MAX_WINDOWS]; /* Window array */
    int window_count;                     /* Number of windows */

    
    vane_blur_t blur;                     /* Blur state */

    
    vane_config_t config;                 /* Configuration */

    
    vane_ipc_server_t ipc;                /* IPC server */

    
    bool running;                         /* Main loop running */
    bool needs_redraw;                    /* Redraw requested */
    bool stacking_dirty;                  /* Stacking order needs update */
    bool vsync_active;                    /* Hardware VSync swap interval is active */
    int screen_width;                     /* Screen width in pixels */
    int screen_height;                    /* Screen height in pixels */

    
    vane_anim_queue_t last_ws_in_queue;   /* Incoming workspace switch animation */
    uint64_t last_ws_switch_ms;           /* Last workspace switch timestamp */
    uint32_t last_ws_duration_ms;         /* Workspace switch duration */

    
    xcb_window_t minimized_windows[64];   /* Minimized window IDs */
    int minimized_count;                  /* Number of minimized windows */

    
    bool profile_cli_enabled;
    bool profile_cli_verbose;
    uint32_t profile_cli_interval_ms;
    vane_profile_t profile;               /* Frame profiler state */

    
    char adapter_choice[64];              /* Selected WM adapter */
    char detected_wm[64];                 /* Detected window manager name */
    pid_t adapter_pid;                    /* Adapter process PID */
} vane_compositor_t;




bool vane_compositor_init(vane_compositor_t* comp, const char* adapter_arg, const char* custom_config);


void vane_compositor_destroy(vane_compositor_t* comp);


void vane_compositor_run(vane_compositor_t* comp);


void vane_compositor_handle_workspace_switch(vane_compositor_t* comp, const char* from, const char* to, int delta);




vane_win_t* vane_win_add(vane_compositor_t* comp, xcb_window_t id);


void vane_win_remove(vane_compositor_t* comp, xcb_window_t id);


vane_win_t* vane_win_find(vane_compositor_t* comp, xcb_window_t id);


bool vane_win_update_geometry(vane_compositor_t* comp, vane_win_t* w);


void vane_win_update_type(vane_compositor_t* comp, vane_win_t* w);


int vane_compositor_get_bottom_panel_y(const vane_compositor_t* comp, const vane_win_t* ignore);


void vane_win_acquire_pixmap(vane_compositor_t* comp, vane_win_t* w);


void vane_win_release_pixmap(vane_compositor_t* comp, vane_win_t* w);




bool vane_renderer_init(vane_compositor_t* comp);


void vane_renderer_destroy(vane_compositor_t* comp);


void vane_renderer_bind_texture(vane_compositor_t* comp, vane_win_t* w);


void vane_renderer_refresh_texture(vane_compositor_t* comp, vane_win_t* w);


void vane_renderer_release_texture(vane_compositor_t* comp, vane_win_t* w);


void vane_renderer_draw_frame(vane_compositor_t* comp);


void vane_renderer_update_projection(vane_compositor_t* comp);


void vane_renderer_enable_vsync(vane_compositor_t* comp);


void vane_compositor_update_root_pixmap(vane_compositor_t* comp);


void vane_renderer_bind_root_texture(vane_compositor_t* comp);
void vane_renderer_release_root_texture(vane_compositor_t* comp);

#endif 
