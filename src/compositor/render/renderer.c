

#define _POSIX_C_SOURCE 200809L

#include "../core/compositor.h"

#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_trapped_x_error_code = 0;

static int trap_x_error(Display* dpy, XErrorEvent* err) {
    (void)dpy;
    g_trapped_x_error_code = err->error_code;
    return 0;
}

#ifndef GLX_CONTEXT_MAJOR_VERSION_ARB
#define GLX_CONTEXT_MAJOR_VERSION_ARB 0x2091
#endif
#ifndef GLX_CONTEXT_MINOR_VERSION_ARB
#define GLX_CONTEXT_MINOR_VERSION_ARB 0x2092
#endif

static void mat4_identity(float m[16]) {
    memset(m, 0, sizeof(float) * 16);
    m[0] = 1.0f;
    m[5] = 1.0f;
    m[10] = 1.0f;
    m[15] = 1.0f;
}

/*
 * Build a 4x4 model matrix for a quad at (x, y) with size (w, h).
 */
static void mat4_model(float m[16], float x, float y, float w, float h) {
    mat4_identity(m);
    m[0] = w;
    m[5] = h;
    m[12] = x;
    m[13] = y;
}

/*
 * Check whether a GLX extension string is supported by the display.
 */
static bool glx_ext_supported(Display* dpy, int screen, const char* needle) {
    const char* ext = glXQueryExtensionsString(dpy, screen);
    return ext && strstr(ext, needle) != NULL;
}

/*
 * Check whether a GLXFBConfig supports binding to a given texture target.
 */
static bool fbconfig_supports_target(Display* dpy, GLXFBConfig config, int target_bit) {
    int targets = 0;
    glXGetFBConfigAttrib(dpy, config, GLX_BIND_TO_TEXTURE_TARGETS_EXT, &targets);
    return (targets & target_bit) != 0;
}

/*
 * Choose a GLX framebuffer config with RGBA, double-buffer, 8-bit color.
 */
static GLXFBConfig choose_render_fbconfig(Display* dpy, int screen) {
    int attrs[] = {
        GLX_X_RENDERABLE,
        True,
        GLX_DRAWABLE_TYPE,
        GLX_WINDOW_BIT,
        GLX_RENDER_TYPE,
        GLX_RGBA_BIT,
        GLX_DOUBLEBUFFER,
        True,
        GLX_RED_SIZE,
        8,
        GLX_GREEN_SIZE,
        8,
        GLX_BLUE_SIZE,
        8,
        None,
    };

    int count = 0;
    GLXFBConfig* configs = glXChooseFBConfig(dpy, screen, attrs, &count);
    if (!configs || count == 0) {
        if (configs)
            XFree(configs);
        return NULL;
    }

    GLXFBConfig chosen = NULL;
    int root_depth = DefaultDepth(dpy, screen);
    VisualID root_visual = XVisualIDFromVisual(DefaultVisual(dpy, screen));
    for (int i = 0; i < count; ++i) {
        XVisualInfo* visual = glXGetVisualFromFBConfig(dpy, configs[i]);
        if (!visual)
            continue;
        if (visual->visualid == root_visual && visual->depth == root_depth) {
            chosen = configs[i];
            XFree(visual);
            break;
        }
        XFree(visual);
    }

    XFree(configs);
    return chosen;
}

static GLXFBConfig choose_texture_fbconfig(Display* dpy, int screen, int depth, int target_bit) {
    int bind = GLX_BIND_TO_TEXTURE_RGB_EXT;

    if (depth == 32) {
        bind = GLX_BIND_TO_TEXTURE_RGBA_EXT;
    }

    int strict_attrs[] = {
        GLX_X_RENDERABLE,
        True,
        GLX_DRAWABLE_TYPE,
        GLX_PIXMAP_BIT,
        GLX_RENDER_TYPE,
        GLX_RGBA_BIT,
        GLX_RED_SIZE,
        8,
        GLX_GREEN_SIZE,
        8,
        GLX_BLUE_SIZE,
        8,
        GLX_ALPHA_SIZE,
        depth == 32 ? 8 : 0,
        bind,
        True,
        GLX_BIND_TO_TEXTURE_TARGETS_EXT,
        target_bit,
        GLX_BIND_TO_MIPMAP_TEXTURE_EXT,
        False,
        None,
    };

    int count = 0;
    GLXFBConfig* configs = glXChooseFBConfig(dpy, screen, strict_attrs, &count);
    if ((!configs || count == 0) && depth == 24) {
        if (configs)
            XFree(configs);
        int relaxed_attrs[] = {
            GLX_X_RENDERABLE,
            True,
            GLX_DRAWABLE_TYPE,
            GLX_PIXMAP_BIT,
            GLX_RENDER_TYPE,
            GLX_RGBA_BIT,
            GLX_RED_SIZE,
            8,
            GLX_GREEN_SIZE,
            8,
            GLX_BLUE_SIZE,
            8,
            GLX_BIND_TO_TEXTURE_RGB_EXT,
            True,
            GLX_BIND_TO_TEXTURE_TARGETS_EXT,
            target_bit,
            None,
        };
        configs = glXChooseFBConfig(dpy, screen, relaxed_attrs, &count);
    }
    if ((!configs || count == 0) && depth == 32) {
        if (configs)
            XFree(configs);
        int relaxed_attrs[] = {
            GLX_X_RENDERABLE,
            True,
            GLX_DRAWABLE_TYPE,
            GLX_PIXMAP_BIT,
            GLX_RENDER_TYPE,
            GLX_RGBA_BIT,
            GLX_RED_SIZE,
            8,
            GLX_GREEN_SIZE,
            8,
            GLX_BLUE_SIZE,
            8,
            GLX_ALPHA_SIZE,
            8,
            GLX_BIND_TO_TEXTURE_RGBA_EXT,
            True,
            GLX_BIND_TO_TEXTURE_TARGETS_EXT,
            target_bit,
            None,
        };
        configs = glXChooseFBConfig(dpy, screen, relaxed_attrs, &count);
    }
    if (!configs || count == 0) {
        if (configs)
            XFree(configs);
        return NULL;
    }

    GLXFBConfig chosen = NULL;
    int chosen_visual_depth = -1;
    VisualID chosen_visual = 0;
    for (int i = 0; i < count; ++i) {
        XVisualInfo* visual = glXGetVisualFromFBConfig(dpy, configs[i]);
        if (!visual)
            continue;

        bool target_ok = fbconfig_supports_target(dpy, configs[i], target_bit);
        if (visual->depth == depth && target_ok) {
            
            if (depth == 32 && visual->visualid < 0x80) {
                XFree(visual);
                continue;
            }
            chosen = configs[i];
            chosen_visual_depth = visual->depth;
            chosen_visual = visual->visualid;
            XFree(visual);
            break;
        }
        XFree(visual);
    }
    if (!chosen && count > 0) {
        chosen = configs[0];
        XVisualInfo* visual = glXGetVisualFromFBConfig(dpy, chosen);
        if (visual) {
            chosen_visual_depth = visual->depth;
            chosen_visual = visual->visualid;
            XFree(visual);
        }
    }
    XFree(configs);
    if (chosen) {
        fprintf(stderr, "[vane] TFP FBConfig depth=%d target=%s visual=0x%lx\n", chosen_visual_depth,
                target_bit == GLX_TEXTURE_RECTANGLE_BIT_EXT ? "rect" : "2d", chosen_visual);
    }
    return chosen;
}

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
        fprintf(stderr, "[vane] Shader compile failed: %.*s\n", len, log);
        glDeleteShader(shader);
        return 0;
    }
    return shader;
}

static bool link_shader_program(GLuint* program, GLint* u_projection, GLint* u_model, GLint* u_opacity, GLint* u_tex,
                                GLint* u_tex_size, GLint* u_size, GLint* u_radius, GLint* u_border_width,
                                GLint* u_y_inverted, GLint* u_premultiplied, const char* fs) {
    static const char* vs = "#version 130\n"
                            "in vec2 a_pos;\n"
                            "in vec2 a_uv;\n"
                            "uniform mat4 u_projection;\n"
                            "uniform mat4 u_model;\n"
                            "out vec2 v_uv;\n"
                            "void main(void) {\n"
                            "    gl_Position = u_projection * u_model * vec4(a_pos, 0.0, 1.0);\n"
                            "    v_uv = a_uv;\n"
                            "}\n";

    GLuint vert = compile_shader(GL_VERTEX_SHADER, vs);
    GLuint frag = compile_shader(GL_FRAGMENT_SHADER, fs);
    if (!vert || !frag) {
        if (vert)
            glDeleteShader(vert);
        if (frag)
            glDeleteShader(frag);
        return false;
    }

    *program = glCreateProgram();
    glAttachShader(*program, vert);
    glAttachShader(*program, frag);
    glBindAttribLocation(*program, 0, "a_pos");
    glBindAttribLocation(*program, 1, "a_uv");
    glLinkProgram(*program);

    glDeleteShader(vert);
    glDeleteShader(frag);

    GLint ok = GL_FALSE;
    glGetProgramiv(*program, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[1024];
        GLsizei len = 0;
        glGetProgramInfoLog(*program, sizeof(log), &len, log);
        fprintf(stderr, "[vane] Shader link failed: %.*s\n", len, log);
        return false;
    }

    *u_projection = glGetUniformLocation(*program, "u_projection");
    *u_model = glGetUniformLocation(*program, "u_model");
    *u_opacity = glGetUniformLocation(*program, "u_opacity");
    *u_tex = glGetUniformLocation(*program, "u_tex");
    if (u_tex_size)
        *u_tex_size = glGetUniformLocation(*program, "u_tex_size");
    if (u_size)
        *u_size = glGetUniformLocation(*program, "u_size");
    if (u_radius)
        *u_radius = glGetUniformLocation(*program, "u_radius");
    if (u_border_width)
        *u_border_width = glGetUniformLocation(*program, "u_border_width");
    *u_y_inverted = glGetUniformLocation(*program, "u_y_inverted");
    if (u_premultiplied)
        *u_premultiplied = glGetUniformLocation(*program, "u_premultiplied");
    return true;
}

static bool create_shader_programs(vane_compositor_t* comp) {
    static const char* fs_2d =
        "#version 130\n"
        "uniform sampler2D u_tex;\n"
        "uniform float u_opacity;\n"
        "uniform vec2 u_size;\n"
        "uniform float u_radius;\n"
        "uniform float u_border_width;\n"
        "uniform bool u_y_inverted;\n"
        "uniform bool u_premultiplied;\n"
        "uniform vec2 u_uv_scale;\n"
        "in vec2 v_uv;\n"
        "out vec4 frag_color;\n"
        "void main(void) {\n"
        "    float mask = 1.0;\n"
        "    vec2 uv = (u_y_inverted ? vec2(v_uv.x, 1.0 - v_uv.y) : v_uv) * u_uv_scale;\n"
        "    vec4 c = texture(u_tex, uv);\n"
        "    if (u_radius > 0.5) {\n"
        "        vec2 p = (v_uv - 0.5) * u_size;\n"
        "        vec2 b = u_size * 0.5;\n"
        "        float r = min(u_radius, min(b.x, b.y));\n"
        "        vec2 d = abs(p) - b + vec2(r);\n"
        "        float dist = min(max(d.x, d.y), 0.0) + length(max(d, 0.0)) - r;\n"
        "        mask = clamp(0.5 - dist, 0.0, 1.0);\n"
        "        if (u_border_width > 0.5 && dist > -u_border_width && max(d.x, d.y) > 0.0) {\n"
        "            vec2 edge_uv = v_uv;\n"
        "            if (d.x > d.y) {\n"
        "                edge_uv.x = (p.x > 0.0) ? (1.0 - 0.5 / u_size.x) : (0.5 / u_size.x);\n"
        "            } else {\n"
        "                edge_uv.y = (p.y > 0.0) ? (1.0 - 0.5 / u_size.y) : (0.5 / u_size.y);\n"
        "            }\n"
        "            if (u_y_inverted) edge_uv.y = 1.0 - edge_uv.y;\n"
        "            vec4 border_col = texture(u_tex, edge_uv * u_uv_scale);\n"
        "            float border_factor = clamp(dist + u_border_width + 0.5, 0.0, 1.0);\n"
        "            c = mix(c, border_col, border_factor);\n"
        "        }\n"
        "    }\n"
        "    float mul = u_opacity * mask;\n"
        "    float alpha = c.a * mul;\n"
        "    frag_color = u_premultiplied ? vec4(c.rgb * mul, alpha) : vec4(c.rgb * alpha, alpha);\n"
        "}\n";

    static const char* fs_rect =
        "#version 130\n"
        "#extension GL_ARB_texture_rectangle : require\n"
        "uniform sampler2DRect u_tex;\n"
        "uniform float u_opacity;\n"
        "uniform vec2 u_tex_size;\n"
        "uniform vec2 u_size;\n"
        "uniform float u_radius;\n"
        "uniform float u_border_width;\n"
        "uniform bool u_y_inverted;\n"
        "uniform bool u_premultiplied;\n"
        "in vec2 v_uv;\n"
        "out vec4 frag_color;\n"
        "void main(void) {\n"
        "    float mask = 1.0;\n"
        "    vec2 uv = u_y_inverted ? vec2(v_uv.x, 1.0 - v_uv.y) : v_uv;\n"
        "    vec4 c = texture(u_tex, uv * u_tex_size);\n"
        "    if (u_radius > 0.5) {\n"
        "        vec2 p = (v_uv - 0.5) * u_size;\n"
        "        vec2 b = u_size * 0.5;\n"
        "        float r = min(u_radius, min(b.x, b.y));\n"
        "        vec2 d = abs(p) - b + vec2(r);\n"
        "        float dist = min(max(d.x, d.y), 0.0) + length(max(d, 0.0)) - r;\n"
        "        mask = clamp(0.5 - dist, 0.0, 1.0);\n"
        "        if (u_border_width > 0.5 && dist > -u_border_width && max(d.x, d.y) > 0.0) {\n"
        "            vec2 edge_uv = v_uv;\n"
        "            if (d.x > d.y) {\n"
        "                edge_uv.x = (p.x > 0.0) ? (1.0 - 0.5 / u_size.x) : (0.5 / u_size.x);\n"
        "            } else {\n"
        "                edge_uv.y = (p.y > 0.0) ? (1.0 - 0.5 / u_size.y) : (0.5 / u_size.y);\n"
        "            }\n"
        "            if (u_y_inverted) edge_uv.y = 1.0 - edge_uv.y;\n"
        "            vec4 border_col = texture(u_tex, edge_uv * u_tex_size);\n"
        "            float border_factor = clamp(dist + u_border_width + 0.5, 0.0, 1.0);\n"
        "            c = mix(c, border_col, border_factor);\n"
        "        }\n"
        "    }\n"
        "    float mul = u_opacity * mask;\n"
        "    float alpha = c.a * mul;\n"
        "    frag_color = u_premultiplied ? vec4(c.rgb * mul, alpha) : vec4(c.rgb * alpha, alpha);\n"
        "}\n";

    static const char* fs_2d_simple =
        "#version 130\n"
        "uniform sampler2D u_tex;\n"
        "uniform float u_opacity;\n"
        "uniform bool u_y_inverted;\n"
        "uniform bool u_premultiplied;\n"
        "in vec2 v_uv;\n"
        "out vec4 frag_color;\n"
        "void main(void) {\n"
        "    vec2 uv = u_y_inverted ? vec2(v_uv.x, 1.0 - v_uv.y) : v_uv;\n"
        "    vec4 c = texture(u_tex, uv);\n"
        "    float alpha = c.a * u_opacity;\n"
        "    frag_color = u_premultiplied ? vec4(c.rgb * u_opacity, alpha) : vec4(c.rgb * alpha, alpha);\n"
        "}\n";

    static const char* fs_rect_simple =
        "#version 130\n"
        "#extension GL_ARB_texture_rectangle : require\n"
        "uniform sampler2DRect u_tex;\n"
        "uniform float u_opacity;\n"
        "uniform vec2 u_size;\n"
        "uniform bool u_y_inverted;\n"
        "uniform bool u_premultiplied;\n"
        "in vec2 v_uv;\n"
        "out vec4 frag_color;\n"
        "void main(void) {\n"
        "    vec2 uv = u_y_inverted ? vec2(v_uv.x, 1.0 - v_uv.y) : v_uv;\n"
        "    vec4 c = texture(u_tex, uv * u_size);\n"
        "    float alpha = c.a * u_opacity;\n"
        "    frag_color = u_premultiplied ? vec4(c.rgb * u_opacity, alpha) : vec4(c.rgb * alpha, alpha);\n"
        "}\n";

    bool ok = link_shader_program(&comp->shader_prog, &comp->u_projection, &comp->u_model, &comp->u_opacity,
                                  &comp->u_tex, NULL, &comp->u_size, &comp->u_radius, &comp->u_border_width,
                                  &comp->u_y_inverted, &comp->u_premultiplied, fs_2d) &&
              link_shader_program(&comp->shader_prog_rect, &comp->u_projection_rect, &comp->u_model_rect,
                                  &comp->u_opacity_rect, &comp->u_tex_rect, &comp->u_tex_size_rect, &comp->u_size_rect,
                                  &comp->u_radius_rect, &comp->u_border_width_rect, &comp->u_y_inverted_rect,
                                  &comp->u_premultiplied_rect, fs_rect) &&
              link_shader_program(&comp->shader_prog_simple, &comp->u_projection_simple, &comp->u_model_simple,
                                  &comp->u_opacity_simple, &comp->u_tex_simple, NULL, NULL, NULL, NULL,
                                  &comp->u_y_inverted_simple, &comp->u_premultiplied_simple, fs_2d_simple) &&
              link_shader_program(&comp->shader_prog_rect_simple, &comp->u_projection_rect_simple,
                                  &comp->u_model_rect_simple, &comp->u_opacity_rect_simple, &comp->u_tex_rect_simple,
                                  NULL, &comp->u_size_rect_simple, NULL, NULL, &comp->u_y_inverted_rect_simple,
                                  &comp->u_premultiplied_rect_simple, fs_rect_simple);
    if (ok && comp->shader_prog) {
        comp->u_uv_scale = glGetUniformLocation(comp->shader_prog, "u_uv_scale");
    }
    return ok;
}

static void create_quad(vane_compositor_t* comp) {
    const float vertices[] = {
        0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f,
    };

    glGenVertexArrays(1, &comp->vao);
    glBindVertexArray(comp->vao);
    glGenBuffers(1, &comp->vbo);
    glBindBuffer(GL_ARRAY_BUFFER, comp->vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * (GLsizei)sizeof(float), (const void*)0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * (GLsizei)sizeof(float), (const void*)(2 * sizeof(float)));
    glBindVertexArray(0);
}

void vane_renderer_enable_vsync(vane_compositor_t* comp) {
    int interval = comp->config.vsync ? 1 : 0;
    comp->vsync_active = false;

    if (glx_ext_supported(comp->dpy, comp->xlib_screen, "GLX_EXT_swap_control") && comp->SwapIntervalEXT) {
        comp->SwapIntervalEXT(comp->dpy, comp->glx_win, interval);
        comp->vsync_active = (interval > 0);
        vane_debug("[vane] VSync %s via GLX_EXT_swap_control\n", interval ? "enabled" : "disabled");
        return;
    }

    if (glx_ext_supported(comp->dpy, comp->xlib_screen, "GLX_MESA_swap_control") && comp->SwapIntervalMESA &&
        comp->SwapIntervalMESA((unsigned int)interval) == 0) {
        comp->vsync_active = (interval > 0);
        vane_debug("[vane] VSync %s via GLX_MESA_swap_control\n", interval ? "enabled" : "disabled");
        return;
    }

    if (glx_ext_supported(comp->dpy, comp->xlib_screen, "GLX_SGI_swap_control") && comp->SwapIntervalSGI &&
        comp->SwapIntervalSGI(interval) == 0) {
        comp->vsync_active = (interval > 0);
        vane_debug("[vane] VSync %s via GLX_SGI_swap_control\n", interval ? "enabled" : "disabled");
        return;
    }

    vane_debug("[vane] VSync control unavailable; tearing may occur\n");
}

static bool create_render_window(vane_compositor_t* comp) {
    XVisualInfo* visual = glXGetVisualFromFBConfig(comp->dpy, comp->render_fbconfig);
    if (!visual) {
        fprintf(stderr, "[vane] Failed to get visual for render FBConfig\n");
        return false;
    }
    VisualID visual_id = visual->visualid;
    int visual_depth = visual->depth;

    comp->render_colormap = xcb_generate_id(comp->xcb);
    xcb_void_cookie_t cmap_cookie = xcb_create_colormap_checked(
        comp->xcb, XCB_COLORMAP_ALLOC_NONE, comp->render_colormap, comp->root, (xcb_visualid_t)visual_id);
    xcb_generic_error_t* cmap_err = xcb_request_check(comp->xcb, cmap_cookie);
    if (cmap_err) {
        fprintf(stderr,
                "[vane] Failed to create render colormap: "
                "code=%u major=%u minor=%u\n",
                cmap_err->error_code, cmap_err->major_code, cmap_err->minor_code);
        free(cmap_err);
        XFree(visual);
        return false;
    }

    comp->render_window = xcb_generate_id(comp->xcb);
    uint32_t values[] = {
        0,
        XCB_EVENT_MASK_EXPOSURE | XCB_EVENT_MASK_STRUCTURE_NOTIFY,
        comp->render_colormap,
    };
    
    xcb_void_cookie_t window_cookie = xcb_create_window_checked(
        comp->xcb, (uint8_t)visual->depth, comp->render_window, comp->overlay, 0, 0, (uint16_t)comp->screen_width,
        (uint16_t)comp->screen_height, 0, XCB_WINDOW_CLASS_INPUT_OUTPUT, (xcb_visualid_t)visual_id,
        XCB_CW_COLORMAP | XCB_CW_BORDER_PIXEL | XCB_CW_EVENT_MASK, values);
    XFree(visual);
    xcb_generic_error_t* err = xcb_request_check(comp->xcb, window_cookie);
    if (err) {
        fprintf(stderr,
                "[vane] Failed to create visual-matched render window: "
                "code=%u major=%u minor=%u visual=0x%lx depth=%d\n",
                err->error_code, err->major_code, err->minor_code, visual_id, visual_depth);
        free(err);
        return false;
    }

    xcb_map_window(comp->xcb, comp->render_window);

    xcb_xfixes_region_t empty_region = xcb_generate_id(comp->xcb);
    xcb_xfixes_create_region(comp->xcb, empty_region, 0, NULL);
    xcb_xfixes_set_window_shape_region(comp->xcb, comp->render_window, XCB_SHAPE_SK_INPUT, 0, 0, empty_region);
    xcb_xfixes_destroy_region(comp->xcb, empty_region);

    xcb_flush(comp->xcb);
    return true;
}

bool vane_renderer_init(vane_compositor_t* comp) {
    if (!glXQueryExtension(comp->dpy, NULL, NULL)) {
        fprintf(stderr, "[vane] GLX extension is not available\n");
        return false;
    }
    if (!glx_ext_supported(comp->dpy, comp->xlib_screen, "GLX_EXT_texture_from_pixmap")) {
        fprintf(stderr, "[vane] GLX_EXT_texture_from_pixmap is required\n");
        return false;
    }

    comp->CreateContextAttribsARB =
        (pfn_glXCreateContextAttribsARB)glXGetProcAddressARB((const GLubyte*)"glXCreateContextAttribsARB");
    comp->BindTexImageEXT = (pfn_glXBindTexImageEXT)glXGetProcAddressARB((const GLubyte*)"glXBindTexImageEXT");
    comp->ReleaseTexImageEXT = (pfn_glXReleaseTexImageEXT)glXGetProcAddressARB((const GLubyte*)"glXReleaseTexImageEXT");
    comp->SwapIntervalEXT = (pfn_glXSwapIntervalEXT)glXGetProcAddressARB((const GLubyte*)"glXSwapIntervalEXT");
    comp->SwapIntervalMESA = (pfn_glXSwapIntervalMESA)glXGetProcAddressARB((const GLubyte*)"glXSwapIntervalMESA");
    comp->SwapIntervalSGI = (pfn_glXSwapIntervalSGI)glXGetProcAddressARB((const GLubyte*)"glXSwapIntervalSGI");
    if (!comp->CreateContextAttribsARB || !comp->BindTexImageEXT || !comp->ReleaseTexImageEXT) {
        fprintf(stderr, "[vane] Required GLX function pointers are missing\n");
        return false;
    }

    comp->render_fbconfig = choose_render_fbconfig(comp->dpy, comp->xlib_screen);
    comp->tex_fbconfig_24 = choose_texture_fbconfig(comp->dpy, comp->xlib_screen, 24, GLX_TEXTURE_2D_BIT_EXT);
    comp->tex_fbconfig_32 = choose_texture_fbconfig(comp->dpy, comp->xlib_screen, 32, GLX_TEXTURE_2D_BIT_EXT);
    if (!comp->tex_fbconfig_24) {
        comp->tex_fbconfig_24 =
            choose_texture_fbconfig(comp->dpy, comp->xlib_screen, 24, GLX_TEXTURE_RECTANGLE_BIT_EXT);
    }
    if (!comp->tex_fbconfig_32) {
        comp->tex_fbconfig_32 =
            choose_texture_fbconfig(comp->dpy, comp->xlib_screen, 32, GLX_TEXTURE_RECTANGLE_BIT_EXT);
    }
    comp->tex_target_24 = GL_TEXTURE_2D;
    if (comp->tex_fbconfig_24 && !fbconfig_supports_target(comp->dpy, comp->tex_fbconfig_24, GLX_TEXTURE_2D_BIT_EXT) &&
        fbconfig_supports_target(comp->dpy, comp->tex_fbconfig_24, GLX_TEXTURE_RECTANGLE_BIT_EXT)) {
        comp->tex_target_24 = GL_TEXTURE_RECTANGLE_ARB;
    }
    comp->tex_target_32 = GL_TEXTURE_2D;
    if (comp->tex_fbconfig_32 && !fbconfig_supports_target(comp->dpy, comp->tex_fbconfig_32, GLX_TEXTURE_2D_BIT_EXT) &&
        fbconfig_supports_target(comp->dpy, comp->tex_fbconfig_32, GLX_TEXTURE_RECTANGLE_BIT_EXT)) {
        comp->tex_target_32 = GL_TEXTURE_RECTANGLE_ARB;
    }
    if (!comp->render_fbconfig || !comp->tex_fbconfig_24) {
        fprintf(stderr,
                "[vane] Failed to choose GLX FBConfigs "
                "(render=%s, tfp24=%s, tfp32=%s)\n",
                comp->render_fbconfig ? "ok" : "missing", comp->tex_fbconfig_24 ? "ok" : "missing",
                comp->tex_fbconfig_32 ? "ok" : "missing");
        return false;
    }

    int ctx_attrs[] = {
        GLX_CONTEXT_MAJOR_VERSION_ARB, 3, GLX_CONTEXT_MINOR_VERSION_ARB, 0, None,
    };
    comp->glx_ctx = comp->CreateContextAttribsARB(comp->dpy, comp->render_fbconfig, NULL, True, ctx_attrs);
    if (!comp->glx_ctx) {
        comp->glx_ctx = glXCreateNewContext(comp->dpy, comp->render_fbconfig, GLX_RGBA_TYPE, NULL, True);
    }
    if (!comp->glx_ctx) {
        fprintf(stderr, "[vane] Failed to create GLX context\n");
        return false;
    }

    if (!create_render_window(comp))
        return false;

    comp->glx_win = glXCreateWindow(comp->dpy, comp->render_fbconfig, comp->render_window, NULL);
    if (!comp->glx_win) {
        fprintf(stderr, "[vane] Failed to create GLX overlay drawable\n");
        return false;
    }
    if (!glXMakeContextCurrent(comp->dpy, comp->glx_win, comp->glx_win, comp->glx_ctx)) {
        fprintf(stderr, "[vane] Failed to make GLX context current\n");
        return false;
    }

    const GLubyte* gl_renderer = glGetString(GL_RENDERER);
    const GLubyte* gl_vendor = glGetString(GL_VENDOR);
    const GLubyte* gl_version = glGetString(GL_VERSION);
    Bool is_direct = glXIsDirect(comp->dpy, comp->glx_ctx);

    vane_debug("[vane] =========================================\n");
    vane_debug("[vane] GPU: %s (%s)\n", gl_renderer ? (const char*)gl_renderer : "Unknown",
               gl_vendor ? (const char*)gl_vendor : "Unknown");
    vane_debug("[vane] OpenGL: %s\n", gl_version ? (const char*)gl_version : "Unknown");
    vane_debug("[vane] Direct Rendering: %s\n",
               is_direct ? "YES (Hardware Accelerated GPU)" : "NO (Software Rasterizer)");
    vane_debug("[vane] =========================================\n");

    glViewport(0, 0, comp->screen_width, comp->screen_height);
    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    vane_renderer_enable_vsync(comp);

    if (!create_shader_programs(comp))
        return false;
    create_quad(comp);
    vane_renderer_update_projection(comp);

    vane_blur_init(&comp->blur, comp->screen_width, comp->screen_height);
    return true;
}

void vane_renderer_destroy(vane_compositor_t* comp) {
    vane_blur_destroy(&comp->blur);

    if (comp->dpy && comp->glx_ctx) {
        glXMakeContextCurrent(comp->dpy, None, None, NULL);
    }
    if (comp->scene_fbo)
        glDeleteFramebuffers(1, &comp->scene_fbo);
    if (comp->scene_tex)
        glDeleteTextures(1, &comp->scene_tex);
    if (comp->vbo)
        glDeleteBuffers(1, &comp->vbo);
    if (comp->vao)
        glDeleteVertexArrays(1, &comp->vao);
    if (comp->shader_prog)
        glDeleteProgram(comp->shader_prog);
    if (comp->shader_prog_rect)
        glDeleteProgram(comp->shader_prog_rect);
    if (comp->shader_prog_simple)
        glDeleteProgram(comp->shader_prog_simple);
    if (comp->shader_prog_rect_simple)
        glDeleteProgram(comp->shader_prog_rect_simple);
    if (comp->dpy && comp->glx_win)
        glXDestroyWindow(comp->dpy, comp->glx_win);
    if (comp->dpy && comp->glx_ctx)
        glXDestroyContext(comp->dpy, comp->glx_ctx);
    if (comp->xcb && comp->render_window) {
        xcb_destroy_window(comp->xcb, comp->render_window);
    }
    if (comp->xcb && comp->render_colormap) {
        xcb_free_colormap(comp->xcb, comp->render_colormap);
    }
    comp->scene_fbo = 0;
    comp->scene_tex = 0;
    comp->scene_fbo_w = 0;
    comp->scene_fbo_h = 0;
    comp->vbo = 0;
    comp->vao = 0;
    comp->shader_prog = 0;
    comp->shader_prog_rect = 0;
    comp->shader_prog_simple = 0;
    comp->shader_prog_rect_simple = 0;
    comp->glx_win = 0;
    comp->glx_ctx = NULL;
    comp->render_window = XCB_NONE;
    comp->render_colormap = XCB_NONE;
}

void vane_renderer_update_projection(vane_compositor_t* comp) {
    float w = (float)(comp->screen_width > 0 ? comp->screen_width : 1);
    float h = (float)(comp->screen_height > 0 ? comp->screen_height : 1);

    vane_blur_resize(&comp->blur, comp->screen_width, comp->screen_height);

    memset(comp->projection, 0, sizeof(comp->projection));
    comp->projection[0] = 2.0f / w;
    comp->projection[5] = -2.0f / h;
    comp->projection[10] = 1.0f;
    comp->projection[12] = -1.0f;
    comp->projection[13] = 1.0f;
    comp->projection[15] = 1.0f;

    if (comp->glx_ctx) {
        glViewport(0, 0, comp->screen_width, comp->screen_height);

        if (comp->shader_prog) {
            glUseProgram(comp->shader_prog);
            glUniformMatrix4fv(comp->u_projection, 1, GL_FALSE, comp->projection);
            glUniform1i(comp->u_tex, 0);
            if (comp->u_uv_scale >= 0)
                glUniform2f(comp->u_uv_scale, 1.0f, 1.0f);
        }
        if (comp->shader_prog_simple) {
            glUseProgram(comp->shader_prog_simple);
            glUniformMatrix4fv(comp->u_projection_simple, 1, GL_FALSE, comp->projection);
            glUniform1i(comp->u_tex_simple, 0);
        }
        if (comp->shader_prog_rect) {
            glUseProgram(comp->shader_prog_rect);
            glUniformMatrix4fv(comp->u_projection_rect, 1, GL_FALSE, comp->projection);
            glUniform1i(comp->u_tex_rect, 0);
        }
        if (comp->shader_prog_rect_simple) {
            glUseProgram(comp->shader_prog_rect_simple);
            glUniformMatrix4fv(comp->u_projection_rect_simple, 1, GL_FALSE, comp->projection);
            glUniform1i(comp->u_tex_rect_simple, 0);
        }
    }
    if (comp->xcb && comp->render_window) {
        uint32_t values[] = {
            (uint32_t)comp->screen_width,
            (uint32_t)comp->screen_height,
        };
        xcb_configure_window(comp->xcb, comp->render_window, XCB_CONFIG_WINDOW_WIDTH | XCB_CONFIG_WINDOW_HEIGHT,
                             values);
        xcb_flush(comp->xcb);
    }
}

void vane_renderer_bind_texture(vane_compositor_t* comp, vane_win_t* w) {
    if (!w || !w->pixmap_valid || w->texture_bound)
        return;
    if (w->bind_failures >= VANE_MAX_BIND_FAILURES) {
        w->damaged = false;
        return;
    }

    GLXFBConfig fbconfig = NULL;
    GLenum texture_target = GL_TEXTURE_2D;
    int texture_format = GLX_TEXTURE_FORMAT_RGB_EXT;
    if (w->depth == 32) {
        fbconfig = comp->tex_fbconfig_32;
        texture_target = comp->tex_target_32 ? comp->tex_target_32 : GL_TEXTURE_2D;
        texture_format = GLX_TEXTURE_FORMAT_RGBA_EXT;
    } else if (w->depth == 24) {
        fbconfig = comp->tex_fbconfig_24;
        texture_target = comp->tex_target_24 ? comp->tex_target_24 : GL_TEXTURE_2D;
    }

    if (!fbconfig) {
        fprintf(stderr, "[vane] No GLX texture FBConfig for window 0x%x depth=%u\n", w->id, w->depth);
        w->damaged = false;
        return;
    }

    int glx_target = (texture_target == GL_TEXTURE_RECTANGLE_ARB) ? GLX_TEXTURE_RECTANGLE_EXT : GLX_TEXTURE_2D_EXT;

    if (!w->texture)
        glGenTextures(1, &w->texture);
    glBindTexture(texture_target, w->texture);
    glTexParameteri(texture_target, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(texture_target, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(texture_target, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(texture_target, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    w->tex_filter = GL_LINEAR;

    int attrs[] = {
        GLX_TEXTURE_TARGET_EXT, glx_target, GLX_TEXTURE_FORMAT_EXT, texture_format, None,
    };

    g_trapped_x_error_code = 0;
    int (*old_handler)(Display*, XErrorEvent*) = XSetErrorHandler(trap_x_error);
    w->glx_pixmap = glXCreatePixmap(comp->dpy, fbconfig, w->pixmap, attrs);
    XSync(comp->dpy, False);
    XSetErrorHandler(old_handler);

    if (!w->glx_pixmap || g_trapped_x_error_code != 0) {
        if (w->glx_pixmap) {
            glXDestroyPixmap(comp->dpy, w->glx_pixmap);
            w->glx_pixmap = 0;
        }
        if (w->texture) {
            glDeleteTextures(1, &w->texture);
            w->texture = 0;
        }
        w->damaged = false;
        w->bind_failures++;
        return;
    }

    unsigned int y_inv = 0;
    glXQueryDrawable(comp->dpy, w->glx_pixmap, GLX_Y_INVERTED_EXT, &y_inv);

    if (comp->BindTexImageEXT) {
        g_trapped_x_error_code = 0;
        old_handler = XSetErrorHandler(trap_x_error);
        comp->BindTexImageEXT(comp->dpy, w->glx_pixmap, GLX_FRONT_LEFT_EXT, NULL);
        XSync(comp->dpy, False);
        XSetErrorHandler(old_handler);
        if (g_trapped_x_error_code != 0) {
            glXDestroyPixmap(comp->dpy, w->glx_pixmap);
            w->glx_pixmap = 0;
            if (w->texture) {
                glDeleteTextures(1, &w->texture);
                w->texture = 0;
            }
            w->damaged = false;
            w->bind_failures++;
            return;
        }
    }

    w->texture_target = texture_target;
    w->tex_width = w->width;
    w->tex_height = w->height;
    w->texture_y_inverted = (y_inv != 0);
    w->texture_bound = true;
    w->damaged = false;
    w->bind_failures = 0;
}

void vane_renderer_refresh_texture(vane_compositor_t* comp, vane_win_t* w) {
    if (!w || !w->texture_bound || !w->glx_pixmap) {
        vane_renderer_bind_texture(comp, w);
        return;
    }

    glBindTexture(w->texture_target ? w->texture_target : GL_TEXTURE_2D, w->texture);
    if (comp->ReleaseTexImageEXT) {
        comp->ReleaseTexImageEXT(comp->dpy, w->glx_pixmap, GLX_FRONT_LEFT_EXT);
    }
    if (comp->BindTexImageEXT) {
        comp->BindTexImageEXT(comp->dpy, w->glx_pixmap, GLX_FRONT_LEFT_EXT, NULL);
    }
    w->damaged = false;
}

void vane_renderer_release_texture(vane_compositor_t* comp, vane_win_t* w) {
    if (!w)
        return;

    g_trapped_x_error_code = 0;
    int (*old_handler)(Display*, XErrorEvent*) = XSetErrorHandler(trap_x_error);
    if (w->texture_bound && w->glx_pixmap) {
        if (w->texture) {
            glBindTexture(w->texture_target ? w->texture_target : GL_TEXTURE_2D, w->texture);
        }
        if (comp->ReleaseTexImageEXT) {
            comp->ReleaseTexImageEXT(comp->dpy, w->glx_pixmap, GLX_FRONT_LEFT_EXT);
        }
        w->texture_bound = false;
    }
    if (w->glx_pixmap) {
        glXDestroyPixmap(comp->dpy, w->glx_pixmap);
        w->glx_pixmap = 0;
    }
    XSync(comp->dpy, False);
    XSetErrorHandler(old_handler);
}

void vane_renderer_release_root_texture(vane_compositor_t* comp) {
    if (!comp)
        return;

    if (comp->root_texture_bound && comp->root_glx_pixmap) {
        if (comp->root_texture) {
            glBindTexture(GL_TEXTURE_2D, comp->root_texture);
        }
        if (comp->ReleaseTexImageEXT) {
            g_trapped_x_error_code = 0;
            int (*old_handler)(Display*, XErrorEvent*) = XSetErrorHandler(trap_x_error);
            comp->ReleaseTexImageEXT(comp->dpy, comp->root_glx_pixmap, GLX_FRONT_LEFT_EXT);
            XSync(comp->dpy, False);
            XSetErrorHandler(old_handler);
        }
        comp->root_texture_bound = false;
    }
    if (comp->root_glx_pixmap) {
        glXDestroyPixmap(comp->dpy, comp->root_glx_pixmap);
        comp->root_glx_pixmap = 0;
    }
    if (comp->root_texture) {
        glDeleteTextures(1, &comp->root_texture);
        comp->root_texture = 0;
    }
}

void vane_renderer_bind_root_texture(vane_compositor_t* comp) {
    if (!comp || comp->root_pixmap == XCB_NONE || !comp->tex_fbconfig_24)
        return;

    xcb_get_geometry_cookie_t geo_cookie = xcb_get_geometry(comp->xcb, comp->root_pixmap);
    xcb_get_geometry_reply_t* geo = xcb_get_geometry_reply(comp->xcb, geo_cookie, NULL);
    if (!geo)
        return;
    uint8_t depth = geo->depth;
    free(geo);

    GLXFBConfig fbconfig = (depth == 32) ? comp->tex_fbconfig_32 : comp->tex_fbconfig_24;
    int texture_format = (depth == 32) ? GLX_TEXTURE_FORMAT_RGBA_EXT : GLX_TEXTURE_FORMAT_RGB_EXT;
    if (!fbconfig)
        return;

    if (!comp->root_texture)
        glGenTextures(1, &comp->root_texture);
    glBindTexture(GL_TEXTURE_2D, comp->root_texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    int attrs[] = {
        GLX_TEXTURE_TARGET_EXT, GLX_TEXTURE_2D_EXT, GLX_TEXTURE_FORMAT_EXT, texture_format, None,
    };

    g_trapped_x_error_code = 0;
    int (*old_handler)(Display*, XErrorEvent*) = XSetErrorHandler(trap_x_error);
    comp->root_glx_pixmap = glXCreatePixmap(comp->dpy, fbconfig, comp->root_pixmap, attrs);
    XSync(comp->dpy, False);
    XSetErrorHandler(old_handler);

    if (!comp->root_glx_pixmap || g_trapped_x_error_code != 0) {
        if (comp->root_glx_pixmap) {
            glXDestroyPixmap(comp->dpy, comp->root_glx_pixmap);
            comp->root_glx_pixmap = 0;
        }
        if (comp->root_texture) {
            glDeleteTextures(1, &comp->root_texture);
            comp->root_texture = 0;
        }
        return;
    }

    unsigned int y_inv = 0;
    glXQueryDrawable(comp->dpy, comp->root_glx_pixmap, GLX_Y_INVERTED_EXT, &y_inv);
    comp->root_texture_y_inverted = (y_inv != 0);

    g_trapped_x_error_code = 0;
    old_handler = XSetErrorHandler(trap_x_error);
    comp->BindTexImageEXT(comp->dpy, comp->root_glx_pixmap, GLX_FRONT_LEFT_EXT, NULL);
    XSync(comp->dpy, False);
    XSetErrorHandler(old_handler);

    if (g_trapped_x_error_code != 0) {
        glXDestroyPixmap(comp->dpy, comp->root_glx_pixmap);
        comp->root_glx_pixmap = 0;
        if (comp->root_texture) {
            glDeleteTextures(1, &comp->root_texture);
            comp->root_texture = 0;
        }
        return;
    }

    comp->root_texture_bound = true;
    vane_debug("[vane] Root wallpaper bound (pixmap=0x%x, depth=%d)\n", comp->root_pixmap, depth);
}

typedef float (*vane_easing_fn)(float t);

static float ease_linear(float t) {
    return t;
}
static float ease_in_cubic_fn(float t) {
    return t * t * t;
}
static float ease_out_cubic_fn(float t) {
    float f = 1.0f - t;
    return 1.0f - f * f * f;
}
static float ease_in_out_cubic_fn(float t) {
    if (t < 0.5f)
        return 4.0f * t * t * t;
    float f = 2.0f * t - 2.0f;
    return 0.5f * f * f * f + 1.0f;
}
static float ease_out_quad_fn(float t) {
    return 1.0f - (1.0f - t) * (1.0f - t);
}
static float ease_out_quart_fn(float t) {
    float f = 1.0f - t;
    return 1.0f - f * f * f * f;
}
static float ease_out_expo_fn(float t) {
    return t >= 1.0f ? 1.0f : 1.0f - powf(2.0f, -10.0f * t);
}
static float ease_out_quint_fn(float t) {
    float f = 1.0f - t;
    return 1.0f - f * f * f * f * f;
}
static float ease_in_quint_fn(float t) {
    return t * t * t * t * t;
}
static float ease_in_out_quint_fn(float t) {
    if (t < 0.5f)
        return 16.0f * t * t * t * t * t;
    float f = 2.0f * t - 2.0f;
    return 0.5f * f * f * f * f * f + 1.0f;
}
static float ease_out_circ_fn(float t) {
    float f = t - 1.0f;
    return sqrtf(1.0f - f * f);
}
static float cubic_bezier_sample(float a, float b, float t) {
    float u = 1.0f - t;
    return 3.0f * u * u * t * a + 3.0f * u * t * t * b + t * t * t;
}

static float cubic_bezier_slope(float a, float b, float t) {
    float u = 1.0f - t;
    return 3.0f * u * u * a + 6.0f * u * t * (b - a) + 3.0f * t * t * (1.0f - b);
}

static float cubic_bezier_eval(float x1, float y1, float x2, float y2, float x) {
    if (x <= 0.0f)
        return 0.0f;
    if (x >= 1.0f)
        return 1.0f;
    float t = x;
    for (int i = 0; i < 6; i++) {
        float err = cubic_bezier_sample(x1, x2, t) - x;
        if (fabsf(err) < 1e-5f)
            break;
        float d = cubic_bezier_slope(x1, x2, t);
        if (fabsf(d) < 1e-5f)
            break;
        t -= err / d;
        if (t < 0.0f)
            t = 0.0f;
        else if (t > 1.0f)
            t = 1.0f;
    }
    return cubic_bezier_sample(y1, y2, t);
}

static float smooth_fn(float t) {
    return cubic_bezier_eval(0.22f, 1.0f, 0.36f, 1.0f, t);
}

static float smooth_out_fn(float t) {
    return cubic_bezier_eval(0.16f, 1.0f, 0.30f, 1.0f, t);
}

static float smooth_close_fn(float t) {
    return cubic_bezier_eval(0.40f, 0.0f, 0.20f, 1.0f, t);
}

static float ease_out_back_fn(float t) {
    return cubic_bezier_eval(0.34f, 1.20f, 0.64f, 1.0f, t);
}

static float hypr_bezier_fn(float t) {
    return cubic_bezier_eval(0.05f, 0.90f, 0.10f, 1.02f, t);
}

static inline vane_easing_fn get_easing_by_name(const char* name) {
    if (!name || !name[0])
        return smooth_out_fn;
    switch (name[0]) {
    case 'l':
        if (strcmp(name, "linear") == 0)
            return ease_linear;
        break;
    case 's':
        if (strcmp(name, "smooth") == 0)
            return smooth_fn;
        if (strcmp(name, "smooth_out") == 0)
            return smooth_out_fn;
        if (strcmp(name, "smooth_close") == 0)
            return smooth_close_fn;
        break;
    case 'e':
        if (strcmp(name, "ease_out_cubic") == 0)
            return ease_out_cubic_fn;
        if (strcmp(name, "ease_out_quint") == 0)
            return ease_out_quint_fn;
        if (strcmp(name, "ease_out_quad") == 0)
            return ease_out_quad_fn;
        if (strcmp(name, "ease_out_quart") == 0)
            return ease_out_quart_fn;
        if (strcmp(name, "ease_out_expo") == 0)
            return ease_out_expo_fn;
        if (strcmp(name, "ease_out_back") == 0)
            return ease_out_back_fn;
        if (strcmp(name, "ease_out_circ") == 0)
            return ease_out_circ_fn;
        if (strcmp(name, "ease_out_apple") == 0)
            return smooth_out_fn;
        if (strcmp(name, "ease_in_cubic") == 0)
            return ease_in_cubic_fn;
        if (strcmp(name, "ease_in_quint") == 0)
            return ease_in_quint_fn;
        if (strcmp(name, "ease_in_out_cubic") == 0)
            return ease_in_out_cubic_fn;
        if (strcmp(name, "ease_in_out_quint") == 0)
            return ease_in_out_quint_fn;
        break;
    case 'h':
        if (strcmp(name, "hypr") == 0 || strcmp(name, "hyprland") == 0)
            return hypr_bezier_fn;
        break;
    case 'b':
        if (strcmp(name, "bezier") == 0)
            return hypr_bezier_fn;
        break;
    case 'o':
        if (strcmp(name, "overshoot") == 0)
            return ease_out_back_fn;
        break;
    case 'p':
        if (strcmp(name, "picom") == 0 || strcmp(name, "picom_geom") == 0)
            return ease_out_quart_fn;
        break;
    }
    return smooth_out_fn;
}

static bool ensure_scene_fbo(vane_compositor_t* comp) {
    int w = comp->screen_width > 0 ? comp->screen_width : 1;
    int h = comp->screen_height > 0 ? comp->screen_height : 1;
    if (comp->scene_fbo && comp->scene_fbo_w == w && comp->scene_fbo_h == h) {
        return true;
    }
    if (!comp->scene_fbo) {
        glGenFramebuffers(1, &comp->scene_fbo);
    }
    if (!comp->scene_tex) {
        glGenTextures(1, &comp->scene_tex);
        glBindTexture(GL_TEXTURE_2D, comp->scene_tex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    } else {
        glBindTexture(GL_TEXTURE_2D, comp->scene_tex);
    }
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glBindFramebuffer(GL_FRAMEBUFFER, comp->scene_fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, comp->scene_tex, 0);
    GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glBindTexture(GL_TEXTURE_2D, 0);
    if (status != GL_FRAMEBUFFER_COMPLETE) {
        return false;
    }
    comp->scene_fbo_w = w;
    comp->scene_fbo_h = h;
    return true;
}

static bool window_has_active_blur_regions(const vane_win_t* w) {
    for (int i = 0; i < w->blur_region_count; ++i) {
        if (w->blur_regions[i].width > 0 && w->blur_regions[i].height > 0 &&
            w->blur_regions[i].config.method != VANE_BLUR_METHOD_NONE) {
            return true;
        }
    }
    return false;
}

static bool wants_backdrop(const vane_compositor_t* comp, const vane_win_t* w) {
    return (comp->panel_glass_enabled && w->panel_glass_surface) || w->force_blur ||
           (w->target_opacity > 0.001f && w->target_opacity < 0.999f);
}

static void draw_blurred_backdrop_quad(vane_compositor_t* comp, GLuint blur_tex, int bx, int by, int bw, int bh,
                                       float radius, float opacity, float uv_sx, float uv_sy, bool use_panel_clip,
                                       int clip_max_y) {
    glBindVertexArray(comp->vao);
    float bg_quad[16];
    mat4_model(bg_quad, (float)bx, (float)by, (float)bw, (float)bh);
    glUseProgram(comp->shader_prog);
    glUniformMatrix4fv(comp->u_model, 1, GL_FALSE, bg_quad);
    glUniform2f(comp->u_size, (float)bw, (float)bh);
    glUniform1f(comp->u_radius, radius);
    glUniform1f(comp->u_border_width, 0.0f);
    glUniform1f(comp->u_opacity, opacity);
    glUniform1i(comp->u_y_inverted, 1);
    glUniform1i(comp->u_premultiplied, 0);
    if (comp->u_uv_scale >= 0)
        glUniform2f(comp->u_uv_scale, uv_sx, uv_sy);
    glBindTexture(GL_TEXTURE_2D, blur_tex);
    if (use_panel_clip) {
        glEnable(GL_SCISSOR_TEST);
        glScissor(0, comp->screen_height - clip_max_y, comp->screen_width, clip_max_y);
    }
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    if (use_panel_clip) {
        glDisable(GL_SCISSOR_TEST);
    }
}

void vane_renderer_draw_frame(vane_compositor_t* comp) {
    if (!comp->glx_ctx || !comp->glx_win)
        return;

    
    vane_profile_update_begin(comp);

    uint64_t now_us = monotonic_us();
    bool has_active_anims = false;

    
    for (int i = 0; i < comp->window_count; ++i) {
        vane_win_t* w = &comp->windows[i];
        float target_op = !comp->reduce_transparency && w->target_opacity > 0.01f ? w->target_opacity : 1.0f;

        
        if (w->anim_queue.active) {
            if (w->anim_queue.current_step >= w->anim_queue.step_count) {
                w->anim_queue.active = false;
            } else {
                uint64_t elapsed_anim_us =
                    (now_us > w->anim_queue.step_start_us) ? (now_us - w->anim_queue.step_start_us) : 0;
                if (elapsed_anim_us > 2000000ULL) { 
                    fprintf(stderr,
                            "[vane-diag] WARNING: Window 0x%x (class=%s, title=%s) anim_queue STUCK (elapsed=%llu ms, "
                            "step=%d/%d, dur=%u ms)! Force-clearing.\n",
                            w->id, w->win_class, w->win_title, (unsigned long long)(elapsed_anim_us / 1000),
                            w->anim_queue.current_step, w->anim_queue.step_count,
                            (w->anim_queue.current_step < w->anim_queue.step_count) ?
                                w->anim_queue.steps[w->anim_queue.current_step].duration_ms :
                                0);
                    w->anim_queue.active = false;
                }
            }
        }

        if (w->anim_queue.active && w->anim_queue.current_step < w->anim_queue.step_count) {
            vane_anim_step_t* step = &w->anim_queue.steps[w->anim_queue.current_step];
            vane_easing_fn ease = get_easing_by_name(step->easing);
            uint64_t dur_us = ((uint64_t)step->duration_ms > 0 ? (uint64_t)step->duration_ms : 1) * 1000;
            float elapsed = (float)(now_us - w->anim_queue.step_start_us);
            float progress = elapsed / (float)dur_us;

            if (progress >= 1.0f) {
                
                if (step->has_opacity)
                    w->opacity = step->target_opacity;
                if (step->has_scale) {
                    w->anim_scale_x = step->target_scale_x;
                    w->anim_scale_y = step->target_scale_y;
                }
                if (step->has_offset) {
                    w->anim_offset_x = step->target_offset_x;
                    w->anim_offset_y = step->target_offset_y;
                }

                
                w->anim_queue.current_step++;
                if (w->anim_queue.current_step < w->anim_queue.step_count) {
                    w->anim_queue.step_start_us = now_us;
                    vane_anim_step_t* next_step = &w->anim_queue.steps[w->anim_queue.current_step];
                    if (next_step->has_opacity && !next_step->has_explicit_start_opacity) {
                        next_step->start_opacity = w->opacity;
                    }
                    if (next_step->has_scale && !next_step->has_explicit_start_scale) {
                        next_step->start_scale_x = (w->anim_scale_x > 0.001f) ? w->anim_scale_x : 1.0f;
                        next_step->start_scale_y = (w->anim_scale_y > 0.001f) ? w->anim_scale_y : 1.0f;
                    }
                    if (next_step->has_offset && !next_step->has_explicit_start_offset) {
                        next_step->start_offset_x = w->anim_offset_x;
                        next_step->start_offset_y = w->anim_offset_y;
                    }
                    has_active_anims = true;
                } else {
                    w->anim_queue.active = false;
                    w->ws_out_anim = false;
                    if (!w->mapped && !w->destroying) {
                        vane_win_release_pixmap(comp, w);
                    }
                }
            } else {
                float t = ease(progress);
                if (step->has_opacity) {
                    w->opacity = step->start_opacity + (step->target_opacity - step->start_opacity) * t;
                } else if (w->opacity < 0.001f && !w->destroying) {
                    w->opacity = target_op;
                }
                if (step->has_scale) {
                    w->anim_scale_x = step->start_scale_x + (step->target_scale_x - step->start_scale_x) * t;
                    w->anim_scale_y = step->start_scale_y + (step->target_scale_y - step->start_scale_y) * t;
                }
                if (step->has_offset) {
                    w->anim_offset_x = step->start_offset_x + (step->target_offset_x - step->start_offset_x) * t;
                    w->anim_offset_y = step->start_offset_y + (step->target_offset_y - step->start_offset_y) * t;
                }
                has_active_anims = true;
            }
        } else if (!w->destroying) {
            w->opacity = target_op;
            w->anim_offset_x = 0.0f;
            w->anim_offset_y = 0.0f;
            w->anim_scale_x = 1.0f;
            w->anim_scale_y = 1.0f;
        }

        
        if (w->geom_animating) {
            uint64_t elapsed_geom_us = (now_us > w->geom_anim_start_us) ? (now_us - w->geom_anim_start_us) : 0;
            if (elapsed_geom_us > 2000000ULL) { 
                fprintf(stderr,
                        "[vane-diag] WARNING: Window 0x%x (class=%s) geom_animating STUCK (elapsed=%llu ms, dur=%u "
                        "ms)! Force-clearing.\n",
                        w->id, w->win_class, (unsigned long long)(elapsed_geom_us / 1000), w->geom_anim_duration_ms);
                w->geom_animating = false;
                w->curr_x = (float)w->target_x;
                w->curr_y = (float)w->target_y;
                w->curr_w = (float)w->target_w;
                w->curr_h = (float)w->target_h;
            } else {
                vane_easing_fn ease = get_easing_by_name(comp->config.animations.geometry_change.easing);
                uint64_t dur_us =
                    ((uint64_t)w->geom_anim_duration_ms > 0 ? (uint64_t)w->geom_anim_duration_ms : 100) * 1000;
                float elapsed = (float)elapsed_geom_us;
                float progress = elapsed / (float)dur_us;

                if (progress >= 1.0f) {
                    w->curr_x = (float)w->target_x;
                    w->curr_y = (float)w->target_y;
                    w->curr_w = (float)w->target_w;
                    w->curr_h = (float)w->target_h;
                    w->geom_animating = false;
                } else {
                    float t = ease(progress);
                    w->curr_x = w->geom_start_x + ((float)w->target_x - w->geom_start_x) * t;
                    w->curr_y = w->geom_start_y + ((float)w->target_y - w->geom_start_y) * t;
                    w->curr_w = w->geom_start_w + ((float)w->target_w - w->geom_start_w) * t;
                    w->curr_h = w->geom_start_h + ((float)w->target_h - w->geom_start_h) * t;
                    has_active_anims = true;
                }
            }
        } else {
            w->curr_x = (float)w->x;
            w->curr_y = (float)w->y;
            w->curr_w = (float)w->width;
            w->curr_h = (float)w->height;
        }
    }
    vane_profile_update_end(comp);

    
    vane_profile_windows_begin(comp);

    glXMakeContextCurrent(comp->dpy, comp->glx_win, comp->glx_win, comp->glx_ctx);

    
    bool root_occluded = false;
    int start_window_idx = 0;

    for (int i = comp->window_count - 1; i >= 0; --i) {
        vane_win_t* w = &comp->windows[i];
        if (!w->mapped || w->destroying || w->opacity < 0.999f || !w->pixmap_valid ||
            w->pixmap_stale || !w->texture_bound || !w->texture)
            continue;
        if (w->corner_radius > 0 || w->depth == 32 || w->blur_region_count > 0 ||
            (comp->panel_glass_enabled && w->panel_glass_surface))
            continue;
        if (w->anim_queue.active || w->geom_animating)
            continue;

        float sx = (w->anim_scale_x > 0.001f) ? w->anim_scale_x : 1.0f;
        float sy = (w->anim_scale_y > 0.001f) ? w->anim_scale_y : 1.0f;
        if (fabsf(sx - 1.0f) > 0.001f || fabsf(sy - 1.0f) > 0.001f)
            continue;
        if (fabsf(w->anim_offset_x) > 0.1f || fabsf(w->anim_offset_y) > 0.1f)
            continue;

        if (w->x <= 0 && w->y <= 0 && (w->x + w->width) >= comp->screen_width &&
            (w->y + w->height) >= comp->screen_height) {
            root_occluded = true;
            start_window_idx = i;
            break;
        }
    }

    
    bool needs_any_blur = false;
    if (!comp->reduce_transparency && comp->blur.initialized) {
        bool global_blur_on = (comp->blur.config.method != VANE_BLUR_METHOD_NONE);
        for (int i = start_window_idx; i < comp->window_count; ++i) {
            vane_win_t* w = &comp->windows[i];
            if ((!w->mapped && !w->destroying && !w->anim_queue.active) || w->width == 0 || w->height == 0)
                continue;
            if (w->opacity <= 0.005f)
                continue;
            if (w->blur_region_count > 0) {
                if (window_has_active_blur_regions(w)) {
                    needs_any_blur = true;
                    break;
                }
            } else if (global_blur_on && wants_backdrop(comp, w)) {
                needs_any_blur = true;
                break;
            }
        }
    }

    GLuint target_fbo = 0;
    if (needs_any_blur && ensure_scene_fbo(comp)) {
        target_fbo = comp->scene_fbo;
    }
    glBindFramebuffer(GL_FRAMEBUFFER, target_fbo);

    if (!root_occluded) {
        glClear(GL_COLOR_BUFFER_BIT);
    }

    glActiveTexture(GL_TEXTURE0);
    glBindVertexArray(comp->vao);

    GLuint active_program = 0;

    
    if (!root_occluded && comp->root_texture_bound && comp->root_texture) {
        float bg_model[16];
        mat4_model(bg_model, 0.0f, 0.0f, (float)comp->screen_width, (float)comp->screen_height);
        if (active_program != comp->shader_prog_simple) {
            glUseProgram(comp->shader_prog_simple);
            active_program = comp->shader_prog_simple;
        }
        glUniformMatrix4fv(comp->u_model_simple, 1, GL_FALSE, bg_model);
        glUniform1f(comp->u_opacity_simple, 1.0f);
        glUniform1i(comp->u_y_inverted_simple, comp->root_texture_y_inverted ? 1 : 0);
        glUniform1i(comp->u_premultiplied_simple, 0);
        glBindTexture(GL_TEXTURE_2D, comp->root_texture);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    }

    int drawable_windows = 0;
    int drawn_windows = 0;
    for (int i = start_window_idx; i < comp->window_count; ++i) {
        vane_win_t* w = &comp->windows[i];
        if (w->mapped && !w->destroying && (w->pixmap_stale || !w->pixmap_valid)) {
            vane_win_release_pixmap(comp, w);
            vane_win_acquire_pixmap(comp, w);
        }
        if ((!w->mapped && !w->destroying && !w->anim_queue.active) || !w->pixmap_valid || w->width == 0 ||
            w->height == 0) {
            continue;
        }
        if (w->opacity <= 0.005f) {
            continue;
        }

        float base_w = (w->curr_w > 1.0f) ? w->curr_w : (float)w->width;
        float base_h = (w->curr_h > 1.0f) ? w->curr_h : (float)w->height;
        float sx = (w->anim_scale_x > 0.001f) ? w->anim_scale_x : 1.0f;
        float sy = (w->anim_scale_y > 0.001f) ? w->anim_scale_y : 1.0f;
        float draw_w = base_w * sx;
        float draw_h = base_h * sy;
        float draw_x = w->curr_x + (base_w - draw_w) * 0.5f + w->anim_offset_x;
        float draw_y = w->curr_y + (base_h - draw_h) * 0.5f + w->anim_offset_y;

        
        if (draw_x + draw_w <= 0.0f || draw_x >= (float)comp->screen_width || draw_y + draw_h <= 0.0f ||
            draw_y >= (float)comp->screen_height) {
            continue;
        }

        drawable_windows++;
        if (!w->texture_bound) {
            if (w->damaged && w->damage_id && !w->destroying) {
                xcb_damage_subtract(comp->xcb, w->damage_id, XCB_NONE, XCB_NONE);
            }
            vane_renderer_bind_texture(comp, w);
        } else if (w->damaged && !w->destroying) {
            if (w->damage_id) {
                xcb_damage_subtract(comp->xcb, w->damage_id, XCB_NONE, XCB_NONE);
            }
            vane_renderer_refresh_texture(comp, w);
        }
        if (!w->texture_bound)
            continue;

        bool is_1to1 = !w->anim_queue.active && !w->geom_animating && fabsf(sx - 1.0f) < 0.001f &&
                       fabsf(sy - 1.0f) < 0.001f && w->tex_width > 0 && w->tex_height > 0 &&
                       w->tex_width == (uint16_t)lroundf(draw_w) && w->tex_height == (uint16_t)lroundf(draw_h);
        if (is_1to1) {
            draw_x = roundf(draw_x);
            draw_y = roundf(draw_y);
            draw_w = (float)w->tex_width;
            draw_h = (float)w->tex_height;
        }

        float scaled_radius = (float)w->corner_radius * ((sx + sy) * 0.5f);
        if (w->is_panel_anchor && comp->screen_width > 0) {
            float fullSpan = (float)comp->screen_width;
            float marginSpan = fmaxf(1.0f, fullSpan * 0.04f);
            float marginRatio = fmaxf(0.0f, fminf(1.0f, (fullSpan - draw_w) / marginSpan));
            scaled_radius *= marginRatio;
        }
        float scaled_border = (float)w->border_width * ((sx + sy) * 0.5f);

        int clip_max_y = comp->screen_height;
        bool use_panel_clip = false;
        if (w->is_taskbar_ui && !w->is_panel_anchor && (w->anim_queue.active || fabsf(w->anim_offset_y) > 0.1f)) {
            int panel_y = vane_compositor_get_bottom_panel_y(comp, w);
            if (panel_y < comp->screen_height && w->y + (int)w->height <= panel_y) {
                clip_max_y = panel_y;
                if (draw_y >= (float)clip_max_y) {
                    continue;
                }
                if ((int)ceilf(draw_y + draw_h) > clip_max_y) {
                    use_panel_clip = true;
                }
            }
        }

        
        float surface_opacity = w->opacity;
        if (!comp->reduce_transparency && comp->blur.initialized && w->blur_region_count > 0) {
            int wx0 = (int)floorf(draw_x);
            int wy0 = (int)floorf(draw_y);
            int wx1 = (int)ceilf(draw_x + draw_w);
            int wy1 = (int)ceilf(draw_y + draw_h);
            if (wx0 < 0)
                wx0 = 0;
            if (wy0 < 0)
                wy0 = 0;
            if (wx1 > comp->screen_width)
                wx1 = comp->screen_width;
            if (wy1 > comp->screen_height)
                wy1 = comp->screen_height;

            float rscale = (sx + sy) * 0.5f;
            for (int r = 0; r < w->blur_region_count; ++r) {
                const vane_blur_region_t* reg = &w->blur_regions[r];
                if (reg->config.method == VANE_BLUR_METHOD_NONE || reg->width == 0 || reg->height == 0)
                    continue;
                int reg_x = (int)lroundf(draw_x + (float)reg->x * sx);
                int reg_y = (int)lroundf(draw_y + (float)reg->y * sy);
                int reg_w = (int)lroundf((float)reg->width * sx);
                int reg_h = (int)lroundf((float)reg->height * sy);
                int bx = (int)floorf(draw_x + (float)reg->x * sx);
                int by = (int)floorf(draw_y + (float)reg->y * sy);
                int bx1 = (int)ceilf(draw_x + (float)(reg->x + (int)reg->width) * sx);
                int by1 = (int)ceilf(draw_y + (float)(reg->y + (int)reg->height) * sy);
                if (bx < wx0)
                    bx = wx0;
                if (by < wy0)
                    by = wy0;
                if (bx1 > wx1)
                    bx1 = wx1;
                if (by1 > wy1)
                    by1 = wy1;
                int bw = bx1 - bx;
                int bh = by1 - by;
                if (bw <= 0 || bh <= 0)
                    continue;

                vane_profile_blur_begin(comp);
                if (vane_blur_render_region_direct(
                        &comp->blur, &reg->config, reg_x, reg_y, reg_w, reg_h, bx, by, bw, bh,
                        (float)reg->corner_radius * rscale, w->opacity, target_fbo,
                        target_fbo ? comp->scene_tex : 0, use_panel_clip, 0, comp->screen_height - clip_max_y,
                        comp->screen_width, clip_max_y)) {
                    active_program = 0;
                    glBindVertexArray(comp->vao);
                } else {
                    float blur_uv_sx = 1.0f, blur_uv_sy = 1.0f;
                    GLuint blur_tex = vane_blur_process_region_with_config(
                        &comp->blur, &reg->config, bx, by, bw, bh, target_fbo, target_fbo ? comp->scene_tex : 0,
                        &blur_uv_sx, &blur_uv_sy);
                    active_program = 0;
                    if (blur_tex) {
                        draw_blurred_backdrop_quad(comp, blur_tex, bx, by, bw, bh, (float)reg->corner_radius * rscale,
                                                   w->opacity, blur_uv_sx, blur_uv_sy, use_panel_clip, clip_max_y);
                        active_program = comp->shader_prog;
                    } else {
                        glBindVertexArray(comp->vao);
                    }
                }
                vane_profile_blur_end(comp);
            }
        } else {
            bool needs_blur = !comp->reduce_transparency && comp->blur.initialized &&
                              comp->blur.config.method != VANE_BLUR_METHOD_NONE && wants_backdrop(comp, w);
            if (needs_blur) {
                int reg_x = (int)lroundf(draw_x);
                int reg_y = (int)lroundf(draw_y);
                int reg_w = (int)lroundf(draw_w);
                int reg_h = (int)lroundf(draw_h);
                int bx = (int)floorf(draw_x);
                int by = (int)floorf(draw_y);
                int bw = (int)ceilf(draw_w);
                int bh = (int)ceilf(draw_h);
                if (bx < 0) {
                    bw += bx;
                    bx = 0;
                }
                if (by < 0) {
                    bh += by;
                    by = 0;
                }
                if (bx + bw > comp->screen_width)
                    bw = comp->screen_width - bx;
                if (by + bh > comp->screen_height)
                    bh = comp->screen_height - by;
                if (bw > 0 && bh > 0) {
                    vane_profile_blur_begin(comp);
                    if (vane_blur_render_region_direct(
                            &comp->blur, &comp->blur.config, reg_x, reg_y, reg_w, reg_h, bx, by, bw, bh, scaled_radius,
                            w->opacity, target_fbo, target_fbo ? comp->scene_tex : 0, use_panel_clip, 0,
                            comp->screen_height - clip_max_y, comp->screen_width, clip_max_y)) {
                        if (comp->panel_glass_enabled && w->panel_glass_surface)
                            surface_opacity *= 0.89f;
                        active_program = 0;
                        glBindVertexArray(comp->vao);
                    } else {
                        float blur_uv_sx = 1.0f, blur_uv_sy = 1.0f;
                        GLuint blur_tex = vane_blur_process_region_ex(&comp->blur, bx, by, bw, bh, target_fbo,
                                                                      target_fbo ? comp->scene_tex : 0, &blur_uv_sx,
                                                                      &blur_uv_sy);
                        active_program = 0;
                        if (blur_tex) {
                            if (comp->panel_glass_enabled && w->panel_glass_surface)
                                surface_opacity *= 0.89f;
                            draw_blurred_backdrop_quad(comp, blur_tex, bx, by, bw, bh, scaled_radius, w->opacity,
                                                       blur_uv_sx, blur_uv_sy, use_panel_clip, clip_max_y);
                            active_program = comp->shader_prog;
                        } else {
                            glBindVertexArray(comp->vao);
                        }
                    }
                    vane_profile_blur_end(comp);
                }
            }
        }

        float model[16];
        mat4_model(model, draw_x, draw_y, draw_w, draw_h);

        bool is_rect = (w->texture_target == GL_TEXTURE_RECTANGLE_ARB);
        bool has_corners = (scaled_radius > 0.5f || scaled_border > 0.5f);
        int is_premul = (w->depth == 32) ? 1 : 0;
        float tex_w = (float)(w->tex_width ? w->tex_width : w->width);
        float tex_h = (float)(w->tex_height ? w->tex_height : w->height);

        if (!has_corners) {
            
            if (is_rect) {
                if (active_program != comp->shader_prog_rect_simple) {
                    glUseProgram(comp->shader_prog_rect_simple);
                    active_program = comp->shader_prog_rect_simple;
                }
                glUniformMatrix4fv(comp->u_model_rect_simple, 1, GL_FALSE, model);
                glUniform2f(comp->u_size_rect_simple, tex_w, tex_h);
                glUniform1f(comp->u_opacity_rect_simple, surface_opacity);
                glUniform1i(comp->u_y_inverted_rect_simple, w->texture_y_inverted ? 1 : 0);
                glUniform1i(comp->u_premultiplied_rect_simple, is_premul);
            } else {
                if (active_program != comp->shader_prog_simple) {
                    glUseProgram(comp->shader_prog_simple);
                    active_program = comp->shader_prog_simple;
                }
                glUniformMatrix4fv(comp->u_model_simple, 1, GL_FALSE, model);
                glUniform1f(comp->u_opacity_simple, surface_opacity);
                glUniform1i(comp->u_y_inverted_simple, w->texture_y_inverted ? 1 : 0);
                glUniform1i(comp->u_premultiplied_simple, is_premul);
            }
        } else {
            
            if (is_rect) {
                if (active_program != comp->shader_prog_rect) {
                    glUseProgram(comp->shader_prog_rect);
                    active_program = comp->shader_prog_rect;
                }
                glUniformMatrix4fv(comp->u_model_rect, 1, GL_FALSE, model);
                glUniform2f(comp->u_tex_size_rect, tex_w, tex_h);
                glUniform2f(comp->u_size_rect, draw_w, draw_h);
                glUniform1f(comp->u_radius_rect, scaled_radius);
                glUniform1f(comp->u_border_width_rect, scaled_border);
                glUniform1f(comp->u_opacity_rect, surface_opacity);
                glUniform1i(comp->u_y_inverted_rect, w->texture_y_inverted ? 1 : 0);
                glUniform1i(comp->u_premultiplied_rect, is_premul);
            } else {
                if (active_program != comp->shader_prog) {
                    glUseProgram(comp->shader_prog);
                    active_program = comp->shader_prog;
                }
                glUniformMatrix4fv(comp->u_model, 1, GL_FALSE, model);
                glUniform2f(comp->u_size, draw_w, draw_h);
                glUniform1f(comp->u_radius, scaled_radius);
                glUniform1f(comp->u_border_width, scaled_border);
                glUniform1f(comp->u_opacity, surface_opacity);
                glUniform1i(comp->u_y_inverted, w->texture_y_inverted ? 1 : 0);
                glUniform1i(comp->u_premultiplied, is_premul);
                if (comp->u_uv_scale >= 0)
                    glUniform2f(comp->u_uv_scale, 1.0f, 1.0f);
            }
        }
        glBindTexture(w->texture_target, w->texture);
        GLenum desired_filter = is_1to1 ? GL_NEAREST : GL_LINEAR;
        if (w->tex_filter != desired_filter) {
            glTexParameteri(w->texture_target, GL_TEXTURE_MIN_FILTER, (GLint)desired_filter);
            glTexParameteri(w->texture_target, GL_TEXTURE_MAG_FILTER, (GLint)desired_filter);
            w->tex_filter = desired_filter;
        }
        if (use_panel_clip) {
            glEnable(GL_SCISSOR_TEST);
            glScissor(0, comp->screen_height - clip_max_y, comp->screen_width, clip_max_y);
        }
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        if (use_panel_clip) {
            glDisable(GL_SCISSOR_TEST);
        }
        drawn_windows++;
    }

    if (target_fbo != 0) {
        glBindFramebuffer(GL_READ_FRAMEBUFFER, target_fbo);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
        glBlitFramebuffer(0, 0, comp->screen_width, comp->screen_height, 0, 0, comp->screen_width, comp->screen_height,
                          GL_COLOR_BUFFER_BIT, GL_NEAREST);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
    }

    static bool logged_first_frame = false;
    if (!logged_first_frame) {
        vane_debug("[vane] First frame: managed=%d drawable=%d drawn=%d\n", comp->window_count, drawable_windows,
                   drawn_windows);
        logged_first_frame = true;
    }

    vane_profile_windows_end(comp);

    
    vane_profile_present_begin(comp);
    glBindVertexArray(0);
    glXSwapBuffers(comp->dpy, comp->glx_win);
    vane_profile_present_end(comp);

    
    for (int i = comp->window_count - 1; i >= 0; --i) {
        vane_win_t* w = &comp->windows[i];
        if (w->destroying && !w->anim_queue.active) {
            vane_debug("[vane] Window 0x%x destroyed animation complete, removing\n", w->id);
            if (w->damage_id) {
                xcb_damage_destroy(comp->xcb, w->damage_id);
                w->damage_id = XCB_NONE;
            }
            if (w->texture) {
                glDeleteTextures(1, &w->texture);
                w->texture = 0;
            }
            vane_win_release_pixmap(comp, w);
            if (i != comp->window_count - 1) {
                comp->windows[i] = comp->windows[comp->window_count - 1];
                comp->stacking_dirty = true;
            }
            comp->window_count--;
        }
    }

    if (has_active_anims) {
        comp->needs_redraw = true;
    }
}
