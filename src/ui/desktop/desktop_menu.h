#ifndef XDE_DESKTOP_MENU_H
#define XDE_DESKTOP_MENU_H

#include <SDL3/SDL.h>
#include <stdbool.h>

typedef enum {
    DMENU_NONE = -1,
    DMENU_BG_NEW_FOLDER = 0,
    DMENU_BG_NEW_FILE,
    DMENU_BG_TERMINAL,
    DMENU_BG_OPEN_DIR,
    DMENU_BG_SORT,
    DMENU_BG_TOGGLE_HIDDEN,
    DMENU_BG_REFRESH,
    DMENU_BG_SETTINGS,
    DMENU_ITEM_OPEN,
    DMENU_ITEM_RENAME,
    DMENU_ITEM_COPY_PATH,
    DMENU_ITEM_TRASH,
    DMENU_WIDGET_RESET_POS,
    DMENU_WIDGET_REMOVE
} DesktopMenuAction;

bool DesktopMenu_Init(void);
void DesktopMenu_Cleanup(void);

void DesktopMenu_OpenBg(int screenX, int screenY, int screenW, int screenH, bool showHidden);
void DesktopMenu_OpenItem(int screenX, int screenY, int screenW, int screenH, int targetIdx, int selectedCount,
                          bool isExec);
void DesktopMenu_OpenWidget(int screenX, int screenY, int screenW, int screenH, const char* widgetId);
void DesktopMenu_Close(void);
bool DesktopMenu_IsVisible(void);
int DesktopMenu_GetTargetIndex(void);
const char* DesktopMenu_GetTargetWidgetId(void);

void DesktopMenu_HandleEvent(const SDL_Event* ev);
DesktopMenuAction DesktopMenu_RenderAndPollAction(float theme, float deltaTime);
bool DesktopMenu_IsAnimating(void);

#endif
