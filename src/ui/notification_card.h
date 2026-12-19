#pragma once
#include "clay.h"
#include "fonts.h"
#include "widgets/ui_common.h"
#include "notifyd/notify_dbus.h"
#include <SDL3_image/SDL_image.h>
#include <time.h>

#define CARD_WIDTH 460
#define CARD_HEIGHT 80
#define CARD_STEP 100
static inline Clay_Color Card_Color(float theme, float light, Clay_Color dark) {
    return Ui_LerpColor((Clay_Color){light, light, light, 255}, dark, theme);
}
static inline Clay_Color Card_Background(float theme) { return Card_Color(theme, 217, UI_DARK(SURFACE)); }
static inline Clay_Color Card_Ink(float theme) { return Card_Color(theme, 0, UI_DARK(TEXT)); }
static inline void Card_TintIcons(float theme, SDL_Texture *close, SDL_Texture *bell) {
    Clay_Color closeColor = Ui_LerpColor((Clay_Color){120, 120, 130, 255}, UI_DARK(MUTED), theme);
    Clay_Color bellColor = Ui_LerpColor((Clay_Color){0, 128, 128, 255}, Ui_DarkInk(UI_DARK(ACCENT)), theme);
    if (close)
        SDL_SetTextureColorMod(close, closeColor.r, closeColor.g, closeColor.b);
    if (bell)
        SDL_SetTextureColorMod(bell, bellColor.r, bellColor.g, bellColor.b);
}
static inline float Card_Ease(float t) {
    t = SDL_clamp(t, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}
#define CARD_SIZE(w, h) {.width = CLAY_SIZING_FIXED(w), .height = CLAY_SIZING_FIXED(h)}
#define CARD_AT(x, y)                                                                                                  \
    {.offset = {(x), (y)},                                                                                             \
     .attachTo = CLAY_ATTACH_TO_PARENT,                                                                                \
     .pointerCaptureMode = CLAY_POINTER_CAPTURE_MODE_PASSTHROUGH,                                                      \
     .zIndex = 2}

static inline SDL_Texture *Card_RoundPicture(SDL_Renderer *r, SDL_Surface *s) {
    if (!s)
        return NULL;
    float radius = SDL_min(s->w, s->h) * .5f;
    for (int y = 0; y < s->h; y++)
        for (int x = 0; x < s->w; x++) {
            float dx = x + .5f - s->w * .5f, dy = y + .5f - s->h * .5f;
            if (dx * dx + dy * dy > radius * radius)
                ((Uint8 *)s->pixels)[y * s->pitch + x * 4 + 3] = 0;
        }
    SDL_Texture *tex = SDL_CreateTextureFromSurface(r, s);
    SDL_DestroySurface(s);
    return tex;
}
static inline SDL_Texture *Card_Picture(SDL_Renderer *r, const char *path) {
    if (!path || path[0] != '/')
        return NULL;
    SDL_Surface *src = IMG_Load(path);
    if (!src)
        return NULL;
    SDL_Surface *s = SDL_ConvertSurface(src, SDL_PIXELFORMAT_RGBA32);
    SDL_DestroySurface(src);
    return Card_RoundPicture(r, s);
}
static inline SDL_Texture *Card_Avatar(SDL_Renderer *r, const char *path, const uint8_t *rgba, size_t length) {
    if (rgba && length == NOTIFY_AVATAR_BYTES) {
        SDL_Surface *surface = SDL_CreateSurface(NOTIFY_AVATAR_SIZE, NOTIFY_AVATAR_SIZE, SDL_PIXELFORMAT_RGBA32);
        if (surface) {
            for (int y = 0; y < NOTIFY_AVATAR_SIZE; y++)
                SDL_memcpy((Uint8 *)surface->pixels + y * surface->pitch, rgba + y * NOTIFY_AVATAR_SIZE * 4,
                           NOTIFY_AVATAR_SIZE * 4);
            SDL_Texture *texture = Card_RoundPicture(r, surface);
            if (texture)
                return texture;
        }
    }
    return Card_Picture(r, path);
}
static inline void Card_Text(const char *t, float x, float y, float width, float h, int size, Clay_Color color,
                             Clay_LayoutAlignmentX align) {
    if (!t || !*t)
        return;
    Clay_String str = {.chars = t, .length = (int32_t)SDL_strlen(t)};
    CLAY_AUTO_ID({.layout = {.sizing = CARD_SIZE(width, h), .childAlignment = {.x = align, .y = CLAY_ALIGN_Y_CENTER}},
                  .floating = CARD_AT(x, y),
                  .clip = {.horizontal = true, .vertical = true}}) {
        CLAY_TEXT(str, CLAY_TEXT_CONFIG({.fontId = FONT_ID_GOOGLE_SANS,
                                         .fontSize = size,
                                         .textColor = color,
                                         .wrapMode = CLAY_TEXT_WRAP_NONE}));
    }
}
static inline void Card_Image(SDL_Texture *tex, float x, float y, float size) {
    if (!tex)
        return;
    CLAY_AUTO_ID(
        {.layout = {.sizing = CARD_SIZE(size, size)}, .floating = CARD_AT(x, y), .image = {.imageData = tex}}) {}
}
static inline void Card_Box(float x, float y, float w, float h, float radius, Clay_Color color) {
    CLAY_AUTO_ID({.layout = {.sizing = CARD_SIZE(w, h)},
                  .floating = CARD_AT(x, y),
                  .backgroundColor = color,
                  .cornerRadius = CLAY_CORNER_RADIUS(radius)}) {}
}
static const SDL_FRect Card_ReadButton = {349, 49, 96, 22};
static const SDL_FRect Card_CloseButton = {430, 0, 30, 25};
static inline void Card_Content(float theme, const char *app, const char *title, const char *body, time_t timestamp,
                                char stamp[32], SDL_Texture *icon, SDL_Texture *avatar, SDL_Texture *close,
                                bool showRead, float readHover) {
    struct tm tm;
    localtime_r(&timestamp, &tm);
    strftime(stamp, 32, "%I:%M %p", &tm);
    Card_Image(icon, 10, 5, 14);
    Card_Text(app, 26, 4, 396, 16, 9, Card_Ink(theme), CLAY_ALIGN_X_LEFT);
    Card_Image(avatar ? avatar : icon, 10, 23, 52);
    Card_Text(title, 70, 24, showRead ? 270 : 365, 18, 12, Card_Ink(theme), CLAY_ALIGN_X_LEFT);
    Card_Text(body, 71, 43, showRead ? 268 : 370, 16, 10, Card_Color(theme, 44, UI_DARK(TEXT)),
              CLAY_ALIGN_X_LEFT);
    Card_Text(stamp + (stamp[0] == '0'), 349, showRead ? 27 : 62, 96, 16, 10, Card_Color(theme, 56, UI_DARK(MUTED)),
              CLAY_ALIGN_X_RIGHT);
    if (showRead) {
        SDL_FRect b = Card_ReadButton;
        Clay_Color fill = Ui_LerpColor(Card_Color(theme, 204, UI_DARK(RAISED)),
                                       Card_Color(theme, 187, UI_DARK(SELECTION)), Card_Ease(readHover));
        Clay_Color ink = Card_Color(theme, 56, UI_DARK(TEXT));
        Card_Box(b.x, b.y, b.w, b.h, b.h / 2, fill);
        Card_Text("Mark as read", b.x, b.y, b.w, b.h, 10, ink, CLAY_ALIGN_X_CENTER);
    }
    Card_Image(close, 440, 7, 8);
}
