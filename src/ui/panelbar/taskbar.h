#ifndef PANELBAR_TASKBAR_H
#define PANELBAR_TASKBAR_H

#include <SDL3/SDL.h>
#include <SDL3_ttf/SDL_ttf.h>
#include <stdbool.h>

void Taskbar_Init(SDL_Window* panelWindow, SDL_Renderer* renderer, TTF_TextEngine* textEngine);
void Taskbar_Cleanup(void);
void Taskbar_AddIgnoredWindow(SDL_Window* win);
void Taskbar_SetLeftInset(float leftInset);
void Taskbar_SetTitleMode(int mode);
void Taskbar_HandleEvent(const SDL_Event* event);
bool Taskbar_Update(bool mouseInside, float mouseX, float mouseY);
bool Taskbar_IsAnimating(void);
bool Taskbar_HasVisibleMenu(void);
void Taskbar_CloseMenu(void);
void Taskbar_OnOutsideClick(float gx, float gy);
void Taskbar_Render(float theme, float deltaTime, float maxRightX, bool mouseInside, float mouseX, float mouseY);
void Taskbar_RenderMenu(float theme, float deltaTime);

#endif
