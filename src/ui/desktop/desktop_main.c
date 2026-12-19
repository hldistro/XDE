#define _POSIX_C_SOURCE 200809L
#define _GNU_SOURCE
#define CLAY_IMPLEMENTATION

#include "../../common/xde_ipc.h"
#include "../asset_path.h"
#include "../fonts.h"
#include "../wallpaper_colors.h"
#include "../widgets/ui_common.h"
#include "clay.h"
#include "clay_renderer_SDL3.c"
#include "desktop_fs.h"
#include "desktop_icons.h"
#include "desktop_menu.h"
#include "desktop_widgets.h"

#include <SDL3/SDL.h>
#include <SDL3_image/SDL_image.h>
#include <SDL3_ttf/SDL_ttf.h>
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <math.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>


#define GRID_MARGIN_X 16
#define GRID_MARGIN_Y 16
#define CELL_W 94
#define CELL_H 106
#define ICON_DRAW_SIZE 48

typedef struct {
    TTF_Text* line1;
    TTF_Text* line2;
    char str1[256];
    char str2[256];
} LabelRenderSlot;

typedef struct {
    SDL_Window* window;
    SDL_Renderer* renderer;
    Display* dpy;
    Window xwin;
    Window rootWin;
    Atom atomRootPmap;
    Atom atomEsetrootPmap;
    bool hasRootWallpaper;
    int winW;
    int winH;

    TTF_TextEngine* textEngine;
    TTF_Font* labelFont;
    TTF_Font* renameFont;

    DesktopFsState fs;
    DesktopWidgetHost widgets;
    DesktopIconCache* iconCache;
    LabelRenderSlot labelSlots[DESKTOP_MAX_ITEMS];

    XdeIpcClient ipc;
    XdeSettingsState settings;
    float targetTheme;
    float currentTheme;
    SDL_Texture* wallpaperTex;
    char loadedWallpaperPath[256];
    int wallpaperTexW;
    int wallpaperTexH;

    int gridCols;
    int gridRows;
    int padTop;
    int padBottom;

    int hoverIdx;
    int anchorIdx;
    int lastClickIdx;
    Uint64 lastClickMs;
    float lastClickX;
    float lastClickY;

    float mouseX;
    float mouseY;
    bool mouseInside;

    int dragCandidateIdx;
    bool itemDragging;
    float dragStartX;
    float dragStartY;
    int dragOriginCols[DESKTOP_MAX_ITEMS];
    int dragOriginRows[DESKTOP_MAX_ITEMS];

    bool marqueeCandidate;
    bool marqueeActive;
    float marqueeStartX;
    float marqueeStartY;
    float marqueeEndX;
    float marqueeEndY;

    int renameIdx;
    int renameFd;
    char renamePath[sizeof(((DesktopItem*)0)->fullPath)];
    struct stat renameStat;
    char renameBuf[256];
    bool renameSelectAll;
    TTF_Text* renameText;
    Uint64 renameStartMs;

    int menuClickCol;
    int menuClickRow;

    bool widgetMouseDown;
    bool widgetMousePressed;
    bool widgetMouseReleased;
    int widgetDragCandidateIdx;
    float widgetDragStartX;
    float widgetDragStartY;

    bool dirty;
    Uint64 lastRescanMs;
} DesktopApp;

static volatile sig_atomic_t g_quit = 0;

static void HandleSignal(int sig) {
    (void)sig;
    g_quit = 1;
}

static int ClampInt(int v, int lo, int hi) {
    if (v < lo)
        return lo;
    if (v > hi)
        return hi;
    return v;
}

static void Desktop_UpdateGridMetrics(DesktopApp* app) {
    int panelTop = 0;
    int panelBottom = 0;
    if (app->settings.panelbarVisible) {
        int ph = ClampInt(app->settings.panelbarHeight, 32, 56);
        if (app->settings.panelbarPosition == XDE_PANELBAR_POS_TOP) {
            panelTop = ph + 6;
        } else {
            panelBottom = ph + 6;
        }
    }
    app->padTop = GRID_MARGIN_Y + panelTop;
    app->padBottom = GRID_MARGIN_Y + panelBottom;

    int usableW = app->winW - GRID_MARGIN_X * 2;
    int usableH = app->winH - app->padTop - app->padBottom;
    app->gridCols = usableW / CELL_W;
    app->gridRows = usableH / CELL_H;
    if (app->gridCols < 1)
        app->gridCols = 1;
    if (app->gridRows < 1)
        app->gridRows = 1;

    DesktopWidgets_SetMetrics(&app->widgets, app->winW, app->winH, GRID_MARGIN_X, app->padTop, CELL_W, CELL_H,
                              app->gridCols, app->gridRows, &app->fs);
}

static SDL_FRect Desktop_CellRect(const DesktopApp* app, int col, int row) {
    return (SDL_FRect){(float)(GRID_MARGIN_X + col * CELL_W), (float)(app->padTop + row * CELL_H), (float)(CELL_W - 6),
                       (float)(CELL_H - 6)};
}

static bool Desktop_CheckRootWallpaper(DesktopApp* app) {
    if (!app->dpy || app->rootWin == None) {
        return false;
    }
    Atom atoms[2] = {app->atomRootPmap, app->atomEsetrootPmap};
    for (int i = 0; i < 2; i++) {
        if (atoms[i] == None) {
            continue;
        }
        Atom actualType = None;
        int actualFormat = 0;
        unsigned long nitems = 0, bytesAfter = 0;
        unsigned char* data = NULL;
        if (XGetWindowProperty(app->dpy, app->rootWin, atoms[i], 0, 1, False, XA_PIXMAP, &actualType, &actualFormat,
                               &nitems, &bytesAfter, &data) == Success &&
            data) {
            bool valid = (actualFormat == 32 && nitems >= 1 && *(Pixmap*)data != None);
            XFree(data);
            if (valid) {
                return true;
            }
        }
    }
    return false;
}

static void Desktop_SetupX11Window(DesktopApp* app) {
    SDL_PropertiesID props = SDL_GetWindowProperties(app->window);
    app->dpy = (Display*)SDL_GetPointerProperty(props, SDL_PROP_WINDOW_X11_DISPLAY_POINTER, NULL);
    app->xwin = (Window)SDL_GetNumberProperty(props, SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0);
    if (!app->dpy || !app->xwin) {
        return;
    }

    int screen = DefaultScreen(app->dpy);
    app->rootWin = RootWindow(app->dpy, screen);
    app->atomRootPmap = XInternAtom(app->dpy, "_XROOTPMAP_ID", False);
    app->atomEsetrootPmap = XInternAtom(app->dpy, "ESETROOT_PMAP_ID", False);

    Atom wmType = XInternAtom(app->dpy, "_NET_WM_WINDOW_TYPE", False);
    Atom typeDesktop = XInternAtom(app->dpy, "_NET_WM_WINDOW_TYPE_DESKTOP", False);
    XChangeProperty(app->dpy, app->xwin, wmType, XA_ATOM, 32, PropModeReplace, (unsigned char*)&typeDesktop, 1);

    Atom wmState = XInternAtom(app->dpy, "_NET_WM_STATE", False);
    Atom states[4] = {
        XInternAtom(app->dpy, "_NET_WM_STATE_STICKY", False),
        XInternAtom(app->dpy, "_NET_WM_STATE_SKIP_TASKBAR", False),
        XInternAtom(app->dpy, "_NET_WM_STATE_SKIP_PAGER", False),
        XInternAtom(app->dpy, "_NET_WM_STATE_BELOW", False),
    };
    XChangeProperty(app->dpy, app->xwin, wmState, XA_ATOM, 32, PropModeReplace, (unsigned char*)states, 4);

    XClassHint hint = {.res_name = "xde-desktop", .res_class = "xde-desktop"};
    XSetClassHint(app->dpy, app->xwin, &hint);

    XSelectInput(app->dpy, app->rootWin, PropertyChangeMask | StructureNotifyMask);
    XMoveResizeWindow(app->dpy, app->xwin, 0, 0, (unsigned int)app->winW, (unsigned int)app->winH);
    XLowerWindow(app->dpy, app->xwin);
    XFlush(app->dpy);

    app->hasRootWallpaper = Desktop_CheckRootWallpaper(app);
}

static size_t Desktop_Utf8PrevCharOffset(const char* s, size_t len) {
    if (len == 0) {
        return 0;
    }
    size_t i = len - 1;
    while (i > 0 && ((unsigned char)s[i] & 0xC0) == 0x80) {
        i--;
    }
    return i;
}

static size_t Desktop_FitTextWidth(TTF_Font* font, const char* str, size_t len, int maxW) {
    if (!font || !str || len == 0) {
        return 0;
    }
    int w = 0, h = 0;
    if (TTF_GetStringSize(font, str, len, &w, &h) && w <= maxW) {
        return len;
    }
    size_t fit = len;
    while (fit > 0) {
        fit = Desktop_Utf8PrevCharOffset(str, fit);
        if (fit == 0) {
            break;
        }
        if (TTF_GetStringSize(font, str, fit, &w, &h) && w <= maxW) {
            return fit;
        }
    }
    return fit;
}

static void Desktop_WrapLabel(TTF_Font* font, const char* text, int maxW, char* out1, size_t out1Size, char* out2,
                              size_t out2Size) {
    out1[0] = '\0';
    out2[0] = '\0';
    if (!text || !text[0]) {
        return;
    }
    size_t len = strlen(text);
    size_t fit1 = Desktop_FitTextWidth(font, text, len, maxW);
    if (fit1 == len) {
        snprintf(out1, out1Size, "%s", text);
        return;
    }
    if (fit1 == 0) {
        fit1 = 1;
    }

    size_t split = fit1;
    for (size_t i = fit1; i > fit1 / 2; i--) {
        if (text[i - 1] == ' ' || text[i - 1] == '-' || text[i - 1] == '_') {
            split = i;
            break;
        }
    }
    size_t l1 = split;
    while (l1 > 0 && text[l1 - 1] == ' ') {
        l1--;
    }
    if (l1 >= out1Size) {
        l1 = out1Size - 1;
    }
    memcpy(out1, text, l1);
    out1[l1] = '\0';

    const char* rest = text + split;
    while (*rest == ' ') {
        rest++;
    }
    size_t rlen = strlen(rest);
    if (rlen == 0) {
        return;
    }

    size_t fit2 = Desktop_FitTextWidth(font, rest, rlen, maxW);
    if (fit2 == rlen) {
        snprintf(out2, out2Size, "%s", rest);
        return;
    }

    int ellW = 0, ellH = 0;
    TTF_GetStringSize(font, "...", 3, &ellW, &ellH);
    size_t fitEll = Desktop_FitTextWidth(font, rest, rlen, maxW - ellW);
    if (fitEll >= out2Size - 4) {
        fitEll = out2Size - 4;
    }
    memcpy(out2, rest, fitEll);
    memcpy(out2 + fitEll, "...", 4);
}

static void Desktop_SyncLabels(DesktopApp* app) {
    if (!app->textEngine || !app->labelFont) {
        return;
    }
    int maxLabelW = CELL_W - 14;
    for (int i = 0; i < app->fs.count; i++) {
        char l1[256], l2[256];
        Desktop_WrapLabel(app->labelFont, app->fs.items[i].displayName, maxLabelW, l1, sizeof(l1), l2, sizeof(l2));
        LabelRenderSlot* slot = &app->labelSlots[i];
        if (!slot->line1) {
            slot->line1 = TTF_CreateText(app->textEngine, app->labelFont, l1, strlen(l1));
            snprintf(slot->str1, sizeof(slot->str1), "%s", l1);
        } else if (strcmp(slot->str1, l1) != 0) {
            TTF_SetTextString(slot->line1, l1, strlen(l1));
            snprintf(slot->str1, sizeof(slot->str1), "%s", l1);
        }

        if (!slot->line2) {
            slot->line2 = TTF_CreateText(app->textEngine, app->labelFont, l2, strlen(l2));
            snprintf(slot->str2, sizeof(slot->str2), "%s", l2);
        } else if (strcmp(slot->str2, l2) != 0) {
            TTF_SetTextString(slot->line2, l2, strlen(l2));
            snprintf(slot->str2, sizeof(slot->str2), "%s", l2);
        }
    }
}

static int Desktop_FindRenameItem(const DesktopApp* app) {
    struct stat current;
    if (lstat(app->renamePath, &current) != 0 || current.st_dev != app->renameStat.st_dev ||
        current.st_ino != app->renameStat.st_ino) {
        return -1;
    }
    for (int i = 0; i < app->fs.count; ++i) {
        if (strcmp(app->fs.items[i].fullPath, app->renamePath) == 0) {
            return i;
        }
    }
    return -1;
}

static void Desktop_RefreshAll(DesktopApp* app) {
    DesktopFs_Scan(&app->fs, app->gridCols, app->gridRows);
    if (app->renameIdx >= 0) {
        app->renameIdx = Desktop_FindRenameItem(app);
        if (app->renameIdx < 0) {
            close(app->renameFd);
            app->renameFd = -1;
            SDL_StopTextInput(app->window);
        }
    }
    DesktopIcons_ResolveAll(app->iconCache, &app->fs, ICON_DRAW_SIZE);
    Desktop_SyncLabels(app);
    if (app->hoverIdx >= app->fs.count) {
        app->hoverIdx = -1;
    }
    if (app->anchorIdx >= app->fs.count) {
        app->anchorIdx = -1;
    }
    app->dirty = true;
}

static void Desktop_SelectByName(DesktopApp* app, const char* name) {
    if (!name || !name[0]) {
        return;
    }
    for (int i = 0; i < app->fs.count; i++) {
        app->fs.items[i].selected = (strcmp(app->fs.items[i].name, name) == 0);
        if (app->fs.items[i].selected) {
            app->fs.items[i].selectAnim = 1.0f;
            app->anchorIdx = i;
        }
    }
}

static int Desktop_FindByName(const DesktopApp* app, const char* name) {
    if (!name || !name[0]) {
        return -1;
    }
    for (int i = 0; i < app->fs.count; i++) {
        if (strcmp(app->fs.items[i].name, name) == 0) {
            return i;
        }
    }
    return -1;
}

static void Desktop_FocusDesktopWindow(DesktopApp* app) {
    if (app->dpy && app->xwin) {
        XSetInputFocus(app->dpy, app->xwin, RevertToPointerRoot, CurrentTime);
        XFlush(app->dpy);
    }
}

static void Desktop_StartRename(DesktopApp* app, int idx) {
    if (idx < 0 || idx >= app->fs.count) {
        return;
    }
    const char* path = app->fs.items[idx].fullPath;
    int fd = open(path, O_PATH | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) {
        return;
    }
    if (fstat(fd, &app->renameStat) != 0) {
        close(fd);
        return;
    }
    if (app->renameFd >= 0) {
        close(app->renameFd);
    }
    app->renameFd = fd;
    snprintf(app->renamePath, sizeof(app->renamePath), "%s", path);
    app->renameIdx = idx;
    app->renameSelectAll = true;
    snprintf(app->renameBuf, sizeof(app->renameBuf), "%s", app->fs.items[idx].name);
    if (app->renameText) {
        TTF_SetTextString(app->renameText, app->renameBuf, strlen(app->renameBuf));
    }
    app->renameStartMs = SDL_GetTicks();
    Desktop_FocusDesktopWindow(app);
    SDL_FRect cell = Desktop_CellRect(app, app->fs.items[idx].gridCol, app->fs.items[idx].gridRow);
    SDL_Rect area = {(int)cell.x, (int)(cell.y + 60), (int)cell.w, 32};
    SDL_SetTextInputArea(app->window, &area, 0);
    SDL_StartTextInput(app->window);
    app->dirty = true;
}

static void Desktop_FinishRename(DesktopApp* app, bool commit) {
    if (app->renameIdx < 0) {
        return;
    }
    int idx = commit ? Desktop_FindRenameItem(app) : -1;
    app->renameIdx = -1;
    close(app->renameFd);
    app->renameFd = -1;
    SDL_StopTextInput(app->window);
    if (idx >= 0 && app->renameBuf[0]) {
        char targetName[256];
        snprintf(targetName, sizeof(targetName), "%s", app->renameBuf);
        if (DesktopFs_RenameItem(&app->fs, idx, targetName)) {
            Desktop_RefreshAll(app);
            Desktop_SelectByName(app, targetName);
        }
    }
    app->dirty = true;
}

static int Desktop_CountSelected(const DesktopApp* app) {
    int n = 0;
    for (int i = 0; i < app->fs.count; i++) {
        if (app->fs.items[i].selected) {
            n++;
        }
    }
    return n;
}

static void Desktop_ClearSelection(DesktopApp* app) {
    for (int i = 0; i < app->fs.count; i++) {
        app->fs.items[i].selected = false;
    }
    app->dirty = true;
}

static int Desktop_HitTestItem(const DesktopApp* app, float x, float y) {
    if (!app->settings.desktopIcons) {
        return -1;
    }
    for (int i = app->fs.count - 1; i >= 0; i--) {
        SDL_FRect r = Desktop_CellRect(app, app->fs.items[i].gridCol, app->fs.items[i].gridRow);
        if (x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h) {
            return i;
        }
    }
    return -1;
}

static void Desktop_PointToCell(const DesktopApp* app, float x, float y, int* outCol, int* outRow) {
    int col = (int)floorf((x - (float)GRID_MARGIN_X) / (float)CELL_W);
    int row = (int)floorf((y - (float)app->padTop) / (float)CELL_H);
    col = ClampInt(col, 0, app->gridCols - 1);
    row = ClampInt(row, 0, app->gridRows - 1);
    if (outCol)
        *outCol = col;
    if (outRow)
        *outRow = row;
}

static void Desktop_OnIpcState(const XdeSettingsState* state, void* userdata) {
    DesktopApp* app = (DesktopApp*)userdata;
    if (!app || !state) {
        return;
    }
    bool layoutChanged = (app->settings.panelbarVisible != state->panelbarVisible ||
                          app->settings.panelbarPosition != state->panelbarPosition ||
                          app->settings.panelbarHeight != state->panelbarHeight);
    bool visChanged = (app->settings.desktopIcons != state->desktopIcons);
    bool hiddenChanged = (app->settings.desktopShowHidden != state->desktopShowHidden);
    bool wpChanged = (app->settings.wallpaperMode != state->wallpaperMode ||
                      app->settings.wallpaperFit != state->wallpaperFit ||
                      strcmp(app->settings.wallpaperPath, state->wallpaperPath) != 0);
    bool styleChanged = (app->settings.desktopIconSize != state->desktopIconSize ||
                         app->settings.accentColor != state->accentColor);
    app->settings = *state;
    app->targetTheme = state->darkTheme ? 1.0f : 0.0f;
    if (hiddenChanged) {
        app->fs.showHidden = state->desktopShowHidden;
        Desktop_RefreshAll(app);
        app->dirty = true;
    }
    if (layoutChanged) {
        Desktop_UpdateGridMetrics(app);
        DesktopFs_Reflow(&app->fs, app->gridCols, app->gridRows, false);
        app->dirty = true;
    }
    if (visChanged) {
        if (!app->settings.desktopIcons) {
            Desktop_ClearSelection(app);
            Desktop_FinishRename(app, false);
        }
        app->dirty = true;
    }
    if (wpChanged || styleChanged) {
        app->dirty = true;
    }
}

static void Desktop_TrashSelection(DesktopApp* app) {
    bool removed = false;
    bool failed = false;
    for (int i = app->fs.count - 1; i >= 0; --i) {
        if (app->fs.items[i].selected) {
            if (DesktopFs_TrashItem(&app->fs, i)) {
                removed = true;
            } else {
                failed = true;
            }
        }
    }
    if (removed) {
        Desktop_RefreshAll(app);
    }
    if (failed) {
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Move to Trash",
                                 "Some selected items could not be moved to the Trash.", app->window);
    }
}

static void Desktop_HandleMenuAction(DesktopApp* app, DesktopMenuAction act) {
    if (act == DMENU_NONE) {
        return;
    }
    switch (act) {
    case DMENU_BG_NEW_FOLDER: {
        char created[256] = {0};
        if (DesktopFs_CreateNewFolder(&app->fs, app->menuClickCol, app->menuClickRow, created, sizeof(created))) {
            Desktop_RefreshAll(app);
            Desktop_SelectByName(app, created);
            int idx = Desktop_FindByName(app, created);
            if (idx >= 0) {
                Desktop_StartRename(app, idx);
            }
        }
        break;
    }
    case DMENU_BG_NEW_FILE: {
        char created[256] = {0};
        if (DesktopFs_CreateNewFile(&app->fs, app->menuClickCol, app->menuClickRow, created, sizeof(created))) {
            Desktop_RefreshAll(app);
            Desktop_SelectByName(app, created);
            int idx = Desktop_FindByName(app, created);
            if (idx >= 0) {
                Desktop_StartRename(app, idx);
            }
        }
        break;
    }
    case DMENU_BG_TERMINAL:
        DesktopFs_OpenTerminalHere(&app->fs);
        break;
    case DMENU_BG_OPEN_DIR:
        DesktopFs_OpenFolderInManager(&app->fs);
        break;
    case DMENU_BG_SORT:
        DesktopFs_Reflow(&app->fs, app->gridCols, app->gridRows, true);
        Desktop_SyncLabels(app);
        app->dirty = true;
        break;
    case DMENU_BG_TOGGLE_HIDDEN:
        app->fs.showHidden = !app->fs.showHidden;
        Desktop_RefreshAll(app);
        break;
    case DMENU_BG_REFRESH:
        Desktop_RefreshAll(app);
        break;
    case DMENU_BG_SETTINGS:
        DesktopFs_LaunchSettings();
        break;
    case DMENU_ITEM_OPEN: {
        int opened = 0;
        for (int i = 0; i < app->fs.count; i++) {
            if (app->fs.items[i].selected) {
                DesktopFs_OpenItem(&app->fs.items[i]);
                opened++;
            }
        }
        int target = DesktopMenu_GetTargetIndex();
        if (opened == 0 && target >= 0 && target < app->fs.count) {
            DesktopFs_OpenItem(&app->fs.items[target]);
        }
        break;
    }
    case DMENU_ITEM_RENAME: {
        int target = DesktopMenu_GetTargetIndex();
        if (target >= 0 && target < app->fs.count) {
            Desktop_StartRename(app, target);
        }
        break;
    }
    case DMENU_ITEM_COPY_PATH: {
        int target = DesktopMenu_GetTargetIndex();
        if (target >= 0 && target < app->fs.count) {
            SDL_SetClipboardText(app->fs.items[target].fullPath);
        }
        break;
    }
    case DMENU_ITEM_TRASH:
        Desktop_TrashSelection(app);
        break;
    case DMENU_WIDGET_RESET_POS:
        DesktopWidgets_ResetPosition(&app->widgets, &app->fs, DesktopMenu_GetTargetWidgetId());
        Desktop_RefreshAll(app);
        break;
    case DMENU_WIDGET_REMOVE:
        DesktopWidgets_RemoveById(&app->widgets, DesktopMenu_GetTargetWidgetId(), true);
        Desktop_RefreshAll(app);
        break;
    default:
        break;
    }
}

static void Desktop_MoveSelectedToCell(DesktopApp* app, int primaryIdx, int targetCol, int targetRow) {
    if (primaryIdx < 0 || primaryIdx >= app->fs.count) {
        return;
    }
    int dCol = targetCol - app->dragOriginCols[primaryIdx];
    int dRow = targetRow - app->dragOriginRows[primaryIdx];
    if (dCol == 0 && dRow == 0) {
        return;
    }

    int selCount = Desktop_CountSelected(app);
    if (selCount <= 1) {
        int occupant = DesktopFs_FindItemAtCell(&app->fs, targetCol, targetRow, primaryIdx);
        if (occupant >= 0) {
            app->fs.items[occupant].gridCol = app->dragOriginCols[primaryIdx];
            app->fs.items[occupant].gridRow = app->dragOriginRows[primaryIdx];
            app->fs.items[occupant].hasCustomPos = true;
        }
        app->fs.items[primaryIdx].gridCol = targetCol;
        app->fs.items[primaryIdx].gridRow = targetRow;
        app->fs.items[primaryIdx].hasCustomPos = true;
        DesktopFs_SavePositions(&app->fs);
        app->dirty = true;
        return;
    }

    for (int i = 0; i < app->fs.count; i++) {
        if (!app->fs.items[i].selected) {
            continue;
        }
        int nc = ClampInt(app->dragOriginCols[i] + dCol, 0, app->gridCols - 1);
        int nr = ClampInt(app->dragOriginRows[i] + dRow, 0, app->gridRows - 1);
        int occ = DesktopFs_FindItemAtCell(&app->fs, nc, nr, i);
        if (occ >= 0 && !app->fs.items[occ].selected) {
            int fc = 0, fr = 0;
            if (DesktopFs_FindFreeCell(&app->fs, app->gridCols, app->gridRows, i, &fc, &fr)) {
                app->fs.items[occ].gridCol = fc;
                app->fs.items[occ].gridRow = fr;
                app->fs.items[occ].hasCustomPos = true;
            }
        }
        app->fs.items[i].gridCol = nc;
        app->fs.items[i].gridRow = nr;
        app->fs.items[i].hasCustomPos = true;
    }

    for (int i = 0; i < app->fs.count; i++) {
        if (!app->fs.items[i].selected) {
            continue;
        }
        if (DesktopFs_FindItemAtCell(&app->fs, app->fs.items[i].gridCol, app->fs.items[i].gridRow, i) >= 0) {
            int fc = 0, fr = 0;
            if (DesktopFs_FindFreeCell(&app->fs, app->gridCols, app->gridRows, i, &fc, &fr)) {
                app->fs.items[i].gridCol = fc;
                app->fs.items[i].gridRow = fr;
            }
        }
    }
    DesktopFs_SavePositions(&app->fs);
    app->dirty = true;
}

static void Desktop_NavigateArrow(DesktopApp* app, SDL_Keycode key) {
    if (!app->settings.desktopIcons || app->fs.count == 0) {
        return;
    }
    int cur = app->anchorIdx;
    if (cur < 0 || cur >= app->fs.count) {
        cur = 0;
    } else {
        int curCol = app->fs.items[cur].gridCol;
        int curRow = app->fs.items[cur].gridRow;
        int best = -1;
        int bestScore = 1000000;
        for (int i = 0; i < app->fs.count; i++) {
            if (i == cur) {
                continue;
            }
            int dc = app->fs.items[i].gridCol - curCol;
            int dr = app->fs.items[i].gridRow - curRow;
            bool valid = false;
            int score = 0;
            if (key == SDLK_RIGHT && dc > 0) {
                valid = true;
                score = dc * 100 + abs(dr);
            } else if (key == SDLK_LEFT && dc < 0) {
                valid = true;
                score = (-dc) * 100 + abs(dr);
            } else if (key == SDLK_DOWN && dr > 0) {
                valid = true;
                score = dr * 100 + abs(dc);
            } else if (key == SDLK_UP && dr < 0) {
                valid = true;
                score = (-dr) * 100 + abs(dc);
            }
            if (valid && score < bestScore) {
                bestScore = score;
                best = i;
            }
        }
        if (best >= 0) {
            cur = best;
        }
    }
    Desktop_ClearSelection(app);
    app->fs.items[cur].selected = true;
    app->anchorIdx = cur;
    app->dirty = true;
}

static void Desktop_HandleEvent(DesktopApp* app, const SDL_Event* ev) {
    DesktopMenu_HandleEvent(ev);
    if (!app->window || !ev) {
        return;
    }

    SDL_WindowID mainId = SDL_GetWindowID(app->window);

    if (ev->type == SDL_EVENT_QUIT) {
        g_quit = 1;
        return;
    }

    if (ev->type == SDL_EVENT_WINDOW_EXPOSED && ev->window.windowID == mainId) {
        app->dirty = true;
        return;
    }

    if (ev->type == SDL_EVENT_WINDOW_MOUSE_ENTER && ev->window.windowID == mainId) {
        app->mouseInside = true;
        app->dirty = true;
        return;
    }

    if (ev->type == SDL_EVENT_WINDOW_MOUSE_LEAVE && ev->window.windowID == mainId) {
        app->mouseInside = false;
        if (app->hoverIdx >= 0) {
            app->hoverIdx = -1;
            app->dirty = true;
        }
        return;
    }

    if (ev->type == SDL_EVENT_TEXT_INPUT && ev->text.windowID == mainId && app->renameIdx >= 0) {
        if (app->renameSelectAll) {
            app->renameBuf[0] = '\0';
            app->renameSelectAll = false;
        }
        size_t curLen = strlen(app->renameBuf);
        size_t addLen = strlen(ev->text.text);
        if (curLen + addLen + 1 < sizeof(app->renameBuf)) {
            memcpy(app->renameBuf + curLen, ev->text.text, addLen + 1);
            if (app->renameText) {
                TTF_SetTextString(app->renameText, app->renameBuf, strlen(app->renameBuf));
            }
            app->dirty = true;
        }
        return;
    }

    if (ev->type == SDL_EVENT_KEY_DOWN && ev->key.windowID == mainId) {
        SDL_Keycode key = ev->key.key;
        SDL_Keymod mod = ev->key.mod;

        if (app->renameIdx >= 0) {
            if (key == SDLK_RETURN || key == SDLK_KP_ENTER) {
                Desktop_FinishRename(app, true);
            } else if (key == SDLK_ESCAPE) {
                Desktop_FinishRename(app, false);
            } else if (key == SDLK_BACKSPACE) {
                if (app->renameSelectAll) {
                    app->renameBuf[0] = '\0';
                    app->renameSelectAll = false;
                    if (app->renameText) {
                        TTF_SetTextString(app->renameText, "", 0);
                    }
                    app->dirty = true;
                } else {
                    size_t len = strlen(app->renameBuf);
                    if (len > 0) {
                        size_t prev = Desktop_Utf8PrevCharOffset(app->renameBuf, len);
                        app->renameBuf[prev] = '\0';
                        if (app->renameText) {
                            TTF_SetTextString(app->renameText, app->renameBuf, prev);
                        }
                        app->dirty = true;
                    }
                }
            } else if (key == SDLK_LEFT || key == SDLK_RIGHT || key == SDLK_HOME || key == SDLK_END) {
                app->renameSelectAll = false;
                app->dirty = true;
            } else if ((mod & SDL_KMOD_CTRL) && key == SDLK_A) {
                app->renameSelectAll = true;
                app->dirty = true;
            }
            return;
        }

        if (key == SDLK_ESCAPE) {
            if (DesktopMenu_IsVisible()) {
                DesktopMenu_Close();
            } else {
                Desktop_ClearSelection(app);
            }
        } else if (key == SDLK_F5 || ((mod & SDL_KMOD_CTRL) && key == SDLK_R)) {
            Desktop_RefreshAll(app);
        } else if ((mod & SDL_KMOD_CTRL) && key == SDLK_A && app->settings.desktopIcons) {
            for (int i = 0; i < app->fs.count; i++) {
                app->fs.items[i].selected = true;
            }
            app->dirty = true;
        } else if (key == SDLK_F2 && app->settings.desktopIcons) {
            for (int i = 0; i < app->fs.count; i++) {
                if (app->fs.items[i].selected) {
                    Desktop_StartRename(app, i);
                    break;
                }
            }
        } else if (key == SDLK_RETURN || key == SDLK_KP_ENTER) {
            for (int i = 0; i < app->fs.count; i++) {
                if (app->fs.items[i].selected) {
                    DesktopFs_OpenItem(&app->fs.items[i]);
                }
            }
        } else if (key == SDLK_DELETE) {
            Desktop_TrashSelection(app);
        } else if (key == SDLK_UP || key == SDLK_DOWN || key == SDLK_LEFT || key == SDLK_RIGHT) {
            Desktop_NavigateArrow(app, key);
        }
        return;
    }

    if (ev->type == SDL_EVENT_MOUSE_MOTION && ev->motion.windowID == mainId) {
        app->mouseInside = true;
        app->mouseX = ev->motion.x;
        app->mouseY = ev->motion.y;

        if (app->widgetDragCandidateIdx >= 0 && app->widgets.draggingIdx < 0) {
            float dx = app->mouseX - app->widgetDragStartX;
            float dy = app->mouseY - app->widgetDragStartY;
            if (!app->widgets.lastInteracted && (dx * dx + dy * dy > 36.0f)) {
                app->widgets.draggingIdx = app->widgetDragCandidateIdx;
                app->widgets.dragOffsetX = dx;
                app->widgets.dragOffsetY = dy;
                app->dirty = true;
            } else if (app->widgets.lastInteracted) {
                app->dirty = true;
            }
            return;
        }
        if (app->widgets.draggingIdx >= 0) {
            app->widgets.dragOffsetX = app->mouseX - app->widgetDragStartX;
            app->widgets.dragOffsetY = app->mouseY - app->widgetDragStartY;
            app->dirty = true;
            return;
        }
        if (app->dragCandidateIdx >= 0 && !app->itemDragging) {
            float dx = app->mouseX - app->dragStartX;
            float dy = app->mouseY - app->dragStartY;
            if (dx * dx + dy * dy > 36.0f) {
                app->itemDragging = true;
                for (int i = 0; i < app->fs.count; i++) {
                    app->dragOriginCols[i] = app->fs.items[i].gridCol;
                    app->dragOriginRows[i] = app->fs.items[i].gridRow;
                }
                app->dirty = true;
            }
        } else if (app->itemDragging) {
            app->dirty = true;
        } else if (app->marqueeCandidate) {
            float dx = app->mouseX - app->marqueeStartX;
            float dy = app->mouseY - app->marqueeStartY;
            if (!app->marqueeActive && (dx * dx + dy * dy > 16.0f)) {
                app->marqueeActive = true;
            }
            if (app->marqueeActive) {
                app->marqueeEndX = app->mouseX;
                app->marqueeEndY = app->mouseY;
                float rx0 = fminf(app->marqueeStartX, app->marqueeEndX);
                float ry0 = fminf(app->marqueeStartY, app->marqueeEndY);
                float rx1 = fmaxf(app->marqueeStartX, app->marqueeEndX);
                float ry1 = fmaxf(app->marqueeStartY, app->marqueeEndY);
                for (int i = 0; i < app->fs.count; i++) {
                    SDL_FRect r = Desktop_CellRect(app, app->fs.items[i].gridCol, app->fs.items[i].gridRow);
                    bool hit = (r.x < rx1 && (r.x + r.w) > rx0 && r.y < ry1 && (r.y + r.h) > ry0);
                    app->fs.items[i].selected = hit;
                }
                app->dirty = true;
            }
        } else {
            int wHit = DesktopWidgets_HitTest(&app->widgets, app->mouseX, app->mouseY);
            if (wHit >= 0 || app->widgets.lastInteracted) {
                app->dirty = true;
            }
            int hit = (wHit >= 0) ? -1 : Desktop_HitTestItem(app, app->mouseX, app->mouseY);
            if (hit != app->hoverIdx) {
                app->hoverIdx = hit;
                app->dirty = true;
            }
        }
        return;
    }

    if (ev->type == SDL_EVENT_MOUSE_BUTTON_DOWN && ev->button.windowID == mainId) {
        app->mouseX = ev->button.x;
        app->mouseY = ev->button.y;
        DesktopMenu_Close();
        Desktop_FocusDesktopWindow(app);

        int wHit = DesktopWidgets_HitTest(&app->widgets, app->mouseX, app->mouseY);
        if (wHit >= 0) {
            if (app->renameIdx >= 0) {
                Desktop_FinishRename(app, true);
            }
            Desktop_ClearSelection(app);
            if (ev->button.button == SDL_BUTTON_LEFT) {
                app->widgetMouseDown = true;
                app->widgetMousePressed = true;
                if (app->widgets.widgets[wHit].draggable && !app->widgets.lastInteracted) {
                    app->widgetDragCandidateIdx = wHit;
                    app->widgetDragStartX = app->mouseX;
                    app->widgetDragStartY = app->mouseY;
                }
            } else if (ev->button.button == SDL_BUTTON_RIGHT) {
                DesktopMenu_OpenWidget((int)app->mouseX, (int)app->mouseY, app->winW, app->winH,
                                       app->widgets.widgets[wHit].id);
            }
            app->dirty = true;
            return;
        }

        int hit = Desktop_HitTestItem(app, app->mouseX, app->mouseY);
        if (app->renameIdx >= 0 && hit != app->renameIdx) {
            Desktop_FinishRename(app, true);
            hit = Desktop_HitTestItem(app, app->mouseX, app->mouseY);
        } else if (app->renameIdx >= 0 && hit == app->renameIdx) {
            return;
        }

        if (ev->button.button == SDL_BUTTON_LEFT) {
            SDL_Keymod mod = SDL_GetModState();
            bool ctrl = (mod & SDL_KMOD_CTRL) != 0;
            bool shift = (mod & SDL_KMOD_SHIFT) != 0;

            if (hit >= 0) {
                if (ctrl) {
                    app->fs.items[hit].selected = !app->fs.items[hit].selected;
                    app->anchorIdx = hit;
                } else if (shift && app->anchorIdx >= 0 && app->anchorIdx < app->fs.count) {
                    int lo = app->anchorIdx < hit ? app->anchorIdx : hit;
                    int hi = app->anchorIdx > hit ? app->anchorIdx : hit;
                    Desktop_ClearSelection(app);
                    for (int i = lo; i <= hi; i++) {
                        app->fs.items[i].selected = true;
                    }
                } else {
                    if (!app->fs.items[hit].selected) {
                        Desktop_ClearSelection(app);
                        app->fs.items[hit].selected = true;
                    }
                    app->anchorIdx = hit;
                }
                app->dragCandidateIdx = hit;
                app->dragStartX = app->mouseX;
                app->dragStartY = app->mouseY;
                app->itemDragging = false;
                app->dirty = true;
            } else {
                if (!ctrl) {
                    Desktop_ClearSelection(app);
                }
                app->marqueeCandidate = true;
                app->marqueeActive = false;
                app->marqueeStartX = app->mouseX;
                app->marqueeStartY = app->mouseY;
                app->marqueeEndX = app->mouseX;
                app->marqueeEndY = app->mouseY;
                app->dirty = true;
            }
        } else if (ev->button.button == SDL_BUTTON_RIGHT) {
            if (hit >= 0) {
                if (!app->fs.items[hit].selected) {
                    Desktop_ClearSelection(app);
                    app->fs.items[hit].selected = true;
                    app->anchorIdx = hit;
                }
                int selCount = Desktop_CountSelected(app);
                DesktopMenu_OpenItem((int)app->mouseX, (int)app->mouseY, app->winW, app->winH, hit, selCount,
                                     app->fs.items[hit].kind == DESKTOP_ITEM_EXEC);
            } else {
                Desktop_ClearSelection(app);
                Desktop_PointToCell(app, app->mouseX, app->mouseY, &app->menuClickCol, &app->menuClickRow);
                DesktopMenu_OpenBg((int)app->mouseX, (int)app->mouseY, app->winW, app->winH, app->fs.showHidden);
            }
            app->dirty = true;
        }
        return;
    }

    if (ev->type == SDL_EVENT_MOUSE_BUTTON_UP && ev->button.windowID == mainId &&
        ev->button.button == SDL_BUTTON_LEFT) {
        if (app->widgetMouseDown || app->widgetDragCandidateIdx >= 0 || app->widgets.draggingIdx >= 0) {
            app->widgetMouseDown = false;
            app->widgetMouseReleased = true;
            if (app->widgets.draggingIdx >= 0) {
                int tCol = 0, tRow = 0;
                Desktop_PointToCell(app, ev->button.x, ev->button.y, &tCol, &tRow);
                DesktopWidgets_MoveToCell(&app->widgets, &app->fs, app->widgets.draggingIdx, tCol, tRow);
                app->widgets.draggingIdx = -1;
            }
            app->widgetDragCandidateIdx = -1;
            app->dirty = true;
            return;
        }
        if (app->itemDragging && app->dragCandidateIdx >= 0) {
            int tCol = 0, tRow = 0;
            Desktop_PointToCell(app, ev->button.x, ev->button.y, &tCol, &tRow);
            Desktop_MoveSelectedToCell(app, app->dragCandidateIdx, tCol, tRow);
        } else if (app->dragCandidateIdx >= 0) {
            int idx = app->dragCandidateIdx;
            SDL_Keymod mod = SDL_GetModState();
            bool ctrl = (mod & SDL_KMOD_CTRL) != 0;
            bool shift = (mod & SDL_KMOD_SHIFT) != 0;

            Uint64 nowMs = SDL_GetTicks();
            float dx = ev->button.x - app->lastClickX;
            float dy = ev->button.y - app->lastClickY;
            bool isDouble = (idx == app->lastClickIdx && (nowMs - app->lastClickMs) < 420 && (dx * dx + dy * dy) < 64.0f);

            if (app->settings.desktopSingleClick && !ctrl && !shift) {
                DesktopFs_OpenItem(&app->fs.items[idx]);
                app->lastClickIdx = -1;
            } else if (isDouble && !ctrl && !shift) {
                DesktopFs_OpenItem(&app->fs.items[idx]);
                app->lastClickIdx = -1;
            } else {
                if (!ctrl && !shift) {
                    Desktop_ClearSelection(app);
                    app->fs.items[idx].selected = true;
                }
                app->lastClickIdx = idx;
                app->lastClickMs = nowMs;
                app->lastClickX = ev->button.x;
                app->lastClickY = ev->button.y;
            }
            app->dirty = true;
        }

        app->dragCandidateIdx = -1;
        app->itemDragging = false;
        app->marqueeCandidate = false;
        if (app->marqueeActive) {
            app->marqueeActive = false;
            app->dirty = true;
        }
    }
}

static void Desktop_SyncWallpaperTex(DesktopApp* app) {
    if (app->settings.wallpaperMode != XDE_WP_IMAGE || !app->settings.wallpaperPath[0]) {
        if (app->wallpaperTex) {
            SDL_DestroyTexture(app->wallpaperTex);
            app->wallpaperTex = NULL;
            app->loadedWallpaperPath[0] = '\0';
        }
        return;
    }
    if (app->wallpaperTex && strcmp(app->loadedWallpaperPath, app->settings.wallpaperPath) == 0) {
        return;
    }
    if (app->wallpaperTex) {
        SDL_DestroyTexture(app->wallpaperTex);
        app->wallpaperTex = NULL;
    }
    snprintf(app->loadedWallpaperPath, sizeof(app->loadedWallpaperPath), "%s", app->settings.wallpaperPath);
    app->wallpaperTex = IMG_LoadTexture(app->renderer, app->settings.wallpaperPath);
    if (app->wallpaperTex) {
        float w = 0.0f, h = 0.0f;
        SDL_GetTextureSize(app->wallpaperTex, &w, &h);
        app->wallpaperTexW = (int)w;
        app->wallpaperTexH = (int)h;
    } else {
        app->wallpaperTexW = 0;
        app->wallpaperTexH = 0;
    }
}

static void Desktop_RenderFallbackBg(DesktopApp* app) {
    Clay_Color topCol, botCol;
    Ui_WallpaperColors(app->settings.wallpaperMode, app->currentTheme, &topCol, &botCol);

    SDL_FColor cTop = {topCol.r / 255.0f, topCol.g / 255.0f, topCol.b / 255.0f, 1.0f};
    SDL_FColor cBot = {botCol.r / 255.0f, botCol.g / 255.0f, botCol.b / 255.0f, 1.0f};
    SDL_Vertex verts[4] = {
        {{0.0f, 0.0f}, cTop, {0.0f, 0.0f}},
        {{(float)app->winW, 0.0f}, cTop, {1.0f, 0.0f}},
        {{(float)app->winW, (float)app->winH}, cBot, {1.0f, 1.0f}},
        {{0.0f, (float)app->winH}, cBot, {0.0f, 1.0f}},
    };
    int indices[6] = {0, 1, 2, 0, 2, 3};
    SDL_RenderGeometry(app->renderer, NULL, verts, 4, indices, 6);

    Desktop_SyncWallpaperTex(app);
    if (app->wallpaperTex && app->wallpaperTexW > 0 && app->wallpaperTexH > 0) {
        float sw = (float)app->winW;
        float sh = (float)app->winH;
        float tw = (float)app->wallpaperTexW;
        float th = (float)app->wallpaperTexH;
        SDL_FRect dst = {0.0f, 0.0f, sw, sh};
        if (app->settings.wallpaperFit == XDE_WPFIT_FILL) {
            float scale = fmaxf(sw / tw, sh / th);
            float dw = tw * scale;
            float dh = th * scale;
            dst = (SDL_FRect){(sw - dw) * 0.5f, (sh - dh) * 0.5f, dw, dh};
        } else if (app->settings.wallpaperFit == XDE_WPFIT_FIT) {
            float scale = fminf(sw / tw, sh / th);
            float dw = tw * scale;
            float dh = th * scale;
            dst = (SDL_FRect){(sw - dw) * 0.5f, (sh - dh) * 0.5f, dw, dh};
        } else if (app->settings.wallpaperFit == XDE_WPFIT_CENTER) {
            dst = (SDL_FRect){(sw - tw) * 0.5f, (sh - th) * 0.5f, tw, th};
        }
        SDL_RenderTexture(app->renderer, app->wallpaperTex, NULL, &dst);
    }
}

static void Desktop_RenderItemCell(DesktopApp* app, int idx, SDL_FRect cell, float alphaMul) {
    const DesktopItem* it = &app->fs.items[idx];
    Clay_SDL3RendererData rdata = {.renderer = app->renderer};

    float sel = it->selectAnim;
    float hov = it->hoverAnim;
    if (sel > 0.001f || hov > 0.001f) {
        unsigned char ar = 32, ag = 136, ab = 152;
        XdeIpc_GetAccentRgb(app->settings.accentColor, &ar, &ag, &ab);
        float bgA = fmaxf(sel * 92.0f, hov * 52.0f) * alphaMul;
        Clay_Color accent = Ui_LerpColor((Clay_Color){ar, ag, ab, 255}, UI_DARK(ACCENT), app->currentTheme);
        Clay_Color pillCol = sel > 0.01f ? accent : Ui_LerpColor((Clay_Color){255, 255, 255, 255},
                                                                UI_DARK(TEXT), app->currentTheme);
        pillCol.a = bgA;
        SDL_Clay_RenderFillRoundedRect(&rdata, cell, CLAY_CORNER_RADIUS(10), pillCol);
        if (sel > 0.05f) {
            Clay_Color borderCol = accent;
            borderCol.a = 200.0f * sel * alphaMul;
            SDL_Clay_RenderUniformRoundedBorder(&rdata, cell, CLAY_CORNER_RADIUS(10), 1.2f, borderCol);
        }
    }

    if (it->iconTex) {
        float maxS = (app->settings.desktopIconSize == 0) ? 36.0f
                     : ((app->settings.desktopIconSize == 2) ? 58.0f : (float)ICON_DRAW_SIZE);
        float iw = (float)(it->texW > 0 ? it->texW : 48);
        float ih = (float)(it->texH > 0 ? it->texH : 48);
        float scale = (iw > ih) ? (maxS / iw) : (maxS / ih);
        float dw = roundf(iw * scale);
        float dh = roundf(ih * scale);
        float topOffset = (app->settings.desktopIconSize == 2) ? 4.0f : 8.0f;
        SDL_FRect dst = {roundf(cell.x + (cell.w - dw) * 0.5f),
                         roundf(cell.y + topOffset + (maxS - dh) * 0.5f), dw, dh};
        float iconAlpha = (it->isHidden ? 0.65f : 1.0f) * alphaMul;
        SDL_SetTextureAlphaModFloat(it->iconTex, iconAlpha);
        SDL_RenderTexture(app->renderer, it->iconTex, NULL, &dst);
        SDL_SetTextureAlphaModFloat(it->iconTex, 1.0f);

        if (it->isSymlink) {
            SDL_FRect badge = {dst.x + dst.w - 13.0f, dst.y + dst.h - 13.0f, 13.0f, 13.0f};
            SDL_Clay_RenderFillRoundedRect(&rdata, badge, CLAY_CORNER_RADIUS(4),
                                           Ui_LerpColor((Clay_Color){28, 32, 40, 215.0f * alphaMul}, UI_DARK_ALPHA(SURFACE, 215.0f * alphaMul), app->currentTheme));
            Clay_Color linkInk = Ui_LerpColor((Clay_Color){220, 232, 248, 255}, UI_DARK(TEXT), app->currentTheme);
            SDL_SetRenderDrawColor(app->renderer, linkInk.r, linkInk.g, linkInk.b, (Uint8)(240.0f * alphaMul));
            SDL_RenderLine(app->renderer, badge.x + 3.0f, badge.y + 9.0f, badge.x + 9.0f, badge.y + 3.0f);
            SDL_RenderLine(app->renderer, badge.x + 5.0f, badge.y + 3.0f, badge.x + 9.0f, badge.y + 3.0f);
            SDL_RenderLine(app->renderer, badge.x + 9.0f, badge.y + 3.0f, badge.x + 9.0f, badge.y + 7.0f);
        }
    }

    if (app->renameIdx == idx && app->renameText) {
        SDL_FRect box = {cell.x + 4.0f, cell.y + 60.0f, cell.w - 8.0f, 26.0f};
        SDL_Clay_RenderFillRoundedRect(&rdata, box, CLAY_CORNER_RADIUS(6), Ui_LerpColor((Clay_Color){24, 28, 34, 238}, UI_DARK_ALPHA(BACKGROUND, 238), app->currentTheme));
        SDL_Clay_RenderUniformRoundedBorder(&rdata, box, CLAY_CORNER_RADIUS(6), 1.4f, Ui_LerpColor((Clay_Color){72, 194, 212, 240}, UI_DARK_ALPHA(ACCENT, 240), app->currentTheme));

        int tw = 0, th = 0;
        TTF_GetTextSize(app->renameText, &tw, &th);
        float tx = box.x + 6.0f;
        if ((float)tw > box.w - 14.0f) {
            tx = box.x + box.w - 8.0f - (float)tw;
        }
        float ty = box.y + (box.h - (float)th) * 0.5f;

        SDL_Rect clip = {(int)(box.x + 3.0f), (int)box.y, (int)(box.w - 6.0f), (int)box.h};
        SDL_SetRenderClipRect(app->renderer, &clip);
        if (app->renameSelectAll && tw > 0) {
            SDL_FRect selBg = {tx - 1.0f, box.y + 4.0f, (float)tw + 2.0f, box.h - 8.0f};
            SDL_Clay_RenderFillRoundedRect(&rdata, selBg, CLAY_CORNER_RADIUS(3), Ui_LerpColor((Clay_Color){42, 138, 162, 190}, UI_DARK_ALPHA(ACCENT, 190), app->currentTheme));
        }
        Clay_Color ink = Ui_LerpColor((Clay_Color){242, 246, 252, 255}, UI_DARK(TEXT), app->currentTheme);
        TTF_SetTextColor(app->renameText, ink.r, ink.g, ink.b, 255);
        TTF_DrawRendererText(app->renameText, roundf(tx), roundf(ty));

        if (!app->renameSelectAll && ((SDL_GetTicks() - app->renameStartMs) / 500) % 2 == 0) {
            float cx = roundf(tx + (float)tw + 1.0f);
            Clay_Color caretInk = Ui_LerpColor((Clay_Color){96, 212, 228, 255}, UI_DARK(MUTED), app->currentTheme);
            SDL_SetRenderDrawColor(app->renderer, caretInk.r, caretInk.g, caretInk.b, 255);
            SDL_FRect caret = {cx, box.y + 5.0f, 1.5f, box.h - 10.0f};
            SDL_RenderFillRect(app->renderer, &caret);
        }
        SDL_SetRenderClipRect(app->renderer, NULL);
        return;
    }

    const LabelRenderSlot* slot = &app->labelSlots[idx];
    float labelTop = cell.y + 62.0f;
    Clay_Color label = Ui_LerpColor((Clay_Color){246, 248, 252, 255}, UI_DARK(TEXT), app->currentTheme);
    Clay_Color shadow = Ui_LerpColor((Clay_Color){0, 0, 0, 255}, UI_DARK(BACKGROUND), app->currentTheme);
    Uint8 textAlpha = (Uint8)roundf(250.0f * alphaMul);
    Uint8 shadAlpha = (Uint8)roundf(185.0f * alphaMul);

    if (slot->line1 && slot->str1[0]) {
        int w1 = 0, h1 = 0;
        TTF_GetTextSize(slot->line1, &w1, &h1);
        float x1 = roundf(cell.x + (cell.w - (float)w1) * 0.5f);
        float y1 = roundf(labelTop);
        TTF_SetTextColor(slot->line1, shadow.r, shadow.g, shadow.b, shadAlpha);
        TTF_DrawRendererText(slot->line1, x1 + 1.0f, y1 + 1.0f);
        TTF_SetTextColor(slot->line1, label.r, label.g, label.b, textAlpha);
        TTF_DrawRendererText(slot->line1, x1, y1);

        if (slot->line2 && slot->str2[0]) {
            int w2 = 0, h2 = 0;
            TTF_GetTextSize(slot->line2, &w2, &h2);
            float x2 = roundf(cell.x + (cell.w - (float)w2) * 0.5f);
            float y2 = roundf(labelTop + (float)h1 + 1.0f);
            TTF_SetTextColor(slot->line2, shadow.r, shadow.g, shadow.b, shadAlpha);
            TTF_DrawRendererText(slot->line2, x2 + 1.0f, y2 + 1.0f);
            TTF_SetTextColor(slot->line2, label.r, label.g, label.b, textAlpha);
            TTF_DrawRendererText(slot->line2, x2, y2);
        }
    }
}

static bool Desktop_StepAnimations(DesktopApp* app, float dt) {
    bool anim = false;
    float nextTheme = Ui_Damp(app->currentTheme, app->targetTheme, 10.0f, dt);
    if (nextTheme != app->currentTheme) {
        app->currentTheme = nextTheme;
        anim = true;
    }

    for (int i = 0; i < app->fs.count; i++) {
        DesktopItem* it = &app->fs.items[i];
        float targetHov = (app->hoverIdx == i && !app->marqueeActive && !app->itemDragging) ? 1.0f : 0.0f;
        float targetSel = it->selected ? 1.0f : 0.0f;
        float nh = Ui_Damp(it->hoverAnim, targetHov, 18.0f, dt);
        float ns = Ui_Damp(it->selectAnim, targetSel, 18.0f, dt);
        if (nh != it->hoverAnim || ns != it->selectAnim) {
            it->hoverAnim = nh;
            it->selectAnim = ns;
            anim = true;
        }
    }
    return anim;
}

static void Desktop_Render(DesktopApp* app, float deltaTime) {
    if (app->hasRootWallpaper) {
        SDL_SetRenderDrawColor(app->renderer, 0, 0, 0, 0);
        SDL_RenderClear(app->renderer);
    } else {
        SDL_SetRenderDrawColor(app->renderer, XDE_RGB(XDE_DARK_BACKGROUND), 255);
        SDL_RenderClear(app->renderer);
        Desktop_RenderFallbackBg(app);
    }

    SDL_SetRenderDrawBlendMode(app->renderer, SDL_BLENDMODE_BLEND);
    Clay_SDL3RendererData rdata = {.renderer = app->renderer};

    if (app->settings.desktopIcons) {
        if (app->itemDragging) {
            int tCol = 0, tRow = 0;
            Desktop_PointToCell(app, app->mouseX, app->mouseY, &tCol, &tRow);
            SDL_FRect targetRect = Desktop_CellRect(app, tCol, tRow);
            SDL_Clay_RenderFillRoundedRect(&rdata, targetRect, CLAY_CORNER_RADIUS(10),
                                           Ui_LerpColor((Clay_Color){255, 255, 255, 26}, UI_DARK_ALPHA(TEXT, 26), app->currentTheme));
            SDL_Clay_RenderUniformRoundedBorder(&rdata, targetRect, CLAY_CORNER_RADIUS(10), 1.0f,
                                                Ui_LerpColor((Clay_Color){160, 220, 232, 120}, UI_DARK_ALPHA(ACCENT, 120), app->currentTheme));
        }

        for (int i = 0; i < app->fs.count; i++) {
            SDL_FRect cell = Desktop_CellRect(app, app->fs.items[i].gridCol, app->fs.items[i].gridRow);
            float alpha = (app->itemDragging && app->fs.items[i].selected) ? 0.35f : 1.0f;
            Desktop_RenderItemCell(app, i, cell, alpha);
        }

        if (app->itemDragging && app->dragCandidateIdx >= 0 && app->dragCandidateIdx < app->fs.count) {
            float dx = app->mouseX - app->dragStartX;
            float dy = app->mouseY - app->dragStartY;
            for (int i = 0; i < app->fs.count; i++) {
                if (!app->fs.items[i].selected) {
                    continue;
                }
                SDL_FRect cell = Desktop_CellRect(app, app->fs.items[i].gridCol, app->fs.items[i].gridRow);
                cell.x += dx;
                cell.y += dy;
                Desktop_RenderItemCell(app, i, cell, 0.85f);
            }
        }

        if (app->marqueeActive) {
            float rx = fminf(app->marqueeStartX, app->marqueeEndX);
            float ry = fminf(app->marqueeStartY, app->marqueeEndY);
            float rw = fabsf(app->marqueeEndX - app->marqueeStartX);
            float rh = fabsf(app->marqueeEndY - app->marqueeStartY);
            if (rw > 1.0f && rh > 1.0f) {
                SDL_FRect mrect = {rx, ry, rw, rh};
                SDL_Clay_RenderFillRoundedRect(&rdata, mrect, CLAY_CORNER_RADIUS(4), Ui_LerpColor((Clay_Color){38, 154, 172, 58}, UI_DARK_ALPHA(ACCENT, 58), app->currentTheme));
                SDL_Clay_RenderUniformRoundedBorder(&rdata, mrect, CLAY_CORNER_RADIUS(4), 1.2f,
                                                    Ui_LerpColor((Clay_Color){96, 212, 228, 210}, UI_DARK_ALPHA(ACCENT, 210), app->currentTheme));
            }
        }
    }

    UiMouseState wMouse = {.x = app->mouseInside ? app->mouseX : -1000.0f,
                           .y = app->mouseInside ? app->mouseY : -1000.0f,
                           .down = app->widgetMouseDown,
                           .pressed = app->widgetMousePressed,
                           .released = app->widgetMouseReleased,
                           .deltaTime = deltaTime,
                           .theme = app->currentTheme};
    app->widgetMousePressed = false;
    app->widgetMouseReleased = false;
    DesktopWidgets_Render(&app->widgets, wMouse);

    SDL_RenderPresent(app->renderer);
}

static void Desktop_PollX11Events(DesktopApp* app) {
    if (!app->dpy) {
        return;
    }
    while (XPending(app->dpy) > 0) {
        XEvent xev;
        XNextEvent(app->dpy, &xev);
        if (xev.type == PropertyNotify && xev.xproperty.window == app->rootWin) {
            if (xev.xproperty.atom == app->atomRootPmap || xev.xproperty.atom == app->atomEsetrootPmap) {
                bool nextWp = Desktop_CheckRootWallpaper(app);
                if (nextWp != app->hasRootWallpaper) {
                    app->hasRootWallpaper = nextWp;
                    app->dirty = true;
                }
            }
        } else if (xev.type == ConfigureNotify && xev.xconfigure.window == app->rootWin) {
            if (xev.xconfigure.width != app->winW || xev.xconfigure.height != app->winH) {
                app->winW = xev.xconfigure.width;
                app->winH = xev.xconfigure.height;
                XMoveResizeWindow(app->dpy, app->xwin, 0, 0, (unsigned int)app->winW, (unsigned int)app->winH);
                XLowerWindow(app->dpy, app->xwin);
                Desktop_UpdateGridMetrics(app);
                DesktopFs_Reflow(&app->fs, app->gridCols, app->gridRows, false);
                app->dirty = true;
            }
        }
    }
}

int main(void) {
    signal(SIGTERM, HandleSignal);
    signal(SIGINT, HandleSignal);

    if (!SDL_Init(SDL_INIT_VIDEO)) {
        fprintf(stderr, "xde-desktop: SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }
    if (!TTF_Init()) {
        fprintf(stderr, "xde-desktop: TTF_Init failed: %s\n", SDL_GetError());
        SDL_Quit();
        return 1;
    }

    DesktopApp app;
    memset(&app, 0, sizeof(app));
    app.hoverIdx = -1;
    app.anchorIdx = -1;
    app.lastClickIdx = -1;
    app.dragCandidateIdx = -1;
    app.widgetDragCandidateIdx = -1;
    app.renameIdx = -1;
    app.renameFd = -1;
    app.dirty = true;

    XdeIpcClient_Init(&app.ipc);
    XdeIpc_LoadState(&app.settings);
    app.fs.showHidden = app.settings.desktopShowHidden;
    app.targetTheme = app.settings.darkTheme ? 1.0f : 0.0f;
    app.currentTheme = app.targetTheme;

    SDL_Rect bounds = {0, 0, 1920, 1080};
    SDL_DisplayID primary = SDL_GetPrimaryDisplay();
    if (primary != 0) {
        SDL_GetDisplayBounds(primary, &bounds);
    }
    app.winW = bounds.w > 0 ? bounds.w : 1920;
    app.winH = bounds.h > 0 ? bounds.h : 1080;

    SDL_WindowFlags flags = SDL_WINDOW_BORDERLESS | SDL_WINDOW_TRANSPARENT | SDL_WINDOW_HIDDEN;
    if (!SDL_CreateWindowAndRenderer("Desktop", app.winW, app.winH, flags, &app.window, &app.renderer)) {
        fprintf(stderr, "xde-desktop: failed to create window: %s\n", SDL_GetError());
        TTF_Quit();
        SDL_Quit();
        return 1;
    }

    Desktop_SetupX11Window(&app);
    SDL_ShowWindow(app.window);
    if (app.dpy && app.xwin) {
        XLowerWindow(app.dpy, app.xwin);
        XFlush(app.dpy);
    }

    app.textEngine = TTF_CreateRendererTextEngine(app.renderer);
    char fontPath[768];
    Ui_ResolveAssetPath("assets/fonts/GoogleSans-Regular.ttf", fontPath, sizeof(fontPath));
    app.labelFont = TTF_OpenFont(fontPath, 12.5f);
    if (app.labelFont) {
        TTF_SetFontHinting(app.labelFont, TTF_HINTING_LIGHT);
    }
    app.renameFont = TTF_OpenFont(fontPath, 12.5f);
    if (app.renameFont) {
        TTF_SetFontHinting(app.renameFont, TTF_HINTING_LIGHT);
        if (app.textEngine) {
            app.renameText = TTF_CreateText(app.textEngine, app.renameFont, "", 0);
        }
    }

    DesktopFs_Init(&app.fs);
    app.fs.extOccupiedFn = DesktopWidgets_IsCellOccupied;
    app.fs.extOccupiedUd = &app.widgets;
    DesktopWidgets_Init(&app.widgets, app.renderer, app.textEngine, app.labelFont, app.winW, app.winH);
    app.iconCache = DesktopIcons_CreateCache(app.renderer);
    Desktop_UpdateGridMetrics(&app);
    Desktop_RefreshAll(&app);
    DesktopMenu_Init();

    uint64_t prevNS = SDL_GetTicksNS();
    uint64_t frameIntervalNS = Ui_GetFrameIntervalNS();
    bool prevAnimating = false;

    while (!g_quit) {
        SDL_Event ev;
        bool hasEvents = prevAnimating ? SDL_PollEvent(&ev) : SDL_WaitEventTimeout(&ev, 25);
        while (hasEvents) {
            Desktop_HandleEvent(&app, &ev);
            hasEvents = SDL_PollEvent(&ev);
        }

        Desktop_PollX11Events(&app);
        if (XdeIpcClient_Poll(&app.ipc, Desktop_OnIpcState, NULL, &app)) {
            app.dirty = true;
        }
        if (DesktopFs_PollWatch(&app.fs)) {
            Desktop_RefreshAll(&app);
        }
        bool needFileReflow = false;
        if (DesktopWidgets_Poll(&app.widgets, &app.fs, &needFileReflow)) {
            if (needFileReflow) {
                DesktopFs_Reflow(&app.fs, app.gridCols, app.gridRows, false);
                Desktop_SyncLabels(&app);
            }
            app.dirty = true;
        }

        Uint64 nowMs = SDL_GetTicks();
        if (nowMs - app.lastRescanMs > 5000) {
            app.lastRescanMs = nowMs;
            if (app.fs.inotifyFd < 0) {
                Desktop_RefreshAll(&app);
            }
        }

        uint64_t nowNS = SDL_GetTicksNS();
        float dt = (float)((double)(nowNS - prevNS) / 1000000000.0);
        prevNS = nowNS;

        bool anim = Desktop_StepAnimations(&app, dt) || DesktopWidgets_IsAnimating(&app.widgets);
        if (app.renameIdx >= 0) {
            anim = true;
        }
        prevAnimating = anim || DesktopMenu_IsAnimating();

        if (app.dirty || anim) {
            app.dirty = false;
            Desktop_Render(&app, dt);
        }

        DesktopMenuAction menuAct = DesktopMenu_RenderAndPollAction(app.currentTheme, dt);
        if (menuAct != DMENU_NONE) {
            Desktop_HandleMenuAction(&app, menuAct);
        }

        uint64_t elapsedNS = SDL_GetTicksNS() - nowNS;
        if ((anim || DesktopMenu_IsAnimating()) && elapsedNS < frameIntervalNS / 2ULL) {
            SDL_DelayNS(frameIntervalNS - elapsedNS);
        }
    }

    if (app.wallpaperTex) {
        SDL_DestroyTexture(app.wallpaperTex);
        app.wallpaperTex = NULL;
    }
    if (app.renameFd >= 0) {
        close(app.renameFd);
    }
    DesktopMenu_Cleanup();
    DesktopWidgets_Cleanup(&app.widgets);
    DesktopIcons_DestroyCache(app.iconCache);
    DesktopFs_Cleanup(&app.fs);
    XdeIpcClient_Destroy(&app.ipc);

    for (int i = 0; i < DESKTOP_MAX_ITEMS; i++) {
        if (app.labelSlots[i].line1) {
            TTF_DestroyText(app.labelSlots[i].line1);
        }
        if (app.labelSlots[i].line2) {
            TTF_DestroyText(app.labelSlots[i].line2);
        }
    }
    if (app.renameText) {
        TTF_DestroyText(app.renameText);
    }
    if (app.labelFont) {
        TTF_CloseFont(app.labelFont);
    }
    if (app.renameFont) {
        TTF_CloseFont(app.renameFont);
    }
    if (app.textEngine) {
        TTF_DestroyRendererTextEngine(app.textEngine);
    }
    if (app.renderer) {
        SDL_DestroyRenderer(app.renderer);
    }
    if (app.window) {
        SDL_DestroyWindow(app.window);
    }
    TTF_Quit();
    SDL_Quit();
    return 0;
}
