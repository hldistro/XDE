#include "blur.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static GLuint compile_shader(GLenum type, const char* source) {
    GLuint shader = glCreateShader(type);
    glShaderSource(shader, 1, &source, NULL);
    glCompileShader(shader);

    GLint ok = GL_FALSE;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[1024];
        GLsizei len = 0;
        glGetShaderInfoLog(shader, sizeof(log), &len, log);
        fprintf(stderr, "[vane-blur] Shader compilation error: %.*s\n", len, log);
        glDeleteShader(shader);
        return 0;
    }
    return shader;
}

static GLuint create_program(const char* vs_src, const char* fs_src) {
    GLuint vs = compile_shader(GL_VERTEX_SHADER, vs_src);
    if (!vs)
        return 0;

    GLuint fs = compile_shader(GL_FRAGMENT_SHADER, fs_src);
    if (!fs) {
        glDeleteShader(vs);
        return 0;
    }

    GLuint prog = glCreateProgram();
    glAttachShader(prog, vs);
    glAttachShader(prog, fs);
    glBindAttribLocation(prog, 0, "a_pos");
    glBindAttribLocation(prog, 1, "a_uv");
    glLinkProgram(prog);

    glDeleteShader(vs);
    glDeleteShader(fs);

    GLint ok = GL_FALSE;
    glGetProgramiv(prog, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[1024];
        GLsizei len = 0;
        glGetProgramInfoLog(prog, sizeof(log), &len, log);
        fprintf(stderr, "[vane-blur] Shader program link failed: %.*s\n", len, log);
        glDeleteProgram(prog);
        return 0;
    }

    return prog;
}



static const char* vs_src = "#version 130\n"
                            "in vec2 a_pos;\n"
                            "in vec2 a_uv;\n"
                            "uniform vec2 u_src_uv_min;\n"
                            "uniform vec2 u_src_uv_max;\n"
                            "out vec2 v_uv;\n"
                            "void main(void) {\n"
                            "    v_uv = mix(u_src_uv_min, u_src_uv_max, a_uv);\n"
                            "    gl_Position = vec4(a_pos, 0.0, 1.0);\n"
                            "}\n";

static const char* fs_gaussian_src = "#version 130\n"
                                     "uniform sampler2D u_tex;\n"
                                     "uniform vec2 u_direction;\n"
                                     "uniform vec2 u_tex_size;\n"
                                     "uniform vec2 u_clamp_max;\n"
                                     "uniform int u_radius;\n"
                                     "uniform float u_weights[65];\n"
                                     "in vec2 v_uv;\n"
                                     "out vec4 frag_color;\n"
                                     "\n"
                                     "void main(void) {\n"
                                     "    vec2 step = u_direction / u_tex_size;\n"
                                     "    vec4 sum = vec4(0.0);\n"
                                     "    int r = u_radius;\n"
                                     "    for (int i = -r; i <= r; ++i) {\n"
                                     "        float weight = u_weights[i + r];\n"
                                     "        vec2 uv = v_uv + float(i) * step;\n"
                                     "        sum += texture(u_tex, clamp(uv, vec2(0.0), u_clamp_max)) * weight;\n"
                                     "    }\n"
                                     "    frag_color = sum;\n"
                                     "}\n";

static const char* fs_box_src = "#version 130\n"
                                "uniform sampler2D u_tex;\n"
                                "uniform vec2 u_direction;\n"
                                "uniform vec2 u_tex_size;\n"
                                "uniform vec2 u_clamp_max;\n"
                                "uniform int u_radius;\n"
                                "in vec2 v_uv;\n"
                                "out vec4 frag_color;\n"
                                "\n"
                                "void main(void) {\n"
                                "    vec2 step = u_direction / u_tex_size;\n"
                                "    vec4 sum = vec4(0.0);\n"
                                "    int r = u_radius;\n"
                                "    for (int i = -r; i <= r; ++i) {\n"
                                "        vec2 uv = v_uv + float(i) * step;\n"
                                "        sum += texture(u_tex, clamp(uv, vec2(0.0), u_clamp_max));\n"
                                "    }\n"
                                "    frag_color = sum / float(2 * r + 1);\n"
                                "}\n";

static const char* fs_kawase_down_src =
    "#version 130\n"
    "uniform sampler2D u_tex;\n"
    "uniform vec2 u_tex_size;\n"
    "uniform float u_offset;\n"
    "uniform vec2 u_uv_min;\n"
    "uniform vec2 u_uv_max;\n"
    "in vec2 v_uv;\n"
    "out vec4 frag_color;\n"
    "\n"
    "void main(void) {\n"
    "    vec2 halfpixel = (1.0 / u_tex_size) * 0.5 * u_offset;\n"
    "    vec2 uv = v_uv;\n"
    "    vec4 sum = texture(u_tex, clamp(uv, u_uv_min, u_uv_max)) * 4.0;\n"
    "    sum += texture(u_tex, clamp(uv - halfpixel, u_uv_min, u_uv_max));\n"
    "    sum += texture(u_tex, clamp(uv + vec2(halfpixel.x, -halfpixel.y), u_uv_min, u_uv_max));\n"
    "    sum += texture(u_tex, clamp(uv + vec2(-halfpixel.x, halfpixel.y), u_uv_min, u_uv_max));\n"
    "    sum += texture(u_tex, clamp(uv + halfpixel, u_uv_min, u_uv_max));\n"
    "    frag_color = sum * 0.125;\n"
    "}\n";

static const char* fs_kawase_up_src =
    "#version 130\n"
    "uniform sampler2D u_tex;\n"
    "uniform vec2 u_tex_size;\n"
    "uniform float u_offset;\n"
    "uniform vec2 u_uv_min;\n"
    "uniform vec2 u_uv_max;\n"
    "in vec2 v_uv;\n"
    "out vec4 frag_color;\n"
    "\n"
    "void main(void) {\n"
    "    vec2 halfpixel = (1.0 / u_tex_size) * 0.5 * u_offset;\n"
    "    vec2 uv = v_uv;\n"
    "    vec4 sum = vec4(0.0);\n"
    "    sum += texture(u_tex, clamp(uv + vec2(-halfpixel.x * 2.0, -halfpixel.y * 2.0), u_uv_min, u_uv_max));\n"
    "    sum += texture(u_tex, clamp(uv + vec2( halfpixel.x * 2.0, -halfpixel.y * 2.0), u_uv_min, u_uv_max));\n"
    "    sum += texture(u_tex, clamp(uv + vec2(-halfpixel.x * 2.0,  halfpixel.y * 2.0), u_uv_min, u_uv_max));\n"
    "    sum += texture(u_tex, clamp(uv + vec2( halfpixel.x * 2.0,  halfpixel.y * 2.0), u_uv_min, u_uv_max));\n"
    "    sum += texture(u_tex, clamp(uv + vec2(-halfpixel.x * 2.0, 0.0), u_uv_min, u_uv_max)) * 2.0;\n"
    "    sum += texture(u_tex, clamp(uv + vec2( halfpixel.x * 2.0, 0.0), u_uv_min, u_uv_max)) * 2.0;\n"
    "    sum += texture(u_tex, clamp(uv + vec2(0.0, -halfpixel.y * 2.0), u_uv_min, u_uv_max)) * 2.0;\n"
    "    sum += texture(u_tex, clamp(uv + vec2(0.0,  halfpixel.y * 2.0), u_uv_min, u_uv_max)) * 2.0;\n"
    "    frag_color = sum * (1.0 / 12.0);\n"
    "}\n";



static void ensure_pingpong_fbo_size(vane_blur_t* blur, int width, int height) {
    if (width <= blur->tex_width && height <= blur->tex_height)
        return;
    int new_w = width > blur->tex_width ? width : blur->tex_width;
    int new_h = height > blur->tex_height ? height : blur->tex_height;
    blur->tex_width = new_w;
    blur->tex_height = new_h;

    for (int i = 0; i < 2; ++i) {
        glBindTexture(GL_TEXTURE_2D, blur->texture[i]);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, new_w, new_h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    }
}

static void ensure_kawase_pyramid_size(vane_blur_t* blur, int width, int height, int iterations) {
    int cur_w = width;
    int cur_h = height;
    for (int i = 0; i <= iterations && i < VANE_KAWASE_MAX_LEVELS; ++i) {
        if (cur_w > blur->kawase_w[i] || cur_h > blur->kawase_h[i]) {
            int new_w = cur_w > blur->kawase_w[i] ? cur_w : blur->kawase_w[i];
            int new_h = cur_h > blur->kawase_h[i] ? cur_h : blur->kawase_h[i];
            blur->kawase_w[i] = new_w;
            blur->kawase_h[i] = new_h;
            glBindTexture(GL_TEXTURE_2D, blur->kawase_tex[i]);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, new_w, new_h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
        }
        cur_w = (cur_w > 1) ? (cur_w >> 1) : 1;
        cur_h = (cur_h > 1) ? (cur_h >> 1) : 1;
    }
}



bool vane_blur_init(vane_blur_t* blur, int screen_width, int screen_height) {
    memset(blur, 0, sizeof(*blur));
    blur->screen_width = screen_width;
    blur->screen_height = screen_height;

    
    blur->config.method = VANE_BLUR_METHOD_DUAL_KAWASE;
    blur->config.radius = 12;
    blur->config.deviation = 6.0f;
    blur->config.downsample = 1;
    blur->config.passes = 1;
    blur->config.strength = 5;
    blur->config.iterations = 3;
    blur->config.offset = 2.0f;

    
    blur->gaussian_prog = create_program(vs_src, fs_gaussian_src);
    if (!blur->gaussian_prog) {
        vane_blur_destroy(blur);
        return false;
    }
    blur->u_gauss_direction = glGetUniformLocation(blur->gaussian_prog, "u_direction");
    blur->u_gauss_tex = glGetUniformLocation(blur->gaussian_prog, "u_tex");
    blur->u_gauss_tex_size = glGetUniformLocation(blur->gaussian_prog, "u_tex_size");
    blur->u_gauss_clamp_max = glGetUniformLocation(blur->gaussian_prog, "u_clamp_max");
    blur->u_gauss_src_uv_min = glGetUniformLocation(blur->gaussian_prog, "u_src_uv_min");
    blur->u_gauss_src_uv_max = glGetUniformLocation(blur->gaussian_prog, "u_src_uv_max");
    blur->u_gauss_radius = glGetUniformLocation(blur->gaussian_prog, "u_radius");
    blur->u_gauss_weights = glGetUniformLocation(blur->gaussian_prog, "u_weights");
    blur->shader_prog = blur->gaussian_prog;

    
    blur->box_prog = create_program(vs_src, fs_box_src);
    if (!blur->box_prog) {
        vane_blur_destroy(blur);
        return false;
    }
    blur->u_box_direction = glGetUniformLocation(blur->box_prog, "u_direction");
    blur->u_box_tex = glGetUniformLocation(blur->box_prog, "u_tex");
    blur->u_box_tex_size = glGetUniformLocation(blur->box_prog, "u_tex_size");
    blur->u_box_clamp_max = glGetUniformLocation(blur->box_prog, "u_clamp_max");
    blur->u_box_src_uv_min = glGetUniformLocation(blur->box_prog, "u_src_uv_min");
    blur->u_box_src_uv_max = glGetUniformLocation(blur->box_prog, "u_src_uv_max");
    blur->u_box_radius = glGetUniformLocation(blur->box_prog, "u_radius");

    
    blur->kawase_down_prog = create_program(vs_src, fs_kawase_down_src);
    if (!blur->kawase_down_prog) {
        vane_blur_destroy(blur);
        return false;
    }
    blur->u_kdown_tex = glGetUniformLocation(blur->kawase_down_prog, "u_tex");
    blur->u_kdown_tex_size = glGetUniformLocation(blur->kawase_down_prog, "u_tex_size");
    blur->u_kdown_offset = glGetUniformLocation(blur->kawase_down_prog, "u_offset");
    blur->u_kdown_uv_min = glGetUniformLocation(blur->kawase_down_prog, "u_uv_min");
    blur->u_kdown_uv_max = glGetUniformLocation(blur->kawase_down_prog, "u_uv_max");
    blur->u_kdown_src_uv_min = glGetUniformLocation(blur->kawase_down_prog, "u_src_uv_min");
    blur->u_kdown_src_uv_max = glGetUniformLocation(blur->kawase_down_prog, "u_src_uv_max");

    blur->kawase_up_prog = create_program(vs_src, fs_kawase_up_src);
    if (!blur->kawase_up_prog) {
        vane_blur_destroy(blur);
        return false;
    }
    blur->u_kup_tex = glGetUniformLocation(blur->kawase_up_prog, "u_tex");
    blur->u_kup_tex_size = glGetUniformLocation(blur->kawase_up_prog, "u_tex_size");
    blur->u_kup_offset = glGetUniformLocation(blur->kawase_up_prog, "u_offset");
    blur->u_kup_uv_min = glGetUniformLocation(blur->kawase_up_prog, "u_uv_min");
    blur->u_kup_uv_max = glGetUniformLocation(blur->kawase_up_prog, "u_uv_max");
    blur->u_kup_src_uv_min = glGetUniformLocation(blur->kawase_up_prog, "u_src_uv_min");
    blur->u_kup_src_uv_max = glGetUniformLocation(blur->kawase_up_prog, "u_src_uv_max");

    
    glGenFramebuffers(2, blur->fbo);
    glGenTextures(2, blur->texture);
    for (int i = 0; i < 2; ++i) {
        glBindTexture(GL_TEXTURE_2D, blur->texture[i]);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

        glBindFramebuffer(GL_FRAMEBUFFER, blur->fbo[i]);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, blur->texture[i], 0);
    }

    
    glGenFramebuffers(VANE_KAWASE_MAX_LEVELS, blur->kawase_fbo);
    glGenTextures(VANE_KAWASE_MAX_LEVELS, blur->kawase_tex);
    for (int i = 0; i < VANE_KAWASE_MAX_LEVELS; ++i) {
        glBindTexture(GL_TEXTURE_2D, blur->kawase_tex[i]);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

        glBindFramebuffer(GL_FRAMEBUFFER, blur->kawase_fbo[i]);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, blur->kawase_tex[i], 0);
    }

    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glBindTexture(GL_TEXTURE_2D, 0);

    
    static const float quad_data[] = {
        
        -1.0f, -1.0f, 0.0f, 0.0f, 1.0f, -1.0f, 1.0f, 0.0f, -1.0f, 1.0f, 0.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f,
    };

    glGenVertexArrays(1, &blur->vao);
    glGenBuffers(1, &blur->vbo);

    glBindVertexArray(blur->vao);
    glBindBuffer(GL_ARRAY_BUFFER, blur->vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(quad_data), quad_data, GL_STATIC_DRAW);

    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), (void*)0);

    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), (void*)(2 * sizeof(float)));

    if (screen_width > 0 && screen_height > 0) {
        ensure_kawase_pyramid_size(blur, screen_width, screen_height, VANE_KAWASE_MAX_LEVELS - 1);
    }

    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindVertexArray(0);

    blur->initialized = true;
    vane_debug("[vane-blur] Blur engine initialized (dual_kawase, box, gaussian ready)\n");
    return true;
}

void vane_blur_destroy(vane_blur_t* blur) {
    if (!blur)
        return;

    if (blur->fbo[0])
        glDeleteFramebuffers(2, blur->fbo);
    if (blur->texture[0])
        glDeleteTextures(2, blur->texture);
    if (blur->kawase_fbo[0])
        glDeleteFramebuffers(VANE_KAWASE_MAX_LEVELS, blur->kawase_fbo);
    if (blur->kawase_tex[0])
        glDeleteTextures(VANE_KAWASE_MAX_LEVELS, blur->kawase_tex);

    if (blur->vao)
        glDeleteVertexArrays(1, &blur->vao);
    if (blur->vbo)
        glDeleteBuffers(1, &blur->vbo);

    if (blur->gaussian_prog)
        glDeleteProgram(blur->gaussian_prog);
    if (blur->box_prog)
        glDeleteProgram(blur->box_prog);
    if (blur->kawase_down_prog)
        glDeleteProgram(blur->kawase_down_prog);
    if (blur->kawase_up_prog)
        glDeleteProgram(blur->kawase_up_prog);

    memset(blur, 0, sizeof(*blur));
}

void vane_blur_resize(vane_blur_t* blur, int screen_width, int screen_height) {
    if (!blur || !blur->initialized)
        return;
    blur->screen_width = screen_width;
    blur->screen_height = screen_height;
    if (screen_width > 0 && screen_height > 0) {
        ensure_kawase_pyramid_size(blur, screen_width, screen_height, VANE_KAWASE_MAX_LEVELS - 1);
    }
}

void vane_blur_set_gaussian_params(vane_blur_t* blur, int radius, float deviation, int downsample) {
    if (!blur)
        return;
    blur->config.method = VANE_BLUR_METHOD_GAUSSIAN;
    blur->config.radius = radius > 0 ? radius : 15;
    blur->config.deviation = deviation > 0.01f ? deviation : 8.0f;
    blur->config.downsample = downsample > 0 ? downsample : 1;
}

void vane_blur_set_dual_kawase_params(vane_blur_t* blur, int iterations, float offset) {
    if (!blur)
        return;
    blur->config.method = VANE_BLUR_METHOD_DUAL_KAWASE;
    blur->config.iterations = iterations > 0 ? iterations : 3;
    blur->config.offset = offset > 0.01f ? offset : 2.0f;
}

void vane_blur_set_box_params(vane_blur_t* blur, int radius, int passes) {
    if (!blur)
        return;
    blur->config.method = VANE_BLUR_METHOD_BOX;
    blur->config.radius = radius > 0 ? radius : 10;
    blur->config.passes = passes > 0 ? passes : 2;
}



static void compute_kawase_clamps(int reg_x, int reg_y, int reg_w, int reg_h, int tex_w, int tex_h, float* src_min_x,
                                  float* src_min_y, float* src_max_x, float* src_max_y, float* clamp_min_x,
                                  float* clamp_min_y, float* clamp_max_x, float* clamp_max_y) {
    float inv_w = 1.0f / (float)(tex_w > 0 ? tex_w : 1);
    float inv_h = 1.0f / (float)(tex_h > 0 ? tex_h : 1);
    *src_min_x = (float)reg_x * inv_w;
    *src_min_y = (float)reg_y * inv_h;
    *src_max_x = (float)(reg_x + reg_w) * inv_w;
    *src_max_y = (float)(reg_y + reg_h) * inv_h;
    float cmin_x = *src_min_x + 0.5f * inv_w;
    float cmin_y = *src_min_y + 0.5f * inv_h;
    float cmax_x = *src_max_x - 0.5f * inv_w;
    float cmax_y = *src_max_y - 0.5f * inv_h;
    if (cmin_x > cmax_x)
        cmin_x = cmax_x = 0.5f * (*src_min_x + *src_max_x);
    if (cmin_y > cmax_y)
        cmin_y = cmax_y = 0.5f * (*src_min_y + *src_max_y);
    *clamp_min_x = cmin_x;
    *clamp_min_y = cmin_y;
    *clamp_max_x = cmax_x;
    *clamp_max_y = cmax_y;
}

static GLuint process_dual_kawase(vane_blur_t* blur, int x, int gl_y, int width, int height, GLuint scene_tex,
                                  int iterations, float* out_uv_scale_x, float* out_uv_scale_y) {
    float offset = blur->config.offset;
    if (offset <= 0.01f) {
        if (blur->config.strength > 0) {
            offset = 1.0f + (float)(blur->config.strength % 3) * 0.7f;
        } else if (blur->config.radius > 0) {
            offset = fmaxf(1.0f, (float)blur->config.radius * 0.2f);
        } else {
            offset = 2.0f;
        }
    }

    ensure_kawase_pyramid_size(blur, width, height, iterations);

    int level_w[VANE_KAWASE_MAX_LEVELS];
    int level_h[VANE_KAWASE_MAX_LEVELS];
    level_w[0] = width;
    level_h[0] = height;
    for (int i = 0; i < iterations; ++i) {
        level_w[i + 1] = (level_w[i] > 1) ? (level_w[i] >> 1) : 1;
        level_h[i + 1] = (level_h[i] > 1) ? (level_h[i] >> 1) : 1;
    }

    glBindVertexArray(blur->vao);
    glActiveTexture(GL_TEXTURE0);

    
    glUseProgram(blur->kawase_down_prog);
    glUniform1i(blur->u_kdown_tex, 0);
    glUniform1f(blur->u_kdown_offset, offset);

    for (int i = 0; i < iterations; ++i) {
        GLuint src_tex;
        int src_alloc_w, src_alloc_h;
        float smin_x, smin_y, smax_x, smax_y;
        float cmin_x, cmin_y, cmax_x, cmax_y;

        if (i == 0 && scene_tex != 0) {
            src_tex = scene_tex;
            src_alloc_w = blur->screen_width;
            src_alloc_h = blur->screen_height;
            compute_kawase_clamps(x, gl_y, width, height, src_alloc_w, src_alloc_h, &smin_x, &smin_y, &smax_x, &smax_y,
                                  &cmin_x, &cmin_y, &cmax_x, &cmax_y);
        } else {
            src_tex = blur->kawase_tex[i];
            src_alloc_w = blur->kawase_w[i];
            src_alloc_h = blur->kawase_h[i];
            compute_kawase_clamps(0, 0, level_w[i], level_h[i], src_alloc_w, src_alloc_h, &smin_x, &smin_y, &smax_x,
                                  &smax_y, &cmin_x, &cmin_y, &cmax_x, &cmax_y);
        }

        glBindFramebuffer(GL_FRAMEBUFFER, blur->kawase_fbo[i + 1]);
        glViewport(0, 0, level_w[i + 1], level_h[i + 1]);
        glUniform2f(blur->u_kdown_tex_size, (float)src_alloc_w, (float)src_alloc_h);
        glUniform2f(blur->u_kdown_src_uv_min, smin_x, smin_y);
        glUniform2f(blur->u_kdown_src_uv_max, smax_x, smax_y);
        glUniform2f(blur->u_kdown_uv_min, cmin_x, cmin_y);
        glUniform2f(blur->u_kdown_uv_max, cmax_x, cmax_y);
        glBindTexture(GL_TEXTURE_2D, src_tex);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    }

    
    glUseProgram(blur->kawase_up_prog);
    glUniform1i(blur->u_kup_tex, 0);
    glUniform1f(blur->u_kup_offset, offset);

    for (int i = iterations - 1; i >= 0; --i) {
        int src_alloc_w = blur->kawase_w[i + 1];
        int src_alloc_h = blur->kawase_h[i + 1];
        float smin_x, smin_y, smax_x, smax_y;
        float cmin_x, cmin_y, cmax_x, cmax_y;
        compute_kawase_clamps(0, 0, level_w[i + 1], level_h[i + 1], src_alloc_w, src_alloc_h, &smin_x, &smin_y, &smax_x,
                              &smax_y, &cmin_x, &cmin_y, &cmax_x, &cmax_y);

        glBindFramebuffer(GL_FRAMEBUFFER, blur->kawase_fbo[i]);
        glViewport(0, 0, level_w[i], level_h[i]);
        glUniform2f(blur->u_kup_tex_size, (float)src_alloc_w, (float)src_alloc_h);
        glUniform2f(blur->u_kup_src_uv_min, smin_x, smin_y);
        glUniform2f(blur->u_kup_src_uv_max, smax_x, smax_y);
        glUniform2f(blur->u_kup_uv_min, cmin_x, cmin_y);
        glUniform2f(blur->u_kup_uv_max, cmax_x, cmax_y);
        glBindTexture(GL_TEXTURE_2D, blur->kawase_tex[i + 1]);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    }

    if (out_uv_scale_x)
        *out_uv_scale_x = (float)width / (float)(blur->kawase_w[0] > 0 ? blur->kawase_w[0] : 1);
    if (out_uv_scale_y)
        *out_uv_scale_y = (float)height / (float)(blur->kawase_h[0] > 0 ? blur->kawase_h[0] : 1);
    return blur->kawase_tex[0];
}

static GLuint process_box(vane_blur_t* blur, int width, int height, float* out_uv_scale_x, float* out_uv_scale_y) {
    ensure_pingpong_fbo_size(blur, width, height);

    glUseProgram(blur->box_prog);
    glBindVertexArray(blur->vao);
    glActiveTexture(GL_TEXTURE0);

    int r = blur->config.radius > 0 ? blur->config.radius : 10;
    if (r > 40)
        r = 40;
    int passes = blur->config.passes > 0 ? blur->config.passes : 2;
    if (passes > 5)
        passes = 5;

    float uv_max_x = (float)width / (float)(blur->tex_width > 0 ? blur->tex_width : 1);
    float uv_max_y = (float)height / (float)(blur->tex_height > 0 ? blur->tex_height : 1);
    float clamp_max_x = ((float)width - 0.5f) / (float)(blur->tex_width > 0 ? blur->tex_width : 1);
    float clamp_max_y = ((float)height - 0.5f) / (float)(blur->tex_height > 0 ? blur->tex_height : 1);
    if (clamp_max_x < 0.0f)
        clamp_max_x = 0.0f;
    if (clamp_max_y < 0.0f)
        clamp_max_y = 0.0f;

    glUniform1i(blur->u_box_tex, 0);
    glUniform1i(blur->u_box_radius, r);
    glUniform2f(blur->u_box_tex_size, (float)blur->tex_width, (float)blur->tex_height);
    glUniform2f(blur->u_box_src_uv_min, 0.0f, 0.0f);
    glUniform2f(blur->u_box_src_uv_max, uv_max_x, uv_max_y);
    glUniform2f(blur->u_box_clamp_max, clamp_max_x, clamp_max_y);

    for (int p = 0; p < passes; ++p) {
        
        glBindFramebuffer(GL_FRAMEBUFFER, blur->fbo[1]);
        glViewport(0, 0, width, height);
        glUniform2f(blur->u_box_direction, 1.0f, 0.0f);
        glBindTexture(GL_TEXTURE_2D, blur->texture[0]);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);

        
        glBindFramebuffer(GL_FRAMEBUFFER, blur->fbo[0]);
        glViewport(0, 0, width, height);
        glUniform2f(blur->u_box_direction, 0.0f, 1.0f);
        glBindTexture(GL_TEXTURE_2D, blur->texture[1]);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    }

    if (out_uv_scale_x)
        *out_uv_scale_x = uv_max_x;
    if (out_uv_scale_y)
        *out_uv_scale_y = uv_max_y;
    return blur->texture[0];
}

static GLuint process_gaussian(vane_blur_t* blur, int width, int height, float* out_uv_scale_x, float* out_uv_scale_y) {
    ensure_pingpong_fbo_size(blur, width, height);

    glUseProgram(blur->gaussian_prog);
    glBindVertexArray(blur->vao);
    glActiveTexture(GL_TEXTURE0);

    int r = blur->config.radius > 0 ? blur->config.radius : 15;
    if (r > 30)
        r = 30;
    float sigma = blur->config.deviation > 0.01f ? blur->config.deviation : fmaxf((float)r * 0.5f, 1.0f);

    float weights[65];
    float total_w = 0.0f;
    for (int i = -r; i <= r; ++i) {
        float w = expf(-((float)(i * i)) / (2.0f * sigma * sigma));
        weights[i + r] = w;
        total_w += w;
    }
    float inv_total = 1.0f / total_w;
    for (int i = 0; i <= 2 * r; ++i) {
        weights[i] *= inv_total;
    }

    float uv_max_x = (float)width / (float)(blur->tex_width > 0 ? blur->tex_width : 1);
    float uv_max_y = (float)height / (float)(blur->tex_height > 0 ? blur->tex_height : 1);
    float clamp_max_x = ((float)width - 0.5f) / (float)(blur->tex_width > 0 ? blur->tex_width : 1);
    float clamp_max_y = ((float)height - 0.5f) / (float)(blur->tex_height > 0 ? blur->tex_height : 1);
    if (clamp_max_x < 0.0f)
        clamp_max_x = 0.0f;
    if (clamp_max_y < 0.0f)
        clamp_max_y = 0.0f;

    glUniform1i(blur->u_gauss_tex, 0);
    glUniform1i(blur->u_gauss_radius, r);
    glUniform1fv(blur->u_gauss_weights, 2 * r + 1, weights);
    glUniform2f(blur->u_gauss_tex_size, (float)blur->tex_width, (float)blur->tex_height);
    glUniform2f(blur->u_gauss_src_uv_min, 0.0f, 0.0f);
    glUniform2f(blur->u_gauss_src_uv_max, uv_max_x, uv_max_y);
    glUniform2f(blur->u_gauss_clamp_max, clamp_max_x, clamp_max_y);

    int passes = blur->config.passes > 0 ? blur->config.passes : 1;
    if (passes > 4)
        passes = 4;

    for (int p = 0; p < passes; ++p) {
        
        glBindFramebuffer(GL_FRAMEBUFFER, blur->fbo[1]);
        glViewport(0, 0, width, height);
        glUniform2f(blur->u_gauss_direction, 1.0f, 0.0f);
        glBindTexture(GL_TEXTURE_2D, blur->texture[0]);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);

        
        glBindFramebuffer(GL_FRAMEBUFFER, blur->fbo[0]);
        glViewport(0, 0, width, height);
        glUniform2f(blur->u_gauss_direction, 0.0f, 1.0f);
        glBindTexture(GL_TEXTURE_2D, blur->texture[1]);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    }

    if (out_uv_scale_x)
        *out_uv_scale_x = uv_max_x;
    if (out_uv_scale_y)
        *out_uv_scale_y = uv_max_y;
    return blur->texture[0];
}

GLuint vane_blur_process_region_ex(vane_blur_t* blur, int x, int y, int width, int height, GLuint main_fbo,
                                   GLuint scene_tex, float* out_uv_scale_x, float* out_uv_scale_y) {
    if (out_uv_scale_x)
        *out_uv_scale_x = 1.0f;
    if (out_uv_scale_y)
        *out_uv_scale_y = 1.0f;

    if (!blur || !blur->initialized || blur->config.method == VANE_BLUR_METHOD_NONE) {
        return 0;
    }
    if (width <= 0 || height <= 0)
        return 0;

    
    if (x < 0) {
        width += x;
        x = 0;
    }
    if (y < 0) {
        height += y;
        y = 0;
    }
    if (x + width > blur->screen_width)
        width = blur->screen_width - x;
    if (y + height > blur->screen_height)
        height = blur->screen_height - y;
    if (width <= 0 || height <= 0)
        return 0;

    
    int gl_y = blur->screen_height - (y + height);

    glDisable(GL_BLEND);

    GLuint result_tex = 0;

    if (blur->config.method == VANE_BLUR_METHOD_DUAL_KAWASE) {
        int iterations = blur->config.iterations;
        if (iterations <= 0) {
            if (blur->config.strength > 0) {
                iterations = 1 + blur->config.strength / 3;
            } else if (blur->config.radius > 0) {
                iterations = blur->config.radius / 4;
            } else {
                iterations = 3;
            }
        }
        if (iterations < 1)
            iterations = 1;
        if (iterations > 6)
            iterations = 6;

        ensure_kawase_pyramid_size(blur, width, height, iterations);
        if (scene_tex == 0) {
            glBindFramebuffer(GL_READ_FRAMEBUFFER, main_fbo);
            glBindTexture(GL_TEXTURE_2D, blur->kawase_tex[0]);
            glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, x, gl_y, width, height);
        }
        result_tex =
            process_dual_kawase(blur, x, gl_y, width, height, scene_tex, iterations, out_uv_scale_x, out_uv_scale_y);
    } else if (blur->config.method == VANE_BLUR_METHOD_BOX) {
        ensure_pingpong_fbo_size(blur, width, height);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, main_fbo);
        glBindTexture(GL_TEXTURE_2D, blur->texture[0]);
        glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, x, gl_y, width, height);
        result_tex = process_box(blur, width, height, out_uv_scale_x, out_uv_scale_y);
    } else if (blur->config.method == VANE_BLUR_METHOD_GAUSSIAN) {
        ensure_pingpong_fbo_size(blur, width, height);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, main_fbo);
        glBindTexture(GL_TEXTURE_2D, blur->texture[0]);
        glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, x, gl_y, width, height);
        result_tex = process_gaussian(blur, width, height, out_uv_scale_x, out_uv_scale_y);
    }

    
    glUseProgram(0);
    glBindVertexArray(0);
    glBindFramebuffer(GL_FRAMEBUFFER, main_fbo);
    glViewport(0, 0, blur->screen_width, blur->screen_height);
    glEnable(GL_BLEND);

    return result_tex;
}

GLuint vane_blur_process_region(vane_blur_t* blur, int x, int y, int width, int height, GLuint main_fbo) {
    return vane_blur_process_region_ex(blur, x, y, width, height, main_fbo, 0, NULL, NULL);
}
