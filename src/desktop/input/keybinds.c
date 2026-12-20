#define _POSIX_C_SOURCE 200809L
#include "keybinds.h"
#include "../client/client.h"
#include "../layout/layout.h"
#include "../../common/xde_ipc.h"
#include "../../common/xde_spawn.h"
#include <X11/keysym.h>
#include <libgen.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

typedef void (*KeybindFn)(DesktopState* d, int arg);

/*
 * A single keybinding entry: modifier mask, keysym, callback, and argument.
 */
typedef struct {
    const char* actionId;
    uint16_t mod;
    xcb_keysym_t keysym;
    KeybindFn fn;
    int arg;
} KeybindEntry;

/*
 * Spawn a terminal emulator (kitty, alacritty, or xterm fallback).
 */
static void Keybind_SpawnTerminal(DesktopState* d, int arg) {
    (void)d;
    (void)arg;
    if (XdeSpawn_Detach() == 0) {
        char preferred[128];
        if (XdeIpc_GetPreferredTerminal(preferred, sizeof(preferred))) {
            execlp(preferred, preferred, (char*)NULL);
        }
        const char* const fallback[] = {"kitty", "alacritty", "xterm", NULL};
        for (size_t i = 0; fallback[i]; i++) {
            execlp(fallback[i], fallback[i], (char*)NULL);
        }
        _exit(127);
    }
}

/*
 * Close the currently focused window.
 */
static void Keybind_CloseFocused(DesktopState* d, int arg) {
    (void)arg;
    Client_Close(d, d->focused);
}

/*
 * Cycle focus to the next/previous window.
 */
static void Keybind_FocusCycle(DesktopState* d, int dir) {
    Client_FocusNext(d, dir);
}

/*
 * Toggle fullscreen state of the focused window.
 */
static void Keybind_ToggleFullscreen(DesktopState* d, int arg) {
    (void)arg;
    if (d->focused) {
        Client_SetFullscreen(d, d->focused, !d->focused->fullscreen);
    }
}

/*
 * Toggle floating state of the focused window.
 */
static void Keybind_ToggleFloating(DesktopState* d, int arg) {
    (void)arg;
    Client_ToggleMaximize(d, d->focused);
}

/*
 * Snap the focused window to the left or right half of the screen.
 */
static void Keybind_SnapHalf(DesktopState* d, int rightHalf) {
    if (!d->focused || d->focused->fullscreen) {
        return;
    }
    if (d->focused->maximized) {
        Client_SetMaximized(d, d->focused, false);
    }
    d->focused->userPositioned = true;
    Client_MoveResize(d, d->focused, Layout_HalfRect(d, rightHalf != 0));
}

static void Keybind_ResolveSiblingBinary(const char* name, char* out, size_t outSize) {
    snprintf(out, outSize, "%s", name);
    char exePath[512];
    ssize_t len = readlink("/proc/self/exe", exePath, sizeof(exePath) - 1);
    if (len > 0) {
        exePath[len] = '\0';
        char* dir = dirname(exePath);
        char candidate[600];
        snprintf(candidate, sizeof(candidate), "%s/%s", dir, name);
        if (access(candidate, X_OK) == 0) {
            snprintf(out, outSize, "%s", candidate);
        }
    }
}

static void Keybind_SpawnSettings(DesktopState* d, int arg) {
    (void)arg;
    if (d) {
        for (DesktopClient* c = d->clients; c; c = c->next) {
            if (strcmp(c->title, "Settings") == 0) {
                if (c->minimized) {
                    Client_SetMinimized(d, c, false);
                } else {
                    Client_Focus(d, c);
                }
                return;
            }
        }
    }

    char binPath[600];
    Keybind_ResolveSiblingBinary("xde-settings", binPath, sizeof(binPath));

    if (XdeSpawn_Detach() == 0) {
        char* const argv[] = {binPath, NULL};
        execvp(binPath, argv);
        _exit(127);
    }
}

static void Keybind_ToggleSpotlight(DesktopState* d, int arg) {
    (void)arg;
    if (d->spotlightPid > 0) {
        int status = 0;
        pid_t res = waitpid(d->spotlightPid, &status, WNOHANG);
        if (res == 0) {
            kill(d->spotlightPid, SIGTERM);
            waitpid(d->spotlightPid, &status, 0);
            d->spotlightPid = 0;
            return;
        }
        d->spotlightPid = 0;
    }

    char binPath[600];
    Keybind_ResolveSiblingBinary("xde-spotlight", binPath, sizeof(binPath));

    pid_t pid = fork();
    if (pid == 0) {
        setsid();
        char* const argv[] = {binPath, NULL};
        execvp(binPath, argv);
        _exit(127);
    }
    if (pid > 0) {
        d->spotlightPid = pid;
    }
}

static void Keybind_SpawnScreenshot(DesktopState* d, int full) {
    (void)d;
    char binPath[600];
    Keybind_ResolveSiblingBinary("xde-screenshot", binPath, sizeof(binPath));

    if (XdeSpawn_Detach() == 0) {
        if (full) {
            char* const argv[] = {binPath, "--full", NULL};
            execvp(binPath, argv);
        } else {
            char* const argv[] = {binPath, NULL};
            execvp(binPath, argv);
        }
        _exit(127);
    }
}

static void Keybind_ToggleClipboard(DesktopState* d, int arg) {
    (void)d;
    (void)arg;
    char sockPath[256];
    const char* envSock = getenv("XDE_CLIPBOARD_SOCKET");
    const char* runtimeDir = getenv("XDG_RUNTIME_DIR");
    if (envSock && envSock[0]) {
        snprintf(sockPath, sizeof(sockPath), "%s", envSock);
    } else if (runtimeDir && runtimeDir[0]) {
        snprintf(sockPath, sizeof(sockPath), "%s/xde-clipboard.sock", runtimeDir);
    } else {
        snprintf(sockPath, sizeof(sockPath), "/tmp/xde-clipboard-%lu.sock", (unsigned long)getuid());
    }

    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd >= 0) {
        struct sockaddr_un addr;
        memset(&addr, 0, sizeof(addr));
        addr.sun_family = AF_UNIX;
        if (strlen(sockPath) < sizeof(addr.sun_path)) {
            snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", sockPath);
            if (connect(fd, (const struct sockaddr*)&addr, sizeof(addr)) == 0) {
                static const char msg[] = "TOGGLE\n";
                ssize_t ignored = write(fd, msg, sizeof(msg) - 1);
                (void)ignored;
                close(fd);
                return;
            }
        }
        close(fd);
    }

    char binPath[600];
    Keybind_ResolveSiblingBinary("xde-clipboardd", binPath, sizeof(binPath));
    if (XdeSpawn_Detach() == 0) {
        char* const argv[] = {binPath, NULL};
        execvp(binPath, argv);
        _exit(127);
    }
}

static void Keybind_ToggleShowDesktop(DesktopState* d, int arg) {
    (void)arg;
    Client_ToggleShowDesktop(d);
}

static void Keybind_RestartCompositor(DesktopState* d, int arg) {
    (void)arg;
    Desktop_RestartCompositor(d);
}

static void Keybind_RestartWm(DesktopState* d, int arg) {
    (void)arg;
    d->restartRequested = true;
    d->running = false;
}

static void Keybind_Quit(DesktopState* d, int arg) {
    (void)arg;
    d->running = false;
}

static void Keybind_FinishAltTab(DesktopState* d, bool commit) {
    if (!d || !d->altTabActive) {
        return;
    }
    d->altTabActive = false;
    if (d->conn) {
        xcb_ungrab_keyboard(d->conn, XCB_CURRENT_TIME);
        xcb_flush(d->conn);
    }
    Desktop_SendPanelbarIpc(d, commit ? "ALTTAB_CLOSE commit=1\n" : "ALTTAB_CLOSE commit=0\n");
}

/* Cancel an active Alt-Tab switcher. */
void Keybinds_CancelAltTab(DesktopState* d) {
    if (!d || !d->altTabActive) {
        return;
    }
    d->altTabActive = false;
    if (d->conn) {
        xcb_ungrab_keyboard(d->conn, XCB_CURRENT_TIME);
        xcb_flush(d->conn);
    }
}

static void Keybind_AltTab(DesktopState* d, int dir) {
    if (!d)
        return;
    char msg[48];
    snprintf(msg, sizeof(msg), "ALTTAB_STEP dir=%d\n", dir < 0 ? -1 : 1);
    if (!d->altTabActive) {
        if (!Desktop_SendPanelbarIpc(d, msg)) {
            Client_FocusNext(d, dir);
            return;
        }
        d->altTabActive = true;
        xcb_grab_keyboard(d->conn, 0, d->root, XCB_CURRENT_TIME, XCB_GRAB_MODE_ASYNC, XCB_GRAB_MODE_ASYNC);
        xcb_flush(d->conn);
    } else if (!Desktop_SendPanelbarIpc(d, msg)) {
        Keybinds_CancelAltTab(d);
        Client_FocusNext(d, dir);
    }
}

static KeybindEntry KEYBINDS[] = {
    {"terminal", DESKTOP_MOD_MASK, XK_Return, Keybind_SpawnTerminal, 0},
    {"show_desktop", DESKTOP_MOD_MASK, XK_d, Keybind_ToggleShowDesktop, 0},
    {"spotlight", XCB_MOD_MASK_1, XK_space, Keybind_ToggleSpotlight, 0},
    {"alttab_next", XCB_MOD_MASK_1, XK_Tab, Keybind_AltTab, 1},
    {"alttab_prev", XCB_MOD_MASK_1 | XCB_MOD_MASK_SHIFT, XK_Tab, Keybind_AltTab, -1},
    {"alttab_iso_shift", XCB_MOD_MASK_1 | XCB_MOD_MASK_SHIFT, XK_ISO_Left_Tab, Keybind_AltTab, -1},
    {"alttab_iso", XCB_MOD_MASK_1, XK_ISO_Left_Tab, Keybind_AltTab, -1},
    {"settings", DESKTOP_MOD_MASK, XK_i, Keybind_SpawnSettings, 0},
    {"close", DESKTOP_MOD_MASK, XK_q, Keybind_CloseFocused, 0},
    {"focus_next", DESKTOP_MOD_MASK, XK_j, Keybind_FocusCycle, 1},
    {"focus_prev", DESKTOP_MOD_MASK, XK_k, Keybind_FocusCycle, -1},
    {"snap_left", DESKTOP_MOD_MASK, XK_Left, Keybind_SnapHalf, 0},
    {"snap_right", DESKTOP_MOD_MASK, XK_Right, Keybind_SnapHalf, 1},
    {"maximize", DESKTOP_MOD_MASK, XK_Up, Keybind_ToggleFloating, 0},
    {"fullscreen", DESKTOP_MOD_MASK, XK_f, Keybind_ToggleFullscreen, 0},
    {"float_toggle", DESKTOP_MOD_MASK, XK_space, Keybind_ToggleFloating, 0},
    {"restart_comp", DESKTOP_MOD_MASK | XCB_MOD_MASK_SHIFT, XK_c, Keybind_RestartCompositor, 0},
    {"restart_wm", DESKTOP_MOD_MASK | XCB_MOD_MASK_SHIFT, XK_r, Keybind_RestartWm, 0},
    {"quit_de", DESKTOP_MOD_MASK | XCB_MOD_MASK_SHIFT, XK_e, Keybind_Quit, 0},
    {"screenshot", 0, XK_Print, Keybind_SpawnScreenshot, 0},
    {"screenshot_full", XCB_MOD_MASK_SHIFT, XK_Print, Keybind_SpawnScreenshot, 1},
    {"clipboard", DESKTOP_MOD_MASK, XK_v, Keybind_ToggleClipboard, 0},
};

static const KeybindEntry DEFAULT_KEYBINDS[] = {
    {"terminal", DESKTOP_MOD_MASK, XK_Return, Keybind_SpawnTerminal, 0},
    {"show_desktop", DESKTOP_MOD_MASK, XK_d, Keybind_ToggleShowDesktop, 0},
    {"spotlight", XCB_MOD_MASK_1, XK_space, Keybind_ToggleSpotlight, 0},
    {"alttab_next", XCB_MOD_MASK_1, XK_Tab, Keybind_AltTab, 1},
    {"alttab_prev", XCB_MOD_MASK_1 | XCB_MOD_MASK_SHIFT, XK_Tab, Keybind_AltTab, -1},
    {"alttab_iso_shift", XCB_MOD_MASK_1 | XCB_MOD_MASK_SHIFT, XK_ISO_Left_Tab, Keybind_AltTab, -1},
    {"alttab_iso", XCB_MOD_MASK_1, XK_ISO_Left_Tab, Keybind_AltTab, -1},
    {"settings", DESKTOP_MOD_MASK, XK_i, Keybind_SpawnSettings, 0},
    {"close", DESKTOP_MOD_MASK, XK_q, Keybind_CloseFocused, 0},
    {"focus_next", DESKTOP_MOD_MASK, XK_j, Keybind_FocusCycle, 1},
    {"focus_prev", DESKTOP_MOD_MASK, XK_k, Keybind_FocusCycle, -1},
    {"snap_left", DESKTOP_MOD_MASK, XK_Left, Keybind_SnapHalf, 0},
    {"snap_right", DESKTOP_MOD_MASK, XK_Right, Keybind_SnapHalf, 1},
    {"maximize", DESKTOP_MOD_MASK, XK_Up, Keybind_ToggleFloating, 0},
    {"fullscreen", DESKTOP_MOD_MASK, XK_f, Keybind_ToggleFullscreen, 0},
    {"float_toggle", DESKTOP_MOD_MASK, XK_space, Keybind_ToggleFloating, 0},
    {"restart_comp", DESKTOP_MOD_MASK | XCB_MOD_MASK_SHIFT, XK_c, Keybind_RestartCompositor, 0},
    {"restart_wm", DESKTOP_MOD_MASK | XCB_MOD_MASK_SHIFT, XK_r, Keybind_RestartWm, 0},
    {"quit_de", DESKTOP_MOD_MASK | XCB_MOD_MASK_SHIFT, XK_e, Keybind_Quit, 0},
    {"screenshot", 0, XK_Print, Keybind_SpawnScreenshot, 0},
    {"screenshot_full", XCB_MOD_MASK_SHIFT, XK_Print, Keybind_SpawnScreenshot, 1},
    {"clipboard", DESKTOP_MOD_MASK, XK_v, Keybind_ToggleClipboard, 0},
};

static xcb_keysym_t Keybinds_ParseKeyName(const char* name) {
    if (!name || !name[0]) {
        return XCB_NO_SYMBOL;
    }
    if (strlen(name) == 1) {
        unsigned char ch = (unsigned char)name[0];
        if (ch >= 'A' && ch <= 'Z') {
            return (xcb_keysym_t)(ch + 32);
        }
        if ((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9')) {
            return (xcb_keysym_t)ch;
        }
    }
    if (strcasecmp(name, "Return") == 0 || strcasecmp(name, "Enter") == 0)
        return XK_Return;
    if (strcasecmp(name, "Space") == 0)
        return XK_space;
    if (strcasecmp(name, "Tab") == 0)
        return XK_Tab;
    if (strcasecmp(name, "Left") == 0)
        return XK_Left;
    if (strcasecmp(name, "Right") == 0)
        return XK_Right;
    if (strcasecmp(name, "Up") == 0)
        return XK_Up;
    if (strcasecmp(name, "Down") == 0)
        return XK_Down;
    if (strcasecmp(name, "Escape") == 0 || strcasecmp(name, "Esc") == 0)
        return XK_Escape;
    if (strcasecmp(name, "BackSpace") == 0)
        return XK_BackSpace;
    if (strcasecmp(name, "Delete") == 0)
        return XK_Delete;
    if (strcasecmp(name, "Print") == 0 || strcasecmp(name, "PrintScreen") == 0 || strcasecmp(name, "Sys_Req") == 0 ||
        strcasecmp(name, "SysReq") == 0)
        return XK_Print;
    if ((name[0] == 'F' || name[0] == 'f') && name[1] >= '1' && name[1] <= '9') {
        char* end;
        long fn = strtol(name + 1, &end, 10);
        if (*end == '\0' && fn >= 1 && fn <= 12) {
            return (xcb_keysym_t)(XK_F1 + (fn - 1));
        }
    }
    return XCB_NO_SYMBOL;
}

static bool Keybinds_ParseCombo(const char* combo, uint16_t* outMod, xcb_keysym_t* outSym) {
    if (!combo || !combo[0]) {
        return false;
    }
    char copy[128];
    snprintf(copy, sizeof(copy), "%s", combo);
    uint16_t mod = 0;
    xcb_keysym_t sym = XCB_NO_SYMBOL;

    char* savePtr = NULL;
    for (char* tok = strtok_r(copy, "+", &savePtr); tok; tok = strtok_r(NULL, "+", &savePtr)) {
        while (*tok == ' ' || *tok == '\t') {
            tok++;
        }
        size_t len = strlen(tok);
        while (len > 0 && (tok[len - 1] == ' ' || tok[len - 1] == '\t')) {
            tok[--len] = '\0';
        }
        if (strcasecmp(tok, "Super") == 0 || strcasecmp(tok, "Mod4") == 0) {
            mod |= XCB_MOD_MASK_4;
        } else if (strcasecmp(tok, "Alt") == 0 || strcasecmp(tok, "Mod1") == 0) {
            mod |= XCB_MOD_MASK_1;
        } else if (strcasecmp(tok, "Ctrl") == 0 || strcasecmp(tok, "Control") == 0) {
            mod |= XCB_MOD_MASK_CONTROL;
        } else if (strcasecmp(tok, "Shift") == 0) {
            mod |= XCB_MOD_MASK_SHIFT;
        } else {
            sym = Keybinds_ParseKeyName(tok);
        }
    }
    if (sym == XCB_NO_SYMBOL) {
        return false;
    }
    *outMod = mod;
    *outSym = sym;
    return true;
}

static void Keybinds_LoadOverrides(void) {
    memcpy(KEYBINDS, DEFAULT_KEYBINDS, sizeof(KEYBINDS));
    char path[512];
    const char* xdgCfg = getenv("XDG_CONFIG_HOME");
    const char* home = getenv("HOME");
    if (xdgCfg && xdgCfg[0]) {
        snprintf(path, sizeof(path), "%s/xde/keybinds.conf", xdgCfg);
    } else if (home && home[0]) {
        snprintf(path, sizeof(path), "%s/.config/xde/keybinds.conf", home);
    } else {
        return;
    }
    FILE* fp = fopen(path, "r");
    if (!fp) {
        return;
    }
    char line[256];
    while (fgets(line, sizeof(line), fp)) {
        size_t len = strlen(line);
        while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) {
            line[--len] = '\0';
        }
        if (line[0] == '\0' || line[0] == '#') {
            continue;
        }
        char* eq = strchr(line, '=');
        if (!eq) {
            continue;
        }
        *eq = '\0';
        const char* act = line;
        const char* combo = eq + 1;
        uint16_t mod = 0;
        xcb_keysym_t sym = XCB_NO_SYMBOL;
        if (!Keybinds_ParseCombo(combo, &mod, &sym)) {
            continue;
        }
        for (size_t i = 0; i < sizeof(KEYBINDS) / sizeof(KEYBINDS[0]); i++) {
            if (strcmp(KEYBINDS[i].actionId, act) == 0) {
                KEYBINDS[i].mod = mod;
                KEYBINDS[i].keysym = sym;
            }
        }
    }
    fclose(fp);
}

void Keybinds_Reload(DesktopState* d) {
    Keybinds_LoadOverrides();
    if (d && d->conn) {
        Keybinds_GrabAll(d);
        xcb_flush(d->conn);
    }
}

static const uint16_t IGNORED_MODIFIERS[] = {0, XCB_MOD_MASK_LOCK, XCB_MOD_MASK_2, XCB_MOD_MASK_LOCK | XCB_MOD_MASK_2};

/*
 * Grab all configured keys and mouse buttons on the root window.
 * Ignores lock/mod2 modifiers so bindings work with NumLock/CapsLock on.
 * Also grabs button1/button3 with the desktop modifier for window dragging/resizing.
 */
void Keybinds_GrabAll(DesktopState* d) {
    static bool overridesLoaded = false;
    if (!overridesLoaded) {
        Keybinds_LoadOverrides();
        overridesLoaded = true;
    }
    xcb_ungrab_key(d->conn, XCB_GRAB_ANY, d->root, XCB_MOD_MASK_ANY);
    xcb_ungrab_button(d->conn, XCB_BUTTON_INDEX_ANY, d->root, XCB_MOD_MASK_ANY);

    if (d->keysyms) {
        for (size_t i = 0; i < sizeof(KEYBINDS) / sizeof(KEYBINDS[0]); i++) {
            xcb_keycode_t* codes = xcb_key_symbols_get_keycode(d->keysyms, KEYBINDS[i].keysym);
            if (!codes) {
                continue;
            }
            for (size_t k = 0; codes[k] != XCB_NO_SYMBOL; k++) {
                for (size_t m = 0; m < sizeof(IGNORED_MODIFIERS) / sizeof(IGNORED_MODIFIERS[0]); m++) {
                    xcb_grab_key(d->conn, 1, d->root, KEYBINDS[i].mod | IGNORED_MODIFIERS[m], codes[k],
                                 XCB_GRAB_MODE_ASYNC, XCB_GRAB_MODE_ASYNC);
                }
            }
            free(codes);
        }
    }

    const uint8_t dragButtons[2] = {XCB_BUTTON_INDEX_1, XCB_BUTTON_INDEX_3};
    for (size_t b = 0; b < 2; b++) {
        for (size_t m = 0; m < sizeof(IGNORED_MODIFIERS) / sizeof(IGNORED_MODIFIERS[0]); m++) {
            xcb_grab_button(d->conn, 0, d->root,
                            XCB_EVENT_MASK_BUTTON_PRESS | XCB_EVENT_MASK_BUTTON_RELEASE | XCB_EVENT_MASK_POINTER_MOTION,
                            XCB_GRAB_MODE_ASYNC, XCB_GRAB_MODE_ASYNC, d->root, XCB_NONE, dragButtons[b],
                            DESKTOP_MOD_MASK | IGNORED_MODIFIERS[m]);
        }
    }
}

/*
 * Handle a key press event.  If Alt-Tab is active, handle tab cycling.
 * Otherwise, look up the key in the binding table and invoke its callback.
 */
void Keybinds_HandleKeyPress(DesktopState* d, const xcb_key_press_event_t* ev) {
    if (!d->keysyms) {
        return;
    }

    xcb_keysym_t sym = xcb_key_press_lookup_keysym(d->keysyms, (xcb_key_press_event_t*)ev, 0);
    uint16_t cleanState = ev->state & ~(XCB_MOD_MASK_LOCK | XCB_MOD_MASK_2);

    if (d->altTabActive) {
        if (sym == XK_Escape) {
            Keybind_FinishAltTab(d, false);
        } else if (sym == XK_Return || sym == XK_KP_Enter) {
            Keybind_FinishAltTab(d, true);
        } else if (sym == XK_Tab || sym == XK_Right || sym == XK_Down) {
            int dir = (cleanState & XCB_MOD_MASK_SHIFT) ? -1 : 1;
            Keybind_AltTab(d, dir);
        } else if (sym == XK_ISO_Left_Tab || sym == XK_Left || sym == XK_Up) {
            Keybind_AltTab(d, -1);
        }
        return;
    }

    for (size_t i = 0; i < sizeof(KEYBINDS) / sizeof(KEYBINDS[0]); i++) {
        if (KEYBINDS[i].keysym == sym && KEYBINDS[i].mod == cleanState) {
            KEYBINDS[i].fn(d, KEYBINDS[i].arg);
            break;
        }
    }
}

/*
 * Handle a key release: finish Alt-Tab if a modifier key was released.
 */
void Keybinds_HandleKeyRelease(DesktopState* d, const xcb_key_release_event_t* ev) {
    if (!d || !d->altTabActive || !d->keysyms || !ev) {
        return;
    }
    xcb_keysym_t sym = xcb_key_press_lookup_keysym(d->keysyms, (xcb_key_press_event_t*)ev, 0);
    if (sym == XK_Alt_L || sym == XK_Alt_R || sym == XK_Meta_L || sym == XK_Meta_R) {
        Keybind_FinishAltTab(d, true);
    }
}
