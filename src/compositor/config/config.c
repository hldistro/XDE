#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE

#include <errno.h>
#include <libgen.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../core/compositor.h"
#include "config.h"

#include <lauxlib.h>
#include <lua.h>
#include <lualib.h>

static const char* default_lua_config[] = {
    "--  _    _____    _   ________  __________  __  _______ \n"
    "-- | |  / /   |  / | / / ____/ / ____/ __ \\/  |/  / __ \\\n"
    "-- | | / / /| | /  |/ / __/   / /   / / / / /|_/ / /_/ /\n"
    "-- | |/ / ___ |/ /|  / /___ _/ /___/ /_/ / /  / / ____/ \n"
    "-- |___/_/  |_/_/ |_/_____/(_)____/\\____/_/  /_/_/      \n"
    "--\n"
    "-- Vane Compositor Configuration (~/.config/vane/config.lua)\n"
    "-- Changes are applied automatically on save via inotify hot-reload.\n"
    "\n"
    "config = {\n"
    "    -- =========================================================================\n"
    "    -- 1. Performance & Display Settings\n"
    "    -- =========================================================================\n"
    "\n"
    "    -- OpenGL VSync synchronization (true / false).\n"
    "    -- false = lowest possible input latency (zero swap lag, recommended with NVIDIA Composition Pipeline).\n"
    "    -- true  = lock buffer swaps strictly to display VBlank pulses.\n"
    "    vsync = false,\n"
    "\n"
    "    -- Compositor target frame rate (FPS).\n"
    "    -- Set to match your monitor refresh rate (e.g., 60, 75, 120, 144, 240).\n"
    "    target_fps = 60,\n"
    "\n"
    "    -- Default window opacity (0.0 to 1.0, where 1.0 = fully opaque).\n"
    "    default_opacity = 1.0,\n"
    "\n"
    "    -- Subpixel anti-aliased corner rounding radius in pixels (SDF shader).\n"
    "    -- 0 = disabled (sharp rectangular corners), 8-16 = modern rounded corners.\n"
    "    corner_radius = 12,\n"
    "\n"
    "    -- Border width in pixels for seamless corner contour wrapping.\n"
    "    border_width = 2,\n"
    "\n"
    "    -- =========================================================================\n"
    "    -- 2. Fallback Animations\n"
    "    -- Used when corresponding Lua hooks below are omitted or return nil.\n"
    "    -- Available easing curves:\n"
    "    --   \"ease_out_quint\" - silky smooth modern deceleration (recommended)\n"
    "    --   \"ease_out_cubic\" - classic cubic deceleration\n"
    "    --   \"ease_in_cubic\"  - acceleration curve for clean window dismissals\n"
    "    --   \"hypr\"           - bouncy spring curve inspired by Hyprland\n"
    "    --   \"ease_out_back\"  - subtle overshoot / spring effect\n"
    "    --   \"linear\"         - linear interpolation\n"
    "    -- =========================================================================\n"
    "    animations = {\n"
    "        -- New window opening animation\n"
    "        window_open      = { enabled = true, duration = 200, easing = \"ease_out_cubic\" },\n"
    "\n"
    "        -- Window close / dismissal animation\n"
    "        window_close     = { enabled = true, duration = 180, easing = \"ease_in_cubic\" },\n"
    "\n"
    "        -- Workspace transition animation\n"
    "        workspace_switch = { enabled = true, duration = 240, easing = \"ease_out_cubic\" },\n"
    "\n"
    "        -- Smooth window resize & geometry movement transitions\n"
    "        geometry_change  = { enabled = true, duration = 120, easing = \"ease_out_quint\" },\n"
    "    },\n"
    "\n"
    "    -- =========================================================================\n"
    "    -- =========================================================================\n"
    "    -- 3. Background Blur\n"
    "    -- Supported algorithms: \"dual_kawase\", \"box\", \"gaussian\", \"none\"\n"
    "    -- =========================================================================\n"
    "    blur = {\n"
    "        -- Enable or disable background blur behind translucent windows\n"
    "        enabled = false,\n"
    "\n"
    "        -- Blur algorithm: \"dual_kawase\", \"box\", \"gaussian\", or \"none\"\n"
    "        method = \"dual_kawase\",\n"
    "\n"
    "        -- [Dual Kawase settings]\n"
    "        iterations = 3,       -- Number of pyramid downsample/upsample passes (1..6)\n"
    "        offset = 2.0,         -- Sample spread multiplier (0.5..5.0)\n"
    "        -- strength = 5,      -- Alternative preset strength (1..20)\n"
    "\n"
    "        -- [Gaussian / Box blur settings]\n"
    "        radius = 12,          -- Blur radius in pixels (1..30)\n"
    "        deviation = 6.0,      -- Gaussian standard deviation (sigma)\n"
    "        passes = 1,           -- Number of blur passes (1..5)\n"
    "        downsample = 1,       -- 1 = full resolution, 2 = half resolution\n"
    "    },\n"
    "\n",
    "    -- =========================================================================\n"
    "    -- 4. Window Rules\n"
    "    -- Match windows by WM_CLASS or WM_NAME to override defaults.\n"
    "    -- =========================================================================\n"
    "    rules = {\n"
    "        -- Panels and status bars (keep sharp corners and place on top layer)\n"
    "        { match_class = \"polybar\", is_dock = true, corner_radius = 0 },\n"
    "        { match_class = \"i3bar\",   is_dock = true, corner_radius = 0 },\n"
    "\n"
    "        -- Translucent terminal examples with background blur enabled\n"
    "        { match_class = \"Alacritty\", opacity = 0.90, blur = true, corner_radius = 12 },\n"
    "        { match_class = \"kitty\",     opacity = 0.90, blur = true, corner_radius = 12 },\n"
    "\n"
    "        -- Example: disable rounded corners for media players\n"
    "        -- { match_class = \"vlc\", corner_radius = 0 },\n"
    "    },\n"
    "\n"
    "    -- =========================================================================\n"
    "    -- 5. Lua Animation Hooks (Custom Scriptable Logic)\n"
    "    -- =========================================================================\n"
    "\n"
    "    -- Window open hook:\n"
    "    -- Receives `win` table: win.class, win.title, win.target_opacity, win.id.\n"
    "    -- Returns animation steps with scale, fade, slide_x, slide_y, duration, easing.\n"
    "    on_window_open = function(win)\n"
    "        return {\n"
    "            {\n"
    "                -- Soft pop-in from 88% scale to 100%\n"
    "                scale    = { from = 0.88, to = 1.0 },\n"
    "                -- Smooth fade-in to window's target opacity\n"
    "                fade     = { from = 0.0, to = win.target_opacity },\n"
    "                duration = 220,\n"
    "                easing   = \"hypr\",\n"
    "            }\n"
    "        }\n"
    "    end,\n"
    "\n"
    "    -- Window close hook:\n"
    "    -- Triggered before the window is unmapped/destroyed in X11.\n"
    "    on_window_close = function(win)\n"
    "        return {\n"
    "            {\n"
    "                -- Slight scale-down and fade-out\n"
    "                scale    = { from = 1.0, to = 0.90 },\n"
    "                fade     = { from = win.opacity, to = 0.0 },\n"
    "                duration = 180,\n"
    "                easing   = \"ease_out_quint\",\n"
    "            }\n"
    "        }\n"
    "    end,\n"
    "\n"
    "    -- Workspace switch hook:\n"
    "    -- Receives `event` table:\n"
    "    --   event.delta (> 0 right/next, < 0 left/prev, 0 same workspace)\n"
    "    --   event.screen_width, event.screen_height\n"
    "    on_workspace_switch = function(event)\n"
    "        -- In-place switch: smooth fade transition\n"
    "        if event.delta == 0 then\n"
    "            return {\n"
    "                out_animation = { { fade = { 1.0, 0.0 }, duration = 160, easing = \"ease_out_quint\" } },\n"
    "                in_animation  = { { fade = { 0.0, 1.0 }, duration = 160, easing = \"ease_out_quint\" } },\n"
    "            }\n"
    "        end\n"
    "\n"
    "        local dir = event.delta > 0 and 1 or -1\n"
    "        local offset = event.screen_width * 0.40\n"
    "\n"
    "        return {\n"
    "            -- Outgoing workspace windows animation\n"
    "            out_animation = {\n"
    "                {\n"
    "                    slide_x  = { 0, dir * offset },\n"
    "                    scale    = { 1.0, 0.96 },\n"
    "                    fade     = { 1.0, 0.30 },\n"
    "                    duration = 120,\n"
    "                    easing   = \"ease_out_quint\",\n"
    "                }\n"
    "            },\n"
    "            -- Incoming workspace windows animation\n"
    "            in_animation = {\n"
    "                {\n"
    "                    slide_x  = { -dir * offset, 0 },\n"
    "                    scale    = { 0.96, 1.0 },\n"
    "                    fade     = { 0.30, 1.0 },\n"
    "                    duration = 260,\n"
    "                    easing   = \"ease_out_quint\",\n"
    "                }\n"
    "            }\n"
    "        }\n"
    "    end,\n"
    "}\n"
    "\n"
    "return config\n",
    NULL};

static void set_defaults(vane_config_t* cfg) {
    cfg->vsync = true;
    cfg->target_fps = 120;
    cfg->default_opacity = 1.0f;
    cfg->corner_radius = 0;
    cfg->border_width = 2;

    cfg->animations.window_open.enabled = true;
    cfg->animations.window_open.duration_ms = 240;
    strncpy(cfg->animations.window_open.easing, "smooth_out", sizeof(cfg->animations.window_open.easing) - 1);

    cfg->animations.window_close.enabled = true;
    cfg->animations.window_close.duration_ms = 190;
    strncpy(cfg->animations.window_close.easing, "smooth_close", sizeof(cfg->animations.window_close.easing) - 1);

    cfg->animations.window_minimize.enabled = true;
    cfg->animations.window_minimize.duration_ms = 240;
    strncpy(cfg->animations.window_minimize.easing, "smooth_close",
            sizeof(cfg->animations.window_minimize.easing) - 1);

    cfg->animations.window_unminimize.enabled = true;
    cfg->animations.window_unminimize.duration_ms = 260;
    strncpy(cfg->animations.window_unminimize.easing, "smooth_out",
            sizeof(cfg->animations.window_unminimize.easing) - 1);

    cfg->animations.taskbar_open.enabled = true;
    cfg->animations.taskbar_open.duration_ms = 250;
    strncpy(cfg->animations.taskbar_open.easing, "smooth_out", sizeof(cfg->animations.taskbar_open.easing) - 1);

    cfg->animations.taskbar_close.enabled = true;
    cfg->animations.taskbar_close.duration_ms = 190;
    strncpy(cfg->animations.taskbar_close.easing, "smooth_close", sizeof(cfg->animations.taskbar_close.easing) - 1);

    cfg->animations.notification_open.enabled = true;
    cfg->animations.notification_open.duration_ms = 270;
    strncpy(cfg->animations.notification_open.easing, "smooth_out",
            sizeof(cfg->animations.notification_open.easing) - 1);

    cfg->animations.notification_close.enabled = true;
    cfg->animations.notification_close.duration_ms = 200;
    strncpy(cfg->animations.notification_close.easing, "smooth_close",
            sizeof(cfg->animations.notification_close.easing) - 1);

    cfg->animations.workspace_switch.enabled = true;
    cfg->animations.workspace_switch.duration_ms = 280;
    strncpy(cfg->animations.workspace_switch.easing, "smooth",
            sizeof(cfg->animations.workspace_switch.easing) - 1);

    cfg->animations.geometry_change.enabled = true;
    cfg->animations.geometry_change.duration_ms = 250;
    strncpy(cfg->animations.geometry_change.easing, "smooth_out",
            sizeof(cfg->animations.geometry_change.easing) - 1);

    cfg->blur.enabled = true;
    strncpy(cfg->blur.method, "dual_kawase", sizeof(cfg->blur.method) - 1);
    cfg->blur.radius = 12;
    cfg->blur.deviation = 6.0f;
    cfg->blur.downsample = 1;
    cfg->blur.passes = 1;
    cfg->blur.strength = 5;
    cfg->blur.iterations = 3;
    cfg->blur.offset = 2.0f;
    cfg->blur.prog_angle = 90.0f;
    cfg->blur.prog_start = 0.0f;
    cfg->blur.prog_end = 1.0f;
    cfg->blur.prog_sigma_min = 0.0f;
    cfg->blur.prog_sigma_max = 24.0f;
    cfg->blur.prog_curve = 1.5f;
    cfg->blur.glass_ior = 1.50f;
    cfg->blur.glass_thickness = 22.0f;
    cfg->blur.glass_bevel = 28.0f;
    cfg->blur.glass_profile = VANE_GLASS_PROFILE_SQUIRCLE;
    cfg->blur.glass_dispersion = 0.035f;
    cfg->blur.glass_frost = 6.0f;
    cfg->blur.glass_specular = 0.55f;
    cfg->blur.glass_saturation = 1.20f;

    cfg->profile_enabled = false;
    cfg->profile_verbose = false;
    cfg->profile_interval_ms = 1000;

    cfg->rule_count = 0;
}

static void ensure_default_config_exists(const char* path) {
    if (access(path, F_OK) == 0)
        return;

    char dir_copy[512];
    strncpy(dir_copy, path, sizeof(dir_copy) - 1);
    dir_copy[sizeof(dir_copy) - 1] = '\0';
    char* dir = dirname(dir_copy);

    mkdir(dir, 0755);

    FILE* f = fopen(path, "w");
    if (f) {
        for (int i = 0; default_lua_config[i]; ++i) {
            fputs(default_lua_config[i], f);
        }
        fclose(f);
        vane_debug("[vane-config] Created default configuration at %s\n", path);
    }
}

static void parse_anim_cfg_field(lua_State* L, const char* name, vane_anim_cfg_t* out) {
    lua_getfield(L, -1, name);
    if (lua_istable(L, -1)) {
        lua_getfield(L, -1, "enabled");
        if (lua_isboolean(L, -1))
            out->enabled = lua_toboolean(L, -1);
        lua_pop(L, 1);

        lua_getfield(L, -1, "duration");
        if (lua_isnumber(L, -1))
            out->duration_ms = (uint32_t)lua_tointeger(L, -1);
        lua_pop(L, 1);

        lua_getfield(L, -1, "easing");
        if (lua_isstring(L, -1)) {
            snprintf(out->easing, sizeof(out->easing), "%s", lua_tostring(L, -1));
        }
        lua_pop(L, 1);
    }
    lua_pop(L, 1);
}

static bool parse_lua_config(vane_config_t* cfg, const char* path) {
    lua_State* L = luaL_newstate();
    if (!L) {
        fprintf(stderr, "[vane-config] Failed to initialize Lua runtime\n");
        return false;
    }
    luaL_openlibs(L);

    if (luaL_dofile(L, path) != LUA_OK) {
        fprintf(stderr, "[vane-config] Error executing %s: %s\n", path, lua_tostring(L, -1));
        lua_close(L);
        return false;
    }

    if (!lua_istable(L, -1)) {
        lua_getglobal(L, "config");
        if (!lua_istable(L, -1)) {
            fprintf(stderr, "[vane-config] %s must return a config table or define 'config'\n", path);
            lua_close(L);
            return false;
        }
    }

    
    lua_getfield(L, -1, "vsync");
    if (lua_isboolean(L, -1))
        cfg->vsync = lua_toboolean(L, -1);
    lua_pop(L, 1);

    
    lua_getfield(L, -1, "target_fps");
    if (lua_isnil(L, -1)) {
        lua_pop(L, 1);
        lua_getfield(L, -1, "fps");
    }
    if (lua_isnil(L, -1)) {
        lua_pop(L, 1);
        lua_getfield(L, -1, "max_fps");
    }
    if (lua_isnumber(L, -1)) {
        int fps = (int)lua_tointeger(L, -1);
        if (fps >= 10 && fps <= 360)
            cfg->target_fps = fps;
    }
    lua_pop(L, 1);

    
    lua_getfield(L, -1, "default_opacity");
    if (lua_isnumber(L, -1)) {
        float op = (float)lua_tonumber(L, -1);
        if (op > 0.0f && op <= 1.0f)
            cfg->default_opacity = op;
    }
    lua_pop(L, 1);

    
    lua_getfield(L, -1, "corner_radius");
    if (lua_isnumber(L, -1)) {
        int r = (int)lua_tointeger(L, -1);
        cfg->corner_radius = r >= 0 ? r : 0;
    }
    lua_pop(L, 1);

    
    lua_getfield(L, -1, "border_width");
    if (lua_isnumber(L, -1)) {
        int bw = (int)lua_tointeger(L, -1);
        cfg->border_width = bw >= 0 ? bw : 0;
    }
    lua_pop(L, 1);

    
    lua_getfield(L, -1, "animations");
    if (lua_istable(L, -1)) {
        parse_anim_cfg_field(L, "window_open", &cfg->animations.window_open);
        parse_anim_cfg_field(L, "window_close", &cfg->animations.window_close);
        parse_anim_cfg_field(L, "window_minimize", &cfg->animations.window_minimize);
        parse_anim_cfg_field(L, "window_unminimize", &cfg->animations.window_unminimize);
        parse_anim_cfg_field(L, "taskbar_open", &cfg->animations.taskbar_open);
        parse_anim_cfg_field(L, "taskbar_close", &cfg->animations.taskbar_close);
        parse_anim_cfg_field(L, "notification_open", &cfg->animations.notification_open);
        parse_anim_cfg_field(L, "notification_close", &cfg->animations.notification_close);
        parse_anim_cfg_field(L, "workspace_switch", &cfg->animations.workspace_switch);
        parse_anim_cfg_field(L, "geometry_change", &cfg->animations.geometry_change);
    }
    lua_pop(L, 1);

    
    lua_getfield(L, -1, "blur");
    if (lua_istable(L, -1)) {
        lua_getfield(L, -1, "enabled");
        if (lua_isboolean(L, -1))
            cfg->blur.enabled = lua_toboolean(L, -1);
        lua_pop(L, 1);

        lua_getfield(L, -1, "method");
        if (lua_isstring(L, -1)) {
            strncpy(cfg->blur.method, lua_tostring(L, -1), sizeof(cfg->blur.method) - 1);
        }
        lua_pop(L, 1);

        lua_getfield(L, -1, "radius");
        if (lua_isnumber(L, -1))
            cfg->blur.radius = (int)lua_tointeger(L, -1);
        lua_pop(L, 1);

        lua_getfield(L, -1, "deviation");
        if (lua_isnumber(L, -1))
            cfg->blur.deviation = (float)lua_tonumber(L, -1);
        lua_pop(L, 1);

        lua_getfield(L, -1, "downsample");
        if (lua_isnumber(L, -1))
            cfg->blur.downsample = (int)lua_tointeger(L, -1);
        lua_pop(L, 1);

        lua_getfield(L, -1, "passes");
        if (lua_isnumber(L, -1))
            cfg->blur.passes = (int)lua_tointeger(L, -1);
        lua_pop(L, 1);

        lua_getfield(L, -1, "strength");
        if (lua_isnumber(L, -1))
            cfg->blur.strength = (int)lua_tointeger(L, -1);
        lua_pop(L, 1);

        lua_getfield(L, -1, "iterations");
        if (lua_isnumber(L, -1))
            cfg->blur.iterations = (int)lua_tointeger(L, -1);
        lua_pop(L, 1);

        lua_getfield(L, -1, "offset");
        if (lua_isnumber(L, -1))
            cfg->blur.offset = (float)lua_tonumber(L, -1);
        lua_pop(L, 1);

        /* Progressive blur flat fields */
        lua_getfield(L, -1, "prog_angle");
        if (lua_isnumber(L, -1))
            cfg->blur.prog_angle = (float)lua_tonumber(L, -1);
        lua_pop(L, 1);
        lua_getfield(L, -1, "prog_start");
        if (lua_isnumber(L, -1))
            cfg->blur.prog_start = (float)lua_tonumber(L, -1);
        lua_pop(L, 1);
        lua_getfield(L, -1, "prog_end");
        if (lua_isnumber(L, -1))
            cfg->blur.prog_end = (float)lua_tonumber(L, -1);
        lua_pop(L, 1);
        lua_getfield(L, -1, "prog_sigma_min");
        if (lua_isnumber(L, -1))
            cfg->blur.prog_sigma_min = (float)lua_tonumber(L, -1);
        lua_pop(L, 1);
        lua_getfield(L, -1, "prog_sigma_max");
        if (lua_isnumber(L, -1))
            cfg->blur.prog_sigma_max = (float)lua_tonumber(L, -1);
        lua_pop(L, 1);
        lua_getfield(L, -1, "prog_curve");
        if (lua_isnumber(L, -1))
            cfg->blur.prog_curve = (float)lua_tonumber(L, -1);
        lua_pop(L, 1);

        /* Optional nested progressive = { ... } table */
        lua_getfield(L, -1, "progressive");
        if (lua_istable(L, -1)) {
            lua_getfield(L, -1, "angle");
            if (lua_isnumber(L, -1))
                cfg->blur.prog_angle = (float)lua_tonumber(L, -1);
            lua_pop(L, 1);
            lua_getfield(L, -1, "start");
            if (lua_isnumber(L, -1))
                cfg->blur.prog_start = (float)lua_tonumber(L, -1);
            lua_pop(L, 1);
            lua_getfield(L, -1, "end");
            if (lua_isnumber(L, -1))
                cfg->blur.prog_end = (float)lua_tonumber(L, -1);
            lua_pop(L, 1);
            lua_getfield(L, -1, "sigma_min");
            if (lua_isnumber(L, -1))
                cfg->blur.prog_sigma_min = (float)lua_tonumber(L, -1);
            lua_pop(L, 1);
            lua_getfield(L, -1, "sigma_max");
            if (lua_isnumber(L, -1))
                cfg->blur.prog_sigma_max = (float)lua_tonumber(L, -1);
            lua_pop(L, 1);
            lua_getfield(L, -1, "curve");
            if (lua_isnumber(L, -1))
                cfg->blur.prog_curve = (float)lua_tonumber(L, -1);
            lua_pop(L, 1);
        }
        lua_pop(L, 1);

        /* Liquid glass flat fields */
        lua_getfield(L, -1, "glass_ior");
        if (lua_isnumber(L, -1))
            cfg->blur.glass_ior = (float)lua_tonumber(L, -1);
        lua_pop(L, 1);
        lua_getfield(L, -1, "glass_thickness");
        if (lua_isnumber(L, -1))
            cfg->blur.glass_thickness = (float)lua_tonumber(L, -1);
        lua_pop(L, 1);
        lua_getfield(L, -1, "glass_bevel");
        if (lua_isnumber(L, -1))
            cfg->blur.glass_bevel = (float)lua_tonumber(L, -1);
        lua_pop(L, 1);
        lua_getfield(L, -1, "glass_profile");
        if (lua_isstring(L, -1)) {
            cfg->blur.glass_profile = (strcmp(lua_tostring(L, -1), "circle") == 0) ? VANE_GLASS_PROFILE_CIRCLE
                                                                                   : VANE_GLASS_PROFILE_SQUIRCLE;
        } else if (lua_isnumber(L, -1)) {
            cfg->blur.glass_profile = (lua_tointeger(L, -1) == 1) ? VANE_GLASS_PROFILE_CIRCLE
                                                                  : VANE_GLASS_PROFILE_SQUIRCLE;
        }
        lua_pop(L, 1);
        lua_getfield(L, -1, "glass_dispersion");
        if (lua_isnumber(L, -1))
            cfg->blur.glass_dispersion = (float)lua_tonumber(L, -1);
        lua_pop(L, 1);
        lua_getfield(L, -1, "glass_frost");
        if (lua_isnumber(L, -1))
            cfg->blur.glass_frost = (float)lua_tonumber(L, -1);
        lua_pop(L, 1);
        lua_getfield(L, -1, "glass_specular");
        if (lua_isnumber(L, -1))
            cfg->blur.glass_specular = (float)lua_tonumber(L, -1);
        lua_pop(L, 1);
        lua_getfield(L, -1, "glass_saturation");
        if (lua_isnumber(L, -1))
            cfg->blur.glass_saturation = (float)lua_tonumber(L, -1);
        lua_pop(L, 1);

        /* Optional nested liquid_glass = { ... } table */
        lua_getfield(L, -1, "liquid_glass");
        if (lua_istable(L, -1)) {
            lua_getfield(L, -1, "ior");
            if (lua_isnumber(L, -1))
                cfg->blur.glass_ior = (float)lua_tonumber(L, -1);
            lua_pop(L, 1);
            lua_getfield(L, -1, "thickness");
            if (lua_isnumber(L, -1))
                cfg->blur.glass_thickness = (float)lua_tonumber(L, -1);
            lua_pop(L, 1);
            lua_getfield(L, -1, "bevel");
            if (lua_isnumber(L, -1))
                cfg->blur.glass_bevel = (float)lua_tonumber(L, -1);
            lua_pop(L, 1);
            lua_getfield(L, -1, "profile");
            if (lua_isstring(L, -1)) {
                cfg->blur.glass_profile = (strcmp(lua_tostring(L, -1), "circle") == 0) ? VANE_GLASS_PROFILE_CIRCLE
                                                                                       : VANE_GLASS_PROFILE_SQUIRCLE;
            }
            lua_pop(L, 1);
            lua_getfield(L, -1, "dispersion");
            if (lua_isnumber(L, -1))
                cfg->blur.glass_dispersion = (float)lua_tonumber(L, -1);
            lua_pop(L, 1);
            lua_getfield(L, -1, "frost");
            if (lua_isnumber(L, -1))
                cfg->blur.glass_frost = (float)lua_tonumber(L, -1);
            lua_pop(L, 1);
            lua_getfield(L, -1, "specular");
            if (lua_isnumber(L, -1))
                cfg->blur.glass_specular = (float)lua_tonumber(L, -1);
            lua_pop(L, 1);
            lua_getfield(L, -1, "saturation");
            if (lua_isnumber(L, -1))
                cfg->blur.glass_saturation = (float)lua_tonumber(L, -1);
            lua_pop(L, 1);
        }
        lua_pop(L, 1);
    }
    lua_pop(L, 1);

    
    cfg->rule_count = 0;
    lua_getfield(L, -1, "rules");
    if (lua_istable(L, -1)) {
        int len = (int)lua_rawlen(L, -1);
        for (int i = 1; i <= len && cfg->rule_count < VANE_MAX_RULES; ++i) {
            lua_rawgeti(L, -1, i);
            if (lua_istable(L, -1)) {
                vane_rule_t* r = &cfg->rules[cfg->rule_count];
                memset(r, 0, sizeof(*r));
                r->blur = -1;
                r->is_dock = -1;
                r->taskbar_slide = -1;

                lua_getfield(L, -1, "match_class");
                if (lua_isstring(L, -1)) {
                    strncpy(r->match_class, lua_tostring(L, -1), sizeof(r->match_class) - 1);
                }
                lua_pop(L, 1);

                lua_getfield(L, -1, "match_title");
                if (lua_isstring(L, -1)) {
                    strncpy(r->match_title, lua_tostring(L, -1), sizeof(r->match_title) - 1);
                }
                lua_pop(L, 1);

                lua_getfield(L, -1, "opacity");
                if (lua_isnumber(L, -1)) {
                    r->opacity = (float)lua_tonumber(L, -1);
                }
                lua_pop(L, 1);

                lua_getfield(L, -1, "blur");
                if (lua_isboolean(L, -1)) {
                    r->blur = lua_toboolean(L, -1) ? 1 : 0;
                }
                lua_pop(L, 1);

                lua_getfield(L, -1, "is_dock");
                if (lua_isboolean(L, -1)) {
                    r->is_dock = lua_toboolean(L, -1) ? 1 : 0;
                }
                lua_pop(L, 1);

                lua_getfield(L, -1, "taskbar_slide");
                if (lua_isnil(L, -1)) {
                    lua_pop(L, 1);
                    lua_getfield(L, -1, "slide_from_bottom");
                }
                if (lua_isboolean(L, -1)) {
                    r->taskbar_slide = lua_toboolean(L, -1) ? 1 : 0;
                }
                lua_pop(L, 1);

                r->corner_radius = -1;
                lua_getfield(L, -1, "corner_radius");
                if (lua_isnumber(L, -1)) {
                    r->corner_radius = (int)lua_tointeger(L, -1);
                }
                lua_pop(L, 1);

                r->border_width = -1;
                lua_getfield(L, -1, "border_width");
                if (lua_isnumber(L, -1)) {
                    r->border_width = (int)lua_tointeger(L, -1);
                }
                lua_pop(L, 1);

                cfg->rule_count++;
            }
            lua_pop(L, 1);
        }
    }
    lua_pop(L, 1);

    
    lua_getfield(L, -1, "profile");
    if (lua_isboolean(L, -1)) {
        cfg->profile_enabled = lua_toboolean(L, -1);
    } else if (lua_istable(L, -1)) {
        lua_getfield(L, -1, "enabled");
        if (lua_isboolean(L, -1))
            cfg->profile_enabled = lua_toboolean(L, -1);
        lua_pop(L, 1);

        lua_getfield(L, -1, "verbose");
        if (lua_isboolean(L, -1))
            cfg->profile_verbose = lua_toboolean(L, -1);
        lua_pop(L, 1);

        lua_getfield(L, -1, "interval");
        if (lua_isnumber(L, -1)) {
            int interval = (int)lua_tointeger(L, -1);
            if (interval > 0)
                cfg->profile_interval_ms = (uint32_t)interval;
        }
        lua_pop(L, 1);
    }
    lua_pop(L, 1);

    lua_getfield(L, -1, "timings");
    if (lua_isboolean(L, -1)) {
        cfg->profile_enabled = lua_toboolean(L, -1);
    } else if (lua_istable(L, -1)) {
        lua_getfield(L, -1, "enabled");
        if (lua_isboolean(L, -1))
            cfg->profile_enabled = lua_toboolean(L, -1);
        lua_pop(L, 1);

        lua_getfield(L, -1, "verbose");
        if (lua_isboolean(L, -1))
            cfg->profile_verbose = lua_toboolean(L, -1);
        lua_pop(L, 1);

        lua_getfield(L, -1, "interval");
        if (lua_isnumber(L, -1)) {
            int interval = (int)lua_tointeger(L, -1);
            if (interval > 0)
                cfg->profile_interval_ms = (uint32_t)interval;
        }
        lua_pop(L, 1);
    }
    lua_pop(L, 1);

    if (cfg->lua_state) {
        lua_close((lua_State*)cfg->lua_state);
    }
    cfg->lua_state = L;
    return true;
}

bool vane_config_init(vane_config_t* cfg, const char* custom_path) {
    memset(cfg, 0, sizeof(*cfg));
    cfg->inotify_fd = -1;
    cfg->watch_wd = -1;
    cfg->lua_state = NULL;
    set_defaults(cfg);

    if (custom_path && custom_path[0]) {
        strncpy(cfg->config_path, custom_path, sizeof(cfg->config_path) - 1);
    } else {
        const char* xdg = getenv("XDG_CONFIG_HOME");
        const char* home = getenv("HOME");
        if (xdg && xdg[0]) {
            snprintf(cfg->config_path, sizeof(cfg->config_path), "%s/vane/config.lua", xdg);
        } else if (home && home[0]) {
            snprintf(cfg->config_path, sizeof(cfg->config_path), "%s/.config/vane/config.lua", home);
        } else {
            strncpy(cfg->config_path, "config.lua", sizeof(cfg->config_path) - 1);
        }
    }

    char path_copy[512];
    strncpy(path_copy, cfg->config_path, sizeof(path_copy) - 1);
    path_copy[sizeof(path_copy) - 1] = '\0';
    strncpy(cfg->config_dir, dirname(path_copy), sizeof(cfg->config_dir) - 1);

    ensure_default_config_exists(cfg->config_path);

    if (access(cfg->config_path, R_OK) == 0) {
        parse_lua_config(cfg, cfg->config_path);
        vane_debug("[vane-config] Loaded configuration from %s (rules=%d, fps=%d)\n", cfg->config_path, cfg->rule_count,
                   cfg->target_fps);
    } else {
        vane_debug("[vane-config] Using built-in defaults (cannot read %s)\n", cfg->config_path);
    }

    cfg->inotify_fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (cfg->inotify_fd >= 0) {
        cfg->watch_wd = inotify_add_watch(cfg->inotify_fd, cfg->config_dir, IN_CLOSE_WRITE | IN_MOVED_TO | IN_CREATE);
        if (cfg->watch_wd >= 0) {
            vane_debug("[vane-config] Watching %s for hot-reload\n", cfg->config_dir);
        }
    }

    return true;
}

void vane_config_destroy(vane_config_t* cfg) {
    if (!cfg)
        return;
    if (cfg->lua_state) {
        lua_close((lua_State*)cfg->lua_state);
        cfg->lua_state = NULL;
    }
    if (cfg->inotify_fd >= 0) {
        if (cfg->watch_wd >= 0) {
            inotify_rm_watch(cfg->inotify_fd, cfg->watch_wd);
        }
        close(cfg->inotify_fd);
        cfg->inotify_fd = -1;
    }
}

void vane_config_apply(const vane_config_t* cfg, vane_compositor_t* comp) {
    if (!cfg || !comp)
        return;

    
    if (comp->blur.initialized) {
        if (cfg->blur.enabled && strcmp(cfg->blur.method, "none") != 0) {
            if (strcmp(cfg->blur.method, "dual_kawase") == 0 || strcmp(cfg->blur.method, "kawase") == 0) {
                comp->blur.config.method = VANE_BLUR_METHOD_DUAL_KAWASE;
            } else if (strcmp(cfg->blur.method, "box") == 0) {
                comp->blur.config.method = VANE_BLUR_METHOD_BOX;
            } else if (strcmp(cfg->blur.method, "progressive") == 0) {
                comp->blur.config.method = VANE_BLUR_METHOD_PROGRESSIVE;
            } else if (strcmp(cfg->blur.method, "liquid_glass") == 0 || strcmp(cfg->blur.method, "glass") == 0) {
                comp->blur.config.method = VANE_BLUR_METHOD_LIQUID_GLASS;
            } else {
                comp->blur.config.method = VANE_BLUR_METHOD_GAUSSIAN;
            }
            comp->blur.config.radius = cfg->blur.radius > 0 ? cfg->blur.radius : 12;
            comp->blur.config.deviation = cfg->blur.deviation > 0.1f ? cfg->blur.deviation : 6.0f;
            comp->blur.config.downsample = cfg->blur.downsample > 0 ? cfg->blur.downsample : 1;
            comp->blur.config.passes = cfg->blur.passes > 0 ? cfg->blur.passes : 1;
            comp->blur.config.strength = cfg->blur.strength > 0 ? cfg->blur.strength : 5;
            comp->blur.config.iterations = cfg->blur.iterations > 0 ? cfg->blur.iterations : 3;
            comp->blur.config.offset = cfg->blur.offset > 0.01f ? cfg->blur.offset : 2.0f;
            comp->blur.config.prog_angle = cfg->blur.prog_angle;
            comp->blur.config.prog_start = cfg->blur.prog_start;
            comp->blur.config.prog_end = cfg->blur.prog_end;
            comp->blur.config.prog_sigma_min = cfg->blur.prog_sigma_min >= 0.0f ? cfg->blur.prog_sigma_min : 0.0f;
            comp->blur.config.prog_sigma_max = cfg->blur.prog_sigma_max >= 0.0f ? cfg->blur.prog_sigma_max : 24.0f;
            comp->blur.config.prog_curve = cfg->blur.prog_curve >= 0.1f ? cfg->blur.prog_curve : 1.5f;
            comp->blur.config.glass_ior = cfg->blur.glass_ior >= 1.01f ? cfg->blur.glass_ior : 1.50f;
            comp->blur.config.glass_thickness = cfg->blur.glass_thickness >= 0.0f ? cfg->blur.glass_thickness : 22.0f;
            comp->blur.config.glass_bevel = cfg->blur.glass_bevel >= 1.0f ? cfg->blur.glass_bevel : 28.0f;
            comp->blur.config.glass_profile = cfg->blur.glass_profile == VANE_GLASS_PROFILE_CIRCLE
                                                  ? VANE_GLASS_PROFILE_CIRCLE
                                                  : VANE_GLASS_PROFILE_SQUIRCLE;
            comp->blur.config.glass_dispersion =
                cfg->blur.glass_dispersion >= 0.0f ? cfg->blur.glass_dispersion : 0.035f;
            comp->blur.config.glass_frost = cfg->blur.glass_frost >= 0.0f ? cfg->blur.glass_frost : 6.0f;
            comp->blur.config.glass_specular = cfg->blur.glass_specular >= 0.0f ? cfg->blur.glass_specular : 0.55f;
            comp->blur.config.glass_saturation =
                cfg->blur.glass_saturation >= 0.0f ? cfg->blur.glass_saturation : 1.20f;
        } else {
            comp->blur.config.method = VANE_BLUR_METHOD_NONE;
        }
    }

    
    if (comp->glx_win && comp->glx_ctx) {
        vane_renderer_enable_vsync(comp);
    }

    
    comp->profile.enabled = cfg->profile_enabled || comp->profile_cli_enabled;
    comp->profile.verbose = cfg->profile_verbose || comp->profile_cli_verbose;
    comp->profile.report_interval_ms = comp->profile_cli_interval_ms ? comp->profile_cli_interval_ms
                                                                   : cfg->profile_interval_ms;

    
    for (int i = 0; i < comp->window_count; ++i) {
        vane_win_update_type(comp, &comp->windows[i]);
        if (!comp->windows[i].anim_queue.active) {
            comp->windows[i].opacity = comp->windows[i].target_opacity;
        }
    }

    comp->needs_redraw = true;
}

void vane_anim_queue_clear(vane_anim_queue_t* q) {
    if (!q)
        return;
    memset(q, 0, sizeof(*q));
}

void vane_anim_queue_add_step(vane_anim_queue_t* q, const vane_anim_step_t* step) {
    if (!q || !step)
        return;
    if (q->step_count >= VANE_MAX_ANIM_STEPS)
        return;
    q->steps[q->step_count++] = *step;
}

void vane_anim_queue_start(vane_win_t* w, const vane_anim_queue_t* q, uint64_t now) {
    if (!w || !q)
        return;
    w->anim_queue = *q;
    w->anim_queue.current_step = 0;
    w->anim_queue.step_start_us = now;
    w->anim_queue.active = (q->step_count > 0);

    if (w->anim_queue.active) {
        bool set_op = false, set_scale = false, set_offset = false;
        for (int i = 0; i < w->anim_queue.step_count; ++i) {
            vane_anim_step_t* s = &w->anim_queue.steps[i];
            if (!set_op && s->has_opacity && s->has_explicit_start_opacity) {
                w->opacity = s->start_opacity;
                set_op = true;
            }
            if (!set_scale && s->has_scale && s->has_explicit_start_scale) {
                w->anim_scale_x = s->start_scale_x;
                w->anim_scale_y = s->start_scale_y;
                set_scale = true;
            }
            if (!set_offset && s->has_offset && s->has_explicit_start_offset) {
                w->anim_offset_x = s->start_offset_x;
                w->anim_offset_y = s->start_offset_y;
                set_offset = true;
            }
        }
        if (!set_op && w->opacity < 0.001f) {
            w->opacity = (w->target_opacity > 0.01f) ? w->target_opacity : 1.0f;
        }
        if (!set_scale) {
            if (w->anim_scale_x < 0.001f)
                w->anim_scale_x = 1.0f;
            if (w->anim_scale_y < 0.001f)
                w->anim_scale_y = 1.0f;
        }
    }
}

static bool parse_single_anim_step(lua_State* L, int index, vane_anim_step_t* step, float default_opacity, int screen_w,
                                   int screen_h) {
    (void)screen_h;
    if (!lua_istable(L, index))
        return false;
    memset(step, 0, sizeof(*step));
    step->duration_ms = 200;
    snprintf(step->easing, sizeof(step->easing), "ease_out_cubic");

    
    lua_getfield(L, index, "duration");
    if (lua_isnumber(L, -1)) {
        step->duration_ms = (uint32_t)lua_tointeger(L, -1);
    }
    lua_pop(L, 1);

    
    lua_getfield(L, index, "easing");
    if (lua_isstring(L, -1)) {
        strncpy(step->easing, lua_tostring(L, -1), sizeof(step->easing) - 1);
    }
    lua_pop(L, 1);

    
    lua_getfield(L, index, "fade");
    if (lua_isnil(L, -1)) {
        lua_pop(L, 1);
        lua_getfield(L, index, "opacity");
    }
    if (lua_istable(L, -1)) {
        step->has_opacity = true;
        lua_getfield(L, -1, "from");
        if (lua_isnumber(L, -1)) {
            step->start_opacity = (float)lua_tonumber(L, -1);
            step->has_explicit_start_opacity = true;
        } else {
            lua_pop(L, 1);
            lua_rawgeti(L, -1, 1);
            if (lua_isnumber(L, -1)) {
                step->start_opacity = (float)lua_tonumber(L, -1);
                step->has_explicit_start_opacity = true;
            }
        }
        lua_pop(L, 1);

        lua_getfield(L, -1, "to");
        if (lua_isnumber(L, -1)) {
            step->target_opacity = (float)lua_tonumber(L, -1);
        } else {
            lua_pop(L, 1);
            lua_rawgeti(L, -1, 2);
            if (lua_isnumber(L, -1)) {
                step->target_opacity = (float)lua_tonumber(L, -1);
            } else {
                step->target_opacity = default_opacity;
            }
        }
        lua_pop(L, 1);
    } else if (lua_isnumber(L, -1)) {
        step->has_opacity = true;
        step->target_opacity = (float)lua_tonumber(L, -1);
    }
    lua_pop(L, 1);

    
    lua_getfield(L, index, "scale");
    if (lua_isnil(L, -1)) {
        lua_pop(L, 1);
        lua_getfield(L, index, "zoom");
    }
    if (lua_istable(L, -1)) {
        step->has_scale = true;
        lua_getfield(L, -1, "from");
        if (lua_isnumber(L, -1)) {
            float s = (float)lua_tonumber(L, -1);
            step->start_scale_x = s;
            step->start_scale_y = s;
            step->has_explicit_start_scale = true;
        } else {
            lua_pop(L, 1);
            lua_rawgeti(L, -1, 1);
            if (lua_isnumber(L, -1)) {
                float s = (float)lua_tonumber(L, -1);
                step->start_scale_x = s;
                step->start_scale_y = s;
                step->has_explicit_start_scale = true;
            }
        }
        lua_pop(L, 1);

        lua_getfield(L, -1, "to");
        if (lua_isnumber(L, -1)) {
            float s = (float)lua_tonumber(L, -1);
            step->target_scale_x = s;
            step->target_scale_y = s;
        } else {
            lua_pop(L, 1);
            lua_rawgeti(L, -1, 2);
            if (lua_isnumber(L, -1)) {
                float s = (float)lua_tonumber(L, -1);
                step->target_scale_x = s;
                step->target_scale_y = s;
            } else {
                step->target_scale_x = 1.0f;
                step->target_scale_y = 1.0f;
            }
        }
        lua_pop(L, 1);
    } else if (lua_isnumber(L, -1)) {
        step->has_scale = true;
        float s = (float)lua_tonumber(L, -1);
        step->target_scale_x = s;
        step->target_scale_y = s;
    }
    lua_pop(L, 1);

    
    lua_getfield(L, index, "slide");
    if (lua_isnil(L, -1)) {
        lua_pop(L, 1);
        lua_getfield(L, index, "offset");
    }
    if (lua_istable(L, -1)) {
        step->has_offset = true;
        lua_getfield(L, -1, "from_x");
        if (lua_isnumber(L, -1)) {
            step->start_offset_x = (float)lua_tonumber(L, -1);
            step->has_explicit_start_offset = true;
        }
        lua_pop(L, 1);
        lua_getfield(L, -1, "to_x");
        if (lua_isnumber(L, -1)) {
            step->target_offset_x = (float)lua_tonumber(L, -1);
        }
        lua_pop(L, 1);

        lua_getfield(L, -1, "from_y");
        if (lua_isnumber(L, -1)) {
            step->start_offset_y = (float)lua_tonumber(L, -1);
            step->has_explicit_start_offset = true;
        }
        lua_pop(L, 1);
        lua_getfield(L, -1, "to_y");
        if (lua_isnumber(L, -1)) {
            step->target_offset_y = (float)lua_tonumber(L, -1);
        }
        lua_pop(L, 1);

        lua_getfield(L, -1, "direction");
        if (lua_isstring(L, -1)) {
            const char* dir = lua_tostring(L, -1);
            float dist = 50.0f;
            lua_getfield(L, -2, "distance");
            if (lua_isnumber(L, -1))
                dist = (float)lua_tonumber(L, -1);
            lua_pop(L, 1);

            if (strcmp(dir, "bottom") == 0 || strcmp(dir, "down") == 0) {
                step->start_offset_y = dist;
                step->target_offset_y = 0.0f;
                step->has_explicit_start_offset = true;
            } else if (strcmp(dir, "top") == 0 || strcmp(dir, "up") == 0) {
                step->start_offset_y = -dist;
                step->target_offset_y = 0.0f;
                step->has_explicit_start_offset = true;
            } else if (strcmp(dir, "left") == 0) {
                step->start_offset_x = -dist;
                step->target_offset_x = 0.0f;
                step->has_explicit_start_offset = true;
            } else if (strcmp(dir, "right") == 0) {
                step->start_offset_x = dist;
                step->target_offset_x = 0.0f;
                step->has_explicit_start_offset = true;
            }
        }
        lua_pop(L, 1);
    }
    lua_pop(L, 1);

    
    lua_getfield(L, index, "slide_x");
    if (lua_istable(L, -1)) {
        step->has_offset = true;
        lua_rawgeti(L, -1, 1);
        if (lua_isnumber(L, -1)) {
            step->start_offset_x = (float)lua_tonumber(L, -1);
            step->has_explicit_start_offset = true;
        }
        lua_pop(L, 1);
        lua_rawgeti(L, -1, 2);
        if (lua_isnumber(L, -1)) {
            step->target_offset_x = (float)lua_tonumber(L, -1);
        }
        lua_pop(L, 1);
    } else if (lua_isnumber(L, -1)) {
        step->has_offset = true;
        step->target_offset_x = (float)lua_tonumber(L, -1);
    }
    lua_pop(L, 1);

    
    lua_getfield(L, index, "slide_y");
    if (lua_istable(L, -1)) {
        step->has_offset = true;
        lua_rawgeti(L, -1, 1);
        if (lua_isnumber(L, -1)) {
            step->start_offset_y = (float)lua_tonumber(L, -1);
            step->has_explicit_start_offset = true;
        }
        lua_pop(L, 1);
        lua_rawgeti(L, -1, 2);
        if (lua_isnumber(L, -1)) {
            step->target_offset_y = (float)lua_tonumber(L, -1);
        }
        lua_pop(L, 1);
    } else if (lua_isnumber(L, -1)) {
        step->has_offset = true;
        step->target_offset_y = (float)lua_tonumber(L, -1);
    }
    lua_pop(L, 1);

    
    lua_getfield(L, index, "type");
    if (lua_isnil(L, -1)) {
        lua_pop(L, 1);
        lua_getfield(L, index, "animation");
    }
    if (lua_isstring(L, -1)) {
        const char* t = lua_tostring(L, -1);
        if (strcmp(t, "fade") == 0 || strcmp(t, "fade_in") == 0) {
            step->has_opacity = true;
            step->start_opacity = 0.0f;
            step->target_opacity = default_opacity;
            step->has_explicit_start_opacity = true;
        } else if (strcmp(t, "fade_out") == 0) {
            step->has_opacity = true;
            step->start_opacity = default_opacity;
            step->target_opacity = 0.0f;
            step->has_explicit_start_opacity = true;
        } else if (strcmp(t, "pop_center") == 0 || strcmp(t, "pop") == 0) {
            step->has_scale = true;
            step->start_scale_x = 0.85f;
            step->start_scale_y = 0.85f;
            step->target_scale_x = 1.0f;
            step->target_scale_y = 1.0f;
            step->has_explicit_start_scale = true;
            step->has_opacity = true;
            step->start_opacity = 0.0f;
            step->target_opacity = default_opacity;
            step->has_explicit_start_opacity = true;
        } else if (strcmp(t, "slide_left") == 0) {
            step->has_offset = true;
            step->start_offset_x = (float)screen_w;
            step->target_offset_x = 0.0f;
            step->has_explicit_start_offset = true;
            step->has_opacity = true;
            step->start_opacity = 0.0f;
            step->target_opacity = default_opacity;
            step->has_explicit_start_opacity = true;
        } else if (strcmp(t, "slide_right") == 0) {
            step->has_offset = true;
            step->start_offset_x = -(float)screen_w;
            step->target_offset_x = 0.0f;
            step->has_explicit_start_offset = true;
            step->has_opacity = true;
            step->start_opacity = 0.0f;
            step->target_opacity = default_opacity;
            step->has_explicit_start_opacity = true;
        }
    }
    lua_pop(L, 1);

    return true;
}

static void parse_anim_queue_from_lua(lua_State* L, int index, vane_anim_queue_t* queue, float default_opacity,
                                      int screen_w, int screen_h) {
    vane_anim_queue_clear(queue);
    if (!lua_istable(L, index))
        return;

    
    lua_rawgeti(L, index, 1);
    if (lua_istable(L, -1)) {
        lua_pop(L, 1);
        for (int i = 1; i <= VANE_MAX_ANIM_STEPS; ++i) {
            lua_rawgeti(L, index, i);
            if (lua_istable(L, -1)) {
                int step_idx = lua_gettop(L);

                
                uint32_t delay_ms = 0;
                lua_getfield(L, step_idx, "delay");
                if (lua_isnumber(L, -1)) {
                    delay_ms = (uint32_t)lua_tointeger(L, -1);
                }
                lua_pop(L, 1);

                if (delay_ms > 0) {
                    vane_anim_step_t pause_step = {0};
                    pause_step.duration_ms = delay_ms;
                    snprintf(pause_step.easing, sizeof(pause_step.easing), "linear");
                    vane_anim_queue_add_step(queue, &pause_step);
                }

                vane_anim_step_t step;
                if (parse_single_anim_step(L, step_idx, &step, default_opacity, screen_w, screen_h)) {
                    vane_anim_queue_add_step(queue, &step);
                }
                lua_pop(L, 1);
            } else {
                lua_pop(L, 1);
                break;
            }
        }
    } else {
        lua_pop(L, 1);
        
        uint32_t delay_ms = 0;
        lua_getfield(L, index, "delay");
        if (lua_isnumber(L, -1)) {
            delay_ms = (uint32_t)lua_tointeger(L, -1);
        }
        lua_pop(L, 1);

        if (delay_ms > 0) {
            vane_anim_step_t pause_step = {0};
            pause_step.duration_ms = delay_ms;
            snprintf(pause_step.easing, sizeof(pause_step.easing), "linear");
            vane_anim_queue_add_step(queue, &pause_step);
        }

        vane_anim_step_t step;
        if (parse_single_anim_step(L, index, &step, default_opacity, screen_w, screen_h)) {
            vane_anim_queue_add_step(queue, &step);
        }
    }
}

static void push_window_table(lua_State* L, const vane_compositor_t* comp, const vane_win_t* w) {
    lua_newtable(L);
    lua_pushinteger(L, (lua_Integer)w->id);
    lua_setfield(L, -2, "id");
    lua_pushstring(L, w->win_class[0] ? w->win_class : "");
    lua_setfield(L, -2, "class");
    lua_pushstring(L, w->win_instance[0] ? w->win_instance : "");
    lua_setfield(L, -2, "instance");
    lua_pushstring(L, w->win_title[0] ? w->win_title : "");
    lua_setfield(L, -2, "title");
    lua_pushinteger(L, w->x);
    lua_setfield(L, -2, "x");
    lua_pushinteger(L, w->y);
    lua_setfield(L, -2, "y");
    lua_pushinteger(L, w->width);
    lua_setfield(L, -2, "width");
    lua_pushinteger(L, w->height);
    lua_setfield(L, -2, "height");
    lua_pushboolean(L, w->is_dock);
    lua_setfield(L, -2, "is_dock");
    lua_pushboolean(L, w->is_taskbar_ui);
    lua_setfield(L, -2, "is_taskbar_ui");
    lua_pushboolean(L, w->is_panel_anchor);
    lua_setfield(L, -2, "is_panel_anchor");
    lua_pushnumber(L, (lua_Number)w->opacity);
    lua_setfield(L, -2, "opacity");
    lua_pushnumber(L, (lua_Number)(w->target_opacity > 0.01f ? w->target_opacity : 1.0f));
    lua_setfield(L, -2, "target_opacity");
    if (comp) {
        lua_pushinteger(L, comp->screen_width);
        lua_setfield(L, -2, "screen_width");
        lua_pushinteger(L, comp->screen_height);
        lua_setfield(L, -2, "screen_height");
        lua_pushinteger(L, vane_compositor_get_bottom_panel_y(comp, w));
        lua_setfield(L, -2, "panel_y");
    }
}

bool vane_config_call_window_hook(vane_config_t* cfg, vane_compositor_t* comp, vane_win_t* w, const char* hook_name,
                                  vane_anim_queue_t* out_queue) {
    if (!cfg || !cfg->lua_state || !hook_name || !out_queue || !w)
        return false;
    lua_State* L = (lua_State*)cfg->lua_state;
    vane_anim_queue_clear(out_queue);

    lua_getglobal(L, "config");
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        return false;
    }

    lua_getfield(L, -1, hook_name);
    if (!lua_isfunction(L, -1)) {
        lua_pop(L, 2);
        return false;
    }

    push_window_table(L, comp, w);

    if (lua_pcall(L, 1, 1, 0) != LUA_OK) {
        fprintf(stderr, "[vane-config] Lua hook '%s' error: %s\n", hook_name, lua_tostring(L, -1));
        lua_pop(L, 2);
        return false;
    }

    if (lua_istable(L, -1)) {
        float def_opacity = w->target_opacity > 0.01f ? w->target_opacity : 1.0f;
        int sw = comp ? comp->screen_width : 1920;
        int sh = comp ? comp->screen_height : 1080;
        parse_anim_queue_from_lua(L, lua_gettop(L), out_queue, def_opacity, sw, sh);
        lua_pop(L, 2);
        return (out_queue->step_count > 0);
    }

    lua_pop(L, 2);
    return false;
}

bool vane_config_call_ws_switch_hook(vane_config_t* cfg, vane_compositor_t* comp, const char* from, const char* to,
                                     int delta, vane_anim_queue_t* out_out_queue, vane_anim_queue_t* out_in_queue) {
    if (!cfg || !cfg->lua_state || !out_out_queue || !out_in_queue)
        return false;
    lua_State* L = (lua_State*)cfg->lua_state;
    vane_anim_queue_clear(out_out_queue);
    vane_anim_queue_clear(out_in_queue);

    lua_getglobal(L, "config");
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        return false;
    }

    lua_getfield(L, -1, "on_workspace_switch");
    if (!lua_isfunction(L, -1)) {
        lua_pop(L, 2);
        return false;
    }

    int sw = comp ? comp->screen_width : 1920;
    int sh = comp ? comp->screen_height : 1080;

    lua_newtable(L);
    lua_pushstring(L, from ? from : "1");
    lua_setfield(L, -2, "from");
    lua_pushstring(L, to ? to : "2");
    lua_setfield(L, -2, "to");
    lua_pushinteger(L, delta);
    lua_setfield(L, -2, "delta");
    lua_pushstring(L, delta > 0 ? "left" : (delta < 0 ? "right" : "none"));
    lua_setfield(L, -2, "direction");
    lua_pushinteger(L, sw);
    lua_setfield(L, -2, "screen_width");
    lua_pushinteger(L, sh);
    lua_setfield(L, -2, "screen_height");

    if (lua_pcall(L, 1, 1, 0) != LUA_OK) {
        fprintf(stderr, "[vane-config] Lua on_workspace_switch error: %s\n", lua_tostring(L, -1));
        lua_pop(L, 2);
        return false;
    }

    if (lua_istable(L, -1)) {
        int res_idx = lua_gettop(L);

        lua_getfield(L, res_idx, "out_animation");
        if (lua_istable(L, -1)) {
            parse_anim_queue_from_lua(L, lua_gettop(L), out_out_queue, 1.0f, sw, sh);
        }
        lua_pop(L, 1);

        lua_getfield(L, res_idx, "in_animation");
        if (lua_istable(L, -1)) {
            parse_anim_queue_from_lua(L, lua_gettop(L), out_in_queue, 1.0f, sw, sh);
        }
        lua_pop(L, 1);

        if (out_out_queue->step_count == 0 && out_in_queue->step_count == 0) {
            char anim_name[32] = "slide";
            uint32_t duration = 250;
            char easing_name[32] = "ease_out_cubic";

            lua_getfield(L, res_idx, "animation");
            if (lua_isstring(L, -1)) {
                snprintf(anim_name, sizeof(anim_name), "%s", lua_tostring(L, -1));
            }
            lua_pop(L, 1);

            lua_getfield(L, res_idx, "duration");
            if (lua_isnumber(L, -1)) {
                duration = (uint32_t)lua_tointeger(L, -1);
            }
            lua_pop(L, 1);

            lua_getfield(L, res_idx, "easing");
            if (lua_isstring(L, -1)) {
                snprintf(easing_name, sizeof(easing_name), "%s", lua_tostring(L, -1));
            }
            lua_pop(L, 1);

            if (strcmp(anim_name, "slide_left") == 0 || (strcmp(anim_name, "fade") != 0 && delta > 0)) {
                vane_anim_step_t step_out = {0};
                step_out.duration_ms = duration;
                snprintf(step_out.easing, sizeof(step_out.easing), "%s", easing_name);
                step_out.has_offset = true;
                step_out.start_offset_x = 0.0f;
                step_out.target_offset_x = -(float)sw;
                step_out.has_explicit_start_offset = true;
                step_out.has_opacity = true;
                step_out.start_opacity = 1.0f;
                step_out.target_opacity = 0.5f;
                step_out.has_explicit_start_opacity = true;
                vane_anim_queue_add_step(out_out_queue, &step_out);

                vane_anim_step_t step_in = {0};
                step_in.duration_ms = duration;
                snprintf(step_in.easing, sizeof(step_in.easing), "%s", easing_name);
                step_in.has_offset = true;
                step_in.start_offset_x = (float)sw;
                step_in.target_offset_x = 0.0f;
                step_in.has_explicit_start_offset = true;
                step_in.has_opacity = true;
                step_in.start_opacity = 0.0f;
                step_in.target_opacity = 1.0f;
                step_in.has_explicit_start_opacity = true;
                vane_anim_queue_add_step(out_in_queue, &step_in);
            } else if (strcmp(anim_name, "slide_right") == 0 || (strcmp(anim_name, "fade") != 0 && delta < 0)) {
                vane_anim_step_t step_out = {0};
                step_out.duration_ms = duration;
                snprintf(step_out.easing, sizeof(step_out.easing), "%s", easing_name);
                step_out.has_offset = true;
                step_out.start_offset_x = 0.0f;
                step_out.target_offset_x = (float)sw;
                step_out.has_explicit_start_offset = true;
                step_out.has_opacity = true;
                step_out.start_opacity = 1.0f;
                step_out.target_opacity = 0.5f;
                step_out.has_explicit_start_opacity = true;
                vane_anim_queue_add_step(out_out_queue, &step_out);

                vane_anim_step_t step_in = {0};
                step_in.duration_ms = duration;
                snprintf(step_in.easing, sizeof(step_in.easing), "%s", easing_name);
                step_in.has_offset = true;
                step_in.start_offset_x = -(float)sw;
                step_in.target_offset_x = 0.0f;
                step_in.has_explicit_start_offset = true;
                step_in.has_opacity = true;
                step_in.start_opacity = 0.0f;
                step_in.target_opacity = 1.0f;
                step_in.has_explicit_start_opacity = true;
                vane_anim_queue_add_step(out_in_queue, &step_in);
            } else {
                vane_anim_step_t step_out = {0};
                step_out.duration_ms = duration;
                snprintf(step_out.easing, sizeof(step_out.easing), "%s", easing_name);
                step_out.has_opacity = true;
                step_out.start_opacity = 1.0f;
                step_out.target_opacity = 0.0f;
                step_out.has_explicit_start_opacity = true;
                vane_anim_queue_add_step(out_out_queue, &step_out);

                vane_anim_step_t step_in = {0};
                step_in.duration_ms = duration;
                snprintf(step_in.easing, sizeof(step_in.easing), "%s", easing_name);
                step_in.has_opacity = true;
                step_in.start_opacity = 0.0f;
                step_in.target_opacity = 1.0f;
                step_in.has_explicit_start_opacity = true;
                vane_anim_queue_add_step(out_in_queue, &step_in);
            }
        }

        lua_pop(L, 2);
        return true;
    }

    lua_pop(L, 2);
    return false;
}

bool vane_config_check_reload(vane_config_t* cfg, vane_compositor_t* comp) {
    if (!cfg || cfg->inotify_fd < 0)
        return false;

    char buf[4096] __attribute__((aligned(__alignof__(struct inotify_event))));
    bool config_changed = false;

    while (1) {
        ssize_t len = read(cfg->inotify_fd, buf, sizeof(buf));
        if (len <= 0)
            break;

        const char* slash = strrchr(cfg->config_path, '/');
        const char* target_name = slash ? (slash + 1) : cfg->config_path;
        const struct inotify_event* event;
        for (char* ptr = buf; ptr < buf + len; ptr += sizeof(struct inotify_event) + event->len) {
            event = (const struct inotify_event*)ptr;
            if (event->len > 0) {
                if (strcmp(event->name, target_name) == 0) {
                    config_changed = true;
                }
            }
        }
    }

    if (config_changed) {
        vane_debug("[vane-config] Detected change in %s, reloading...\n", cfg->config_path);
        vane_config_t next = {.inotify_fd = cfg->inotify_fd, .watch_wd = cfg->watch_wd};
        memcpy(next.config_path, cfg->config_path, sizeof(next.config_path));
        memcpy(next.config_dir, cfg->config_dir, sizeof(next.config_dir));
        set_defaults(&next);
        if (parse_lua_config(&next, next.config_path)) {
            if (cfg->lua_state) {
                lua_close(cfg->lua_state);
            }
            *cfg = next;
            vane_config_apply(cfg, comp);
            vane_debug("[vane-config] Hot-reload applied successfully! (blur=%s [%s], radius=%d, ws_duration=%ums)\n",
                       cfg->blur.enabled ? "on" : "off", cfg->blur.method, cfg->blur.radius,
                       cfg->animations.workspace_switch.duration_ms);
            return true;
        }
    }

    return false;
}
