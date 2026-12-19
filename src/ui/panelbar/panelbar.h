#ifndef PANELBAR_H
#define PANELBAR_H

#include <SDL3/SDL.h>
#include <stdbool.h>

#define PANELBAR_HEIGHT 40

typedef struct {
    bool visible;
    bool ethUp;
    bool wifiUp;
    bool hasWifiAdapter;
    int wifiLevel;
    int volumePercent;
    bool volumeMuted;
    char layoutCode[8];
} PanelbarStatus;

void Panelbar_Init(void);
void Panelbar_HandleEvent(const SDL_Event* event);
void Panelbar_Render(float theme, float deltaTime);
bool Panelbar_IsAnimating(void);
bool Panelbar_HasVisiblePopup(void);
void Panelbar_Cleanup(void);
SDL_Window* Panelbar_GetWindow(void);
bool Panelbar_IsAtTop(void);

void Panelbar_GetStatus(PanelbarStatus* outStatus);
void Panelbar_SetVisible(bool visible);
void Panelbar_Configure(bool fullWidth, int position, int height, bool showDate);
void Panelbar_SetAppearance(int accentColor, bool clock24h, bool highContrast);
void Panelbar_SetVolume(int percent);
void Panelbar_SetMuted(bool muted);

typedef void (*PanelbarAudioChangedFn)(int percent, bool muted, void* userdata);
void Panelbar_SetAudioCallback(PanelbarAudioChangedFn cb, void* userdata);
void Panelbar_NotifyAudioSync(int percent, bool muted);

#endif
