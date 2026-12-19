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
} vane_blur_method_t;

typedef struct {
    vane_blur_method_t method;
    int radius;      
    float deviation; 
    int downsample;  
    int passes;      
    int strength;    
    int iterations;  
    float offset;    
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

GLuint vane_blur_process_region(vane_blur_t* blur, int x, int y, int width, int height, GLuint main_fbo);

#endif 
