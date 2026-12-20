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

/* Exact 7-tap Gaussian (sigma_s = 1.1) discrete variance and cumulative level variances (including cubic B-spline). */
static const float k_prog_eff_var[VANE_KAWASE_MAX_LEVELS] = {
    0.0f, 2.5283f, 11.3083f, 46.4281f, 186.9073f, 748.8240f, 2996.4909f,
};
static const float k_prog_eff_sigma[VANE_KAWASE_MAX_LEVELS] = {
    0.0f, 1.5901f, 3.3628f, 6.8138f, 13.6714f, 27.3646f, 54.7402f,
};

static const char* vs_screen_quad_src =
    "#version 130\n"
    "in vec2 a_pos;\n"
    "in vec2 a_uv;\n"
    "uniform vec4 u_quad_rect;\n"
    "uniform vec2 u_screen_size;\n"
    "out vec2 v_screen_px;\n"
    "void main(void) {\n"
    "    vec2 px = u_quad_rect.xy + a_uv * u_quad_rect.zw;\n"
    "    v_screen_px = px;\n"
    "    vec2 ndc = (px / max(u_screen_size, vec2(1.0))) * 2.0 - 1.0;\n"
    "    gl_Position = vec4(ndc, 0.0, 1.0);\n"
    "}\n";

static const char* fs_prog_down_h0_src =
    "#version 130\n"
    "uniform sampler2D u_tex;\n"
    "uniform ivec2 u_tex_max;\n"
    "uniform vec4 u_src_rect;\n"
    "uniform int u_linear_light;\n"
    "in vec2 v_uv;\n"
    "out vec4 frag_color;\n"
    "vec3 srgb_to_linear(vec3 c) {\n"
    "    c = max(c, vec3(0.0));\n"
    "    vec3 lo = c * (1.0 / 12.92);\n"
    "    vec3 hi = pow((max(c, vec3(1e-6)) + 0.055) * (1.0 / 1.055), vec3(2.4));\n"
    "    return mix(lo, hi, step(vec3(0.04045), c));\n"
    "}\n"
    "void main(void) {\n"
    "    vec2 src_xy = u_src_rect.xy + v_uv * u_src_rect.zw - 0.5;\n"
    "    int base_x = int(floor(src_xy.x));\n"
    "    float f = fract(src_xy.x);\n"
    "    int y = clamp(int(floor(src_xy.y + 0.5)), 0, u_tex_max.y);\n"
    "    vec3 sum = vec3(0.0);\n"
    "    float wsum = 0.0;\n"
    "    for (int k = -3; k <= 4; ++k) {\n"
    "        float d = float(k) - f;\n"
    "        float w = exp(-(d * d) * (1.0 / 2.42));\n"
    "        int x = clamp(base_x + k, 0, u_tex_max.x);\n"
    "        vec3 c = texelFetch(u_tex, ivec2(x, y), 0).rgb;\n"
    "        if (u_linear_light != 0) c = srgb_to_linear(c);\n"
    "        sum += c * w;\n"
    "        wsum += w;\n"
    "    }\n"
    "    frag_color = vec4(sum / max(wsum, 1e-6), 1.0);\n"
    "}\n";

/* Exact 7-tap Gaussian (sigma_s = 1.1) collapsed to 5 hardware GL_LINEAR fetches on linear RGBA16F textures. */
static const char* fs_prog_down_sep_src =
    "#version 130\n"
    "uniform sampler2D u_tex;\n"
    "uniform vec2 u_tex_size;\n"
    "uniform vec2 u_dir;\n"
    "uniform vec2 u_clamp_min;\n"
    "uniform vec2 u_clamp_max;\n"
    "in vec2 v_uv;\n"
    "out vec4 frag_color;\n"
    "void main(void) {\n"
    "    vec2 step_uv = u_dir / max(u_tex_size, vec2(1.0));\n"
    "    vec3 c = texture(u_tex, clamp(v_uv, u_clamp_min, u_clamp_max)).rgb * 0.36303759;\n"
    "    c += texture(u_tex, clamp(v_uv + step_uv * 1.22449353, u_clamp_min, u_clamp_max)).rgb * 0.30967464;\n"
    "    c += texture(u_tex, clamp(v_uv - step_uv * 1.22449353, u_clamp_min, u_clamp_max)).rgb * 0.30967464;\n"
    "    c += texture(u_tex, clamp(v_uv + step_uv * 3.0, u_clamp_min, u_clamp_max)).rgb * 0.00880657;\n"
    "    c += texture(u_tex, clamp(v_uv - step_uv * 3.0, u_clamp_min, u_clamp_max)).rgb * 0.00880657;\n"
    "    frag_color = vec4(c, 1.0);\n"
    "}\n";

#define VANE_PYR_GLSL_HELPERS \
    "uniform sampler2D u_scene;\n" \
    "uniform sampler2D u_pyr_1;\n" \
    "uniform sampler2D u_pyr_2;\n" \
    "uniform sampler2D u_pyr_3;\n" \
    "uniform sampler2D u_pyr_4;\n" \
    "uniform sampler2D u_pyr_5;\n" \
    "uniform sampler2D u_pyr_6;\n" \
    "uniform vec2 u_pyr_valid[7];\n" \
    "uniform vec2 u_pyr_alloc[7];\n" \
    "uniform vec4 u_region_rect;\n" \
    "uniform vec4 u_halo_rect;\n" \
    "uniform vec2 u_screen_size;\n" \
    "uniform float u_corner_radius;\n" \
    "uniform float u_opacity;\n" \
    "uniform int u_max_level;\n" \
    "uniform int u_linear_light;\n" \
    "vec3 srgb_to_linear(vec3 c) {\n" \
    "    c = max(c, vec3(0.0));\n" \
    "    vec3 lo = c * (1.0 / 12.92);\n" \
    "    vec3 hi = pow((max(c, vec3(1e-6)) + 0.055) * (1.0 / 1.055), vec3(2.4));\n" \
    "    return mix(lo, hi, step(vec3(0.04045), c));\n" \
    "}\n" \
    "vec3 linear_to_srgb(vec3 c) {\n" \
    "    c = clamp(c, vec3(0.0), vec3(1.0));\n" \
    "    vec3 lo = c * 12.92;\n" \
    "    vec3 hi = 1.055 * pow(max(c, vec3(1e-6)), vec3(1.0 / 2.4)) - 0.055;\n" \
    "    return mix(lo, hi, step(vec3(0.0031308), c));\n" \
    "}\n" \
    "vec3 sample_bicubic_bspline(sampler2D tex, vec2 uv, vec2 tex_size, vec2 cmin, vec2 cmax) {\n" \
    "    vec2 coord = uv * tex_size - 0.5;\n" \
    "    vec2 f = fract(coord);\n" \
    "    vec2 f2 = f * f;\n" \
    "    vec2 f3 = f2 * f;\n" \
    "    vec2 omf = 1.0 - f;\n" \
    "    vec2 w0 = (omf * omf * omf) * (1.0 / 6.0);\n" \
    "    vec2 w1 = (3.0 * f3 - 6.0 * f2 + 4.0) * (1.0 / 6.0);\n" \
    "    vec2 w2 = (-3.0 * f3 + 3.0 * f2 + 3.0 * f + 1.0) * (1.0 / 6.0);\n" \
    "    vec2 w3 = f3 * (1.0 / 6.0);\n" \
    "    vec2 g0 = w0 + w1;\n" \
    "    vec2 g1 = w2 + w3;\n" \
    "    vec2 base = coord - f;\n" \
    "    vec2 h0 = ((w1 / max(g0, vec2(1e-6))) - 0.5 + base) / tex_size;\n" \
    "    vec2 h1 = ((w3 / max(g1, vec2(1e-6))) + 1.5 + base) / tex_size;\n" \
    "    vec3 s00 = texture(tex, clamp(vec2(h0.x, h0.y), cmin, cmax)).rgb;\n" \
    "    vec3 s10 = texture(tex, clamp(vec2(h1.x, h0.y), cmin, cmax)).rgb;\n" \
    "    vec3 s01 = texture(tex, clamp(vec2(h0.x, h1.y), cmin, cmax)).rgb;\n" \
    "    vec3 s11 = texture(tex, clamp(vec2(h1.x, h1.y), cmin, cmax)).rgb;\n" \
    "    return mix(mix(s00, s10, g1.x), mix(s01, s11, g1.x), g1.y);\n" \
    "}\n" \
    "vec3 sample_pyr_level(int lvl, vec2 sample_px) {\n" \
    "    if (lvl <= 0) {\n" \
    "        vec2 px = clamp(sample_px - u_halo_rect.xy, vec2(0.5), u_halo_rect.zw - 0.5);\n" \
    "        vec2 uv0 = px / vec2(textureSize(u_scene, 0));\n" \
    "        vec3 c = texture(u_scene, uv0).rgb;\n" \
    "        return (u_linear_light != 0) ? srgb_to_linear(c) : c;\n" \
    "    }\n" \
    "    vec2 rel = (sample_px - u_halo_rect.xy) / max(u_halo_rect.zw, vec2(1.0));\n" \
    "    vec2 valid = max(u_pyr_valid[lvl], vec2(1.0));\n" \
    "    vec2 alloc = max(u_pyr_alloc[lvl], vec2(1.0));\n" \
    "    vec2 uv = rel * (valid / alloc);\n" \
    "    vec2 cmin = 0.5 / alloc;\n" \
    "    vec2 cmax = max(cmin, (valid - 0.5) / alloc);\n" \
    "    if (lvl == 1) return sample_bicubic_bspline(u_pyr_1, uv, alloc, cmin, cmax);\n" \
    "    if (lvl == 2) return sample_bicubic_bspline(u_pyr_2, uv, alloc, cmin, cmax);\n" \
    "    if (lvl == 3) return sample_bicubic_bspline(u_pyr_3, uv, alloc, cmin, cmax);\n" \
    "    if (lvl == 4) return sample_bicubic_bspline(u_pyr_4, uv, alloc, cmin, cmax);\n" \
    "    if (lvl == 5) return sample_bicubic_bspline(u_pyr_5, uv, alloc, cmin, cmax);\n" \
    "    return sample_bicubic_bspline(u_pyr_6, uv, alloc, cmin, cmax);\n" \
    "}\n" \
    "vec3 sample_blur_sigma(vec2 sample_px, float sigma) {\n" \
    "    if (u_max_level <= 0 || sigma <= 0.05) {\n" \
    "        return sample_pyr_level(0, sample_px);\n" \
    "    }\n" \
    "    float vars[7];\n" \
    "    vars[0] = 0.0;\n" \
    "    vars[1] = 2.5283;\n" \
    "    vars[2] = 11.3083;\n" \
    "    vars[3] = 46.4281;\n" \
    "    vars[4] = 186.9073;\n" \
    "    vars[5] = 748.8240;\n" \
    "    vars[6] = 2996.4909;\n" \
    "    float v = sigma * sigma;\n" \
    "    int lo = 0;\n" \
    "    for (int i = 0; i < 6; ++i) {\n" \
    "        if (i >= u_max_level) break;\n" \
    "        if (v >= vars[i]) lo = i;\n" \
    "    }\n" \
    "    int hi = min(lo + 1, u_max_level);\n" \
    "    if (lo == hi || v >= vars[hi]) {\n" \
    "        return sample_pyr_level(hi, sample_px);\n" \
    "    }\n" \
    "    float alpha = (lo == hi || v >= vars[hi]) ? 1.0 : clamp((v - vars[lo]) / max(vars[hi] - vars[lo], 1e-4), 0.0, 1.0);\n" \
    "    if (alpha <= 0.002) return sample_pyr_level(lo, sample_px);\n" \
    "    if (alpha >= 0.998) return sample_pyr_level(hi, sample_px);\n" \
    "    vec3 acc = vec3(0.0);\n" \
    "    for (int pass = 0; pass < 2; ++pass) {\n" \
    "        int lvl = (pass == 0) ? lo : hi;\n" \
    "        float w = (pass == 0) ? (1.0 - alpha) : alpha;\n" \
    "        acc += sample_pyr_level(lvl, sample_px) * w;\n" \
    "    }\n" \
    "    return acc;\n" \
    "}\n" \
    "float rounded_box_sdf(vec2 p, vec2 b, float r) {\n" \
    "    float rr = min(r, min(b.x, b.y));\n" \
    "    vec2 q = abs(p) - b + vec2(rr);\n" \
    "    return min(max(q.x, q.y), 0.0) + length(max(q, 0.0)) - rr;\n" \
    "}\n"

static const char* fs_progressive_src =
    "#version 130\n"
    VANE_PYR_GLSL_HELPERS
    "uniform vec2 u_prog_dir;\n"
    "uniform float u_prog_start;\n"
    "uniform float u_prog_end;\n"
    "uniform float u_prog_sigma_min;\n"
    "uniform float u_prog_sigma_max;\n"
    "uniform float u_prog_curve;\n"
    "in vec2 v_screen_px;\n"
    "out vec4 frag_color;\n"
    "void main(void) {\n"
    "    vec2 half_size = max(u_region_rect.zw * 0.5, vec2(0.5));\n"
    "    vec2 p = v_screen_px - (u_region_rect.xy + half_size);\n"
    "    float mask = 1.0;\n"
    "    if (u_corner_radius > 0.5) {\n"
    "        float d = rounded_box_sdf(p, half_size, u_corner_radius);\n"
    "        mask = clamp(0.5 - d, 0.0, 1.0);\n"
    "        if (mask <= 0.001) discard;\n"
    "    }\n"
    "    float span = max(2.0 * (abs(u_prog_dir.x) * half_size.x + abs(u_prog_dir.y) * half_size.y), 1.0);\n"
    "    float s = dot(p, u_prog_dir) / span + 0.5;\n"
    "    float denom = u_prog_end - u_prog_start;\n"
    "    float t = (abs(denom) > 1e-4) ? clamp((s - u_prog_start) / denom, 0.0, 1.0) : step(u_prog_start, s);\n"
    "    t = pow(max(t, 0.0), max(u_prog_curve, 0.1));\n"
    "    float sigma = max(0.0, mix(u_prog_sigma_min, u_prog_sigma_max, t));\n"
    "    vec3 col = sample_blur_sigma(v_screen_px, sigma);\n"
    "    if (u_linear_light != 0) col = linear_to_srgb(col);\n"
    "    float alpha = u_opacity * mask;\n"
    "    frag_color = vec4(col * alpha, alpha);\n"
    "}\n";

static const char* fs_liquid_glass_src =
    "#version 130\n"
    VANE_PYR_GLSL_HELPERS
    "uniform float u_glass_ior;\n"
    "uniform float u_glass_thickness;\n"
    "uniform float u_glass_bevel;\n"
    "uniform int u_glass_profile;\n"
    "uniform float u_glass_dispersion;\n"
    "uniform float u_glass_frost;\n"
    "uniform float u_glass_specular;\n"
    "uniform float u_glass_saturation;\n"
    "uniform int u_glass_frost_lo;\n"
    "uniform int u_glass_frost_hi;\n"
    "uniform float u_glass_frost_alpha;\n"
    "in vec2 v_screen_px;\n"
    "out vec4 frag_color;\n"
    "vec2 refract_offset(vec3 N, float ior, float h) {\n"
    "    vec3 T = refract(vec3(0.0, 0.0, -1.0), N, 1.0 / max(ior, 1.01));\n"
    "    float t_hit = h / max(-T.z, 1e-4);\n"
    "    return T.xy * t_hit;\n"
    "}\n"
    "vec3 sample_glass_backdrop(vec2 sample_px) {\n"
    "    if (u_glass_frost_alpha <= 0.002 || u_glass_frost_lo == u_glass_frost_hi) {\n"
    "        return sample_pyr_level(u_glass_frost_lo, sample_px);\n"
    "    }\n"
    "    if (u_glass_frost_alpha >= 0.998) {\n"
    "        return sample_pyr_level(u_glass_frost_hi, sample_px);\n"
    "    }\n"
    "    vec3 acc = vec3(0.0);\n"
    "    for (int pass = 0; pass < 2; ++pass) {\n"
    "        int lvl = (pass == 0) ? u_glass_frost_lo : u_glass_frost_hi;\n"
    "        float w = (pass == 0) ? (1.0 - u_glass_frost_alpha) : u_glass_frost_alpha;\n"
    "        acc += sample_pyr_level(lvl, sample_px) * w;\n"
    "    }\n"
    "    return acc;\n"
    "}\n"
    "void main(void) {\n"
    "    vec2 half_size = max(u_region_rect.zw * 0.5, vec2(0.5));\n"
    "    vec2 p = v_screen_px - (u_region_rect.xy + half_size);\n"
    "    float rr = min(u_corner_radius, min(half_size.x, half_size.y));\n"
    "    vec2 q = abs(p) - half_size + vec2(rr);\n"
    "    float d = min(max(q.x, q.y), 0.0) + length(max(q, 0.0)) - rr;\n"
    "    float mask = clamp(0.5 - d, 0.0, 1.0);\n"
    "    if (mask <= 0.001) discard;\n"
    "    vec2 sg = vec2(p.x >= 0.0 ? 1.0 : -1.0, p.y >= 0.0 ? 1.0 : -1.0);\n"
    "    vec2 grad;\n"
    "    if (q.x > 0.0 && q.y > 0.0) {\n"
    "        float len = length(q);\n"
    "        grad = (len > 1e-6) ? (q / len) : vec2(0.70710678);\n"
    "    } else if (q.x > q.y) {\n"
    "        grad = vec2(1.0, 0.0);\n"
    "    } else {\n"
    "        grad = vec2(0.0, 1.0);\n"
    "    }\n"
    "    vec2 n_out = grad * sg;\n"
    "    float bevel_w = max(u_glass_bevel, 1.0);\n"
    "    float thick = max(u_glass_thickness, 0.0);\n"
    "    float u = clamp(-d / bevel_w, 0.0, 1.0);\n"
    "    float h = thick;\n"
    "    float slope = 0.0;\n"
    "    if (u < 0.9999 && thick > 0.01) {\n"
    "        float v = 1.0 - u;\n"
    "        float dhdu = 0.0;\n"
    "        if (u_glass_profile == 1) {\n"
    "            float s = max(2.0 * u - u * u, 1e-4);\n"
    "            float sq = sqrt(s);\n"
    "            h = thick * sq;\n"
    "            dhdu = thick * v / sq;\n"
    "        } else {\n"
    "            float v2 = v * v;\n"
    "            float s = max(1.0 - v2 * v2, 1e-4);\n"
    "            h = thick * pow(s, 0.25);\n"
    "            dhdu = thick * (v2 * v) / pow(s, 0.75);\n"
    "        }\n"
    "        slope = min(dhdu / bevel_w, 2.5);\n"
    "    }\n"
    "    vec3 N = normalize(vec3(n_out * slope, 1.0));\n"
    "    float n_g = max(u_glass_ior, 1.01);\n"
    "    vec2 dp_g = (u < 0.9999) ? refract_offset(N, n_g, h) : vec2(0.0);\n"
    "    vec3 col;\n"
    "    if (u_glass_dispersion > 0.001 && u < 0.9999) {\n"
    "        float n_r = max(1.01, n_g - 0.988884 * u_glass_dispersion);\n"
    "        float n_b = max(1.01, n_g + 1.011116 * u_glass_dispersion);\n"
    "        vec2 dp_r = refract_offset(N, n_r, h);\n"
    "        vec2 dp_b = refract_offset(N, n_b, h);\n"
    "        if (length(dp_r - dp_b) >= 0.25) {\n"
    "            col = vec3(0.0);\n"
    "            for (int ch = 0; ch < 3; ++ch) {\n"
    "                vec2 dp = (ch == 0) ? dp_r : ((ch == 1) ? dp_g : dp_b);\n"
    "                vec3 s = sample_glass_backdrop(v_screen_px + dp);\n"
    "                if (ch == 0) col.r = s.r;\n"
    "                else if (ch == 1) col.g = s.g;\n"
    "                else col.b = s.b;\n"
    "            }\n"
    "        } else {\n"
    "            col = sample_glass_backdrop(v_screen_px + dp_g);\n"
    "        }\n"
    "    } else {\n"
    "        col = sample_glass_backdrop(v_screen_px + dp_g);\n"
    "    }\n"
    "    float luma = dot(col, vec3(0.2126, 0.7152, 0.0722));\n"
    "    col = max(mix(vec3(luma), col, u_glass_saturation), vec3(0.0));\n"
    "    col *= exp(-vec3(0.0015, 0.0008, 0.0004) * h);\n"
    "    float f0 = (n_g - 1.0) / (n_g + 1.0);\n"
    "    f0 *= f0;\n"
    "    float ndv = max(N.z, 0.0);\n"
    "    float om = 1.0 - ndv;\n"
    "    float om2 = om * om;\n"
    "    float fresnel = f0 + (1.0 - f0) * (om2 * om2 * om);\n"
    "    vec3 V = vec3(0.0, 0.0, 1.0);\n"
    "    vec3 L1 = normalize(vec3(-0.45, 0.65, 0.61));\n"
    "    vec3 L2 = normalize(vec3(0.50, -0.70, 0.50));\n"
    "    vec3 H1 = normalize(L1 + V);\n"
    "    vec3 H2 = normalize(L2 + V);\n"
    "    float spec1 = pow(max(dot(N, H1), 0.0), 48.0);\n"
    "    float spec2 = pow(max(dot(N, H2), 0.0), 32.0) * 0.45;\n"
    "    float rim_band = 1.0 - smoothstep(0.0, 0.35, u);\n"
    "    float inner_rim = fresnel * rim_band * 0.28;\n"
    "    float env_mix = clamp(0.5 + 0.5 * N.y, 0.0, 1.0);\n"
    "    vec3 rim_col = mix(vec3(0.76, 0.80, 0.86), vec3(1.0, 1.0, 1.0), env_mix);\n"
    "    col += (rim_col * inner_rim + vec3(1.0) * (spec1 + spec2) * (0.25 + 0.75 * fresnel)) * u_glass_specular;\n"
    "    if (u_linear_light != 0) col = linear_to_srgb(col);\n"
    "    else col = clamp(col, 0.0, 1.0);\n"
    "    float alpha = u_opacity * mask;\n"
    "    frag_color = vec4(col * alpha, alpha);\n"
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
    blur->config.prog_angle = 90.0f;
    blur->config.prog_start = 0.0f;
    blur->config.prog_end = 1.0f;
    blur->config.prog_sigma_min = 0.0f;
    blur->config.prog_sigma_max = 24.0f;
    blur->config.prog_curve = 1.5f;
    blur->config.glass_ior = 1.50f;
    blur->config.glass_thickness = 22.0f;
    blur->config.glass_bevel = 28.0f;
    blur->config.glass_profile = VANE_GLASS_PROFILE_SQUIRCLE;
    blur->config.glass_dispersion = 0.035f;
    blur->config.glass_frost = 6.0f;
    blur->config.glass_specular = 0.55f;
    blur->config.glass_saturation = 1.20f;
    blur->prog_use_fp16 = true;

    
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

    blur->prog_down_h0_prog = create_program(vs_src, fs_prog_down_h0_src);
    if (!blur->prog_down_h0_prog) {
        vane_blur_destroy(blur);
        return false;
    }
    blur->u_ph0_tex = glGetUniformLocation(blur->prog_down_h0_prog, "u_tex");
    blur->u_ph0_tex_max = glGetUniformLocation(blur->prog_down_h0_prog, "u_tex_max");
    blur->u_ph0_src_rect = glGetUniformLocation(blur->prog_down_h0_prog, "u_src_rect");
    blur->u_ph0_src_uv_min = glGetUniformLocation(blur->prog_down_h0_prog, "u_src_uv_min");
    blur->u_ph0_src_uv_max = glGetUniformLocation(blur->prog_down_h0_prog, "u_src_uv_max");
    blur->u_ph0_linear_light = glGetUniformLocation(blur->prog_down_h0_prog, "u_linear_light");

    blur->prog_down_sep_prog = create_program(vs_src, fs_prog_down_sep_src);
    if (!blur->prog_down_sep_prog) {
        vane_blur_destroy(blur);
        return false;
    }
    blur->u_psep_tex = glGetUniformLocation(blur->prog_down_sep_prog, "u_tex");
    blur->u_psep_tex_size = glGetUniformLocation(blur->prog_down_sep_prog, "u_tex_size");
    blur->u_psep_dir = glGetUniformLocation(blur->prog_down_sep_prog, "u_dir");
    blur->u_psep_src_uv_min = glGetUniformLocation(blur->prog_down_sep_prog, "u_src_uv_min");
    blur->u_psep_src_uv_max = glGetUniformLocation(blur->prog_down_sep_prog, "u_src_uv_max");
    blur->u_psep_clamp_min = glGetUniformLocation(blur->prog_down_sep_prog, "u_clamp_min");
    blur->u_psep_clamp_max = glGetUniformLocation(blur->prog_down_sep_prog, "u_clamp_max");

    blur->progressive_prog = create_program(vs_screen_quad_src, fs_progressive_src);
    if (!blur->progressive_prog) {
        vane_blur_destroy(blur);
        return false;
    }
    blur->u_pr_scene = glGetUniformLocation(blur->progressive_prog, "u_scene");
    blur->u_pr_quad_rect = glGetUniformLocation(blur->progressive_prog, "u_quad_rect");
    blur->u_pr_region_rect = glGetUniformLocation(blur->progressive_prog, "u_region_rect");
    blur->u_pr_halo_rect = glGetUniformLocation(blur->progressive_prog, "u_halo_rect");
    blur->u_pr_screen_size = glGetUniformLocation(blur->progressive_prog, "u_screen_size");
    blur->u_pr_corner_radius = glGetUniformLocation(blur->progressive_prog, "u_corner_radius");
    blur->u_pr_opacity = glGetUniformLocation(blur->progressive_prog, "u_opacity");
    blur->u_pr_dir = glGetUniformLocation(blur->progressive_prog, "u_prog_dir");
    blur->u_pr_start = glGetUniformLocation(blur->progressive_prog, "u_prog_start");
    blur->u_pr_end = glGetUniformLocation(blur->progressive_prog, "u_prog_end");
    blur->u_pr_sigma_min = glGetUniformLocation(blur->progressive_prog, "u_prog_sigma_min");
    blur->u_pr_sigma_max = glGetUniformLocation(blur->progressive_prog, "u_prog_sigma_max");
    blur->u_pr_curve = glGetUniformLocation(blur->progressive_prog, "u_prog_curve");
    blur->u_pr_max_level = glGetUniformLocation(blur->progressive_prog, "u_max_level");
    blur->u_pr_linear_light = glGetUniformLocation(blur->progressive_prog, "u_linear_light");
    for (int i = 1; i < VANE_KAWASE_MAX_LEVELS; ++i) {
        char name[32];
        snprintf(name, sizeof(name), "u_pyr_%d", i);
        blur->u_pr_pyr[i] = glGetUniformLocation(blur->progressive_prog, name);
        snprintf(name, sizeof(name), "u_pyr_valid[%d]", i);
        blur->u_pr_pyr_valid[i] = glGetUniformLocation(blur->progressive_prog, name);
        snprintf(name, sizeof(name), "u_pyr_alloc[%d]", i);
        blur->u_pr_pyr_alloc[i] = glGetUniformLocation(blur->progressive_prog, name);
    }

    blur->liquid_glass_prog = create_program(vs_screen_quad_src, fs_liquid_glass_src);
    if (!blur->liquid_glass_prog) {
        vane_blur_destroy(blur);
        return false;
    }
    blur->u_lg_scene = glGetUniformLocation(blur->liquid_glass_prog, "u_scene");
    blur->u_lg_quad_rect = glGetUniformLocation(blur->liquid_glass_prog, "u_quad_rect");
    blur->u_lg_region_rect = glGetUniformLocation(blur->liquid_glass_prog, "u_region_rect");
    blur->u_lg_halo_rect = glGetUniformLocation(blur->liquid_glass_prog, "u_halo_rect");
    blur->u_lg_screen_size = glGetUniformLocation(blur->liquid_glass_prog, "u_screen_size");
    blur->u_lg_corner_radius = glGetUniformLocation(blur->liquid_glass_prog, "u_corner_radius");
    blur->u_lg_opacity = glGetUniformLocation(blur->liquid_glass_prog, "u_opacity");
    blur->u_lg_ior = glGetUniformLocation(blur->liquid_glass_prog, "u_glass_ior");
    blur->u_lg_thickness = glGetUniformLocation(blur->liquid_glass_prog, "u_glass_thickness");
    blur->u_lg_bevel = glGetUniformLocation(blur->liquid_glass_prog, "u_glass_bevel");
    blur->u_lg_profile = glGetUniformLocation(blur->liquid_glass_prog, "u_glass_profile");
    blur->u_lg_dispersion = glGetUniformLocation(blur->liquid_glass_prog, "u_glass_dispersion");
    blur->u_lg_frost = glGetUniformLocation(blur->liquid_glass_prog, "u_glass_frost");
    blur->u_lg_specular = glGetUniformLocation(blur->liquid_glass_prog, "u_glass_specular");
    blur->u_lg_saturation = glGetUniformLocation(blur->liquid_glass_prog, "u_glass_saturation");
    blur->u_lg_frost_lo = glGetUniformLocation(blur->liquid_glass_prog, "u_glass_frost_lo");
    blur->u_lg_frost_hi = glGetUniformLocation(blur->liquid_glass_prog, "u_glass_frost_hi");
    blur->u_lg_frost_alpha = glGetUniformLocation(blur->liquid_glass_prog, "u_glass_frost_alpha");
    blur->u_lg_max_level = glGetUniformLocation(blur->liquid_glass_prog, "u_max_level");
    blur->u_lg_linear_light = glGetUniformLocation(blur->liquid_glass_prog, "u_linear_light");
    for (int i = 1; i < VANE_KAWASE_MAX_LEVELS; ++i) {
        char name[32];
        snprintf(name, sizeof(name), "u_pyr_%d", i);
        blur->u_lg_pyr[i] = glGetUniformLocation(blur->liquid_glass_prog, name);
        snprintf(name, sizeof(name), "u_pyr_valid[%d]", i);
        blur->u_lg_pyr_valid[i] = glGetUniformLocation(blur->liquid_glass_prog, name);
        snprintf(name, sizeof(name), "u_pyr_alloc[%d]", i);
        blur->u_lg_pyr_alloc[i] = glGetUniformLocation(blur->liquid_glass_prog, name);
    }

    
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
    vane_debug("[vane-blur] Blur engine initialized (dual_kawase, box, gaussian, progressive, liquid_glass ready)\n");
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
    if (blur->prog_fbo[1])
        glDeleteFramebuffers(VANE_KAWASE_MAX_LEVELS - 1, &blur->prog_fbo[1]);
    if (blur->prog_tex[1])
        glDeleteTextures(VANE_KAWASE_MAX_LEVELS - 1, &blur->prog_tex[1]);
    if (blur->prog_tmp_fbo)
        glDeleteFramebuffers(1, &blur->prog_tmp_fbo);
    if (blur->prog_tmp_tex)
        glDeleteTextures(1, &blur->prog_tmp_tex);
    if (blur->prog_down_h0_prog)
        glDeleteProgram(blur->prog_down_h0_prog);
    if (blur->prog_down_sep_prog)
        glDeleteProgram(blur->prog_down_sep_prog);
    if (blur->progressive_prog)
        glDeleteProgram(blur->progressive_prog);
    if (blur->liquid_glass_prog)
        glDeleteProgram(blur->liquid_glass_prog);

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

static void copy_or_downsample_to_pingpong(vane_blur_t* blur, int x, int gl_y, int width, int height, int proc_w,
                                           int proc_h, GLuint main_fbo) {
    ensure_pingpong_fbo_size(blur, proc_w, proc_h);
    if (proc_w == width && proc_h == height) {
        glBindFramebuffer(GL_READ_FRAMEBUFFER, main_fbo);
        glBindTexture(GL_TEXTURE_2D, blur->texture[0]);
        glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, x, gl_y, width, height);
    } else {
        glBindFramebuffer(GL_READ_FRAMEBUFFER, main_fbo);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, blur->fbo[0]);
        glBlitFramebuffer(x, gl_y, x + width, gl_y + height, 0, 0, proc_w, proc_h, GL_COLOR_BUFFER_BIT, GL_LINEAR);
    }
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
        int ds = blur->config.downsample;
        if (ds < 1)
            ds = 1;
        if (ds > 4)
            ds = 4;
        int proc_w = (width + ds - 1) / ds;
        int proc_h = (height + ds - 1) / ds;
        if (proc_w < 1)
            proc_w = 1;
        if (proc_h < 1)
            proc_h = 1;
        copy_or_downsample_to_pingpong(blur, x, gl_y, width, height, proc_w, proc_h, main_fbo);
        result_tex = process_box(blur, proc_w, proc_h, out_uv_scale_x, out_uv_scale_y);
    } else if (blur->config.method == VANE_BLUR_METHOD_GAUSSIAN) {
        int ds = blur->config.downsample;
        if (ds < 1)
            ds = 1;
        if (ds > 4)
            ds = 4;
        int proc_w = (width + ds - 1) / ds;
        int proc_h = (height + ds - 1) / ds;
        if (proc_w < 1)
            proc_w = 1;
        if (proc_h < 1)
            proc_h = 1;
        copy_or_downsample_to_pingpong(blur, x, gl_y, width, height, proc_w, proc_h, main_fbo);
        result_tex = process_gaussian(blur, proc_w, proc_h, out_uv_scale_x, out_uv_scale_y);
    }

    
    glUseProgram(0);
    glBindVertexArray(0);
    glBindFramebuffer(GL_FRAMEBUFFER, main_fbo);
    glViewport(0, 0, blur->screen_width, blur->screen_height);
    glEnable(GL_BLEND);

    return result_tex;
}

GLuint vane_blur_process_region_with_config(vane_blur_t* blur, const vane_blur_config_t* cfg, int x, int y, int width,
                                            int height, GLuint main_fbo, GLuint scene_tex, float* out_uv_scale_x,
                                            float* out_uv_scale_y) {
    if (!blur || !cfg)
        return 0;
    vane_blur_config_t saved = blur->config;
    blur->config = *cfg;
    GLuint tex = vane_blur_process_region_ex(blur, x, y, width, height, main_fbo, scene_tex, out_uv_scale_x,
                                             out_uv_scale_y);
    blur->config = saved;
    return tex;
}

GLuint vane_blur_process_region(vane_blur_t* blur, int x, int y, int width, int height, GLuint main_fbo) {
    return vane_blur_process_region_ex(blur, x, y, width, height, main_fbo, 0, NULL, NULL);
}

static bool ensure_prog_pyramid_resources(vane_blur_t* blur, int halo_w, int halo_h, int max_level,
                                          int out_valid_w[VANE_KAWASE_MAX_LEVELS],
                                          int out_valid_h[VANE_KAWASE_MAX_LEVELS]) {
    if (max_level < 1)
        return true;
    if (max_level >= VANE_KAWASE_MAX_LEVELS)
        max_level = VANE_KAWASE_MAX_LEVELS - 1;

    out_valid_w[0] = halo_w;
    out_valid_h[0] = halo_h;
    for (int i = 1; i <= max_level; ++i) {
        out_valid_w[i] = (out_valid_w[i - 1] > 1) ? ((out_valid_w[i - 1] + 1) >> 1) : 1;
        out_valid_h[i] = (out_valid_h[i - 1] > 1) ? ((out_valid_h[i - 1] + 1) >> 1) : 1;
    }

    if (!blur->prog_tmp_fbo) {
        glGenFramebuffers(1, &blur->prog_tmp_fbo);
        glGenTextures(1, &blur->prog_tmp_tex);
        glBindTexture(GL_TEXTURE_2D, blur->prog_tmp_tex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D, 0, blur->prog_use_fp16 ? GL_RGBA16F : GL_RGBA8, 16, 16, 0, GL_RGBA,
                     blur->prog_use_fp16 ? GL_HALF_FLOAT : GL_UNSIGNED_BYTE, NULL);
        glBindFramebuffer(GL_FRAMEBUFFER, blur->prog_tmp_fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, blur->prog_tmp_tex, 0);
        if (blur->prog_use_fp16 && glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            blur->prog_use_fp16 = false;
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 16, 16, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
            vane_debug("[vane-blur] GL_RGBA16F FBO unsupported, falling back to GL_RGBA8 pyramid\n");
        }
        blur->prog_tmp_w = 16;
        blur->prog_tmp_h = 16;
    }

    GLint int_fmt = blur->prog_use_fp16 ? GL_RGBA16F : GL_RGBA8;
    GLenum pix_type = blur->prog_use_fp16 ? GL_HALF_FLOAT : GL_UNSIGNED_BYTE;

    if (out_valid_w[1] > blur->prog_tmp_w || halo_h > blur->prog_tmp_h) {
        int nw = out_valid_w[1] > blur->prog_tmp_w ? out_valid_w[1] : blur->prog_tmp_w;
        int nh = halo_h > blur->prog_tmp_h ? halo_h : blur->prog_tmp_h;
        blur->prog_tmp_w = nw;
        blur->prog_tmp_h = nh;
        glBindTexture(GL_TEXTURE_2D, blur->prog_tmp_tex);
        glTexImage2D(GL_TEXTURE_2D, 0, int_fmt, nw, nh, 0, GL_RGBA, pix_type, NULL);
    }

    if (!blur->prog_fbo[1]) {
        glGenFramebuffers(VANE_KAWASE_MAX_LEVELS - 1, &blur->prog_fbo[1]);
        glGenTextures(VANE_KAWASE_MAX_LEVELS - 1, &blur->prog_tex[1]);
        for (int i = 1; i < VANE_KAWASE_MAX_LEVELS; ++i) {
            glBindTexture(GL_TEXTURE_2D, blur->prog_tex[i]);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glBindFramebuffer(GL_FRAMEBUFFER, blur->prog_fbo[i]);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, blur->prog_tex[i], 0);
        }
    }

    for (int i = 1; i <= max_level; ++i) {
        if (out_valid_w[i] > blur->prog_w[i] || out_valid_h[i] > blur->prog_h[i]) {
            int nw = out_valid_w[i] > blur->prog_w[i] ? out_valid_w[i] : blur->prog_w[i];
            int nh = out_valid_h[i] > blur->prog_h[i] ? out_valid_h[i] : blur->prog_h[i];
            blur->prog_w[i] = nw;
            blur->prog_h[i] = nh;
            glBindTexture(GL_TEXTURE_2D, blur->prog_tex[i]);
            glTexImage2D(GL_TEXTURE_2D, 0, int_fmt, nw, nh, 0, GL_RGBA, pix_type, NULL);
        }
    }
    return true;
}

static void bind_sep_pass_uvs(GLint u_tex_size, GLint u_src_min, GLint u_src_max, GLint u_clamp_min, GLint u_clamp_max,
                              int valid_w, int valid_h, int alloc_w, int alloc_h) {
    float inv_w = 1.0f / (float)(alloc_w > 0 ? alloc_w : 1);
    float inv_h = 1.0f / (float)(alloc_h > 0 ? alloc_h : 1);
    float smax_x = (float)valid_w * inv_w;
    float smax_y = (float)valid_h * inv_h;
    float cmin_x = 0.5f * inv_w;
    float cmin_y = 0.5f * inv_h;
    float cmax_x = smax_x - 0.5f * inv_w;
    float cmax_y = smax_y - 0.5f * inv_h;
    if (cmin_x > cmax_x)
        cmin_x = cmax_x = 0.5f * smax_x;
    if (cmin_y > cmax_y)
        cmin_y = cmax_y = 0.5f * smax_y;
    glUniform2f(u_tex_size, (float)alloc_w, (float)alloc_h);
    glUniform2f(u_src_min, 0.0f, 0.0f);
    glUniform2f(u_src_max, smax_x, smax_y);
    glUniform2f(u_clamp_min, cmin_x, cmin_y);
    glUniform2f(u_clamp_max, cmax_x, cmax_y);
}

static int compute_needed_prog_level(float sigma_max) {
    if (sigma_max <= 0.05f)
        return 0;
    for (int i = 1; i < VANE_KAWASE_MAX_LEVELS; ++i) {
        if (k_prog_eff_sigma[i] >= sigma_max)
            return i;
    }
    return VANE_KAWASE_MAX_LEVELS - 1;
}

static int build_gaussian_scale_space(vane_blur_t* blur, GLuint scene_tex, int hx, int gl_hy, int hw, int hh,
                                      float need_sigma, int valid_w[VANE_KAWASE_MAX_LEVELS],
                                      int valid_h[VANE_KAWASE_MAX_LEVELS]) {
    int max_level = compute_needed_prog_level(need_sigma);
    if (max_level <= 0 || hw <= 0 || hh <= 0)
        return 0;

    if (!ensure_prog_pyramid_resources(blur, hw, hh, max_level, valid_w, valid_h))
        return 0;

    glDisable(GL_BLEND);
    glBindVertexArray(blur->vao);
    glActiveTexture(GL_TEXTURE0);

    /* Level 0 -> prog_tmp (horizontal exact subpixel 7/8-tap Gaussian + sRGB->Linear) */
    glUseProgram(blur->prog_down_h0_prog);
    glUniform1i(blur->u_ph0_tex, 0);
    glUniform2i(blur->u_ph0_tex_max, blur->screen_width > 0 ? blur->screen_width - 1 : 0,
                blur->screen_height > 0 ? blur->screen_height - 1 : 0);
    glUniform4f(blur->u_ph0_src_rect, (float)hx, (float)gl_hy, (float)hw, (float)hh);
    glUniform2f(blur->u_ph0_src_uv_min, 0.0f, 0.0f);
    glUniform2f(blur->u_ph0_src_uv_max, 1.0f, 1.0f);
    glUniform1i(blur->u_ph0_linear_light, blur->prog_use_fp16 ? 1 : 0);
    glBindFramebuffer(GL_FRAMEBUFFER, blur->prog_tmp_fbo);
    glViewport(0, 0, valid_w[1], hh);
    glBindTexture(GL_TEXTURE_2D, scene_tex);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);

    /* prog_tmp -> prog_tex[1] (vertical 5-fetch linear Gaussian) */
    glUseProgram(blur->prog_down_sep_prog);
    glUniform1i(blur->u_psep_tex, 0);
    glUniform2f(blur->u_psep_dir, 0.0f, 1.0f);
    bind_sep_pass_uvs(blur->u_psep_tex_size, blur->u_psep_src_uv_min, blur->u_psep_src_uv_max, blur->u_psep_clamp_min,
                      blur->u_psep_clamp_max, valid_w[1], hh, blur->prog_tmp_w, blur->prog_tmp_h);
    glBindFramebuffer(GL_FRAMEBUFFER, blur->prog_fbo[1]);
    glViewport(0, 0, valid_w[1], valid_h[1]);
    glBindTexture(GL_TEXTURE_2D, blur->prog_tmp_tex);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);

    /* Levels 1..max_level-1: separable H -> tmp -> V -> prog_tex[i+1] */
    for (int i = 1; i < max_level; ++i) {
        glUniform2f(blur->u_psep_dir, 1.0f, 0.0f);
        bind_sep_pass_uvs(blur->u_psep_tex_size, blur->u_psep_src_uv_min, blur->u_psep_src_uv_max,
                          blur->u_psep_clamp_min, blur->u_psep_clamp_max, valid_w[i], valid_h[i], blur->prog_w[i],
                          blur->prog_h[i]);
        glBindFramebuffer(GL_FRAMEBUFFER, blur->prog_tmp_fbo);
        glViewport(0, 0, valid_w[i + 1], valid_h[i]);
        glBindTexture(GL_TEXTURE_2D, blur->prog_tex[i]);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);

        glUniform2f(blur->u_psep_dir, 0.0f, 1.0f);
        bind_sep_pass_uvs(blur->u_psep_tex_size, blur->u_psep_src_uv_min, blur->u_psep_src_uv_max,
                          blur->u_psep_clamp_min, blur->u_psep_clamp_max, valid_w[i + 1], valid_h[i],
                          blur->prog_tmp_w, blur->prog_tmp_h);
        glBindFramebuffer(GL_FRAMEBUFFER, blur->prog_fbo[i + 1]);
        glViewport(0, 0, valid_w[i + 1], valid_h[i + 1]);
        glBindTexture(GL_TEXTURE_2D, blur->prog_tmp_tex);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    }

    (void)k_prog_eff_var;
    return max_level;
}

static void bind_pyramid_textures(const vane_blur_t* blur, GLuint scene_tex, int max_level, GLint u_scene,
                                  const GLint u_pyr[VANE_KAWASE_MAX_LEVELS],
                                  const GLint u_valid[VANE_KAWASE_MAX_LEVELS],
                                  const GLint u_alloc[VANE_KAWASE_MAX_LEVELS],
                                  const int valid_w[VANE_KAWASE_MAX_LEVELS],
                                  const int valid_h[VANE_KAWASE_MAX_LEVELS]) {
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, scene_tex);
    glUniform1i(u_scene, 0);
    for (int i = 1; i < VANE_KAWASE_MAX_LEVELS; ++i) {
        glActiveTexture((GLenum)(GL_TEXTURE0 + i));
        GLuint tex = (i <= max_level && blur->prog_tex[i]) ? blur->prog_tex[i] : scene_tex;
        glBindTexture(GL_TEXTURE_2D, tex);
        glUniform1i(u_pyr[i], i);
        float vw = (i <= max_level && valid_w[i] > 0) ? (float)valid_w[i] : 1.0f;
        float vh = (i <= max_level && valid_h[i] > 0) ? (float)valid_h[i] : 1.0f;
        float aw = (i <= max_level && blur->prog_w[i] > 0) ? (float)blur->prog_w[i] : 1.0f;
        float ah = (i <= max_level && blur->prog_h[i] > 0) ? (float)blur->prog_h[i] : 1.0f;
        glUniform2f(u_valid[i], vw, vh);
        glUniform2f(u_alloc[i], aw, ah);
    }
    glActiveTexture(GL_TEXTURE0);
}

bool vane_blur_render_region_direct(vane_blur_t* blur, const vane_blur_config_t* cfg, int reg_x, int reg_y, int reg_w,
                                    int reg_h, int clip_x, int clip_y, int clip_w, int clip_h, float corner_radius,
                                    float opacity, GLuint main_fbo, GLuint scene_tex, bool use_scissor, int scissor_x,
                                    int scissor_y, int scissor_w, int scissor_h) {
    if (!blur || !blur->initialized || !cfg || scene_tex == 0)
        return false;
    if (cfg->method != VANE_BLUR_METHOD_PROGRESSIVE && cfg->method != VANE_BLUR_METHOD_LIQUID_GLASS)
        return false;
    if (clip_w <= 0 || clip_h <= 0 || reg_w <= 0 || reg_h <= 0)
        return true;

    float need_sigma = 0.0f;
    int extra_margin = 0;
    if (cfg->method == VANE_BLUR_METHOD_PROGRESSIVE) {
        float smin = cfg->prog_sigma_min >= 0.0f ? cfg->prog_sigma_min : 0.0f;
        float smax = cfg->prog_sigma_max >= 0.0f ? cfg->prog_sigma_max : 24.0f;
        need_sigma = smin > smax ? smin : smax;
        if (need_sigma > 54.0f)
            need_sigma = 54.0f;
    } else {
        need_sigma = cfg->glass_frost >= 0.0f ? cfg->glass_frost : 6.0f;
        if (need_sigma > 54.0f)
            need_sigma = 54.0f;
        float thick = cfg->glass_thickness >= 0.0f ? cfg->glass_thickness : 22.0f;
        extra_margin = (int)ceilf(thick * 1.25f) + 8;
        if (extra_margin > 64)
            extra_margin = 64;
    }

    int halo = (int)ceilf(need_sigma * 3.0f) + extra_margin;
    if (halo > 96)
        halo = 96;

    int hx = clip_x - halo;
    int hy = clip_y - halo;
    int hx1 = clip_x + clip_w + halo;
    int hy1 = clip_y + clip_h + halo;
    if (hx < 0)
        hx = 0;
    if (hy < 0)
        hy = 0;
    if (hx1 > blur->screen_width)
        hx1 = blur->screen_width;
    if (hy1 > blur->screen_height)
        hy1 = blur->screen_height;
    int hw = hx1 - hx;
    int hh = hy1 - hy;
    int gl_hy = blur->screen_height - (hy + hh);
    int gl_reg_y = blur->screen_height - (reg_y + reg_h);
    int gl_clip_y = blur->screen_height - (clip_y + clip_h);

    int valid_w[VANE_KAWASE_MAX_LEVELS] = {0};
    int valid_h[VANE_KAWASE_MAX_LEVELS] = {0};
    int max_level = 0;
    if (need_sigma > 0.05f && hw > 0 && hh > 0) {
        max_level = build_gaussian_scale_space(blur, scene_tex, hx, gl_hy, hw, hh, need_sigma, valid_w, valid_h);
    }

    /* The final pass writes to the scene FBO. Sample its level-zero backdrop from
       a snapshot of this region, including the halo used for refraction. */
    glActiveTexture(GL_TEXTURE0);
    ensure_pingpong_fbo_size(blur, hw, hh);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, main_fbo);
    glBindTexture(GL_TEXTURE_2D, blur->texture[0]);
    glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, hx, gl_hy, hw, hh);

    glBindFramebuffer(GL_FRAMEBUFFER, main_fbo);
    glViewport(0, 0, blur->screen_width, blur->screen_height);
    glEnable(GL_BLEND);
    glBindVertexArray(blur->vao);

    if (use_scissor) {
        glEnable(GL_SCISSOR_TEST);
        glScissor(scissor_x, scissor_y, scissor_w, scissor_h);
    }

    if (cfg->method == VANE_BLUR_METHOD_PROGRESSIVE) {
        float angle_rad = cfg->prog_angle * (3.14159265358979323846f / 180.0f);
        float dx = cosf(angle_rad);
        float dy = -sinf(angle_rad); /* GL bottom-up: 90 deg ramps top -> bottom */
        glUseProgram(blur->progressive_prog);
        bind_pyramid_textures(blur, blur->texture[0], max_level, blur->u_pr_scene, blur->u_pr_pyr, blur->u_pr_pyr_valid,
                              blur->u_pr_pyr_alloc, valid_w, valid_h);
        glUniform4f(blur->u_pr_quad_rect, (float)clip_x, (float)gl_clip_y, (float)clip_w, (float)clip_h);
        glUniform4f(blur->u_pr_region_rect, (float)reg_x, (float)gl_reg_y, (float)reg_w, (float)reg_h);
        glUniform4f(blur->u_pr_halo_rect, (float)hx, (float)gl_hy, (float)(hw > 0 ? hw : 1), (float)(hh > 0 ? hh : 1));
        glUniform2f(blur->u_pr_screen_size, (float)blur->screen_width, (float)blur->screen_height);
        glUniform1f(blur->u_pr_corner_radius, corner_radius);
        glUniform1f(blur->u_pr_opacity, opacity);
        glUniform2f(blur->u_pr_dir, dx, dy);
        glUniform1f(blur->u_pr_start, cfg->prog_start);
        glUniform1f(blur->u_pr_end, cfg->prog_end);
        glUniform1f(blur->u_pr_sigma_min, cfg->prog_sigma_min >= 0.0f ? cfg->prog_sigma_min : 0.0f);
        glUniform1f(blur->u_pr_sigma_max, cfg->prog_sigma_max >= 0.0f ? cfg->prog_sigma_max : 24.0f);
        glUniform1f(blur->u_pr_curve, cfg->prog_curve >= 0.1f ? cfg->prog_curve : 1.5f);
        glUniform1i(blur->u_pr_max_level, max_level);
        glUniform1i(blur->u_pr_linear_light, blur->prog_use_fp16 ? 1 : 0);
    } else {
        float frost_sigma = cfg->glass_frost >= 0.0f ? cfg->glass_frost : 6.0f;
        int frost_lo = 0;
        int frost_hi = 0;
        float frost_alpha = 0.0f;
        if (max_level > 0 && frost_sigma > 0.05f) {
            float v = frost_sigma * frost_sigma;
            for (int i = 0; i < max_level; ++i) {
                if (v >= k_prog_eff_var[i])
                    frost_lo = i;
            }
            frost_hi = frost_lo + 1;
            if (frost_hi > max_level)
                frost_hi = max_level;
            if (frost_lo != frost_hi) {
                float denom = k_prog_eff_var[frost_hi] - k_prog_eff_var[frost_lo];
                frost_alpha = (v - k_prog_eff_var[frost_lo]) / (denom > 1e-4f ? denom : 1e-4f);
                if (frost_alpha < 0.0f)
                    frost_alpha = 0.0f;
                if (frost_alpha > 1.0f)
                    frost_alpha = 1.0f;
            }
        }
        glUseProgram(blur->liquid_glass_prog);
        bind_pyramid_textures(blur, blur->texture[0], max_level, blur->u_lg_scene, blur->u_lg_pyr, blur->u_lg_pyr_valid,
                              blur->u_lg_pyr_alloc, valid_w, valid_h);
        glUniform4f(blur->u_lg_quad_rect, (float)clip_x, (float)gl_clip_y, (float)clip_w, (float)clip_h);
        glUniform4f(blur->u_lg_region_rect, (float)reg_x, (float)gl_reg_y, (float)reg_w, (float)reg_h);
        glUniform4f(blur->u_lg_halo_rect, (float)hx, (float)gl_hy, (float)(hw > 0 ? hw : 1), (float)(hh > 0 ? hh : 1));
        glUniform2f(blur->u_lg_screen_size, (float)blur->screen_width, (float)blur->screen_height);
        glUniform1f(blur->u_lg_corner_radius, corner_radius);
        glUniform1f(blur->u_lg_opacity, opacity);
        glUniform1f(blur->u_lg_ior, cfg->glass_ior >= 1.01f ? cfg->glass_ior : 1.50f);
        glUniform1f(blur->u_lg_thickness, cfg->glass_thickness >= 0.0f ? cfg->glass_thickness : 22.0f);
        glUniform1f(blur->u_lg_bevel, cfg->glass_bevel >= 1.0f ? cfg->glass_bevel : 28.0f);
        glUniform1i(blur->u_lg_profile, cfg->glass_profile == VANE_GLASS_PROFILE_CIRCLE ? 1 : 0);
        glUniform1f(blur->u_lg_dispersion, cfg->glass_dispersion >= 0.0f ? cfg->glass_dispersion : 0.035f);
        glUniform1f(blur->u_lg_frost, frost_sigma);
        glUniform1f(blur->u_lg_specular, cfg->glass_specular >= 0.0f ? cfg->glass_specular : 0.55f);
        glUniform1f(blur->u_lg_saturation, cfg->glass_saturation >= 0.0f ? cfg->glass_saturation : 1.20f);
        glUniform1i(blur->u_lg_frost_lo, frost_lo);
        glUniform1i(blur->u_lg_frost_hi, frost_hi);
        glUniform1f(blur->u_lg_frost_alpha, frost_alpha);
        glUniform1i(blur->u_lg_max_level, max_level);
        glUniform1i(blur->u_lg_linear_light, blur->prog_use_fp16 ? 1 : 0);
    }

    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);

    if (use_scissor) {
        glDisable(GL_SCISSOR_TEST);
    }
    glUseProgram(0);
    glBindVertexArray(0);
    return true;
}
