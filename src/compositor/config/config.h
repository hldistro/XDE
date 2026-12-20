#ifndef VANE_CONFIG_H
#define VANE_CONFIG_H

#include <stdbool.h>
#include <stdint.h>

typedef struct vane_compositor_s vane_compositor_t;
typedef struct vane_win_s vane_win_t;



#define VANE_MAX_ANIM_STEPS 16

typedef struct {
    uint32_t duration_ms;
    char easing[32]; 

    
    bool has_opacity;
    bool has_explicit_start_opacity;
    float start_opacity;
    float target_opacity;

    
    bool has_scale;
    bool has_explicit_start_scale;
    float start_scale_x;
    float target_scale_x;
    float start_scale_y;
    float target_scale_y;

    
    bool has_offset;
    bool has_explicit_start_offset;
    float start_offset_x;
    float target_offset_x;
    float start_offset_y;
    float target_offset_y;
} vane_anim_step_t;

typedef struct vane_anim_queue_s {
    vane_anim_step_t steps[VANE_MAX_ANIM_STEPS];
    int step_count;
    int current_step;
    uint64_t step_start_us;
    bool active;
} vane_anim_queue_t;



typedef struct {
    bool enabled;
    uint32_t duration_ms;
    char easing[32]; 
} vane_anim_cfg_t;

typedef struct {
    vane_anim_cfg_t window_open;
    vane_anim_cfg_t window_close;
    vane_anim_cfg_t window_minimize;
    vane_anim_cfg_t window_unminimize;
    vane_anim_cfg_t taskbar_open;
    vane_anim_cfg_t taskbar_close;
    vane_anim_cfg_t notification_open;
    vane_anim_cfg_t notification_close;
    vane_anim_cfg_t workspace_switch;
    vane_anim_cfg_t geometry_change;
} vane_animations_cfg_t;



typedef struct {
    bool enabled;
    char method[32]; 
    int radius;
    float deviation;
    int downsample;
    int passes;
    int strength;   
    int iterations; 
    float offset;

    float prog_angle;
    float prog_start;
    float prog_end;
    float prog_sigma_min;
    float prog_sigma_max;
    float prog_curve;

    float glass_ior;
    float glass_thickness;
    float glass_bevel;
    int glass_profile;
    float glass_dispersion;
    float glass_frost;
    float glass_specular;
    float glass_saturation;
} vane_blur_cfg_t;



#define VANE_MAX_RULES 32

typedef struct {
    char match_class[64];
    char match_title[64];
    float opacity;     
    int blur;          
    int is_dock;       
    int taskbar_slide; 
    int corner_radius; 
    int border_width;  
} vane_rule_t;



typedef struct {
    bool vsync;
    int target_fps;
    float default_opacity;
    int corner_radius;
    int border_width;
    vane_animations_cfg_t animations;
    vane_blur_cfg_t blur;

    vane_rule_t rules[VANE_MAX_RULES];
    int rule_count;

    
    bool profile_enabled;
    bool profile_verbose;
    uint32_t profile_interval_ms;

    
    void* lua_state;

    
    char config_path[512];
    char config_dir[512];
    int inotify_fd;
    int watch_wd;
    uint64_t last_modified_time;
} vane_config_t;




bool vane_config_init(vane_config_t* cfg, const char* custom_path);


void vane_config_destroy(vane_config_t* cfg);


bool vane_config_check_reload(vane_config_t* cfg, vane_compositor_t* comp);


void vane_config_apply(const vane_config_t* cfg, vane_compositor_t* comp);


void vane_anim_queue_clear(vane_anim_queue_t* q);
void vane_anim_queue_add_step(vane_anim_queue_t* q, const vane_anim_step_t* step);
void vane_anim_queue_start(vane_win_t* w, const vane_anim_queue_t* q, uint64_t now);


bool vane_config_call_window_hook(vane_config_t* cfg, vane_compositor_t* comp, vane_win_t* w, const char* hook_name,
                                  vane_anim_queue_t* out_queue);


bool vane_config_call_ws_switch_hook(vane_config_t* cfg, vane_compositor_t* comp, const char* from, const char* to,
                                     int delta, vane_anim_queue_t* out_out_queue, vane_anim_queue_t* out_in_queue);

#endif 
