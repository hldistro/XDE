#define _POSIX_C_SOURCE 200809L
#include "desktop.h"
#include "../../common/xde_spawn.h"
#include "../../common/xde_system_theme.h"
#include "../../common/xde_xkb.h"
#include "../client/client.h"
#include "../decor/decor.h"
#include "../events/events.h"
#include "../ewmh/ewmh.h"
#include "../input/keybinds.h"
#include "../layout/layout.h"
#include <fcntl.h>
#include <libgen.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

uint64_t Desktop_NowMs(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)ts.tv_nsec / 1000000ULL;
}

static bool Desktop_GetExeDir(char* out, size_t outSize) {
    char exePath[512];
    ssize_t len = readlink("/proc/self/exe", exePath, sizeof(exePath) - 1);
    if (len <= 0) {
        return false;
    }
    exePath[len] = '\0';
    char* dir = dirname(exePath);
    snprintf(out, outSize, "%s", dir);
    return true;
}

static void Desktop_FindSiblingBinary(const char* name, char* out, size_t outSize) {
    char exeDir[512];
    if (Desktop_GetExeDir(exeDir, sizeof(exeDir))) {
        char candidate[600];
        snprintf(candidate, sizeof(candidate), "%s/%s", exeDir, name);
        if (access(candidate, X_OK) == 0) {
            snprintf(out, outSize, "%s", candidate);
            return;
        }
    }
    snprintf(out, outSize, "%s", name);
}

static bool Desktop_FindCompositorConfig(char* out, size_t outSize) {
    const char* xdg = getenv("XDG_CONFIG_HOME");
    const char* home = getenv("HOME");
    char candidate[600];

    if (xdg && xdg[0]) {
        snprintf(candidate, sizeof(candidate), "%s/xde/compositor.lua", xdg);
        if (access(candidate, R_OK) == 0) {
            snprintf(out, outSize, "%s", candidate);
            return true;
        }
    } else if (home && home[0]) {
        snprintf(candidate, sizeof(candidate), "%s/.config/xde/compositor.lua", home);
        if (access(candidate, R_OK) == 0) {
            snprintf(out, outSize, "%s", candidate);
            return true;
        }
    }

    if (access("config/compositor.lua", R_OK) == 0) {
        snprintf(out, outSize, "config/compositor.lua");
        return true;
    }

    char exeDir[512];
    if (Desktop_GetExeDir(exeDir, sizeof(exeDir))) {
        snprintf(candidate, sizeof(candidate), "%s/../share/xde/config/compositor.lua", exeDir);
        if (access(candidate, R_OK) == 0) {
            snprintf(out, outSize, "%s", candidate);
            return true;
        }
        snprintf(candidate, sizeof(candidate), "%s/../../config/compositor.lua", exeDir);
        if (access(candidate, R_OK) == 0) {
            snprintf(out, outSize, "%s", candidate);
            return true;
        }
    }
    return false;
}

static void Desktop_StartCompositor(DesktopState* d) {
    const char* noComp = getenv("XDE_NO_COMPOSITOR");
    if (noComp && strcmp(noComp, "1") == 0) {
        return;
    }

    char binPath[600];
    Desktop_FindSiblingBinary("xde-compositor", binPath, sizeof(binPath));

    char cfgPath[600];
    bool hasCfg = Desktop_FindCompositorConfig(cfgPath, sizeof(cfgPath));

    pid_t pid = fork();
    if (pid < 0) {
        perror("xde-wm: fork xde-compositor");
        return;
    }

    if (pid == 0) {
        setsid();
        if (hasCfg) {
            char* const argv[] = {binPath, "-a", "none", "-c", cfgPath, NULL};
            execvp(binPath, argv);
        } else {
            char* const argv[] = {binPath, "-a", "none", NULL};
            execvp(binPath, argv);
        }
        perror("xde-wm: exec xde-compositor");
        _exit(127);
    }

    d->compositorPid = pid;
}

static pid_t Desktop_StartSimpleService(const char* envDisable, const char* binName) {
    const char* skip = envDisable ? getenv(envDisable) : NULL;
    if (skip && strcmp(skip, "1") == 0) {
        return 0;
    }

    char binPath[600];
    Desktop_FindSiblingBinary(binName, binPath, sizeof(binPath));

    pid_t pid = fork();
    if (pid < 0) {
        perror(binName);
        return 0;
    }

    if (pid == 0) {
        setsid();
        char* const argv[] = {binPath, NULL};
        execvp(binPath, argv);
        perror(binName);
        _exit(127);
    }

    return pid;
}

static void Desktop_StartDesktopShell(DesktopState* d) {
    d->desktopPid = Desktop_StartSimpleService("XDE_NO_DESKTOP", "xde-desktop");
}

static void Desktop_StartPanelbar(DesktopState* d) {
    d->panelbarPid = Desktop_StartSimpleService("XDE_NO_PANELBAR", "xde-panelbar");
}

static void Desktop_StartNotifyd(DesktopState* d) {
    d->notifydPid = Desktop_StartSimpleService("XDE_NO_NOTIFYD", "xde-notifyd");
}

static void Desktop_StartClipboardd(DesktopState* d) {
    d->clipboardPid = Desktop_StartSimpleService("XDE_NO_CLIPBOARD", "xde-clipboardd");
}

static void Desktop_StopChild(pid_t* pid) {
    if (!pid || *pid <= 0) {
        return;
    }
    kill(*pid, SIGTERM);
    bool exited = false;
    for (int i = 0; i < 25; i++) {
        int status = 0;
        pid_t res = waitpid(*pid, &status, WNOHANG);
        if (res != 0) {
            exited = true;
            break;
        }
        struct timespec ts = {0, 20000000L};
        nanosleep(&ts, NULL);
    }
    if (!exited) {
        kill(*pid, SIGKILL);
        int status = 0;
        waitpid(*pid, &status, 0);
    }
    *pid = 0;
}

static void Desktop_StopCompositor(DesktopState* d) {
    Desktop_StopChild(&d->compositorPid);
}

void Desktop_RestartCompositor(DesktopState* d) {
    Desktop_StopCompositor(d);
    Desktop_StartCompositor(d);
}

static xcb_atom_t Desktop_InternAtom(xcb_connection_t* conn, const char* name) {
    xcb_intern_atom_cookie_t cookie = xcb_intern_atom(conn, 0, (uint16_t)strlen(name), name);
    xcb_intern_atom_reply_t* reply = xcb_intern_atom_reply(conn, cookie, NULL);
    if (!reply) {
        return XCB_NONE;
    }
    xcb_atom_t atom = reply->atom;
    free(reply);
    return atom;
}

static void Desktop_PublishTransparency(DesktopState* d) {
    if (d->atomPanelGlass != XCB_NONE) {
        uint32_t enabled = d->settings.transparentPanel && !d->settings.highContrast && !d->settings.reduceTransparency;
        xcb_change_property(d->conn, XCB_PROP_MODE_REPLACE, d->root, d->atomPanelGlass, XCB_ATOM_CARDINAL, 32, 1, &enabled);
    }
    if (d->atomReduceTransparency != XCB_NONE) {
        uint32_t reduce = d->settings.reduceTransparency;
        xcb_change_property(d->conn, XCB_PROP_MODE_REPLACE, d->root, d->atomReduceTransparency,
                            XCB_ATOM_CARDINAL, 32, 1, &reduce);
    }
}

static xcb_window_t Desktop_GetXSettingsOwner(DesktopState* d) {
    if (!d || !d->conn || d->atomXsettingsSelection == XCB_NONE) {
        return XCB_NONE;
    }
    xcb_get_selection_owner_cookie_t cookie = xcb_get_selection_owner(d->conn, d->atomXsettingsSelection);
    xcb_get_selection_owner_reply_t* reply = xcb_get_selection_owner_reply(d->conn, cookie, NULL);
    xcb_window_t owner = reply ? reply->owner : XCB_NONE;
    free(reply);
    return owner;
}

/*
 * Publish the current GTK theme name as XSETTINGS so that GTK/Qt apps
 * pick up the dark/light theme.  The property is encoded as an XSETTINGS
 * array with a single "Net/ThemeName" string entry.
 */
static void Desktop_PublishNativeXSettings(DesktopState* d) {
    if (!d || !d->conn || d->xsettingsWin == XCB_NONE || d->atomXsettingsSettings == XCB_NONE ||
        d->atomXsettingsSelection == XCB_NONE) {
        return;
    }

    const char* theme = XdeSystemTheme_GetGtkThemeName(d->settings.darkTheme);
    static const char key[] = "Net/ThemeName";
    uint16_t keyLen = (uint16_t)(sizeof(key) - 1);
    uint32_t keyPad = (4U - (keyLen % 4U)) % 4U;
    uint32_t valLen = (uint32_t)strlen(theme);
    uint32_t valPad = (4U - (valLen % 4U)) % 4U;

    uint32_t totalLen = 12U + 4U + keyLen + keyPad + 4U + 4U + valLen + valPad;
    uint8_t buf[256];
    if (totalLen > sizeof(buf)) {
        return;
    }
    memset(buf, 0, totalLen);

    uint32_t serial = ++d->xsettingsSerial;
    uint32_t numSettings = 1U;
#if defined(__BYTE_ORDER__) && defined(__ORDER_BIG_ENDIAN__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
    buf[0] = 1;
#else
    buf[0] = 0;
#endif
    memcpy(buf + 4, &serial, 4);
    memcpy(buf + 8, &numSettings, 4);

    size_t off = 12;
    buf[off] = 1; 
    off += 2;
    memcpy(buf + off, &keyLen, 2);
    off += 2;
    memcpy(buf + off, key, keyLen);
    off += keyLen + keyPad;
    memcpy(buf + off, &serial, 4);
    off += 4;
    memcpy(buf + off, &valLen, 4);
    off += 4;
    memcpy(buf + off, theme, valLen);

    xcb_change_property(d->conn, XCB_PROP_MODE_REPLACE, d->xsettingsWin, d->atomXsettingsSettings,
                        d->atomXsettingsSettings, 8, totalLen, buf);
    xcb_flush(d->conn);
}

static void Desktop_StartOrInitXSettings(DesktopState* d) {
    if (!d || !d->conn)
        return;
    const char* noXset = getenv("XDE_NO_XSETTINGS");
    if (noXset && strcmp(noXset, "1") == 0) {
        return;
    }

    if (d->atomXsettingsSelection == XCB_NONE) {
        char selName[64];
        snprintf(selName, sizeof(selName), "_XSETTINGS_S%d", d->screenIdx);
        d->atomXsettingsSelection = Desktop_InternAtom(d->conn, selName);
    }
    if (d->atomXsettingsSettings == XCB_NONE) {
        d->atomXsettingsSettings = Desktop_InternAtom(d->conn, "_XSETTINGS_SETTINGS");
    }
    if (d->atomManager == XCB_NONE) {
        d->atomManager = Desktop_InternAtom(d->conn, "MANAGER");
    }

    /* If another process already owns the XSETTINGS selection, defer to it. */
    if (Desktop_GetXSettingsOwner(d) != XCB_NONE) {
        return;
    }

    /*
     * Try to start an external xsettingsd first.  If that fails,
     * fall back to acting as the XSETTINGS owner ourselves.
     */
    if (XdeSystemTheme_HasCommand("xsettingsd")) {
        char confPath[640];
        XdeSystemTheme_GetXsettingsdConfigPath(confPath, sizeof(confPath));
        pid_t pid = fork();
        if (pid == 0) {
            setsid();
            int devNull = open("/dev/null", O_RDWR);
            if (devNull >= 0) {
                dup2(devNull, STDIN_FILENO);
                dup2(devNull, STDOUT_FILENO);
                dup2(devNull, STDERR_FILENO);
                if (devNull > STDERR_FILENO) {
                    close(devNull);
                }
            }
            char* const argv[] = {"xsettingsd", "-c", confPath, NULL};
            execvp("xsettingsd", argv);
            _exit(127);
        }
        if (pid > 0) {
            d->xsettingsdPid = pid;
            return;
        }
    }

    /* Create an input-only window to own the XSETTINGS selection. */
    if (d->xsettingsWin == XCB_NONE) {
        d->xsettingsWin = xcb_generate_id(d->conn);
        xcb_create_window(d->conn, XCB_COPY_FROM_PARENT, d->xsettingsWin, d->root, -100, -100, 1, 1, 0,
                          XCB_WINDOW_CLASS_INPUT_ONLY, XCB_COPY_FROM_PARENT, 0, NULL);
    }
    Desktop_PublishNativeXSettings(d);
    xcb_set_selection_owner(d->conn, d->xsettingsWin, d->atomXsettingsSelection, XCB_CURRENT_TIME);
    if (d->atomManager != XCB_NONE) {
        xcb_client_message_event_t ev;
        memset(&ev, 0, sizeof(ev));
        ev.response_type = XCB_CLIENT_MESSAGE;
        ev.format = 32;
        ev.window = d->root;
        ev.type = d->atomManager;
        ev.data.data32[0] = XCB_CURRENT_TIME;
        ev.data.data32[1] = d->atomXsettingsSelection;
        ev.data.data32[2] = d->xsettingsWin;
        /* Notify other clients that the XSETTINGS owner changed. */
        xcb_send_event(d->conn, 0, d->root, XCB_EVENT_MASK_STRUCTURE_NOTIFY, (const char*)&ev);
    }
    xcb_flush(d->conn);
}

static void Desktop_SignalExternalXsettingsd(DesktopState* d, xcb_window_t owner) {
    if (!d || !d->conn || owner == XCB_NONE)
        return;
    xcb_atom_t pidAtom = Desktop_InternAtom(d->conn, "_NET_WM_PID");
    if (pidAtom == XCB_NONE)
        return;
    xcb_get_property_cookie_t cookie = xcb_get_property(d->conn, 0, owner, pidAtom, XCB_ATOM_CARDINAL, 0, 1);
    xcb_get_property_reply_t* reply = xcb_get_property_reply(d->conn, cookie, NULL);
    if (!reply)
        return;
    if (xcb_get_property_value_length(reply) == 4) {
        uint32_t pid = *(const uint32_t*)xcb_get_property_value(reply);
        if (pid > 0) {
            char commPath[64];
            snprintf(commPath, sizeof(commPath), "/proc/%u/comm", pid);
            FILE* fp = fopen(commPath, "r");
            if (fp) {
                char comm[64] = {0};
                if (fgets(comm, sizeof(comm), fp) && strncmp(comm, "xsettingsd", 10) == 0) {
                    kill((pid_t)pid, SIGHUP);
                }
                fclose(fp);
            }
        }
    }
    free(reply);
}

static void Desktop_ReloadXSettings(DesktopState* d) {
    if (!d || !d->conn)
        return;
    const char* noXset = getenv("XDE_NO_XSETTINGS");
    if (noXset && strcmp(noXset, "1") == 0) {
        return;
    }

    if (d->xsettingsdPid > 0) {
        int st = 0;
        pid_t res = waitpid(d->xsettingsdPid, &st, WNOHANG);
        if (res == 0) {
            kill(d->xsettingsdPid, SIGHUP);
            return;
        }
        d->xsettingsdPid = 0;
    }

    if (d->xsettingsWin != XCB_NONE) {
        Desktop_PublishNativeXSettings(d);
        return;
    }

    xcb_window_t owner = Desktop_GetXSettingsOwner(d);
    if (owner == XCB_NONE) {
        Desktop_StartOrInitXSettings(d);
    } else {
        Desktop_SignalExternalXsettingsd(d, owner);
    }
}

static xcb_screen_t* Desktop_FindScreen(xcb_connection_t* conn, int screenIdx) {
    const xcb_setup_t* setup = xcb_get_setup(conn);
    xcb_screen_iterator_t iter = xcb_setup_roots_iterator(setup);
    for (int i = 0; iter.rem; i++, xcb_screen_next(&iter)) {
        if (i == screenIdx) {
            return iter.data;
        }
    }
    return NULL;
}

static void Desktop_ScanExistingWindows(DesktopState* d) {
    xcb_query_tree_cookie_t treeCookie = xcb_query_tree(d->conn, d->root);
    xcb_query_tree_reply_t* tree = xcb_query_tree_reply(d->conn, treeCookie, NULL);
    if (!tree) {
        return;
    }

    xcb_window_t* children = xcb_query_tree_children(tree);
    int len = xcb_query_tree_children_length(tree);
    for (int i = 0; i < len; i++) {
        xcb_window_t win = children[i];
        if (win == d->wmCheckWin) {
            continue;
        }

        xcb_get_window_attributes_cookie_t attrCookie = xcb_get_window_attributes(d->conn, win);
        xcb_get_window_attributes_reply_t* attr = xcb_get_window_attributes_reply(d->conn, attrCookie, NULL);
        if (!attr) {
            continue;
        }
        bool viewable = (attr->map_state == XCB_MAP_STATE_VIEWABLE) && (attr->override_redirect == 0);
        free(attr);
        if (!viewable) {
            continue;
        }

        /* Ask EWMH whether the WM should manage this window (and whether it floats). */
        bool floating = false;
        if (!Ewmh_ShouldManageWindow(d, win, &floating)) {
            if (Ewmh_IsDesktopWindow(d, win)) {
                uint32_t stackMode = XCB_STACK_MODE_BELOW;
                xcb_configure_window(d->conn, win, XCB_CONFIG_WINDOW_STACK_MODE, &stackMode);
            }
            continue;
        }

        DesktopRect geom = {0, 0, 640, 480};
        xcb_get_geometry_cookie_t geomCookie = xcb_get_geometry(d->conn, win);
        xcb_get_geometry_reply_t* g = xcb_get_geometry_reply(d->conn, geomCookie, NULL);
        if (g) {
            geom = (DesktopRect){g->x, g->y, g->width, g->height};
            free(g);
        }
        Client_Add(d, win, geom, floating);
    }

    free(tree);
}

bool Desktop_Init(DesktopState* d) {
    memset(d, 0, sizeof(*d));
    d->panelbarIpcFd = -1;
    d->ipc.serverFd = -1;
    d->widgetBroker.serverFd = -1;
    for (int i = 0; i < XDE_WIDGET_MAX_CLIENTS; ++i) {
        d->widgetBroker.clients[i].fd = -1;
    }
    for (int i = 0; i < XDE_IPC_MAX_CLIENTS; i++) {
        d->ipc.clientFds[i] = -1;
    }
    XdeIpc_LoadState(&d->settings);
    d->panelbarMaximizedActive = false;
    d->strutTop = (d->settings.panelbarVisible && d->settings.panelbarPosition == XDE_PANELBAR_POS_TOP)
                      ? (uint32_t)d->settings.panelbarHeight
                      : 0;
    d->strutBottom = (d->settings.panelbarVisible && d->settings.panelbarPosition != XDE_PANELBAR_POS_TOP)
                         ? (uint32_t)d->settings.panelbarHeight
                         : 0;

    d->conn = xcb_connect(NULL, &d->screenIdx);
    if (!d->conn || xcb_connection_has_error(d->conn)) {
        fprintf(stderr, "xde-wm: failed to connect to X display\n");
        Desktop_Cleanup(d);
        return false;
    }

    d->screen = Desktop_FindScreen(d->conn, d->screenIdx);
    if (!d->screen) {
        fprintf(stderr, "xde-wm: failed to find X screen %d\n", d->screenIdx);
        Desktop_Cleanup(d);
        return false;
    }
    d->root = d->screen->root;

    /* Substructure redirect lets us intercept window creation from other clients. */
    uint32_t rootEvents =
        XCB_EVENT_MASK_SUBSTRUCTURE_REDIRECT | XCB_EVENT_MASK_SUBSTRUCTURE_NOTIFY | XCB_EVENT_MASK_PROPERTY_CHANGE;
    xcb_void_cookie_t maskCookie =
        xcb_change_window_attributes_checked(d->conn, d->root, XCB_CW_EVENT_MASK, &rootEvents);
    xcb_generic_error_t* err = xcb_request_check(d->conn, maskCookie);
    if (err) {
        fprintf(stderr, "xde-wm: another window manager is already running (error %u)\n", err->error_code);
        free(err);
        Desktop_Cleanup(d);
        return false;
    }

    d->wmProtocols = Desktop_InternAtom(d->conn, "WM_PROTOCOLS");
    d->wmDeleteWindow = Desktop_InternAtom(d->conn, "WM_DELETE_WINDOW");
    d->wmChangeState = Desktop_InternAtom(d->conn, "WM_CHANGE_STATE");
    d->wmStateAtom = Desktop_InternAtom(d->conn, "WM_STATE");
    d->atomPanelGlass = Desktop_InternAtom(d->conn, XDE_PANEL_GLASS_ATOM);
    d->atomReduceTransparency = Desktop_InternAtom(d->conn, XDE_REDUCE_TRANSPARENCY_ATOM);
    d->atomXkbRulesNames = Desktop_InternAtom(d->conn, "_XKB_RULES_NAMES");
    Desktop_PublishTransparency(d);
    Desktop_EnsureXkbSwitchOption(d);

    if (xcb_cursor_context_new(d->conn, d->screen, &d->cursorCtx) >= 0) {
        d->normalCursor = xcb_cursor_load_cursor(d->cursorCtx, "left_ptr");
        if (d->normalCursor != XCB_NONE) {
            xcb_change_window_attributes(d->conn, d->root, XCB_CW_CURSOR, &d->normalCursor);
        }
    }

    d->keysyms = xcb_key_symbols_alloc(d->conn);
    Ewmh_Init(d);
    Decor_Init(d);
    Keybinds_GrabAll(d);
    Desktop_ScanExistingWindows(d);
    Desktop_UpdateFullscreenState(d);
    Layout_Apply(d);
    if (d->clients) {
        Client_Focus(d, d->clients);
    }

    xcb_flush(d->conn);
    XdeSystemTheme_ApplyAsync(d->settings.darkTheme);
    Desktop_StartOrInitXSettings(d);
    XdeIpcServer_Init(&d->ipc);
    XdeWidgetBroker_Init(&d->widgetBroker);
    Desktop_StartCompositor(d);
    Desktop_StartDesktopShell(d);
    Desktop_StartPanelbar(d);
    Desktop_StartNotifyd(d);
    Desktop_StartClipboardd(d);
    d->running = true;
    return true;
}

static int Desktop_ClampInt(int v, int lo, int hi) {
    if (v < lo)
        return lo;
    if (v > hi)
        return hi;
    return v;
}

static bool Desktop_AnyVisibleMaximized(const DesktopState* d) {
    if (!d)
        return false;
    for (const DesktopClient* c = d->clients; c; c = c->next) {
        if (c->maximized && c->mapped && !c->minimized && !c->fullscreen) {
            return true;
        }
    }
    return false;
}

static void Desktop_SyncPanelStruts(DesktopState* d, bool applyLayout) {
    if (!d)
        return;

    bool hiddenByMax = (d->settings.panelbarMaxMode == XDE_PANELBAR_MAX_HIDE && d->panelbarMaximizedActive);
    bool reserveStrut = d->settings.panelbarVisible && !hiddenByMax;
    uint32_t h = (uint32_t)Desktop_ClampInt(d->settings.panelbarHeight, 32, 56);
    uint32_t nextTop = (reserveStrut && d->settings.panelbarPosition == XDE_PANELBAR_POS_TOP) ? h : 0;
    uint32_t nextBottom = (reserveStrut && d->settings.panelbarPosition != XDE_PANELBAR_POS_TOP) ? h : 0;

    if (d->strutTop == nextTop && d->strutBottom == nextBottom) {
        return;
    }

    d->strutTop = nextTop;
    d->strutBottom = nextBottom;

    if (applyLayout && d->conn && d->screen) {
        Layout_Apply(d);
        DesktopRect wa = Layout_GetWorkarea(d);
        for (DesktopClient* c = d->clients; c; c = c->next) {
            if (c->maximized && !c->fullscreen && !c->shaded) {
                Client_MoveResize(d, c, wa);
            }
        }
    }
}

static void Desktop_ApplySettingsState(DesktopState* d, const XdeSettingsState* nextState, bool forceSystemTheme,
                                       int clientFd) {
    if (!d || !nextState)
        return;

    XdeSettingsState clean = *nextState;
    XdeIpc_SanitizeState(&clean);

    if (!XdeIpc_SaveState(&clean)) {
        XdeIpcServer_SendTo(&d->ipc, clientFd, "SETTINGS_SAVE_ERROR\n");
        XdeIpcServer_BroadcastState(&d->ipc, &d->settings);
        return;
    }

    bool themeChanged = (d->settings.darkTheme != clean.darkTheme);
    bool decorChanged = themeChanged || (d->settings.windowButtonPos != clean.windowButtonPos) ||
                        (d->settings.highContrast != clean.highContrast);
    bool transparencyChanged = d->settings.reduceTransparency != clean.reduceTransparency ||
                               d->settings.transparentPanel != clean.transparentPanel ||
                               d->settings.highContrast != clean.highContrast;
    d->settings = clean;
    if (transparencyChanged) {
        Desktop_PublishTransparency(d);
    }
    Desktop_SyncPanelStruts(d, true);

    if (decorChanged) {
        Client_RefreshAllDecor(d);
    }
    if (themeChanged || forceSystemTheme) {
        XdeSystemTheme_ApplyAsync(clean.darkTheme);
        Desktop_ReloadXSettings(d);
    }

    XdeIpcServer_BroadcastState(&d->ipc, &d->settings);
    xcb_flush(d->conn);
}

bool Desktop_SendPanelbarIpc(DesktopState* d, const char* line) {
    if (!d || d->panelbarIpcFd < 0 || !line) {
        return false;
    }
    if (!XdeIpcServer_SendTo(&d->ipc, d->panelbarIpcFd, line)) {
        d->panelbarIpcFd = -1;
        return false;
    }
    return true;
}

void Desktop_EnsureXkbSwitchOption(DesktopState* d) {
    if (!d || !d->conn || d->root == XCB_NONE || d->atomXkbRulesNames == XCB_NONE) {
        return;
    }

    xcb_get_property_cookie_t cookie =
        xcb_get_property(d->conn, 0, d->root, d->atomXkbRulesNames, XCB_ATOM_STRING, 0, 256);
    xcb_get_property_reply_t* reply = xcb_get_property_reply(d->conn, cookie, NULL);
    if (!reply) {
        return;
    }

    char layout[sizeof(d->lastXkbFixLayout)] = {0};
    char options[sizeof(d->lastXkbFixOptions)] = {0};
    const char* data = (const char*)xcb_get_property_value(reply);
    int len = xcb_get_property_value_length(reply);
    if (data && len > 0) {
        XdeXkb_ExtractRulesFields(data, (size_t)len, layout, sizeof(layout), options, sizeof(options));
    }
    free(reply);

    if (!XdeXkb_NeedsDefaultToggle(layout, options)) {
        d->lastXkbFixLayout[0] = '\0';
        d->lastXkbFixOptions[0] = '\0';
        return;
    }

    if (strcmp(d->lastXkbFixLayout, layout) == 0 && strcmp(d->lastXkbFixOptions, options) == 0) {
        return;
    }

    snprintf(d->lastXkbFixLayout, sizeof(d->lastXkbFixLayout), "%s", layout);
    snprintf(d->lastXkbFixOptions, sizeof(d->lastXkbFixOptions), "%s", options);

    if (XdeSpawn_Detach() == 0) {
        int devNull = open("/dev/null", O_RDWR);
        if (devNull >= 0) {
            dup2(devNull, STDIN_FILENO);
            dup2(devNull, STDOUT_FILENO);
            dup2(devNull, STDERR_FILENO);
            if (devNull > STDERR_FILENO) {
                close(devNull);
            }
        }
        char* const argv[] = {"setxkbmap", "-option", XDE_XKB_DEFAULT_TOGGLE, NULL};
        execvp("setxkbmap", argv);
        _exit(127);
    }
}

void Desktop_UpdateFullscreenState(DesktopState* d) {
    if (!d) {
        return;
    }
    bool activeFullscreen = (d->focused && d->focused->fullscreen && d->focused->mapped && !d->focused->minimized);
    if (d->panelbarFullscreenHidden != activeFullscreen) {
        d->panelbarFullscreenHidden = activeFullscreen;
        Desktop_SendPanelbarIpc(d, activeFullscreen ? "FULLSCREEN active=1\n" : "FULLSCREEN active=0\n");
    }

    bool anyMaximized = Desktop_AnyVisibleMaximized(d);
    if (d->panelbarMaximizedActive != anyMaximized) {
        d->panelbarMaximizedActive = anyMaximized;
        Desktop_SendPanelbarIpc(d, anyMaximized ? "MAXIMIZED active=1\n" : "MAXIMIZED active=0\n");
    }
    Desktop_SyncPanelStruts(d, true);
}

static void Desktop_HandleIpcLine(int clientFd, const char* line, void* userdata) {
    DesktopState* d = (DesktopState*)userdata;
    if (!d || !line)
        return;

    int a = 0, b = 0, c = 0;
    char s1[768], s2[128], s3[128], s4[128];
    XdeSettingsState next = d->settings;
    if (strcmp(line, "HELLO panelbar") == 0) {
        d->panelbarIpcFd = clientFd;
        Desktop_SendPanelbarIpc(d, d->panelbarFullscreenHidden ? "FULLSCREEN active=1\n" : "FULLSCREEN active=0\n");
        Desktop_SendPanelbarIpc(d, d->panelbarMaximizedActive ? "MAXIMIZED active=1\n" : "MAXIMIZED active=0\n");
    } else if (strcmp(line, "ALTTAB_DONE") == 0) {
        Keybinds_CancelAltTab(d);
    } else if (sscanf(line, "SET_THEME dark=%d", &a) == 1) {
        next.darkTheme = (a != 0);
        Desktop_ApplySettingsState(d, &next, true, clientFd);
    } else if (sscanf(line, "SET_ACCENT idx=%d", &a) == 1) {
        next.accentColor = a;
        Desktop_ApplySettingsState(d, &next, false, clientFd);
    } else if (sscanf(line, "SET_PANELBAR visible=%d", &a) == 1) {
        next.panelbarVisible = (a != 0);
        Desktop_ApplySettingsState(d, &next, false, clientFd);
    } else if (sscanf(line, "SET_PANELBAR_FULL full=%d", &a) == 1) {
        next.panelbarFullWidth = (a != 0);
        Desktop_ApplySettingsState(d, &next, false, clientFd);
    } else if (sscanf(line, "SET_PANELBAR_POS pos=%d", &a) == 1) {
        next.panelbarPosition = a;
        Desktop_ApplySettingsState(d, &next, false, clientFd);
    } else if (sscanf(line, "SET_PANELBAR_MAXMODE mode=%d", &a) == 1) {
        next.panelbarMaxMode = a;
        Desktop_ApplySettingsState(d, &next, false, clientFd);
    } else if (sscanf(line, "SET_PANELBAR_HEIGHT height=%d", &a) == 1) {
        next.panelbarHeight = a;
        Desktop_ApplySettingsState(d, &next, false, clientFd);
    } else if (sscanf(line, "SET_PANELBAR_TITLES mode=%d", &a) == 1) {
        next.panelbarTitleMode = a;
        Desktop_ApplySettingsState(d, &next, false, clientFd);
    } else if (sscanf(line, "SET_PANELBAR_DATE show=%d", &a) == 1) {
        next.panelbarShowDate = (a != 0);
        Desktop_ApplySettingsState(d, &next, false, clientFd);
    } else if (sscanf(line, "SET_NOTIF_DND dnd=%d", &a) == 1) {
        next.notificationsDnd = (a != 0);
        Desktop_ApplySettingsState(d, &next, false, clientFd);
    } else if (sscanf(line, "SET_NOTIF_TIMEOUT ms=%d", &a) == 1) {
        next.notifTimeoutMs = a;
        Desktop_ApplySettingsState(d, &next, false, clientFd);
    } else if (sscanf(line, "SET_DESKTOP_ICONS show=%d", &a) == 1) {
        next.desktopIcons = (a != 0);
        Desktop_ApplySettingsState(d, &next, false, clientFd);
    } else if (sscanf(line, "SET_DESKTOP_CLICK single=%d", &a) == 1) {
        next.desktopSingleClick = (a != 0);
        Desktop_ApplySettingsState(d, &next, false, clientFd);
    } else if (sscanf(line, "SET_DESK_ICON_SIZE size=%d", &a) == 1) {
        next.desktopIconSize = a;
        Desktop_ApplySettingsState(d, &next, false, clientFd);
    } else if (sscanf(line, "SET_DESK_HIDDEN hidden=%d", &a) == 1) {
        next.desktopShowHidden = (a != 0);
        Desktop_ApplySettingsState(d, &next, false, clientFd);
    } else if (sscanf(line, "SET_WALLPAPER mode=%d fit=%d path=%767s", &a, &b, s1) == 3) {
        next.wallpaperMode = a;
        next.wallpaperFit = b;
        if (strcmp(s1, "-") == 0) {
            next.wallpaperPath[0] = '\0';
        } else {
            XdeIpc_DecodeStr(s1, next.wallpaperPath, sizeof(next.wallpaperPath));
        }
        Desktop_ApplySettingsState(d, &next, false, clientFd);
    } else if (sscanf(line, "SET_WIN_BTNS pos=%d", &a) == 1) {
        next.windowButtonPos = a;
        Desktop_ApplySettingsState(d, &next, false, clientFd);
    } else if (sscanf(line, "SET_WIN_SNAP snap=%d", &a) == 1) {
        next.windowSnap = (a != 0);
        Desktop_ApplySettingsState(d, &next, false, clientFd);
    } else if (sscanf(line, "SET_PANEL_GLASS enabled=%d", &a) == 1) {
        next.transparentPanel = a != 0;
        Desktop_ApplySettingsState(d, &next, false, clientFd);
    } else if (sscanf(line, "SET_A11Y contrast=%d trans=%d", &a, &b) == 2) {
        next.highContrast = (a != 0);
        next.reduceTransparency = (b != 0);
        Desktop_ApplySettingsState(d, &next, false, clientFd);
    } else if (sscanf(line, "SET_CLOCK_24H h24=%d", &a) == 1) {
        next.clock24h = (a != 0);
        Desktop_ApplySettingsState(d, &next, false, clientFd);
    } else if (sscanf(line, "SET_APPEARANCE icon=%127s cursor=%127s csize=%d font=%127s fsize=%d", s1, s2, &a, s3, &b) ==
               5) {
        XdeIpc_DecodeStr(s1, next.iconTheme, sizeof(next.iconTheme));
        XdeIpc_DecodeStr(s2, next.cursorTheme, sizeof(next.cursorTheme));
        next.cursorSize = a;
        XdeIpc_DecodeStr(s3, next.fontName, sizeof(next.fontName));
        next.fontSize = b;
        Desktop_ApplySettingsState(d, &next, false, clientFd);
        Desktop_ReloadXSettings(d);
    } else if (sscanf(line, "SET_STATE dark=%d panelbar=%d", &a, &b) == 2) {
        next.darkTheme = (a != 0);
        next.panelbarVisible = (b != 0);
        Desktop_ApplySettingsState(d, &next, true, clientFd);
    } else if (strcmp(line, "RESET_SETTINGS") == 0) {
        XdeIpc_DefaultState(&next);
        Desktop_ApplySettingsState(d, &next, true, clientFd);
        (void)s4;
        (void)c;
    } else if (strcmp(line, "RELOAD_KEYBINDS") == 0) {
        Keybinds_Reload(d);
    } else if (sscanf(line, "NOTIFY_AUDIO pct=%d muted=%d", &a, &b) == 2) {
        char out[64];
        snprintf(out, sizeof(out), "AUDIO pct=%d muted=%d\n", a, b);
        XdeIpcServer_BroadcastLine(&d->ipc, out, clientFd);
    } else if (strcmp(line, "RESTART_COMPOSITOR") == 0) {
        Desktop_RestartCompositor(d);
    } else if (strcmp(line, "RESTART_WM") == 0) {
        d->restartRequested = true;
        d->running = false;
    } else if (strcmp(line, "QUIT_DE") == 0) {
        d->restartRequested = false;
        d->running = false;
    }
}

void Desktop_Run(DesktopState* d) {
    int xfd = d->conn ? xcb_get_file_descriptor(d->conn) : -1;

    while (d->running) {
        xcb_generic_event_t* ev = xcb_poll_for_event(d->conn);
        while (ev && d->running) {
            xcb_generic_event_t* next = xcb_poll_for_event(d->conn);
            if ((ev->response_type & ~0x80) == XCB_MOTION_NOTIFY && next &&
                (next->response_type & ~0x80) == XCB_MOTION_NOTIFY &&
                (d->drag.mode != DESKTOP_DRAG_NONE ||
                 ((const xcb_motion_notify_event_t*)ev)->event == ((const xcb_motion_notify_event_t*)next)->event)) {
                
                free(ev);
                ev = next;
                continue;
            }
            Events_Dispatch(d, ev);
            free(ev);
            ev = next;
        }

        if (!d->running) {
            break;
        }
        if (xcb_connection_has_error(d->conn)) {
            fprintf(stderr, "xde-wm: XCB connection lost\n");
            break;
        }
        xcb_flush(d->conn);

        struct pollfd pfds[3 + XDE_IPC_MAX_CLIENTS + XDE_WIDGET_MAX_CLIENTS];
        nfds_t nfds = 0;

        if (xfd >= 0) {
            pfds[nfds++] = (struct pollfd){.fd = xfd, .events = POLLIN, .revents = 0};
        }
        if (d->ipc.serverFd >= 0) {
            pfds[nfds++] = (struct pollfd){.fd = d->ipc.serverFd, .events = POLLIN, .revents = 0};
        }
        for (int i = 0; i < XDE_IPC_MAX_CLIENTS; i++) {
            if (d->ipc.clientFds[i] >= 0) {
                pfds[nfds++] = (struct pollfd){.fd = d->ipc.clientFds[i], .events = POLLIN, .revents = 0};
            }
        }
        if (d->widgetBroker.serverFd >= 0) {
            pfds[nfds++] = (struct pollfd){.fd = d->widgetBroker.serverFd, .events = POLLIN, .revents = 0};
        }
        for (int i = 0; i < XDE_WIDGET_MAX_CLIENTS; i++) {
            if (d->widgetBroker.clients[i].fd >= 0) {
                pfds[nfds++] = (struct pollfd){.fd = d->widgetBroker.clients[i].fd, .events = POLLIN, .revents = 0};
            }
        }

        if (poll(pfds, nfds, 250) < 0) {
            continue;
        }

        XdeIpcServer_Accept(&d->ipc, &d->settings);
        XdeIpcServer_Poll(&d->ipc, Desktop_HandleIpcLine, d);
        XdeWidgetBroker_Accept(&d->widgetBroker);
        XdeWidgetBroker_Poll(&d->widgetBroker);
    }
}

void Desktop_Cleanup(DesktopState* d) {
    Keybinds_CancelAltTab(d);
    XdeWidgetBroker_Destroy(&d->widgetBroker);
    XdeIpcServer_Destroy(&d->ipc);
    Desktop_StopChild(&d->spotlightPid);
    Desktop_StopChild(&d->panelbarPid);
    Desktop_StopChild(&d->desktopPid);
    Desktop_StopChild(&d->notifydPid);
    Desktop_StopChild(&d->clipboardPid);
    Desktop_StopChild(&d->xsettingsdPid);
    Desktop_StopCompositor(d);

    if (d->xsettingsWin != XCB_NONE && d->conn) {
        xcb_destroy_window(d->conn, d->xsettingsWin);
        d->xsettingsWin = XCB_NONE;
    }

    while (d->clients) {
        Client_Remove(d, d->clients, true);
    }
    Decor_Cleanup();

    if (d->keysyms) {
        xcb_key_symbols_free(d->keysyms);
        d->keysyms = NULL;
    }
    if (d->normalCursor != XCB_NONE && d->conn) {
        xcb_free_cursor(d->conn, d->normalCursor);
        d->normalCursor = XCB_NONE;
    }
    if (d->cursorCtx) {
        xcb_cursor_context_free(d->cursorCtx);
        d->cursorCtx = NULL;
    }

    Ewmh_Cleanup(d);

    if (d->conn) {
        if (d->root != XCB_NONE) {
            uint32_t zero = 0;
            xcb_ungrab_key(d->conn, XCB_GRAB_ANY, d->root, XCB_MOD_MASK_ANY);
            xcb_ungrab_button(d->conn, XCB_BUTTON_INDEX_ANY, d->root, XCB_MOD_MASK_ANY);
            xcb_change_window_attributes(d->conn, d->root, XCB_CW_EVENT_MASK, &zero);
        }
        xcb_flush(d->conn);
        if (d->atomPanelGlass != XCB_NONE) {
            xcb_delete_property(d->conn, d->root, d->atomPanelGlass);
            xcb_flush(d->conn);
        }
        if (d->atomReduceTransparency != XCB_NONE) {
            xcb_delete_property(d->conn, d->root, d->atomReduceTransparency);
            xcb_flush(d->conn);
        }
        xcb_disconnect(d->conn);
        d->conn = NULL;
    }
}
