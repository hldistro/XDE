#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE

#include "taskbar.h"
#include "../../common/xde_icon_lookup.h"
#include "../asset_path.h"
#include "../fonts.h"
#include "../widgets/ui_common.h"
#include "../x11_icon.h"
#include "clay.h"
#include "clay_renderer_SDL3.c"
#include "panel_layer.h"

#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <ctype.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#define TASKBAR_MAX_ITEMS 32
#define TASKBAR_MAX_IGNORED 8

#define TASKBAR_LEFT_PAD 14.0f
#define TASKBAR_ITEM_H 28.0f
#define TASKBAR_COMPACT_W 28.0f
#define TASKBAR_ITEM_GAP 6.0f
#define TASKBAR_ICON_SIZE 20.0f
#define TASKBAR_PILL_LEFT_PAD 6.0f
#define TASKBAR_ICON_TEXT_GAP 7.0f
#define TASKBAR_PILL_RIGHT_PAD 10.0f
#define TASKBAR_MAX_EXPANDED_W 240.0f
#define TASKBAR_FONT_SIZE 13.0f
#define TASKBAR_SYNC_INTERVAL_MS 250
#define TASKBAR_DRAG_THRESHOLD 6.0f

#define TASKBAR_MENU_W 156
#define TASKBAR_MENU_PAD 6
#define TASKBAR_MENU_ROW_H 30
#define TASKBAR_MENU_ROW_GAP 2
#define TASKBAR_MENU_COUNT 3
#define TASKBAR_MENU_H                                                                                                 \
    (TASKBAR_MENU_PAD * 2 + TASKBAR_MENU_COUNT * TASKBAR_MENU_ROW_H + (TASKBAR_MENU_COUNT - 1) * TASKBAR_MENU_ROW_GAP)

typedef enum { TASKBAR_MENU_PIN = 0, TASKBAR_MENU_CLOSE = 1, TASKBAR_MENU_KILL = 2 } TaskbarMenuAction;

typedef struct {
    Window x11Window;
    char title[256];
    char resName[64];
    char resClass[64];
    char gtkAppId[128];
    char pinLabel[128];
    char execCmd[512];
    char cachedDisplayTitle[256];
    TTF_Text* text;
    int fullTextW;
    int fullTextH;
    SDL_Texture* iconTex;
    bool iconTried;
    bool focused;
    bool minimized;
    bool pinned;
    bool pressed;
    float hoverAnim;
    float focusAnim;
    float expandAnim;
    float visualX;
    bool hasVisualX;
    SDL_FRect rect;
} TaskbarItem;

typedef struct {
    SDL_Window* window;
    Clay_SDL3RendererData rendererData;
    Clay_Context* clayCtx;
    void* clayMemory;
    bool visible;
    bool dirty;
    bool mouseInside;
    bool mousePressed;
    bool mouseReleased;
    float openProgress;
    float prevTheme;
    Uint64 lastFocusHideMs;
    int targetIndex;
    Window targetWindow;
    bool targetPinned;
    bool targetHasWindow;
    SDL_FRect anchorRect;
    bool rowPressed[TASKBAR_MENU_COUNT];
    float rowHover[TASKBAR_MENU_COUNT];
} TaskbarMenuState;

typedef struct {
    SDL_Window* panelWindow;
    SDL_Renderer* renderer;
    TTF_TextEngine* textEngine;
    TTF_Font* font;
    TTF_Font* fallbackFont;
    Display* display;
    Atom atomClientList;
    Atom atomActiveWindow;
    Atom atomNetWmName;
    Atom atomNetWmIcon;
    Atom atomNetWmPid;
    Atom atomNetCloseWindow;
    Atom atomNetWmState;
    Atom atomStateHidden;
    Atom atomStateSkipTaskbar;
    Atom atomWindowType;
    Atom atomTypeDock;
    Atom atomTypeUtility;
    Atom atomTypeDesktop;
    Atom atomTypeSplash;
    Atom atomTypeNotification;
    Atom atomTypeTooltip;
    Atom atomTypePopupMenu;
    Atom atomGtkAppId;
    Atom atomUtf8String;
    Atom atomWmChangeState;
    Window ignoredWindows[TASKBAR_MAX_IGNORED];
    int ignoredCount;
    TaskbarItem items[TASKBAR_MAX_ITEMS];
    int count;
    Window activeWindow;
    int pressedIndex;
    int dragIndex;
    bool isDragging;
    float dragStartX;
    float dragOffsetX;
    float dragCurrentX;
    float lastMaxRightX;
    Uint64 lastSyncMs;
    bool dirty;
    int titleMode;
    float leftInset;
    XdeDesktopIconIndex* iconIndex;
    TaskbarMenuState menu;
} TaskbarState;

static TaskbarState taskbar = {0};
static bool taskbarX11Error = false;

static int Taskbar_X11ErrorHandler(Display* dpy, XErrorEvent* ev) {
    (void)dpy;
    (void)ev;
    taskbarX11Error = true;
    return 0;
}

static bool Taskbar_PointInFRect(float x, float y, SDL_FRect r) {
    return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}

static float Taskbar_LeftPad(void) {
    return taskbar.leftInset > TASKBAR_LEFT_PAD ? taskbar.leftInset : TASKBAR_LEFT_PAD;
}

void Taskbar_SetLeftInset(float leftInset) {
    taskbar.leftInset = leftInset;
}

static Window Taskbar_GetSdlX11Window(SDL_Window* win) {
    if (!win) {
        return None;
    }
    SDL_PropertiesID props = SDL_GetWindowProperties(win);
    if (props == 0) {
        return None;
    }
    return (Window)SDL_GetNumberProperty(props, SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0);
}

static bool Taskbar_IsIgnoredWindow(Window win) {
    if (win == None) {
        return true;
    }
    for (int i = 0; i < taskbar.ignoredCount; i++) {
        if (taskbar.ignoredWindows[i] == win) {
            return true;
        }
    }
    return false;
}

static int Taskbar_FindItemIndex(Window win) {
    for (int i = 0; i < taskbar.count; i++) {
        if (taskbar.items[i].x11Window == win) {
            return i;
        }
    }
    return -1;
}

static void Taskbar_DestroyItem(TaskbarItem* item) {
    if (!item) {
        return;
    }
    if (item->text) {
        TTF_DestroyText(item->text);
        item->text = NULL;
    }
    if (item->iconTex) {
        SDL_DestroyTexture(item->iconTex);
        item->iconTex = NULL;
    }
    memset(item, 0, sizeof(*item));
}

static void Taskbar_ResolveItemIcon(TaskbarItem* item) {
    if (!item) {
        return;
    }
    SDL_Texture* tex = NULL;
    if (item->x11Window != None && taskbar.display) {
        tex = Ui_LoadX11WindowIcon(taskbar.display, item->x11Window, taskbar.renderer, &taskbar.iconIndex,
                                   item->resClass, item->resName, (int)TASKBAR_ICON_SIZE);
    } else {
        tex = Ui_LoadDesktopIcon(taskbar.renderer, &taskbar.iconIndex, item->resClass, item->resName, item->gtkAppId,
                                 (int)TASKBAR_ICON_SIZE);
    }
    if (item->iconTex) {
        SDL_DestroyTexture(item->iconTex);
    }
    item->iconTex = tex;
    item->iconTried = true;
}

static void Taskbar_GetPinnedConfigPath(char* out, size_t outSize) {
    if (!out || outSize == 0)
        return;
    const char* xdgCfg = getenv("XDG_CONFIG_HOME");
    if (xdgCfg && xdgCfg[0]) {
        snprintf(out, outSize, "%s/xde/pinned.conf", xdgCfg);
        return;
    }
    const char* home = getenv("HOME");
    if (home && home[0]) {
        snprintf(out, outSize, "%s/.config/xde/pinned.conf", home);
        return;
    }
    snprintf(out, outSize, "/tmp/xde-pinned.conf");
}

static void Taskbar_EnsureParentDir(const char* filePath) {
    char tmp[512];
    snprintf(tmp, sizeof(tmp), "%s", filePath);
    for (char* p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            mkdir(tmp, 0755);
            *p = '/';
        }
    }
}

static void Taskbar_StripNewlines(char* s) {
    if (!s)
        return;
    for (size_t i = 0; s[i]; i++) {
        if (s[i] == '\n' || s[i] == '\r') {
            s[i] = ' ';
        }
    }
}

static void Taskbar_SavePinned(void) {
    char path[512];
    Taskbar_GetPinnedConfigPath(path, sizeof(path));
    Taskbar_EnsureParentDir(path);

    FILE* fp = fopen(path, "w");
    if (!fp) {
        return;
    }

    for (int i = 0; i < taskbar.count; i++) {
        const TaskbarItem* item = &taskbar.items[i];
        if (!item->pinned) {
            continue;
        }
        char cls[64], name[64], gtkId[128], label[128], execCmd[512];
        SDL_strlcpy(cls, item->resClass, sizeof(cls));
        SDL_strlcpy(name, item->resName, sizeof(name));
        SDL_strlcpy(gtkId, item->gtkAppId, sizeof(gtkId));
        SDL_strlcpy(label, item->pinLabel[0] ? item->pinLabel : item->title, sizeof(label));
        SDL_strlcpy(execCmd, item->execCmd, sizeof(execCmd));
        Taskbar_StripNewlines(cls);
        Taskbar_StripNewlines(name);
        Taskbar_StripNewlines(gtkId);
        Taskbar_StripNewlines(label);
        Taskbar_StripNewlines(execCmd);

        fprintf(fp, "[item]\n");
        fprintf(fp, "class=%s\n", cls);
        fprintf(fp, "name=%s\n", name);
        fprintf(fp, "gtk_id=%s\n", gtkId);
        fprintf(fp, "label=%s\n", label);
        fprintf(fp, "exec=%s\n", execCmd);
    }
    fclose(fp);
}

static void Taskbar_UpdateItemTitle(TaskbarItem* item, const char* nextTitle) {
    if (!item || !nextTitle)
        return;
    if (SDL_strcmp(item->title, nextTitle) != 0) {
        SDL_strlcpy(item->title, nextTitle, sizeof(item->title));
        item->cachedDisplayTitle[0] = '\0';
        if (taskbar.font) {
            TTF_GetStringSize(taskbar.font, item->title, SDL_strlen(item->title), &item->fullTextW, &item->fullTextH);
        }
        taskbar.dirty = true;
    }
}

static void Taskbar_LoadPinned(void) {
    char path[512];
    Taskbar_GetPinnedConfigPath(path, sizeof(path));
    FILE* fp = fopen(path, "r");
    if (!fp) {
        return;
    }

    TaskbarItem cur;
    memset(&cur, 0, sizeof(cur));
    bool inItem = false;

    char line[1024];
    while (fgets(line, sizeof(line), fp)) {
        size_t len = strlen(line);
        while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) {
            line[--len] = '\0';
        }
        if (line[0] == '\0') {
            continue;
        }
        if (strcmp(line, "[item]") == 0) {
            if (inItem && (cur.resClass[0] || cur.resName[0] || cur.gtkAppId[0] || cur.execCmd[0]) &&
                taskbar.count < TASKBAR_MAX_ITEMS) {
                cur.pinned = true;
                TaskbarItem* dst = &taskbar.items[taskbar.count++];
                *dst = cur;
                const char* lbl = dst->pinLabel[0] ? dst->pinLabel : (dst->resClass[0] ? dst->resClass : dst->resName);
                Taskbar_UpdateItemTitle(dst, lbl);
                Taskbar_ResolveItemIcon(dst);
            }
            memset(&cur, 0, sizeof(cur));
            inItem = true;
            continue;
        }
        if (!inItem)
            continue;
        char* eq = strchr(line, '=');
        if (!eq)
            continue;
        *eq = '\0';
        const char* k = line;
        const char* v = eq + 1;
        if (strcmp(k, "class") == 0) {
            SDL_strlcpy(cur.resClass, v, sizeof(cur.resClass));
        } else if (strcmp(k, "name") == 0) {
            SDL_strlcpy(cur.resName, v, sizeof(cur.resName));
        } else if (strcmp(k, "gtk_id") == 0) {
            SDL_strlcpy(cur.gtkAppId, v, sizeof(cur.gtkAppId));
        } else if (strcmp(k, "label") == 0) {
            SDL_strlcpy(cur.pinLabel, v, sizeof(cur.pinLabel));
        } else if (strcmp(k, "exec") == 0) {
            SDL_strlcpy(cur.execCmd, v, sizeof(cur.execCmd));
        }
    }
    fclose(fp);

    if (inItem && (cur.resClass[0] || cur.resName[0] || cur.gtkAppId[0] || cur.execCmd[0]) &&
        taskbar.count < TASKBAR_MAX_ITEMS) {
        cur.pinned = true;
        TaskbarItem* dst = &taskbar.items[taskbar.count++];
        *dst = cur;
        const char* lbl = dst->pinLabel[0] ? dst->pinLabel : (dst->resClass[0] ? dst->resClass : dst->resName);
        Taskbar_UpdateItemTitle(dst, lbl);
        Taskbar_ResolveItemIcon(dst);
    }
}

static void Taskbar_ReadGtkAppId(Window win, char* out, size_t outSize) {
    if (!out || outSize == 0)
        return;
    out[0] = '\0';
    if (!taskbar.display || win == None || taskbar.atomGtkAppId == None) {
        return;
    }
    Atom actualType = None;
    int actualFormat = 0;
    unsigned long nitems = 0, bytesAfter = 0;
    unsigned char* data = NULL;
    taskbarX11Error = false;
    if (XGetWindowProperty(taskbar.display, win, taskbar.atomGtkAppId, 0, 128, False, AnyPropertyType, &actualType,
                           &actualFormat, &nitems, &bytesAfter, &data) == Success &&
        data) {
        if (!taskbarX11Error && nitems > 0) {
            SDL_strlcpy(out, (const char*)data, outSize);
        }
        XFree(data);
    }
}

static pid_t Taskbar_ReadWindowPid(Window win) {
    if (!taskbar.display || win == None || taskbar.atomNetWmPid == None) {
        return 0;
    }
    Atom actualType = None;
    int actualFormat = 0;
    unsigned long nitems = 0, bytesAfter = 0;
    unsigned char* data = NULL;
    pid_t pid = 0;
    taskbarX11Error = false;
    if (XGetWindowProperty(taskbar.display, win, taskbar.atomNetWmPid, 0, 1, False, XA_CARDINAL, &actualType,
                           &actualFormat, &nitems, &bytesAfter, &data) == Success &&
        data) {
        if (!taskbarX11Error && actualFormat == 32 && nitems > 0) {
            unsigned long rawPid = *(unsigned long*)data;
            if (rawPid > 1) {
                pid = (pid_t)rawPid;
            }
        }
        XFree(data);
    }
    return pid;
}

static void Taskbar_ReadProcCmdline(pid_t pid, char* outCmd, size_t outSize) {
    if (!outCmd || outSize == 0)
        return;
    outCmd[0] = '\0';
    if (pid <= 1)
        return;

    char procPath[64];
    snprintf(procPath, sizeof(procPath), "/proc/%d/cmdline", (int)pid);
    FILE* fp = fopen(procPath, "rb");
    if (fp) {
        char buf[512];
        size_t n = fread(buf, 1, sizeof(buf) - 1, fp);
        fclose(fp);
        if (n > 0) {
            buf[n] = '\0';
            size_t pos = 0;
            size_t outPos = 0;
            while (pos < n && outPos + 4 < outSize) {
                const char* arg = buf + pos;
                size_t argLen = strlen(arg);
                if (argLen == 0)
                    break;
                bool needsQuote = (strpbrk(arg, " \t'\"\\$&|;<>()[]{}*?!") != NULL);
                if (outPos > 0) {
                    outCmd[outPos++] = ' ';
                }
                if (needsQuote) {
                    outCmd[outPos++] = '\'';
                    for (size_t k = 0; k < argLen && outPos + 6 < outSize; k++) {
                        if (arg[k] == '\'') {
                            memcpy(outCmd + outPos, "'\\''", 4);
                            outPos += 4;
                        } else {
                            outCmd[outPos++] = arg[k];
                        }
                    }
                    outCmd[outPos++] = '\'';
                } else {
                    size_t avail = outSize - outPos - 1;
                    size_t copyLen = argLen < avail ? argLen : avail;
                    memcpy(outCmd + outPos, arg, copyLen);
                    outPos += copyLen;
                }
                pos += argLen + 1;
            }
            outCmd[outPos] = '\0';
        }
    }

    if (outCmd[0] == '\0') {
        snprintf(procPath, sizeof(procPath), "/proc/%d/comm", (int)pid);
        fp = fopen(procPath, "r");
        if (fp) {
            if (fgets(outCmd, (int)outSize, fp)) {
                Taskbar_StripNewlines(outCmd);
                size_t l = strlen(outCmd);
                while (l > 0 && outCmd[l - 1] == ' ')
                    outCmd[--l] = '\0';
            }
            fclose(fp);
        }
    }
}

static void Taskbar_PopulateAppInfo(TaskbarItem* item) {
    if (!item)
        return;
    if (item->x11Window != None && item->gtkAppId[0] == '\0') {
        Taskbar_ReadGtkAppId(item->x11Window, item->gtkAppId, sizeof(item->gtkAppId));
    }
    if (!taskbar.iconIndex) {
        taskbar.iconIndex = XdeIconLookup_CreateIndex();
    }

    char appName[128] = {0};
    char appExec[512] = {0};
    if (XdeIconLookup_FindAppInfo(taskbar.iconIndex, item->resClass, item->resName, item->gtkAppId, appName,
                                  sizeof(appName), appExec, sizeof(appExec))) {
        if (appName[0] && item->pinLabel[0] == '\0') {
            SDL_strlcpy(item->pinLabel, appName, sizeof(item->pinLabel));
        }
        if (appExec[0] && item->execCmd[0] == '\0') {
            SDL_strlcpy(item->execCmd, appExec, sizeof(item->execCmd));
        }
    }

    if (item->execCmd[0] == '\0' && item->x11Window != None) {
        pid_t pid = Taskbar_ReadWindowPid(item->x11Window);
        if (pid > 1) {
            Taskbar_ReadProcCmdline(pid, item->execCmd, sizeof(item->execCmd));
        }
    }
    if (item->execCmd[0] == '\0') {
        if (item->resName[0]) {
            SDL_strlcpy(item->execCmd, item->resName, sizeof(item->execCmd));
        } else if (item->resClass[0]) {
            SDL_strlcpy(item->execCmd, item->resClass, sizeof(item->execCmd));
            for (size_t i = 0; item->execCmd[i]; i++) {
                item->execCmd[i] = (char)tolower((unsigned char)item->execCmd[i]);
            }
        }
    }
    if (item->pinLabel[0] == '\0') {
        const char* fallback = item->resClass[0] ? item->resClass : (item->resName[0] ? item->resName : item->title);
        SDL_strlcpy(item->pinLabel, fallback, sizeof(item->pinLabel));
    }
}

static void Taskbar_LaunchCommand(const char* cmd) {
    if (!cmd || !cmd[0]) {
        return;
    }
    pid_t pid = fork();
    if (pid == 0) {
        setsid();
        pid_t inner = fork();
        if (inner == 0) {
            execl("/bin/sh", "sh", "-c", cmd, (char*)NULL);
            _exit(127);
        }
        _exit(0);
    } else if (pid > 0) {
        waitpid(pid, NULL, 0);
    }
}

static void Taskbar_CloseWindow(Window win) {
    if (!taskbar.display || win == None || taskbar.atomNetCloseWindow == None) {
        return;
    }
    int (*prevHandler)(Display*, XErrorEvent*) = XSetErrorHandler(Taskbar_X11ErrorHandler);
    XEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.xclient.type = ClientMessage;
    ev.xclient.window = win;
    ev.xclient.message_type = taskbar.atomNetCloseWindow;
    ev.xclient.format = 32;
    ev.xclient.data.l[0] = CurrentTime;
    ev.xclient.data.l[1] = 2; 
    XSendEvent(taskbar.display, DefaultRootWindow(taskbar.display), False,
               SubstructureNotifyMask | SubstructureRedirectMask, &ev);
    XFlush(taskbar.display);
    XSetErrorHandler(prevHandler);
}

static void Taskbar_KillWindow(const TaskbarItem* item) {
    if (!taskbar.display || !item || item->x11Window == None) {
        return;
    }

    int (*prevHandler)(Display*, XErrorEvent*) = XSetErrorHandler(Taskbar_X11ErrorHandler);
    XKillClient(taskbar.display, item->x11Window);
    XSync(taskbar.display, False);
    XSetErrorHandler(prevHandler);
}

static bool Taskbar_QueryWindowMeta(Window win, bool* outSkip, bool* outMinimized) {
    if (outSkip)
        *outSkip = false;
    if (outMinimized)
        *outMinimized = false;

    Display* dpy = taskbar.display;
    if (!dpy) {
        return false;
    }

    taskbarX11Error = false;
    XWindowAttributes attrs;
    if (!XGetWindowAttributes(dpy, win, &attrs) || taskbarX11Error) {
        return false;
    }

    if (taskbar.atomWindowType != None) {
        Atom actualType = None;
        int actualFormat = 0;
        unsigned long nitems = 0, bytesAfter = 0;
        unsigned char* data = NULL;
        taskbarX11Error = false;
        if (XGetWindowProperty(dpy, win, taskbar.atomWindowType, 0, 16, False, XA_ATOM, &actualType, &actualFormat,
                               &nitems, &bytesAfter, &data) == Success &&
            data) {
            if (!taskbarX11Error) {
                Atom* atoms = (Atom*)data;
                for (unsigned long i = 0; i < nitems; i++) {
                    if (atoms[i] == taskbar.atomTypeDock || atoms[i] == taskbar.atomTypeUtility ||
                        atoms[i] == taskbar.atomTypeDesktop || atoms[i] == taskbar.atomTypeSplash ||
                        atoms[i] == taskbar.atomTypeNotification || atoms[i] == taskbar.atomTypeTooltip ||
                        atoms[i] == taskbar.atomTypePopupMenu) {
                        if (outSkip)
                            *outSkip = true;
                        break;
                    }
                }
            }
            XFree(data);
        }
    }

    if (taskbar.atomNetWmState != None) {
        Atom actualType = None;
        int actualFormat = 0;
        unsigned long nitems = 0, bytesAfter = 0;
        unsigned char* data = NULL;
        taskbarX11Error = false;
        if (XGetWindowProperty(dpy, win, taskbar.atomNetWmState, 0, 32, False, XA_ATOM, &actualType, &actualFormat,
                               &nitems, &bytesAfter, &data) == Success &&
            data) {
            if (!taskbarX11Error) {
                Atom* atoms = (Atom*)data;
                for (unsigned long i = 0; i < nitems; i++) {
                    if (atoms[i] == taskbar.atomStateSkipTaskbar && outSkip) {
                        *outSkip = true;
                    }
                    if (atoms[i] == taskbar.atomStateHidden && outMinimized) {
                        *outMinimized = true;
                    }
                }
            }
            XFree(data);
        }
    }

    return true;
}

static void Taskbar_ReadWindowTitleAndClass(TaskbarItem* item) {
    Display* dpy = taskbar.display;
    if (!dpy || !item) {
        return;
    }

    char nextTitle[256] = {0};

    if (taskbar.atomNetWmName != None && taskbar.atomUtf8String != None) {
        Atom actualType = None;
        int actualFormat = 0;
        unsigned long nitems = 0, bytesAfter = 0;
        unsigned char* data = NULL;
        taskbarX11Error = false;
        if (XGetWindowProperty(dpy, item->x11Window, taskbar.atomNetWmName, 0, 256, False, taskbar.atomUtf8String,
                               &actualType, &actualFormat, &nitems, &bytesAfter, &data) == Success &&
            data) {
            if (!taskbarX11Error && nitems > 0) {
                SDL_strlcpy(nextTitle, (const char*)data, sizeof(nextTitle));
            }
            XFree(data);
        }
    }

    if (nextTitle[0] == '\0') {
        char* wmName = NULL;
        taskbarX11Error = false;
        if (XFetchName(dpy, item->x11Window, &wmName) && !taskbarX11Error && wmName) {
            SDL_strlcpy(nextTitle, wmName, sizeof(nextTitle));
            XFree(wmName);
        }
    }

    if (item->resClass[0] == '\0' && item->resName[0] == '\0') {
        XClassHint hint = {0};
        taskbarX11Error = false;
        if (XGetClassHint(dpy, item->x11Window, &hint) && !taskbarX11Error) {
            if (hint.res_name && hint.res_name[0]) {
                SDL_strlcpy(item->resName, hint.res_name, sizeof(item->resName));
            }
            if (hint.res_class && hint.res_class[0]) {
                SDL_strlcpy(item->resClass, hint.res_class, sizeof(item->resClass));
            }
            if (hint.res_name)
                XFree(hint.res_name);
            if (hint.res_class)
                XFree(hint.res_class);
        }
    }

    if (nextTitle[0] == '\0') {
        if (item->resClass[0]) {
            SDL_strlcpy(nextTitle, item->resClass, sizeof(nextTitle));
        } else if (item->resName[0]) {
            SDL_strlcpy(nextTitle, item->resName, sizeof(nextTitle));
        } else {
            snprintf(nextTitle, sizeof(nextTitle), "Window 0x%lx", (unsigned long)item->x11Window);
        }
    }

    Taskbar_UpdateItemTitle(item, nextTitle);
}

static void Taskbar_QueryWindowBasicMeta(Window win, char* outClass, size_t classSize, char* outName, size_t nameSize,
                                         char* outGtkId, size_t gtkSize) {
    if (outClass && classSize > 0)
        outClass[0] = '\0';
    if (outName && nameSize > 0)
        outName[0] = '\0';
    if (outGtkId && gtkSize > 0)
        outGtkId[0] = '\0';
    if (!taskbar.display || win == None)
        return;

    XClassHint hint = {0};
    taskbarX11Error = false;
    if (XGetClassHint(taskbar.display, win, &hint) && !taskbarX11Error) {
        if (hint.res_name && hint.res_name[0] && outName) {
            SDL_strlcpy(outName, hint.res_name, nameSize);
        }
        if (hint.res_class && hint.res_class[0] && outClass) {
            SDL_strlcpy(outClass, hint.res_class, classSize);
        }
        if (hint.res_name)
            XFree(hint.res_name);
        if (hint.res_class)
            XFree(hint.res_class);
    }
    if (outGtkId) {
        Taskbar_ReadGtkAppId(win, outGtkId, gtkSize);
    }
}

static bool Taskbar_MatchPinnedItem(const TaskbarItem* p, const char* cls, const char* name, const char* gtkId) {
    if (!p || !p->pinned)
        return false;
    if (p->gtkAppId[0] && gtkId && gtkId[0] && strcasecmp(p->gtkAppId, gtkId) == 0) {
        return true;
    }
    if (p->resClass[0] && cls && cls[0] && strcasecmp(p->resClass, cls) == 0) {
        return true;
    }
    if (p->resName[0] && name && name[0] && strcasecmp(p->resName, name) == 0) {
        return true;
    }
    return false;
}

static Window Taskbar_ReadActiveWindow(void) {
    if (!taskbar.display || taskbar.atomActiveWindow == None) {
        return None;
    }
    Atom aType = None;
    int aFmt = 0;
    unsigned long aCount = 0, aAfter = 0;
    unsigned char* aData = NULL;
    Window active = None;
    taskbarX11Error = false;
    if (XGetWindowProperty(taskbar.display, DefaultRootWindow(taskbar.display), taskbar.atomActiveWindow, 0, 1, False,
                           XA_WINDOW, &aType, &aFmt, &aCount, &aAfter, &aData) == Success &&
        aData) {
        if (!taskbarX11Error && aCount > 0) {
            active = *(Window*)aData;
        }
        XFree(aData);
    }
    return active;
}

static void Taskbar_SyncClients(void) {
    if (!taskbar.display || taskbar.atomClientList == None) {
        return;
    }

    int (*prevHandler)(Display*, XErrorEvent*) = XSetErrorHandler(Taskbar_X11ErrorHandler);

    Window nextActive = Taskbar_ReadActiveWindow();
    if (nextActive != taskbar.activeWindow) {
        taskbar.activeWindow = nextActive;
        taskbar.dirty = true;
    }

    Atom actualType = None;
    int actualFormat = 0;
    unsigned long nitems = 0, bytesAfter = 0;
    unsigned char* data = NULL;
    taskbarX11Error = false;
    int res = XGetWindowProperty(taskbar.display, DefaultRootWindow(taskbar.display), taskbar.atomClientList, 0, 256,
                                 False, XA_WINDOW, &actualType, &actualFormat, &nitems, &bytesAfter, &data);

    if (taskbarX11Error || res != Success || !data) {
        if (data)
            XFree(data);
        XSetErrorHandler(prevHandler);
        return;
    }

    Window* clientList = (Window*)data;
    Window validWins[TASKBAR_MAX_ITEMS];
    bool validMin[TASKBAR_MAX_ITEMS];
    bool validConsumed[TASKBAR_MAX_ITEMS];
    int validCount = 0;

    
    for (unsigned long idx = nitems; idx > 0 && validCount < TASKBAR_MAX_ITEMS; idx--) {
        Window w = clientList[idx - 1];
        if (Taskbar_IsIgnoredWindow(w)) {
            continue;
        }
        bool skip = false;
        bool minimized = false;
        if (!Taskbar_QueryWindowMeta(w, &skip, &minimized) || skip) {
            continue;
        }
        bool dup = false;
        for (int k = 0; k < validCount; k++) {
            if (validWins[k] == w) {
                dup = true;
                break;
            }
        }
        if (dup) {
            continue;
        }
        validWins[validCount] = w;
        validMin[validCount] = minimized;
        validConsumed[validCount] = false;
        validCount++;
    }
    XFree(data);

    int prevDragIdx = taskbar.dragIndex;
    int prevPressedIdx = taskbar.pressedIndex;
    int prevMenuIdx = taskbar.menu.visible ? taskbar.menu.targetIndex : -1;
    bool dragAlive = false;
    bool pressedAlive = false;
    bool menuAlive = false;

    
    int writeIdx = 0;
    for (int i = 0; i < taskbar.count; i++) {
        TaskbarItem* src = &taskbar.items[i];
        bool keep = false;

        if (src->x11Window == None) {
            if (src->pinned) {
                keep = true;
            } else {
                Taskbar_DestroyItem(src);
                taskbar.dirty = true;
            }
        } else {
            Window w = src->x11Window;
            int foundAt = -1;
            for (int v = 0; v < validCount; v++) {
                if (validWins[v] == w) {
                    foundAt = v;
                    break;
                }
            }
            if (foundAt < 0) {
                if (src->pinned) {
                    src->x11Window = None;
                    src->focused = false;
                    src->minimized = false;
                    src->pressed = false;
                    const char* lbl =
                        src->pinLabel[0] ? src->pinLabel : (src->resClass[0] ? src->resClass : src->resName);
                    Taskbar_UpdateItemTitle(src, lbl);
                    Taskbar_ResolveItemIcon(src);
                    keep = true;
                    taskbar.dirty = true;
                } else {
                    Taskbar_DestroyItem(src);
                    taskbar.dirty = true;
                }
            } else {
                validConsumed[foundAt] = true;
                keep = true;
                bool nextFocused = (w == taskbar.activeWindow && !validMin[foundAt]);
                if (src->focused != nextFocused || src->minimized != validMin[foundAt]) {
                    src->focused = nextFocused;
                    src->minimized = validMin[foundAt];
                    taskbar.dirty = true;
                }
                Taskbar_ReadWindowTitleAndClass(src);
                if (!src->iconTried) {
                    Taskbar_ResolveItemIcon(src);
                    taskbar.dirty = true;
                }
            }
        }

        if (keep) {
            if (writeIdx != i) {
                taskbar.items[writeIdx] = taskbar.items[i];
                memset(&taskbar.items[i], 0, sizeof(TaskbarItem));
            }
            if (i == prevDragIdx) {
                taskbar.dragIndex = writeIdx;
                dragAlive = true;
            }
            if (i == prevPressedIdx) {
                taskbar.pressedIndex = writeIdx;
                pressedAlive = true;
            }
            if (i == prevMenuIdx) {
                taskbar.menu.targetIndex = writeIdx;
                taskbar.menu.targetHasWindow = (taskbar.items[writeIdx].x11Window != None);
                taskbar.menu.targetWindow = taskbar.items[writeIdx].x11Window;
                taskbar.menu.dirty = true;
                menuAlive = true;
            }
            writeIdx++;
        }
    }
    taskbar.count = writeIdx;

    if (prevDragIdx >= 0 && !dragAlive) {
        taskbar.isDragging = false;
        taskbar.dragIndex = -1;
        SDL_CaptureMouse(false);
    }
    if (prevPressedIdx >= 0 && !pressedAlive) {
        taskbar.pressedIndex = -1;
        SDL_CaptureMouse(false);
    }
    if (prevMenuIdx >= 0 && !menuAlive) {
        Taskbar_CloseMenu();
    }

    
    for (int v = 0; v < validCount; v++) {
        if (validConsumed[v]) {
            continue;
        }
        Window w = validWins[v];
        if (Taskbar_FindItemIndex(w) >= 0) {
            continue;
        }

        char cls[64], name[64], gtkId[128];
        Taskbar_QueryWindowBasicMeta(w, cls, sizeof(cls), name, sizeof(name), gtkId, sizeof(gtkId));

        TaskbarItem* attached = NULL;
        for (int i = 0; i < taskbar.count; i++) {
            TaskbarItem* p = &taskbar.items[i];
            if (p->pinned && p->x11Window == None && Taskbar_MatchPinnedItem(p, cls, name, gtkId)) {
                attached = p;
                break;
            }
        }

        if (attached) {
            attached->x11Window = w;
            attached->minimized = validMin[v];
            attached->focused = (w == taskbar.activeWindow && !validMin[v]);
            if (cls[0] && !attached->resClass[0])
                SDL_strlcpy(attached->resClass, cls, sizeof(attached->resClass));
            if (name[0] && !attached->resName[0])
                SDL_strlcpy(attached->resName, name, sizeof(attached->resName));
            if (gtkId[0] && !attached->gtkAppId[0])
                SDL_strlcpy(attached->gtkAppId, gtkId, sizeof(attached->gtkAppId));

            taskbarX11Error = false;
            XSelectInput(taskbar.display, w, PropertyChangeMask);
            Taskbar_ReadWindowTitleAndClass(attached);
            Taskbar_ResolveItemIcon(attached);
            if (taskbar.menu.visible && attached == &taskbar.items[taskbar.menu.targetIndex]) {
                taskbar.menu.targetHasWindow = true;
                taskbar.menu.targetWindow = w;
                taskbar.menu.dirty = true;
            }
            taskbar.dirty = true;
        } else if (taskbar.count < TASKBAR_MAX_ITEMS) {
            TaskbarItem* item = &taskbar.items[taskbar.count++];
            memset(item, 0, sizeof(*item));
            item->x11Window = w;
            item->minimized = validMin[v];
            item->focused = (w == taskbar.activeWindow && !validMin[v]);
            item->focusAnim = item->focused ? 1.0f : 0.0f;
            item->expandAnim = 0.0f;
            if (cls[0])
                SDL_strlcpy(item->resClass, cls, sizeof(item->resClass));
            if (name[0])
                SDL_strlcpy(item->resName, name, sizeof(item->resName));
            if (gtkId[0])
                SDL_strlcpy(item->gtkAppId, gtkId, sizeof(item->gtkAppId));

            taskbarX11Error = false;
            XSelectInput(taskbar.display, w, PropertyChangeMask);
            Taskbar_ReadWindowTitleAndClass(item);
            Taskbar_ResolveItemIcon(item);
            taskbar.dirty = true;
        }
    }

    XSetErrorHandler(prevHandler);
}

static void Taskbar_ActivateOrToggleWindow(const TaskbarItem* item) {
    if (!taskbar.display || !item || item->x11Window == None) {
        return;
    }

    int (*prevHandler)(Display*, XErrorEvent*) = XSetErrorHandler(Taskbar_X11ErrorHandler);

    if (item->focused && !item->minimized && taskbar.atomNetWmState != None && taskbar.atomStateHidden != None) {
        XEvent ev;
        memset(&ev, 0, sizeof(ev));
        ev.xclient.type = ClientMessage;
        ev.xclient.window = item->x11Window;
        ev.xclient.message_type = taskbar.atomNetWmState;
        ev.xclient.format = 32;
        ev.xclient.data.l[0] = 1; 
        ev.xclient.data.l[1] = (long)taskbar.atomStateHidden;
        ev.xclient.data.l[2] = 0;
        ev.xclient.data.l[3] = 2; 
        XSendEvent(taskbar.display, DefaultRootWindow(taskbar.display), False,
                   SubstructureNotifyMask | SubstructureRedirectMask, &ev);
    } else if (taskbar.atomActiveWindow != None) {
        XEvent ev;
        memset(&ev, 0, sizeof(ev));
        ev.xclient.type = ClientMessage;
        ev.xclient.window = item->x11Window;
        ev.xclient.message_type = taskbar.atomActiveWindow;
        ev.xclient.format = 32;
        ev.xclient.data.l[0] = 2; 
        ev.xclient.data.l[1] = CurrentTime;
        XSendEvent(taskbar.display, DefaultRootWindow(taskbar.display), False,
                   SubstructureNotifyMask | SubstructureRedirectMask, &ev);
    }
    XFlush(taskbar.display);

    XSetErrorHandler(prevHandler);
}

static Clay_Dimensions Taskbar_MenuMeasureText(Clay_StringSlice text, Clay_TextElementConfig* config, void* userData) {
    TTF_Font** fonts = userData;
    TTF_Font* font = fonts ? fonts[config->fontId] : NULL;
    int w = 0, h = 0;
    if (!font)
        return (Clay_Dimensions){0, 0};
    TTF_SetFontSize(font, config->fontSize);
    TTF_GetStringSize(font, text.chars, text.length, &w, &h);
    return (Clay_Dimensions){(float)w, (float)h};
}

static void Taskbar_MenuHandleClayError(Clay_ErrorData errorData) {
    SDL_LogError(SDL_LOG_CATEGORY_ERROR, "Taskbar menu Clay error: %s", errorData.errorText.chars);
}

static Clay_String Taskbar_DynString(const char* s) {
    return (Clay_String){.isStaticallyAllocated = false, .length = (int32_t)SDL_strlen(s), .chars = s};
}

static void Taskbar_InitMenu(void) {
    SDL_WindowFlags flags = SDL_WINDOW_BORDERLESS | SDL_WINDOW_ALWAYS_ON_TOP | SDL_WINDOW_UTILITY | SDL_WINDOW_HIDDEN;
    if (!SDL_CreateWindowAndRenderer("TaskbarMenu", TASKBAR_MENU_W, TASKBAR_MENU_H, flags, &taskbar.menu.window,
                                     &taskbar.menu.rendererData.renderer)) {
        return;
    }
    PanelLayer_SetupWindow(taskbar.menu.window);

    taskbar.menu.rendererData.textEngine = TTF_CreateRendererTextEngine(taskbar.menu.rendererData.renderer);
    taskbar.menu.rendererData.fonts = SDL_calloc(FONT_COUNT, sizeof(TTF_Font*));
    if (taskbar.menu.rendererData.fonts) {
        char fontPath[768];
        Ui_ResolveAssetPath("assets/fonts/GoogleSans-Regular.ttf", fontPath, sizeof(fontPath));
        taskbar.menu.rendererData.fonts[FONT_ID_GOOGLE_SANS] = TTF_OpenFont(fontPath, 16.0f);
        if (taskbar.menu.rendererData.fonts[FONT_ID_GOOGLE_SANS]) {
            TTF_SetFontHinting(taskbar.menu.rendererData.fonts[FONT_ID_GOOGLE_SANS], TTF_HINTING_LIGHT);
        }
    }

    Clay_Context* prevCtx = Clay_GetCurrentContext();
    uint64_t memSize = Clay_MinMemorySize();
    taskbar.menu.clayMemory = malloc(memSize);
    if (taskbar.menu.clayMemory) {
        Clay_Arena arena = Clay_CreateArenaWithCapacityAndMemory(memSize, taskbar.menu.clayMemory);
        taskbar.menu.clayCtx = Clay_Initialize(arena, (Clay_Dimensions){(float)TASKBAR_MENU_W, (float)TASKBAR_MENU_H},
                                               (Clay_ErrorHandler){Taskbar_MenuHandleClayError});
        Clay_SetMeasureTextFunction(Taskbar_MenuMeasureText, taskbar.menu.rendererData.fonts);
    }
    Clay_SetCurrentContext(prevCtx);

    taskbar.menu.openProgress = 1.0f;
    taskbar.menu.prevTheme = -1.0f;
    taskbar.menu.targetIndex = -1;
    Taskbar_AddIgnoredWindow(taskbar.menu.window);
}

static void Taskbar_DestroyMenu(void) {
    if (taskbar.menu.rendererData.fonts) {
        for (int i = 0; i < FONT_COUNT; i++) {
            if (taskbar.menu.rendererData.fonts[i]) {
                TTF_CloseFont(taskbar.menu.rendererData.fonts[i]);
            }
        }
        SDL_free(taskbar.menu.rendererData.fonts);
        taskbar.menu.rendererData.fonts = NULL;
    }
    free(taskbar.menu.clayMemory);
    taskbar.menu.clayMemory = NULL;
    taskbar.menu.clayCtx = NULL;
    if (taskbar.menu.rendererData.textEngine) {
        TTF_DestroyRendererTextEngine(taskbar.menu.rendererData.textEngine);
        taskbar.menu.rendererData.textEngine = NULL;
    }
    if (taskbar.menu.rendererData.renderer) {
        SDL_DestroyRenderer(taskbar.menu.rendererData.renderer);
        taskbar.menu.rendererData.renderer = NULL;
    }
    if (taskbar.menu.window) {
        SDL_DestroyWindow(taskbar.menu.window);
        taskbar.menu.window = NULL;
    }
}

static void Taskbar_PositionMenuAboveRect(SDL_FRect anchorRect) {
    if (!taskbar.panelWindow || !taskbar.menu.window)
        return;
    int panelX = 0, panelY = 0, panelW = 0, panelH = 0;
    SDL_GetWindowPosition(taskbar.panelWindow, &panelX, &panelY);
    SDL_GetWindowSize(taskbar.panelWindow, &panelW, &panelH);

    int popupX = panelX + (int)SDL_roundf(anchorRect.x + anchorRect.w * 0.5f) - TASKBAR_MENU_W / 2;
    if (popupX + TASKBAR_MENU_W > panelX + panelW) {
        popupX = panelX + panelW - TASKBAR_MENU_W;
    }
    if (popupX < panelX) {
        popupX = panelX;
    }
    int popupY = (panelY - TASKBAR_MENU_H - 8 < 0) ? (panelY + panelH + 8) : (panelY - TASKBAR_MENU_H - 8);
    SDL_SetWindowPosition(taskbar.menu.window, popupX, popupY);
}

static void Taskbar_OpenMenu(int itemIdx) {
    if (!taskbar.menu.window || itemIdx < 0 || itemIdx >= taskbar.count) {
        return;
    }
    const TaskbarItem* item = &taskbar.items[itemIdx];
    taskbar.menu.targetIndex = itemIdx;
    taskbar.menu.targetWindow = item->x11Window;
    taskbar.menu.targetPinned = item->pinned;
    taskbar.menu.targetHasWindow = (item->x11Window != None);
    taskbar.menu.anchorRect = item->rect;
    taskbar.menu.openProgress = 0.0f;
    taskbar.menu.dirty = true;
    taskbar.menu.mousePressed = false;
    taskbar.menu.mouseReleased = false;
    SDL_memset(taskbar.menu.rowHover, 0, sizeof(taskbar.menu.rowHover));
    SDL_memset(taskbar.menu.rowPressed, 0, sizeof(taskbar.menu.rowPressed));

    Taskbar_PositionMenuAboveRect(item->rect);
    if (!taskbar.menu.visible) {
        taskbar.menu.visible = true;
        SDL_ShowWindow(taskbar.menu.window);
    }
    SDL_RaiseWindow(taskbar.menu.window);
}

void Taskbar_CloseMenu(void) {
    if (!taskbar.menu.window) {
        taskbar.menu.visible = false;
        return;
    }
    if (taskbar.menu.visible) {
        taskbar.menu.visible = false;
        taskbar.menu.targetIndex = -1;
        taskbar.menu.targetWindow = None;
        SDL_memset(taskbar.menu.rowPressed, 0, sizeof(taskbar.menu.rowPressed));
        SDL_HideWindow(taskbar.menu.window);
    }
}

bool Taskbar_HasVisibleMenu(void) {
    return taskbar.menu.visible;
}

void Taskbar_OnOutsideClick(float gx, float gy) {
    if (!taskbar.menu.visible || !taskbar.menu.window) {
        return;
    }
    int px = 0, py = 0, pw = 0, ph = 0;
    SDL_GetWindowPosition(taskbar.menu.window, &px, &py);
    SDL_GetWindowSize(taskbar.menu.window, &pw, &ph);
    if (gx >= (float)px && gx < (float)(px + pw) && gy >= (float)py && gy < (float)(py + ph)) {
        return;
    }
    if (taskbar.panelWindow) {
        int barX = 0, barY = 0;
        SDL_GetWindowPosition(taskbar.panelWindow, &barX, &barY);
        float rx = (float)barX + taskbar.menu.anchorRect.x;
        float ry = (float)barY + taskbar.menu.anchorRect.y;
        if (gx >= rx && gx < rx + taskbar.menu.anchorRect.w && gy >= ry && gy < ry + taskbar.menu.anchorRect.h) {
            return;
        }
    }
    taskbar.menu.lastFocusHideMs = SDL_GetTicks();
    Taskbar_CloseMenu();
}

static void Taskbar_ExecuteMenuAction(TaskbarMenuAction action) {
    int idx = -1;
    if (taskbar.menu.targetHasWindow && taskbar.menu.targetWindow != None) {
        idx = Taskbar_FindItemIndex(taskbar.menu.targetWindow);
    }
    if (idx < 0 && taskbar.menu.targetIndex >= 0 && taskbar.menu.targetIndex < taskbar.count) {
        idx = taskbar.menu.targetIndex;
    }

    if (idx >= 0 && idx < taskbar.count) {
        TaskbarItem* item = &taskbar.items[idx];
        if (action == TASKBAR_MENU_PIN) {
            if (!item->pinned) {
                Taskbar_PopulateAppInfo(item);
                item->pinned = true;
            } else {
                item->pinned = false;
                if (item->x11Window == None) {
                    Taskbar_DestroyItem(item);
                    for (int j = idx; j + 1 < taskbar.count; j++) {
                        taskbar.items[j] = taskbar.items[j + 1];
                    }
                    if (taskbar.count > 0) {
                        memset(&taskbar.items[taskbar.count - 1], 0, sizeof(TaskbarItem));
                        taskbar.count--;
                    }
                }
            }
            Taskbar_SavePinned();
            taskbar.dirty = true;
        } else if (action == TASKBAR_MENU_CLOSE && item->x11Window != None) {
            Taskbar_CloseWindow(item->x11Window);
        } else if (action == TASKBAR_MENU_KILL && item->x11Window != None) {
            Taskbar_KillWindow(item);
        }
    }

    Taskbar_CloseMenu();
}

static void Taskbar_FitTitle(const char* src, float maxTextW, char* out, size_t outSize) {
    if (!out || outSize == 0) {
        return;
    }
    out[0] = '\0';
    if (!src || !src[0] || !taskbar.font || maxTextW <= 4.0f) {
        return;
    }

    int fullW = 0, fullH = 0;
    TTF_GetStringSize(taskbar.font, src, SDL_strlen(src), &fullW, &fullH);
    if ((float)fullW <= maxTextW) {
        SDL_strlcpy(out, src, outSize);
        return;
    }

    size_t len = SDL_strlen(src);
    if (len >= outSize) {
        len = outSize - 4;
    }
    while (len > 0) {
        while (len > 0 && (((unsigned char)src[len] & 0xC0) == 0x80)) {
            len--;
        }
        if (len == 0) {
            break;
        }
        memcpy(out, src, len);
        memcpy(out + len, "...", 4);
        int w = 0, h = 0;
        TTF_GetStringSize(taskbar.font, out, len + 3, &w, &h);
        if ((float)w <= maxTextW) {
            return;
        }
        len--;
    }
    SDL_strlcpy(out, "...", outSize);
}

static void Taskbar_DrawFallbackIcon(SDL_FRect iconRect, Clay_Color tint, const TaskbarItem* item) {
    Clay_SDL3RendererData rdata = {.renderer = taskbar.renderer};
    Clay_Color badgeBg = {tint.r, tint.g, tint.b, tint.a * 0.16f};
    SDL_Clay_RenderFillRoundedRect(&rdata, iconRect, CLAY_CORNER_RADIUS(5), badgeBg);

    if (taskbar.fallbackFont && taskbar.textEngine) {
        char ch[2] = {'A', '\0'};
        const char* src = item->resClass[0] ? item->resClass : item->title;
        if (src[0]) {
            ch[0] = (char)toupper((unsigned char)src[0]);
        }
        TTF_Text* glyph = TTF_CreateText(taskbar.textEngine, taskbar.fallbackFont, ch, 1);
        if (glyph) {
            int gw = 0, gh = 0;
            TTF_GetTextSize(glyph, &gw, &gh);
            TTF_SetTextColor(glyph, (Uint8)tint.r, (Uint8)tint.g, (Uint8)tint.b, (Uint8)tint.a);
            TTF_DrawRendererText(glyph, SDL_roundf(iconRect.x + (iconRect.w - (float)gw) * 0.5f),
                                 SDL_roundf(iconRect.y + (iconRect.h - (float)gh) * 0.5f));
            TTF_DestroyText(glyph);
        }
    }
}

void Taskbar_Init(SDL_Window* panelWindow, SDL_Renderer* renderer, TTF_TextEngine* textEngine) {
    memset(&taskbar, 0, sizeof(taskbar));
    taskbar.panelWindow = panelWindow;
    taskbar.renderer = renderer;
    taskbar.textEngine = textEngine;
    taskbar.pressedIndex = -1;
    taskbar.dragIndex = -1;
    taskbar.dirty = true;

    char fontPath[768];
    Ui_ResolveAssetPath("assets/fonts/GoogleSans-Regular.ttf", fontPath, sizeof(fontPath));
    taskbar.font = TTF_OpenFont(fontPath, TASKBAR_FONT_SIZE);
    if (taskbar.font) {
        TTF_SetFontHinting(taskbar.font, TTF_HINTING_LIGHT);
    }
    taskbar.fallbackFont = TTF_OpenFont(fontPath, 11.0f);
    if (taskbar.fallbackFont) {
        TTF_SetFontHinting(taskbar.fallbackFont, TTF_HINTING_LIGHT);
    }

    Taskbar_AddIgnoredWindow(panelWindow);
    Taskbar_InitMenu();

    taskbar.display = XOpenDisplay(NULL);
    if (taskbar.display) {
        taskbar.atomClientList = XInternAtom(taskbar.display, "_NET_CLIENT_LIST", False);
        taskbar.atomActiveWindow = XInternAtom(taskbar.display, "_NET_ACTIVE_WINDOW", False);
        taskbar.atomNetWmName = XInternAtom(taskbar.display, "_NET_WM_NAME", False);
        taskbar.atomNetWmIcon = XInternAtom(taskbar.display, "_NET_WM_ICON", False);
        taskbar.atomNetWmPid = XInternAtom(taskbar.display, "_NET_WM_PID", False);
        taskbar.atomNetCloseWindow = XInternAtom(taskbar.display, "_NET_CLOSE_WINDOW", False);
        taskbar.atomNetWmState = XInternAtom(taskbar.display, "_NET_WM_STATE", False);
        taskbar.atomStateHidden = XInternAtom(taskbar.display, "_NET_WM_STATE_HIDDEN", False);
        taskbar.atomStateSkipTaskbar = XInternAtom(taskbar.display, "_NET_WM_STATE_SKIP_TASKBAR", False);
        taskbar.atomWindowType = XInternAtom(taskbar.display, "_NET_WM_WINDOW_TYPE", False);
        taskbar.atomTypeDock = XInternAtom(taskbar.display, "_NET_WM_WINDOW_TYPE_DOCK", False);
        taskbar.atomTypeUtility = XInternAtom(taskbar.display, "_NET_WM_WINDOW_TYPE_UTILITY", False);
        taskbar.atomTypeDesktop = XInternAtom(taskbar.display, "_NET_WM_WINDOW_TYPE_DESKTOP", False);
        taskbar.atomTypeSplash = XInternAtom(taskbar.display, "_NET_WM_WINDOW_TYPE_SPLASH", False);
        taskbar.atomTypeNotification = XInternAtom(taskbar.display, "_NET_WM_WINDOW_TYPE_NOTIFICATION", False);
        taskbar.atomTypeTooltip = XInternAtom(taskbar.display, "_NET_WM_WINDOW_TYPE_TOOLTIP", False);
        taskbar.atomTypePopupMenu = XInternAtom(taskbar.display, "_NET_WM_WINDOW_TYPE_POPUP_MENU", False);
        taskbar.atomGtkAppId = XInternAtom(taskbar.display, "_GTK_APPLICATION_ID", False);
        taskbar.atomUtf8String = XInternAtom(taskbar.display, "UTF8_STRING", False);
        taskbar.atomWmChangeState = XInternAtom(taskbar.display, "WM_CHANGE_STATE", False);

        XSelectInput(taskbar.display, DefaultRootWindow(taskbar.display), PropertyChangeMask);
        Taskbar_LoadPinned();
        Taskbar_SyncClients();
        taskbar.lastSyncMs = SDL_GetTicks();
    } else {
        Taskbar_LoadPinned();
    }
}

void Taskbar_AddIgnoredWindow(SDL_Window* win) {
    Window xid = Taskbar_GetSdlX11Window(win);
    if (xid == None || taskbar.ignoredCount >= TASKBAR_MAX_IGNORED) {
        return;
    }
    for (int i = 0; i < taskbar.ignoredCount; i++) {
        if (taskbar.ignoredWindows[i] == xid) {
            return;
        }
    }
    taskbar.ignoredWindows[taskbar.ignoredCount++] = xid;
}

static void Taskbar_SwapItems(int idxA, int idxB) {
    if (idxA < 0 || idxB < 0 || idxA >= taskbar.count || idxB >= taskbar.count || idxA == idxB) {
        return;
    }
    TaskbarItem tmp = taskbar.items[idxA];
    taskbar.items[idxA] = taskbar.items[idxB];
    taskbar.items[idxB] = tmp;

    
    int lo = idxA < idxB ? idxA : idxB;
    float curX = (lo == 0) ? Taskbar_LeftPad()
                           : (taskbar.items[lo - 1].rect.x + taskbar.items[lo - 1].rect.w + TASKBAR_ITEM_GAP);
    for (int k = lo; k < taskbar.count; k++) {
        taskbar.items[k].rect.x = curX;
        curX += taskbar.items[k].rect.w + TASKBAR_ITEM_GAP;
    }
}

static float Taskbar_GetMaxRightBound(void) {
    float leftPad = Taskbar_LeftPad();
    if (taskbar.lastMaxRightX > leftPad) {
        return taskbar.lastMaxRightX;
    }
    int pw = 0, ph = 0;
    if (taskbar.panelWindow) {
        SDL_GetWindowSize(taskbar.panelWindow, &pw, &ph);
    }
    return pw > 14 ? (float)(pw - 14) : leftPad + 200.0f;
}

void Taskbar_HandleEvent(const SDL_Event* event) {
    if (!event || !taskbar.panelWindow) {
        return;
    }
    SDL_WindowID panelId = SDL_GetWindowID(taskbar.panelWindow);
    SDL_WindowID menuId = taskbar.menu.window ? SDL_GetWindowID(taskbar.menu.window) : 0;

    if (panelId != 0) {
        if (event->type == SDL_EVENT_WINDOW_MOUSE_LEAVE && event->window.windowID == panelId) {
            if (!taskbar.isDragging && taskbar.pressedIndex < 0) {
                for (int i = 0; i < taskbar.count; i++) {
                    taskbar.items[i].pressed = false;
                }
                taskbar.dirty = true;
            }
        } else if (event->type == SDL_EVENT_MOUSE_BUTTON_DOWN && event->button.windowID == panelId &&
                   event->button.button == SDL_BUTTON_LEFT) {
            if (taskbar.menu.visible) {
                Taskbar_CloseMenu();
            }
            float mx = event->button.x;
            float my = event->button.y;
            taskbar.pressedIndex = -1;
            taskbar.dragIndex = -1;
            taskbar.isDragging = false;
            for (int i = 0; i < taskbar.count; i++) {
                taskbar.items[i].pressed = false;
                if (Taskbar_PointInFRect(mx, my, taskbar.items[i].rect)) {
                    taskbar.items[i].pressed = true;
                    taskbar.pressedIndex = i;
                    taskbar.dragStartX = mx;
                    SDL_CaptureMouse(true);
                    taskbar.dirty = true;
                }
            }
        } else if (event->type == SDL_EVENT_MOUSE_MOTION && event->motion.windowID == panelId &&
                   taskbar.pressedIndex >= 0 && taskbar.pressedIndex < taskbar.count) {
            float mx = event->motion.x;
            if (!taskbar.isDragging && SDL_fabsf(mx - taskbar.dragStartX) > TASKBAR_DRAG_THRESHOLD) {
                taskbar.isDragging = true;
                taskbar.dragIndex = taskbar.pressedIndex;
                TaskbarItem* ditem = &taskbar.items[taskbar.dragIndex];
                taskbar.dragOffsetX = taskbar.dragStartX - ditem->rect.x;
                taskbar.dragCurrentX = mx - taskbar.dragOffsetX;
                ditem->visualX = taskbar.dragCurrentX;
                ditem->hasVisualX = true;
                taskbar.dirty = true;
            }
            if (taskbar.isDragging && taskbar.dragIndex >= 0 && taskbar.dragIndex < taskbar.count) {
                TaskbarItem* ditem = &taskbar.items[taskbar.dragIndex];
                float maxRight = Taskbar_GetMaxRightBound();
                float nextX = mx - taskbar.dragOffsetX;
                float minX = Taskbar_LeftPad();
                float maxX = SDL_max(minX, maxRight - ditem->rect.w);
                if (nextX < minX)
                    nextX = minX;
                if (nextX > maxX)
                    nextX = maxX;
                taskbar.dragCurrentX = nextX;

                while (taskbar.dragIndex > 0) {
                    TaskbarItem* left = &taskbar.items[taskbar.dragIndex - 1];
                    float leftMid = left->rect.x + left->rect.w * 0.5f;
                    if (taskbar.dragCurrentX < leftMid) {
                        Taskbar_SwapItems(taskbar.dragIndex, taskbar.dragIndex - 1);
                        taskbar.dragIndex--;
                        taskbar.pressedIndex = taskbar.dragIndex;
                    } else {
                        break;
                    }
                }
                while (taskbar.dragIndex + 1 < taskbar.count) {
                    TaskbarItem* right = &taskbar.items[taskbar.dragIndex + 1];
                    float rightMid = right->rect.x + right->rect.w * 0.5f;
                    float dragRight = taskbar.dragCurrentX + taskbar.items[taskbar.dragIndex].rect.w;
                    if (dragRight > rightMid) {
                        Taskbar_SwapItems(taskbar.dragIndex, taskbar.dragIndex + 1);
                        taskbar.dragIndex++;
                        taskbar.pressedIndex = taskbar.dragIndex;
                    } else {
                        break;
                    }
                }
                taskbar.items[taskbar.dragIndex].visualX = taskbar.dragCurrentX;
                taskbar.items[taskbar.dragIndex].hasVisualX = true;
                taskbar.dirty = true;
            }
        } else if (event->type == SDL_EVENT_MOUSE_BUTTON_UP && event->button.windowID == panelId &&
                   event->button.button == SDL_BUTTON_LEFT) {
            float mx = event->button.x;
            float my = event->button.y;
            SDL_CaptureMouse(false);

            bool wasDragging = taskbar.isDragging;
            int idx = taskbar.pressedIndex;
            taskbar.isDragging = false;
            taskbar.dragIndex = -1;
            taskbar.pressedIndex = -1;
            for (int i = 0; i < taskbar.count; i++) {
                taskbar.items[i].pressed = false;
            }

            if (wasDragging) {
                for (int i = 0; i < taskbar.count; i++) {
                    if (taskbar.items[i].pinned) {
                        Taskbar_SavePinned();
                        break;
                    }
                }
                taskbar.dirty = true;
            } else if (idx >= 0 && idx < taskbar.count && Taskbar_PointInFRect(mx, my, taskbar.items[idx].rect)) {
                const TaskbarItem* item = &taskbar.items[idx];
                if (item->x11Window != None) {
                    Taskbar_ActivateOrToggleWindow(item);
                } else if (item->pinned && item->execCmd[0]) {
                    Taskbar_LaunchCommand(item->execCmd);
                }
                taskbar.dirty = true;
            }
        } else if (event->type == SDL_EVENT_MOUSE_BUTTON_DOWN && event->button.windowID == panelId &&
                   event->button.button == SDL_BUTTON_RIGHT) {
            if (taskbar.pressedIndex >= 0 || taskbar.isDragging) {
                SDL_CaptureMouse(false);
                taskbar.isDragging = false;
                taskbar.dragIndex = -1;
                taskbar.pressedIndex = -1;
                for (int i = 0; i < taskbar.count; i++) {
                    taskbar.items[i].pressed = false;
                }
            }
            float mx = event->button.x;
            float my = event->button.y;
            int hitIdx = -1;
            for (int i = 0; i < taskbar.count; i++) {
                if (Taskbar_PointInFRect(mx, my, taskbar.items[i].rect)) {
                    hitIdx = i;
                    break;
                }
            }
            if (hitIdx >= 0) {
                Taskbar_OpenMenu(hitIdx);
            } else if (taskbar.menu.visible) {
                Taskbar_CloseMenu();
            }
            taskbar.dirty = true;
        }
    }

    if (menuId != 0) {
        if (event->type == SDL_EVENT_WINDOW_EXPOSED && event->window.windowID == menuId) {
            taskbar.menu.dirty = true;
        } else if (event->type == SDL_EVENT_WINDOW_CLOSE_REQUESTED && event->window.windowID == menuId) {
            Taskbar_CloseMenu();
        } else if (event->type == SDL_EVENT_WINDOW_FOCUS_LOST && event->window.windowID == menuId) {
            if (taskbar.menu.visible) {
                taskbar.menu.lastFocusHideMs = SDL_GetTicks();
                Taskbar_CloseMenu();
            }
        } else if (event->type == SDL_EVENT_KEY_DOWN && event->key.windowID == menuId &&
                   event->key.key == SDLK_ESCAPE) {
            Taskbar_CloseMenu();
        } else if (event->type == SDL_EVENT_WINDOW_MOUSE_ENTER && event->window.windowID == menuId) {
            taskbar.menu.mouseInside = true;
            taskbar.menu.dirty = true;
        } else if (event->type == SDL_EVENT_MOUSE_MOTION && event->motion.windowID == menuId) {
            taskbar.menu.mouseInside = true;
            taskbar.menu.dirty = true;
        } else if (event->type == SDL_EVENT_WINDOW_MOUSE_LEAVE && event->window.windowID == menuId) {
            taskbar.menu.mouseInside = false;
            taskbar.menu.dirty = true;
        } else if (event->type == SDL_EVENT_MOUSE_BUTTON_DOWN && event->button.windowID == menuId &&
                   event->button.button == SDL_BUTTON_LEFT) {
            taskbar.menu.mousePressed = true;
            taskbar.menu.dirty = true;
        } else if (event->type == SDL_EVENT_MOUSE_BUTTON_UP && event->button.windowID == menuId &&
                   event->button.button == SDL_BUTTON_LEFT) {
            taskbar.menu.mouseReleased = true;
            taskbar.menu.dirty = true;
        }
    }
}

static float Taskbar_ExpandTarget(const TaskbarItem* item, bool hovered) {
    if (taskbar.titleMode == 1)
        return 1.0f;
    if (taskbar.titleMode == 2)
        return 0.0f;
    return (item->focused || hovered) ? 1.0f : 0.0f;
}

void Taskbar_SetTitleMode(int mode) {
    if (mode < 0 || mode > 2)
        mode = 0;
    if (taskbar.titleMode != mode) {
        taskbar.titleMode = mode;
        taskbar.dirty = true;
    }
}

bool Taskbar_Update(bool mouseInside, float mouseX, float mouseY) {
    bool needSync = false;
    bool activeOnly = false;

    if (taskbar.display) {
        int (*prevHandler)(Display*, XErrorEvent*) = XSetErrorHandler(Taskbar_X11ErrorHandler);
        Window rootWin = DefaultRootWindow(taskbar.display);
        XEvent ev;
        while (XPending(taskbar.display) > 0) {
            XNextEvent(taskbar.display, &ev);
            if (ev.type != PropertyNotify) {
                continue;
            }
            if (ev.xproperty.window == rootWin) {
                if (ev.xproperty.atom == taskbar.atomClientList) {
                    needSync = true;
                } else if (ev.xproperty.atom == taskbar.atomActiveWindow) {
                    activeOnly = true;
                }
            } else {
                int idx = Taskbar_FindItemIndex(ev.xproperty.window);
                if (idx >= 0) {
                    TaskbarItem* item = &taskbar.items[idx];
                    if (ev.xproperty.atom == taskbar.atomNetWmName || ev.xproperty.atom == XA_WM_NAME) {
                        Taskbar_ReadWindowTitleAndClass(item);
                    } else if (ev.xproperty.atom == taskbar.atomNetWmIcon) {
                        Taskbar_ResolveItemIcon(item);
                        taskbar.dirty = true;
                    } else if (ev.xproperty.atom == taskbar.atomNetWmState) {
                        bool skip = false, min = false;
                        if (Taskbar_QueryWindowMeta(item->x11Window, &skip, &min)) {
                            if (skip) {
                                needSync = true;
                            } else {
                                bool nextFocused = (item->x11Window == taskbar.activeWindow && !min);
                                if (item->minimized != min || item->focused != nextFocused) {
                                    item->minimized = min;
                                    item->focused = nextFocused;
                                    taskbar.dirty = true;
                                }
                            }
                        }
                    }
                }
            }
        }
        XSetErrorHandler(prevHandler);
    }

    Uint64 nowMs = SDL_GetTicks();
    if (needSync || (nowMs - taskbar.lastSyncMs >= TASKBAR_SYNC_INTERVAL_MS)) {
        Taskbar_SyncClients();
        taskbar.lastSyncMs = nowMs;
    } else if (activeOnly) {
        int (*prevHandler)(Display*, XErrorEvent*) = XSetErrorHandler(Taskbar_X11ErrorHandler);
        Window nextActive = Taskbar_ReadActiveWindow();
        XSetErrorHandler(prevHandler);
        if (nextActive != taskbar.activeWindow) {
            taskbar.activeWindow = nextActive;
            for (int i = 0; i < taskbar.count; i++) {
                taskbar.items[i].focused = (taskbar.items[i].x11Window != None &&
                                            taskbar.items[i].x11Window == nextActive && !taskbar.items[i].minimized);
            }
            taskbar.dirty = true;
        }
    }

    for (int i = 0; i < taskbar.count; i++) {
        const TaskbarItem* item = &taskbar.items[i];
        bool hovered = !taskbar.isDragging && mouseInside && Taskbar_PointInFRect(mouseX, mouseY, item->rect);
        if (taskbar.isDragging && i == taskbar.dragIndex) {
            hovered = true;
        }
        float hoverTarget = hovered ? 1.0f : 0.0f;
        float focusTarget = item->focused ? 1.0f : 0.0f;
        float expandTarget = Taskbar_ExpandTarget(item, hovered);
        if (SDL_fabsf(item->hoverAnim - hoverTarget) > 0.0005f || SDL_fabsf(item->focusAnim - focusTarget) > 0.0005f ||
            SDL_fabsf(item->expandAnim - expandTarget) > 0.0005f ||
            (item->hasVisualX && SDL_fabsf(item->visualX - item->rect.x) > 0.25f)) {
            taskbar.dirty = true;
            break;
        }
    }

    bool res = taskbar.dirty;
    taskbar.dirty = false;
    return res;
}

bool Taskbar_IsAnimating(void) {
    if (taskbar.dirty || taskbar.isDragging) {
        return true;
    }
    if (taskbar.menu.visible) {
        if (taskbar.menu.dirty || taskbar.menu.openProgress < 0.999f) {
            return true;
        }
        for (int i = 0; i < TASKBAR_MENU_COUNT; i++) {
            if (taskbar.menu.rowHover[i] > 0.001f && taskbar.menu.rowHover[i] < 0.999f) {
                return true;
            }
        }
    }
    for (int i = 0; i < taskbar.count; i++) {
        const TaskbarItem* item = &taskbar.items[i];
        if ((item->hoverAnim > 0.001f && item->hoverAnim < 0.999f) ||
            (item->focusAnim > 0.001f && item->focusAnim < 0.999f) ||
            (item->expandAnim > 0.001f && item->expandAnim < 0.999f) ||
            (item->hasVisualX && SDL_fabsf(item->visualX - item->rect.x) > 0.25f)) {
            return true;
        }
    }
    return false;
}

static void Taskbar_DrawItem(TaskbarItem* item, bool isDragged, float maxAllowedW, Clay_Color focusedPillBg,
                             Clay_Color hoverPillBg, Clay_Color textColor) {
    if (!item || item->rect.w <= 0.0f) {
        return;
    }

    float expandT = item->expandAnim;
    float hoverT = item->hoverAnim;
    float focusT = item->focusAnim;

    SDL_FRect drawRect = {SDL_roundf(item->hasVisualX ? item->visualX : item->rect.x), item->rect.y, item->rect.w,
                          item->rect.h};

    Clay_SDL3RendererData rdata = {.renderer = taskbar.renderer};

    
    float bgAlpha = isDragged ? 1.0f : SDL_max(focusT, hoverT);
    if (bgAlpha > 0.001f) {
        float mixFocus = focusT / SDL_max(bgAlpha, 0.001f);
        Clay_Color pillCol = Ui_LerpColor(hoverPillBg, focusedPillBg, isDragged ? SDL_max(mixFocus, 0.7f) : mixFocus);
        pillCol.a = 255.0f * bgAlpha;
        SDL_Clay_RenderFillRoundedRect(&rdata, drawRect, CLAY_CORNER_RADIUS(6), pillCol);
    }

    float collapsedIconOffset = (TASKBAR_COMPACT_W - TASKBAR_ICON_SIZE) * 0.5f;
    float iconOffset = Ui_LerpFloat(collapsedIconOffset, TASKBAR_PILL_LEFT_PAD, expandT);
    SDL_FRect iconRect = {SDL_roundf(drawRect.x + iconOffset),
                          SDL_floorf(drawRect.y + (drawRect.h - TASKBAR_ICON_SIZE) * 0.5f), TASKBAR_ICON_SIZE,
                          TASKBAR_ICON_SIZE};

    float baseOpacity = (item->x11Window == None) ? 0.78f : (item->minimized ? 0.52f : 1.0f);
    float iconOpacity = Ui_LerpFloat(baseOpacity, 1.0f, SDL_max(focusT, hoverT));
    if (item->iconTex) {
        SDL_SetTextureColorMod(item->iconTex, 255, 255, 255);
        SDL_SetTextureAlphaMod(item->iconTex, (Uint8)SDL_roundf(255.0f * iconOpacity));
        SDL_RenderTexture(taskbar.renderer, item->iconTex, NULL, &iconRect);
    } else {
        Clay_Color fbTint = {textColor.r, textColor.g, textColor.b, 255.0f * iconOpacity};
        Taskbar_DrawFallbackIcon(iconRect, fbTint, item);
    }

    if (item->pinned && item->x11Window != None) {
        float dotW = item->focused ? 10.0f : 6.0f;
        SDL_FRect dotRect = {SDL_roundf(iconRect.x + (iconRect.w - dotW) * 0.5f), drawRect.y + drawRect.h - 3.0f, dotW,
                             2.0f};
        Clay_Color dotCol = {textColor.r, textColor.g, textColor.b, item->focused ? 220.0f : 130.0f};
        SDL_Clay_RenderFillRoundedRect(&rdata, dotRect, CLAY_CORNER_RADIUS(1), dotCol);
    }

    if (expandT > 0.01f && taskbar.font && taskbar.textEngine) {
        float naturalExpandedW = TASKBAR_PILL_LEFT_PAD + TASKBAR_ICON_SIZE + TASKBAR_ICON_TEXT_GAP +
                                 (float)item->fullTextW + TASKBAR_PILL_RIGHT_PAD;
        float clampedExpandedW = SDL_min(maxAllowedW, SDL_max(TASKBAR_COMPACT_W, naturalExpandedW));
        float textX = iconRect.x + TASKBAR_ICON_SIZE + TASKBAR_ICON_TEXT_GAP;
        float maxTextW = clampedExpandedW - TASKBAR_PILL_LEFT_PAD - TASKBAR_ICON_SIZE - TASKBAR_ICON_TEXT_GAP -
                         TASKBAR_PILL_RIGHT_PAD;
        if (maxTextW > 4.0f) {
            char fitted[256];
            Taskbar_FitTitle(item->title, maxTextW, fitted, sizeof(fitted));
            if (!item->text) {
                item->text = TTF_CreateText(taskbar.textEngine, taskbar.font, fitted, SDL_strlen(fitted));
                SDL_strlcpy(item->cachedDisplayTitle, fitted, sizeof(item->cachedDisplayTitle));
            } else if (SDL_strcmp(item->cachedDisplayTitle, fitted) != 0) {
                SDL_strlcpy(item->cachedDisplayTitle, fitted, sizeof(item->cachedDisplayTitle));
                TTF_SetTextString(item->text, fitted, SDL_strlen(fitted));
            }

            if (item->text) {
                float clipRight = drawRect.x + drawRect.w - 6.0f;
                int clipW = (int)SDL_floorf(clipRight - textX);
                if (clipW > 2) {
                    SDL_Rect textClip = {(int)SDL_floorf(textX), (int)drawRect.y, clipW, (int)drawRect.h};
                    SDL_SetRenderClipRect(taskbar.renderer, &textClip);

                    int tw = 0, th = 0;
                    TTF_GetTextSize(item->text, &tw, &th);
                    float textY = SDL_floorf(drawRect.y + (drawRect.h - (float)th) * 0.5f);
                    Uint8 alpha = (Uint8)SDL_roundf(textColor.a * expandT);
                    TTF_SetTextColor(item->text, (Uint8)textColor.r, (Uint8)textColor.g, (Uint8)textColor.b, alpha);
                    TTF_DrawRendererText(item->text, SDL_roundf(textX), textY);

                    SDL_SetRenderClipRect(taskbar.renderer, NULL);
                }
            }
        }
    }
}

void Taskbar_Render(float theme, float deltaTime, float maxRightX, bool mouseInside, float mouseX, float mouseY) {
    taskbar.lastMaxRightX = maxRightX;
    if (!taskbar.renderer || !taskbar.panelWindow || taskbar.count <= 0) {
        return;
    }

    int panelW = 0, panelH = 0;
    SDL_GetWindowSize(taskbar.panelWindow, &panelW, &panelH);

    float dt = Ui_ClampDt(deltaTime);
    float leftPad = Taskbar_LeftPad();
    float availTotal = maxRightX - leftPad;
    if (availTotal < TASKBAR_COMPACT_W) {
        return;
    }

    int expandedCount = 0;
    for (int i = 0; i < taskbar.count; i++) {
        TaskbarItem* item = &taskbar.items[i];
        bool hovered = !taskbar.isDragging && mouseInside && Taskbar_PointInFRect(mouseX, mouseY, item->rect);
        if (taskbar.isDragging && i == taskbar.dragIndex) {
            hovered = true;
        }

        item->hoverAnim = Ui_Damp(item->hoverAnim, hovered ? 1.0f : 0.0f, 18.0f, dt);
        item->focusAnim = Ui_Damp(item->focusAnim, item->focused ? 1.0f : 0.0f, 16.0f, dt);
        item->expandAnim = Ui_Damp(item->expandAnim, Taskbar_ExpandTarget(item, hovered), 16.0f, dt);

        if (item->expandAnim > 0.001f) {
            expandedCount++;
        }
    }

    float minAllCompact = (float)taskbar.count * TASKBAR_COMPACT_W + (float)(taskbar.count - 1) * TASKBAR_ITEM_GAP;
    float extraBudget = SDL_max(0.0f, availTotal - minAllCompact);
    float maxAllowedW = TASKBAR_MAX_EXPANDED_W;
    if (expandedCount > 0) {
        float budgetPerItem = TASKBAR_COMPACT_W + extraBudget / (float)expandedCount;
        if (budgetPerItem < maxAllowedW) {
            maxAllowedW = SDL_max(TASKBAR_COMPACT_W, budgetPerItem);
        }
    }

    Clay_Color focusedPillBg = Ui_LerpColor((Clay_Color){222, 222, 228, 255}, UI_DARK(BORDER), theme);
    Clay_Color hoverPillBg = Ui_LerpColor((Clay_Color){232, 232, 238, 255}, UI_DARK(SELECTION), theme);
    Clay_Color textColor = Ui_LerpColor((Clay_Color){25, 25, 28, 255}, UI_DARK(TEXT), theme);

    SDL_SetRenderDrawBlendMode(taskbar.renderer, SDL_BLENDMODE_BLEND);

    float cursorX = leftPad;
    float itemY = SDL_floorf(((float)panelH - TASKBAR_ITEM_H) * 0.5f);

    for (int i = 0; i < taskbar.count; i++) {
        TaskbarItem* item = &taskbar.items[i];
        if (cursorX + TASKBAR_COMPACT_W > maxRightX) {
            item->rect = (SDL_FRect){0, 0, 0, 0};
            continue;
        }

        float naturalExpandedW = TASKBAR_PILL_LEFT_PAD + TASKBAR_ICON_SIZE + TASKBAR_ICON_TEXT_GAP +
                                 (float)item->fullTextW + TASKBAR_PILL_RIGHT_PAD;
        float clampedExpandedW = SDL_min(maxAllowedW, SDL_max(TASKBAR_COMPACT_W, naturalExpandedW));
        float remainingSpace = maxRightX - cursorX;
        if (clampedExpandedW > remainingSpace) {
            clampedExpandedW = SDL_max(TASKBAR_COMPACT_W, remainingSpace);
        }

        float expandT = item->expandAnim;
        float pillW = SDL_roundf(Ui_LerpFloat(TASKBAR_COMPACT_W, clampedExpandedW, expandT));
        item->rect = (SDL_FRect){cursorX, itemY, pillW, TASKBAR_ITEM_H};

        if (taskbar.isDragging && i == taskbar.dragIndex) {
            item->visualX = taskbar.dragCurrentX;
            item->hasVisualX = true;
        } else if (!item->hasVisualX) {
            item->visualX = cursorX;
            item->hasVisualX = true;
        } else {
            float diff = cursorX - item->visualX;
            if (SDL_fabsf(diff) <= 0.4f) {
                item->visualX = cursorX;
            } else {
                float alpha = 1.0f - SDL_expf(-22.0f * dt);
                item->visualX += diff * alpha;
            }
        }

        cursorX += pillW + TASKBAR_ITEM_GAP;
    }

    for (int i = 0; i < taskbar.count; i++) {
        if (taskbar.isDragging && i == taskbar.dragIndex) {
            continue;
        }
        Taskbar_DrawItem(&taskbar.items[i], false, maxAllowedW, focusedPillBg, hoverPillBg, textColor);
    }
    if (taskbar.isDragging && taskbar.dragIndex >= 0 && taskbar.dragIndex < taskbar.count) {
        Taskbar_DrawItem(&taskbar.items[taskbar.dragIndex], true, maxAllowedW, focusedPillBg, hoverPillBg, textColor);
    }
}

void Taskbar_RenderMenu(float theme, float deltaTime) {
    if (!taskbar.menu.visible || !taskbar.menu.window || !taskbar.menu.clayCtx) {
        return;
    }

    Clay_Context* prevCtx = Clay_GetCurrentContext();
    Clay_SetCurrentContext(taskbar.menu.clayCtx);

    float mx = 0.0f, my = 0.0f;
    SDL_MouseButtonFlags buttons = SDL_GetMouseState(&mx, &my);
    bool hasFocus = (SDL_GetMouseFocus() == taskbar.menu.window);
    UiMouseState mouse = {.x = (taskbar.menu.mouseInside && hasFocus) ? mx : -1.0f,
                          .y = (taskbar.menu.mouseInside && hasFocus) ? my : -1.0f,
                          .down = hasFocus && (buttons & SDL_BUTTON_LMASK) != 0,
                          .pressed = taskbar.menu.mousePressed,
                          .released = taskbar.menu.mouseReleased,
                          .deltaTime = deltaTime,
                          .theme = theme};
    taskbar.menu.mousePressed = false;
    taskbar.menu.mouseReleased = false;

    Clay_SetPointerState((Clay_Vector2){mouse.x, mouse.y}, mouse.down || mouse.pressed);

    if (SDL_fabsf(theme - taskbar.menu.prevTheme) > 0.001f) {
        taskbar.menu.prevTheme = theme;
        taskbar.menu.dirty = true;
    }

    bool hoverAnimating = false;
    for (int i = 0; i < TASKBAR_MENU_COUNT; i++) {
        if (taskbar.menu.rowHover[i] > 0.001f && taskbar.menu.rowHover[i] < 0.999f) {
            hoverAnimating = true;
            break;
        }
    }
    bool openAnimating = (taskbar.menu.openProgress < 0.999f);
    if (!taskbar.menu.dirty && !hoverAnimating && !openAnimating && !mouse.pressed && !mouse.released) {
        Clay_SetCurrentContext(prevCtx);
        return;
    }
    taskbar.menu.dirty = false;

    float dt = Ui_ClampDt(deltaTime);
    taskbar.menu.openProgress = Ui_Damp(taskbar.menu.openProgress, 1.0f, 18.0f, dt);
    float openEase = taskbar.menu.openProgress;
    float openSlideY = 3.0f * (1.0f - openEase);
    float openAlpha = 0.35f + 0.65f * openEase;

    Clay_Color cardBg = Ui_LerpColor((Clay_Color){217, 217, 217, 255}, UI_DARK(SURFACE), theme);
    Clay_Color hoverPillBg = Ui_LerpColor((Clay_Color){204, 204, 210, 255}, UI_DARK(SELECTION), theme);
    Clay_Color killHoverBg = Ui_LerpColor((Clay_Color){232, 198, 198, 255}, Ui_LerpColor(UI_DARK(SURFACE), UI_DARK(DANGER), .25f), theme);
    Clay_Color textActive = Ui_LerpColor((Clay_Color){25, 25, 28, 255}, UI_DARK(TEXT), theme);
    Clay_Color textDisabled = Ui_LerpColor((Clay_Color){136, 136, 146, 255}, UI_DARK(MUTED), theme);
    Clay_Color killTextCol = Ui_LerpColor((Clay_Color){192, 46, 52, 255}, Ui_DarkInk(UI_DARK(DANGER)), theme);

    const char* labels[TASKBAR_MENU_COUNT] = {taskbar.menu.targetPinned ? "Unpin" : "Pin", "Close", "Kill"};
    bool enabled[TASKBAR_MENU_COUNT] = {true, taskbar.menu.targetHasWindow, taskbar.menu.targetHasWindow};

    int rowW = TASKBAR_MENU_W - TASKBAR_MENU_PAD * 2;
    int clickedAction = -1;

    Clay_BeginLayout();

    CLAY(CLAY_ID("TaskbarMenuRoot"), {.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)},
                                                 .padding = {.left = TASKBAR_MENU_PAD,
                                                             .right = TASKBAR_MENU_PAD,
                                                             .top = TASKBAR_MENU_PAD,
                                                             .bottom = TASKBAR_MENU_PAD},
                                                 .layoutDirection = CLAY_TOP_TO_BOTTOM,
                                                 .childGap = TASKBAR_MENU_ROW_GAP},
                                      .cornerRadius = CLAY_CORNER_RADIUS(8),
                                      .backgroundColor = cardBg}) {
        CLAY(
            CLAY_ID("TaskbarMenuRows"),
            {.layout = {.sizing = {.width = CLAY_SIZING_FIXED((float)rowW),
                                   .height = CLAY_SIZING_FIXED((float)(TASKBAR_MENU_H - TASKBAR_MENU_PAD * 2))},
                        .layoutDirection = CLAY_TOP_TO_BOTTOM,
                        .childGap = TASKBAR_MENU_ROW_GAP},
             .floating = {.attachTo = CLAY_ATTACH_TO_PARENT,
                          .attachPoints = {.element = CLAY_ATTACH_POINT_LEFT_TOP, .parent = CLAY_ATTACH_POINT_LEFT_TOP},
                          .offset = {(float)TASKBAR_MENU_PAD, (float)TASKBAR_MENU_PAD + openSlideY},
                          .zIndex = 2}}) {
            for (int i = 0; i < TASKBAR_MENU_COUNT; i++) {
                Clay_ElementId rowId = CLAY_IDI("TaskbarMenuRow", i);
                bool hovered = enabled[i] && Clay_PointerOver(rowId);
                if (enabled[i]) {
                    if (Ui_UpdateClickState(hovered, &taskbar.menu.rowPressed[i], mouse)) {
                        clickedAction = i;
                    }
                } else {
                    taskbar.menu.rowPressed[i] = false;
                }

                taskbar.menu.rowHover[i] = Ui_Damp(taskbar.menu.rowHover[i], hovered ? 1.0f : 0.0f, 20.0f, dt);
                float h = taskbar.menu.rowHover[i];

                Clay_Color baseHover = (i == TASKBAR_MENU_KILL) ? killHoverBg : hoverPillBg;
                Clay_Color rowBg = {baseHover.r, baseHover.g, baseHover.b, 255.0f * h * openAlpha};
                Clay_Color rowText = enabled[i] ? ((i == TASKBAR_MENU_KILL) ? killTextCol : textActive) : textDisabled;
                rowText.a *= openAlpha;

                CLAY(rowId, {.layout = {.sizing = {.width = CLAY_SIZING_FIXED((float)rowW),
                                                   .height = CLAY_SIZING_FIXED((float)TASKBAR_MENU_ROW_H)},
                                        .padding = {.left = 10, .right = 10},
                                        .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}},
                             .cornerRadius = CLAY_CORNER_RADIUS(6),
                             .backgroundColor = rowBg}) {
                    CLAY_TEXT(Taskbar_DynString(labels[i]), CLAY_TEXT_CONFIG({.fontId = FONT_ID_GOOGLE_SANS,
                                                                              .fontSize = 13,
                                                                              .textColor = rowText,
                                                                              .wrapMode = CLAY_TEXT_WRAP_NONE}));
                }
            }
        }
    }

    Clay_RenderCommandArray cmds = Clay_EndLayout(deltaTime);
    SDL_SetRenderDrawColor(taskbar.menu.rendererData.renderer, (Uint8)cardBg.r, (Uint8)cardBg.g, (Uint8)cardBg.b,
                           (Uint8)cardBg.a);
    SDL_RenderClear(taskbar.menu.rendererData.renderer);
    SDL_Clay_RenderClayCommands(&taskbar.menu.rendererData, &cmds);
    SDL_RenderPresent(taskbar.menu.rendererData.renderer);

    Clay_SetCurrentContext(prevCtx);

    if (clickedAction >= 0) {
        Taskbar_ExecuteMenuAction((TaskbarMenuAction)clickedAction);
    }
}

void Taskbar_Cleanup(void) {
    Taskbar_CloseMenu();
    Taskbar_DestroyMenu();

    for (int i = 0; i < taskbar.count; i++) {
        Taskbar_DestroyItem(&taskbar.items[i]);
    }
    taskbar.count = 0;

    if (taskbar.display) {
        XCloseDisplay(taskbar.display);
        taskbar.display = NULL;
    }
    if (taskbar.font) {
        TTF_CloseFont(taskbar.font);
        taskbar.font = NULL;
    }
    if (taskbar.fallbackFont) {
        TTF_CloseFont(taskbar.fallbackFont);
        taskbar.fallbackFont = NULL;
    }
    XdeIconLookup_DestroyIndex(taskbar.iconIndex);
    taskbar.iconIndex = NULL;
}
