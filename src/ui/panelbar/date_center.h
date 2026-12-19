#pragma once
#include "common/xde_ipc.h"
#include <SDL3/SDL.h>

void DateCenter_Sync(XdeIpcClient *client, const XdeSettingsState *settings);
void DateCenter_SetRect(SDL_FRect rect, float theme);
bool DateCenter_Click(const SDL_Event *event, SDL_Window *panel);
void DateCenter_Close(void);
SDL_Window *DateCenter_Init(SDL_Window *panel);
void DateCenter_Cleanup(void);
bool DateCenter_Visible(void);
void DateCenter_Render(float theme, float dt);
void DateCenter_Outside(float gx, float gy);
