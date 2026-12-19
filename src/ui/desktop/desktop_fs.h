#ifndef XDE_DESKTOP_FS_H
#define XDE_DESKTOP_FS_H

#include <SDL3/SDL.h>
#include <stdbool.h>
#include <time.h>
#include <stddef.h>

#define DESKTOP_MAX_ITEMS 256

typedef enum {
    DESKTOP_ITEM_DIR = 0,
    DESKTOP_ITEM_APP,
    DESKTOP_ITEM_LINK,
    DESKTOP_ITEM_IMAGE,
    DESKTOP_ITEM_EXEC,
    DESKTOP_ITEM_FILE
} DesktopItemKind;

typedef struct {
    char name[256];
    char displayName[256];
    char fullPath[1024];
    char iconName[256];
    char execCmd[512];
    char url[512];
    DesktopItemKind kind;
    bool terminal;
    bool isSymlink;
    bool isHidden;
    int gridCol;
    int gridRow;
    bool hasCustomPos;
    bool selected;
    float hoverAnim;
    float selectAnim;
    SDL_Texture* iconTex;
    int texW;
    int texH;
} DesktopItem;

typedef bool (*DesktopFsOccupiedFn)(int col, int row, void* userdata);

typedef struct {
    char desktopDir[1024];
    char posFile[1024];
    DesktopItem items[DESKTOP_MAX_ITEMS];
    int count;
    bool showHidden;
    int inotifyFd;
    int watchFd;
    time_t nextWatchRetry;
    DesktopFsOccupiedFn extOccupiedFn;
    void* extOccupiedUd;
} DesktopFsState;

void DesktopFs_ResolveDir(char* out, size_t outSize);
void DesktopFs_Init(DesktopFsState* fs);
void DesktopFs_Cleanup(DesktopFsState* fs);
bool DesktopFs_PollWatch(DesktopFsState* fs);

void DesktopFs_Scan(DesktopFsState* fs, int cols, int rows);
void DesktopFs_Reflow(DesktopFsState* fs, int cols, int rows, bool sortByName);
void DesktopFs_SavePositions(const DesktopFsState* fs);

int DesktopFs_FindItemAtCell(const DesktopFsState* fs, int col, int row, int skipIdx);
bool DesktopFs_FindFreeCell(const DesktopFsState* fs, int cols, int rows, int skipIdx, int* outCol, int* outRow);

void DesktopFs_OpenItem(const DesktopItem* item);
bool DesktopFs_CreateNewFolder(DesktopFsState* fs, int prefCol, int prefRow, char* outCreatedName, size_t outSize);
bool DesktopFs_CreateNewFile(DesktopFsState* fs, int prefCol, int prefRow, char* outCreatedName, size_t outSize);
bool DesktopFs_RenameItem(DesktopFsState* fs, int index, const char* newName);
bool DesktopFs_TrashItem(DesktopFsState* fs, int index);
void DesktopFs_OpenTerminalHere(const DesktopFsState* fs);
void DesktopFs_OpenFolderInManager(const DesktopFsState* fs);
void DesktopFs_LaunchSettings(void);

#endif
