#ifndef UI_TASK_SWITCHER_H
#define UI_TASK_SWITCHER_H

#include <SDL3/SDL.h>
#include <stdbool.h>

void AltTab_Init(SDL_Window* primaryWindow);
void AltTab_HandleEvent(const SDL_Event* event);
void AltTab_Render(float theme, float deltaTime);
void AltTab_Cleanup(void);
bool AltTab_IsVisible(void);
void AltTab_Step(int direction);
void AltTab_Commit(bool commit);

typedef void (*AltTabDoneFn)(void* userdata);
void AltTab_SetDoneCallback(AltTabDoneFn cb, void* userdata);

#endif
