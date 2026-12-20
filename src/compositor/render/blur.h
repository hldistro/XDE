#ifndef VANE_BLUR_H
#define VANE_BLUR_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

extern bool vane_debug_mode;

#ifndef vane_debug
#define vane_debug(...)                                                                                                \
    do {                                                                                                               \
        if (vane_debug_mode) {                                                                                         \
            fprintf(stderr, __VA_ARGS__);                                                                              \
        }                                                                                                              \
    } while (0)
#endif

#define GL_GLEXT_PROTOTYPES
#include <GL/gl.h>
#include <GL/glext.h>

#define VANE_KAWASE_MAX_LEVELS 7 



typedef enum {
    VANE_BLUR_METHOD_NONE = 0,
    VANE_BLUR_METHOD_GAUSSIAN,
    VANE_BLUR_METHOD_DUAL_KAWASE,
    VANE_BLUR_METHOD_BOX,
    VANE_BLUR_METHOD_PROGRESSIVE,
    VANE_BLUR_METHOD_LIQUID_GLASS,
} vane_blur_method_t;

typedef enum {
    VANE_GLASS_PROFILE_SQUIRCLE = 0,
    VANE_GLASS_PROFILE_CIRCLE = 1,
} vane_glass_profile_t;

typedef struct {
    vane_blur_method_t method;
    int radius;
    float deviation;
    int downsample;
    int passes;
    int strength;
    int iterations;
    float offset;

    /* Progressive blur parameters */
    float prog_angle;     /* Ramp direction in degrees (0=L->R, 90=T->B) */
    float prog_start;     /* Normalized start [0..1] */
    float prog_end;       /* Normalized end [0..1] */
    float prog_sigma_min; /* Start Gaussian sigma in pixels */
    float prog_sigma_max; /* End Gaussian sigma in pixels */
    float prog_curve;     /* Exponent gamma for t^gamma */

    /* Liquid glass parameters */
    float glass_ior;        /* Refractive index (crown glass ~ 1.50) */
    float glass_thickness;  /* Bevel height H in pixels */
    float glass_bevel;      /* Curved rim width w in pixels */
    int glass_profile;      /* vane_glass_profile_t */
    float glass_dispersion; /* Cauchy spectral dispersion delta */
    float glass_frost;      /* Sub-surface linear-light Gaussian sigma (px) */
    float glass_specular;   /* Fresnel dual specular intensity */
    float glass_saturation; /* Linear-light saturation multiplier */
} vane_blur_config_t;

typedef struct {
    
    int screen_width;
    int screen_height;

    
    GLuint fbo[2];
    GLuint texture[2];
    int tex_width;
    int tex_height;

    
    GLuint kawase_fbo[VANE_KAWASE_MAX_LEVELS];
    GLuint kawase_tex[VANE_KAWASE_MAX_LEVELS];
    int kawase_w[VANE_KAWASE_MAX_LEVELS];
    int kawase_h[VANE_KAWASE_MAX_LEVELS];

    
    GLuint gaussian_prog;
    GLint u_gauss_direction; 
    GLint u_gauss_tex;       
    GLint u_gauss_tex_size;  
    GLint u_gauss_radius;    
    GLint u_gauss_weights;   

    
    GLuint box_prog;
    GLint u_box_direction; 
    GLint u_box_tex;       
    GLint u_box_tex_size;  
    GLint u_box_radius;    

    
    GLuint kawase_down_prog;
    GLint u_kdown_tex;        
    GLint u_kdown_tex_size;   
    GLint u_kdown_offset;     
    GLint u_kdown_uv_min;     
    GLint u_kdown_uv_max;     
    GLint u_kdown_src_uv_min; 
    GLint u_kdown_src_uv_max; 

    
    GLuint kawase_up_prog;
    GLint u_kup_tex;        
    GLint u_kup_tex_size;   
    GLint u_kup_offset;     
    GLint u_kup_uv_min;     
    GLint u_kup_uv_max;     
    GLint u_kup_src_uv_min; 
    GLint u_kup_src_uv_max; 

    
    GLint u_gauss_src_uv_min;
    GLint u_gauss_src_uv_max;
    GLint u_gauss_clamp_max;
    GLint u_box_src_uv_min;
    GLint u_box_src_uv_max;
    GLint u_box_clamp_max;

    
    GLuint shader_prog;

    /* Shared linear-light Gaussian scale-space pyramid (levels 1..6) */
    GLuint prog_fbo[VANE_KAWASE_MAX_LEVELS];
    GLuint prog_tex[VANE_KAWASE_MAX_LEVELS];
    int prog_w[VANE_KAWASE_MAX_LEVELS];
    int prog_h[VANE_KAWASE_MAX_LEVELS];
    GLuint prog_tmp_fbo;
    GLuint prog_tmp_tex;
    int prog_tmp_w;
    int prog_tmp_h;
    bool prog_use_fp16;

    /* Level 0 -> temp horizontal exact sRGB->Linear 7-tap downsample */
    GLuint prog_down_h0_prog;
    GLint u_ph0_tex;
    GLint u_ph0_tex_max;
    GLint u_ph0_src_rect;
    GLint u_ph0_src_uv_min;
    GLint u_ph0_src_uv_max;
    GLint u_ph0_linear_light;

    /* Linear-light separable 5-fetch (exact 7-tap) downsample */
    GLuint prog_down_sep_prog;
    GLint u_psep_tex;
    GLint u_psep_tex_size;
    GLint u_psep_dir;
    GLint u_psep_src_uv_min;
    GLint u_psep_src_uv_max;
    GLint u_psep_clamp_min;
    GLint u_psep_clamp_max;

    /* Direct progressive blur composite shader */
    GLuint progressive_prog;
    GLint u_pr_scene;
    GLint u_pr_pyr[VANE_KAWASE_MAX_LEVELS];
    GLint u_pr_pyr_valid[VANE_KAWASE_MAX_LEVELS];
    GLint u_pr_pyr_alloc[VANE_KAWASE_MAX_LEVELS];
    GLint u_pr_quad_rect;
    GLint u_pr_region_rect;
    GLint u_pr_halo_rect;
    GLint u_pr_screen_size;
    GLint u_pr_corner_radius;
    GLint u_pr_opacity;
    GLint u_pr_dir;
    GLint u_pr_start;
    GLint u_pr_end;
    GLint u_pr_sigma_min;
    GLint u_pr_sigma_max;
    GLint u_pr_curve;
    GLint u_pr_max_level;
    GLint u_pr_linear_light;

    /* Direct liquid glass shader */
    GLuint liquid_glass_prog;
    GLint u_lg_scene;
    GLint u_lg_pyr[VANE_KAWASE_MAX_LEVELS];
    GLint u_lg_pyr_valid[VANE_KAWASE_MAX_LEVELS];
    GLint u_lg_pyr_alloc[VANE_KAWASE_MAX_LEVELS];
    GLint u_lg_quad_rect;
    GLint u_lg_region_rect;
    GLint u_lg_halo_rect;
    GLint u_lg_screen_size;
    GLint u_lg_corner_radius;
    GLint u_lg_opacity;
    GLint u_lg_ior;
    GLint u_lg_thickness;
    GLint u_lg_bevel;
    GLint u_lg_profile;
    GLint u_lg_dispersion;
    GLint u_lg_frost;
    GLint u_lg_specular;
    GLint u_lg_saturation;
    GLint u_lg_frost_lo;
    GLint u_lg_frost_hi;
    GLint u_lg_frost_alpha;
    GLint u_lg_max_level;
    GLint u_lg_linear_light;

    
    GLuint vao;
    GLuint vbo;

    
    vane_blur_config_t config;
    bool initialized;
} vane_blur_t;




bool vane_blur_init(vane_blur_t* blur, int screen_width, int screen_height);


void vane_blur_destroy(vane_blur_t* blur);


void vane_blur_resize(vane_blur_t* blur, int screen_width, int screen_height);


void vane_blur_set_gaussian_params(vane_blur_t* blur, int radius, float deviation, int downsample);
void vane_blur_set_dual_kawase_params(vane_blur_t* blur, int iterations, float offset);
void vane_blur_set_box_params(vane_blur_t* blur, int radius, int passes);


GLuint vane_blur_process_region_ex(vane_blur_t* blur, int x, int y, int width, int height, GLuint main_fbo,
                                   GLuint scene_tex, float* out_uv_scale_x, float* out_uv_scale_y);

GLuint vane_blur_process_region_with_config(vane_blur_t* blur, const vane_blur_config_t* cfg, int x, int y, int width,
                                            int height, GLuint main_fbo, GLuint scene_tex, float* out_uv_scale_x,
                                            float* out_uv_scale_y);

bool vane_blur_render_region_direct(vane_blur_t* blur, const vane_blur_config_t* cfg, int reg_x, int reg_y, int reg_w,
                                    int reg_h, int clip_x, int clip_y, int clip_w, int clip_h, float corner_radius,
                                    float opacity, GLuint main_fbo, GLuint scene_tex, bool use_scissor, int scissor_x,
                                    int scissor_y, int scissor_w, int scissor_h);

GLuint vane_blur_process_region(vane_blur_t* blur, int x, int y, int width, int height, GLuint main_fbo);

#endif 
