#ifndef TITLEBAR_H
#define TITLEBAR_H

#include "../widgets/titlebar/button_common.h"
#include "clay.h"
#include <SDL3/SDL.h>
#include <stdbool.h>

#define TITLEBAR_HEIGHT 32

typedef struct {
    Clay_BoundingBox titlebarBox;
    Clay_BoundingBox controlsBox;
    bool hasLayout;
} TitlebarHitTestData;

void Titlebar_Init(SDL_Renderer* renderer);
void Titlebar_Cleanup(void);
void Titlebar_AttachToWindow(SDL_Window* window, TitlebarHitTestData* hitTestData);
void Titlebar_UpdateHitTest(TitlebarHitTestData* hitTestData);
bool Titlebar(SDL_Window* window, TitlebarMouseState mouse);

#endif
