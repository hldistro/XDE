#ifndef PANELBAR_NET_POPUP_H
#define PANELBAR_NET_POPUP_H

#include <SDL3/SDL.h>
#include <stdbool.h>

void NetPopup_Init(SDL_Window* panelWindow);
void NetPopup_Cleanup(void);
SDL_Window* NetPopup_GetWindow(void);

bool NetPopup_IsVisible(void);
void NetPopup_SetVisible(bool visible, SDL_FRect anchorRect);
bool NetPopup_WasRecentlyHidden(Uint64 nowMs);
void NetPopup_OnOutsideClick(float gx, float gy, SDL_FRect toggleRect);

void NetPopup_HandleEvent(const SDL_Event* event);
bool NetPopup_IsAnimating(void);
void NetPopup_Render(float theme, float deltaTime, SDL_FRect anchorRect);

#endif
