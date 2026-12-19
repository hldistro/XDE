#ifndef UI_COMMON_H
#define UI_COMMON_H

#include "clay.h"
#include "common/xde_palette.h"
#include <SDL3/SDL.h>
#include <stdbool.h>
#include <stdint.h>

#define UI_DARK_ALPHA(role, alpha) ((Clay_Color){XDE_RGB(XDE_DARK_##role), (alpha)})
#define UI_DARK(role) UI_DARK_ALPHA(role, 255)

typedef struct {
    float x;
    float y;
    bool down;
    bool pressed;
    bool released;
    float deltaTime;
    float theme;
    bool keyboardFocused;
    bool activate;
    int adjust;
} UiMouseState;

static inline float Ui_ClampDt(float deltaTime) {
    if (deltaTime <= 0.0f) {
        return 0.0f;
    }
    return deltaTime > 0.05f ? 0.05f : deltaTime;
}

static inline float Ui_StepTowards(float current, float target, float maxDelta) {
    if (current < target) {
        current += maxDelta;
        return current > target ? target : current;
    }
    if (current > target) {
        current -= maxDelta;
        return current < target ? target : current;
    }
    return current;
}

static inline float Ui_Smoothstep(float x) {
    if (x <= 0.0f)
        return 0.0f;
    if (x >= 1.0f)
        return 1.0f;
    return x * x * (3.0f - 2.0f * x);
}

static inline float Ui_EaseOutCubic(float x) {
    if (x <= 0.0f)
        return 0.0f;
    if (x >= 1.0f)
        return 1.0f;
    float f = 1.0f - x;
    return 1.0f - f * f * f;
}

static inline float Ui_EaseOutQuint(float x) {
    if (x <= 0.0f)
        return 0.0f;
    if (x >= 1.0f)
        return 1.0f;
    float f = 1.0f - x;
    return 1.0f - f * f * f * f * f;
}

/* Frame-rate independent exponential damping (snaps cleanly within eps). */
static inline float Ui_DampValue(float current, float target, float speed, float dt, float eps) {
    if (current == target) {
        return target;
    }
    float clampedDt = Ui_ClampDt(dt);
    if (clampedDt <= 0.0f) {
        return current;
    }
    float alpha = 1.0f - SDL_expf(-speed * clampedDt);
    float next = current + (target - current) * alpha;
    if (SDL_fabsf(target - next) <= eps) {
        return target;
    }
    return next;
}

static inline float Ui_Damp(float current, float target, float speed, float dt) {
    return Ui_DampValue(current, target, speed, dt, 0.0005f);
}

static inline uint64_t Ui_GetFrameIntervalNS(void) {
    float hz = 60.0f;
    SDL_DisplayID primary = SDL_GetPrimaryDisplay();
    if (primary != 0) {
        const SDL_DisplayMode* mode = SDL_GetCurrentDisplayMode(primary);
        if (mode && mode->refresh_rate > 24.0f) {
            hz = mode->refresh_rate;
        }
    }
    if (hz > 240.0f) {
        hz = 240.0f;
    }
    return (uint64_t)(1000000000.0 / (double)hz);
}

static inline float Ui_LerpFloat(float a, float b, float t) {
    return a + (b - a) * t;
}

static inline uint8_t Ui_LerpByte(float a, float b, float t) {
    float v = a + (b - a) * t + 0.5f;
    if (v < 0.0f)
        return 0;
    if (v > 255.0f)
        return 255;
    return (uint8_t)v;
}

static inline Clay_Color Ui_LerpColor(Clay_Color a, Clay_Color b, float t) {
    return (Clay_Color){Ui_LerpFloat(a.r, b.r, t), Ui_LerpFloat(a.g, b.g, t), Ui_LerpFloat(a.b, b.b, t),
                        Ui_LerpFloat(a.a, b.a, t)};
}

/* Accent and danger fills need lighter variants for small text on dark surfaces. */
static inline Clay_Color Ui_DarkInk(Clay_Color fill) {
    return Ui_LerpColor(fill, UI_DARK(ON_ACCENT), 0.5f);
}

static inline bool Ui_UpdateClickState(bool hovered, bool* isActive, UiMouseState mouse) {
    bool clicked = false;
    if (hovered && mouse.pressed) {
        *isActive = true;
    }
    if (mouse.released) {
        if (*isActive && hovered) {
            clicked = true;
        }
        *isActive = false;
    } else if (!mouse.down) {
        *isActive = false;
    }
    return clicked;
}

#endif
