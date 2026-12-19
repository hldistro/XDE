#ifndef XDE_PANEL_WIDGETS_H
#define XDE_PANEL_WIDGETS_H

#include <SDL3/SDL.h>
#include <SDL3_ttf/SDL_ttf.h>
#include <stdbool.h>

void PanelWidgets_Init(SDL_Window* panelWindow, SDL_Renderer* renderer, TTF_TextEngine* textEngine);
void PanelWidgets_Cleanup(void);

bool PanelWidgets_PollIpc(void);
void PanelWidgets_HandleEvent(const SDL_Event* ev);
void PanelWidgets_OnOutsideClick(float globalX, float globalY);
void PanelWidgets_ClosePopup(void);
bool PanelWidgets_HasVisiblePopup(void);
bool PanelWidgets_IsBarDirty(void);
bool PanelWidgets_IsAnimating(void);

void PanelWidgets_GetReservedEdges(float rightTrayLeftX, float* outLeftStartX, float* outTaskbarMaxRightX);
void PanelWidgets_RenderBar(float theme, float deltaTime, float rightTrayLeftX, bool mouseInside, float mouseX,
                            float mouseY);
void PanelWidgets_RenderPopup(float theme, float deltaTime);

#endif
