#ifndef XDE_DESKTOP_WIDGETS_H
#define XDE_DESKTOP_WIDGETS_H

#include "../../common/xde_widget_ipc.h"
#include "../widgets/xde_widget_ui.h"
#include "desktop_fs.h"
#include <SDL3/SDL.h>
#include <SDL3_ttf/SDL_ttf.h>
#include <stdbool.h>

#define DESKTOP_MAX_WIDGETS 32

typedef struct {
    bool active;
    char id[64];
    int cols;
    int rows;
    int gridCol;
    int gridRow;
    bool hasCustomPos;
    bool draggable;
    XdeWidgetTree tree;
} DesktopWidget;

typedef struct {
    XdeWidgetLink link;
    XdeWidgetUiContext* uiCtx;
    SDL_Renderer* renderer;
    TTF_TextEngine* textEngine;
    TTF_Font** fonts;
    Clay_Context* clayCtx;
    void* clayMem;
    DesktopWidget widgets[DESKTOP_MAX_WIDGETS];
    char posFile[1024];
    int winW;
    int winH;
    int marginX;
    int padTop;
    int cellW;
    int cellH;
    int gridCols;
    int gridRows;
    bool dirty;
    bool lastInteracted;
    int draggingIdx;
    float dragOffsetX;
    float dragOffsetY;
} DesktopWidgetHost;

bool DesktopWidgets_Init(DesktopWidgetHost* host, SDL_Renderer* renderer, TTF_TextEngine* textEngine, TTF_Font* font,
                         int winW, int winH);
void DesktopWidgets_Cleanup(DesktopWidgetHost* host);

void DesktopWidgets_SetMetrics(DesktopWidgetHost* host, int winW, int winH, int marginX, int padTop, int cellW,
                               int cellH, int gridCols, int gridRows, const DesktopFsState* fs);

bool DesktopWidgets_IsCellOccupied(int col, int row, void* userdata);
int DesktopWidgets_HitTest(const DesktopWidgetHost* host, float x, float y);
SDL_FRect DesktopWidgets_GetRect(const DesktopWidgetHost* host, int idx);

bool DesktopWidgets_Poll(DesktopWidgetHost* host, DesktopFsState* fs, bool* outNeedFileReflow);
void DesktopWidgets_MoveToCell(DesktopWidgetHost* host, DesktopFsState* fs, int idx, int targetCol, int targetRow);
void DesktopWidgets_ResetPosition(DesktopWidgetHost* host, DesktopFsState* fs, const char* widgetId);
void DesktopWidgets_RemoveById(DesktopWidgetHost* host, const char* widgetId, bool notifyOwner);

bool DesktopWidgets_IsAnimating(const DesktopWidgetHost* host);
void DesktopWidgets_Render(DesktopWidgetHost* host, UiMouseState mouse);

#endif
