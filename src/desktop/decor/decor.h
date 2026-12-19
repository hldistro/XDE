#ifndef DESKTOP_DECOR_H
#define DESKTOP_DECOR_H

#include "../core/desktop.h"

enum { DECOR_BTN_NONE, DECOR_BTN_MINIMIZE, DECOR_BTN_MAXIMIZE, DECOR_BTN_CLOSE };

enum {
    DECOR_BORDER = 1u << 0,
    DECOR_RESIZE_HANDLES = 1u << 1,
    DECOR_TITLE = 1u << 2,
    DECOR_CLOSE = 1u << 3,
    DECOR_MINIMIZE = 1u << 4,
    DECOR_MAXIMIZE = 1u << 5,
    DECOR_MOVE = 1u << 6,
    DECOR_RESIZE = 1u << 7,
};

typedef struct {
    uint16_t side;
    uint16_t top;
    uint16_t outerBorder;
} DecorExtents;

void Decor_Init(DesktopState* d);
void Decor_Cleanup(void);
uint32_t Decor_ReadHints(DesktopState* d, xcb_window_t win);
bool Decor_HasFrame(const DesktopClient* c);
uint16_t Decor_TitlebarHeight(const DesktopClient* c);
DecorExtents Decor_GetExtents(const DesktopClient* c);
void Decor_SetNetFrameExtents(DesktopState* d, const DesktopClient* c);
void Decor_CreateFrame(DesktopState* d, DesktopClient* c, bool alreadyViewable);
void Decor_DestroyFrame(DesktopState* d, DesktopClient* c, bool reparentToRoot);
void Decor_UpdateTitle(DesktopState* d, DesktopClient* c);
void Decor_UpdateIcon(DesktopState* d, DesktopClient* c);
void Decor_Draw(DesktopState* d, const DesktopClient* c);

int Decor_HitTestButton(const DesktopState* d, const DesktopClient* c, int16_t x, int16_t y);
void Decor_HandleMotion(DesktopState* d, DesktopClient* c, int16_t x, int16_t y);
void Decor_HandleLeave(DesktopState* d, DesktopClient* c);

#endif
