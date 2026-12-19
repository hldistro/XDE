#define _POSIX_C_SOURCE 200809L
#include "xde_ipc.h"
#include "xde_atomic_file.h"
#include "xde_line_buffer.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

static unsigned long long XdeIpc_NowMs(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (unsigned long long)ts.tv_sec * 1000ULL + (unsigned long long)ts.tv_nsec / 1000000ULL;
}

static void XdeIpc_SetNonBlocking(int fd) {
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags >= 0) {
        fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    }
    int fdFlags = fcntl(fd, F_GETFD, 0);
    if (fdFlags >= 0) {
        fcntl(fd, F_SETFD, fdFlags | FD_CLOEXEC);
    }
}

static void XdeIpc_EnsureParentDir(const char* filePath) {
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

void XdeIpc_GetSocketPath(char* out, size_t outSize) {
    if (!out || outSize == 0) {
        return;
    }
    const char* envSock = getenv("XDE_IPC_SOCKET");
    if (envSock && envSock[0]) {
        snprintf(out, outSize, "%s", envSock);
        return;
    }
    const char* runtimeDir = getenv("XDG_RUNTIME_DIR");
    if (runtimeDir && runtimeDir[0]) {
        snprintf(out, outSize, "%s/xde-de.sock", runtimeDir);
        return;
    }
    snprintf(out, outSize, "/tmp/xde-de.sock");
}

void XdeIpc_GetConfigPath(char* out, size_t outSize) {
    if (!out || outSize == 0) {
        return;
    }
    const char* envCfg = getenv("XDE_SETTINGS_CONF");
    if (envCfg && envCfg[0]) {
        snprintf(out, outSize, "%s", envCfg);
        return;
    }
    const char* xdgCfg = getenv("XDG_CONFIG_HOME");
    if (xdgCfg && xdgCfg[0]) {
        snprintf(out, outSize, "%s/xde/settings.conf", xdgCfg);
        return;
    }
    const char* home = getenv("HOME");
    if (home && home[0]) {
        snprintf(out, outSize, "%s/.config/xde/settings.conf", home);
        return;
    }
    snprintf(out, outSize, "/tmp/xde-settings.conf");
}

bool XdeIpc_GetPreferredTerminal(char* out, size_t outSize) {
    if (!out || !outSize) {
        return false;
    }
    out[0] = '\0';
    const char* config = getenv("XDG_CONFIG_HOME");
    const char* userHome = getenv("HOME");
    char path[640];
    if (config && *config) {
        snprintf(path, sizeof(path), "%s/xde/defaults.conf", config);
    } else if (userHome && *userHome) {
        snprintf(path, sizeof(path), "%s/.config/xde/defaults.conf", userHome);
    } else {
        return false;
    }
    FILE* file = fopen(path, "r");
    if (!file) {
        return false;
    }
    char line[192];
    while (fgets(line, sizeof(line), file)) {
        if (strncmp(line, "terminal=", 9) == 0) {
            char* value = line + 9;
            size_t length = strcspn(value, "\r\n");
            if (length && length < outSize) {
                memcpy(out, value, length);
                out[length] = '\0';
            }
            break;
        }
    }
    fclose(file);
    return out[0] != '\0';
}

static int XdeIpc_ClampInt(int v, int lo, int hi) {
    if (v < lo) {
        return lo;
    }
    if (v > hi) {
        return hi;
    }
    return v;
}

void XdeIpc_EncodeStr(const char* src, char* dst, size_t dstSize) {
    if (!dst || dstSize == 0) {
        return;
    }
    if (!src) {
        dst[0] = '\0';
        return;
    }
    size_t j = 0;
    for (size_t i = 0; src[i] != '\0' && j + 1 < dstSize; i++) {
        unsigned char ch = (unsigned char)src[i];
        if (ch <= ' ' || ch == '%' || ch == '=') {
            if (j + 3 >= dstSize) {
                break;
            }
            static const char hex[] = "0123456789ABCDEF";
            dst[j++] = '%';
            dst[j++] = hex[(ch >> 4) & 0x0F];
            dst[j++] = hex[ch & 0x0F];
        } else {
            dst[j++] = (char)ch;
        }
    }
    dst[j] = '\0';
}

static int XdeIpc_HexVal(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'A' && c <= 'F') {
        return 10 + (c - 'A');
    }
    if (c >= 'a' && c <= 'f') {
        return 10 + (c - 'a');
    }
    return -1;
}

void XdeIpc_DecodeStr(const char* src, char* dst, size_t dstSize) {
    if (!dst || dstSize == 0) {
        return;
    }
    if (!src) {
        dst[0] = '\0';
        return;
    }
    size_t j = 0;
    for (size_t i = 0; src[i] != '\0' && j + 1 < dstSize; i++) {
        if (src[i] == '%' && src[i + 1] != '\0' && src[i + 2] != '\0') {
            int hi = XdeIpc_HexVal(src[i + 1]);
            int lo = XdeIpc_HexVal(src[i + 2]);
            if (hi >= 0 && lo >= 0) {
                dst[j++] = (char)((hi << 4) | lo);
                i += 2;
                continue;
            }
        }
        dst[j++] = src[i];
    }
    dst[j] = '\0';
}

void XdeIpc_GetAccentRgb(int accentIdx, unsigned char* r, unsigned char* g, unsigned char* b) {
    static const unsigned char palette[XDE_ACCENT_COUNT][3] = {
        [XDE_ACCENT_TEAL] = {0, 128, 128},
        [XDE_ACCENT_BLUE] = {0, 122, 255},
        [XDE_ACCENT_INDIGO] = {88, 86, 214},
        [XDE_ACCENT_PURPLE] = {175, 82, 222},
        [XDE_ACCENT_ROSE] = {255, 55, 95},
        [XDE_ACCENT_ORANGE] = {255, 149, 0},
        [XDE_ACCENT_GREEN] = {52, 199, 89},
    };
    int idx = XdeIpc_ClampInt(accentIdx, 0, XDE_ACCENT_COUNT - 1);
    if (r) {
        *r = palette[idx][0];
    }
    if (g) {
        *g = palette[idx][1];
    }
    if (b) {
        *b = palette[idx][2];
    }
}

void XdeIpc_SanitizeState(XdeSettingsState* state) {
    if (!state) {
        return;
    }
    state->accentColor = XdeIpc_ClampInt(state->accentColor, 0, XDE_ACCENT_COUNT - 1);
    state->panelbarPosition = XdeIpc_ClampInt(state->panelbarPosition, XDE_PANELBAR_POS_BOTTOM, XDE_PANELBAR_POS_TOP);
    state->panelbarMaxMode = XdeIpc_ClampInt(state->panelbarMaxMode, XDE_PANELBAR_MAX_STAY, XDE_PANELBAR_MAX_HIDE);
    state->panelbarHeight = XdeIpc_ClampInt(state->panelbarHeight, 32, 56);
    state->panelbarTitleMode =
        XdeIpc_ClampInt(state->panelbarTitleMode, XDE_PANELBAR_TITLES_ACTIVE, XDE_PANELBAR_TITLES_ICONS);
    state->notifTimeoutMs = XdeIpc_ClampInt(state->notifTimeoutMs, 2000, 30000);
    state->desktopIconSize = XdeIpc_ClampInt(state->desktopIconSize, 0, 2);
    state->wallpaperMode = XdeIpc_ClampInt(state->wallpaperMode, 0, XDE_WP_COUNT - 1);
    state->wallpaperFit = XdeIpc_ClampInt(state->wallpaperFit, 0, XDE_WPFIT_COUNT - 1);
    state->windowButtonPos = XdeIpc_ClampInt(state->windowButtonPos, 0, 1);
    state->cursorSize = XdeIpc_ClampInt(state->cursorSize, 16, 48);
    state->fontSize = XdeIpc_ClampInt(state->fontSize, 10, 20);
    if (!state->iconTheme[0]) {
        snprintf(state->iconTheme, sizeof(state->iconTheme), "Adwaita");
    }
    if (!state->cursorTheme[0]) {
        snprintf(state->cursorTheme, sizeof(state->cursorTheme), "Adwaita");
    }
    if (!state->fontName[0]) {
        snprintf(state->fontName, sizeof(state->fontName), "Google Sans");
    }
}

static int XdeIpc_FormatStateMsg(char* out, size_t outSize, const XdeSettingsState* state) {
    char wpEnc[sizeof(state->wallpaperPath) * 3];
    char iconEnc[sizeof(state->iconTheme) * 3];
    char cursorEnc[sizeof(state->cursorTheme) * 3];
    char fontEnc[sizeof(state->fontName) * 3];
    XdeIpc_EncodeStr(state->wallpaperPath, wpEnc, sizeof(wpEnc));
    XdeIpc_EncodeStr(state->iconTheme, iconEnc, sizeof(iconEnc));
    XdeIpc_EncodeStr(state->cursorTheme, cursorEnc, sizeof(cursorEnc));
    XdeIpc_EncodeStr(state->fontName, fontEnc, sizeof(fontEnc));
    return snprintf(out, outSize,
                    "STATE dark=%d accent=%d panelbar=%d full=%d pos=%d maxmode=%d height=%d titles=%d date=%d "
                    "dnd=%d notifms=%d deskicons=%d deskclick=%d desksize=%d deskhidden=%d wpmode=%d wpfit=%d "
                    "wppath=%s winbtns=%d winsnap=%d hc=%d rtrans=%d glass=%d clock24=%d icon=%s cursor=%s csize=%d font=%s "
                    "fsize=%d\n",
                    state->darkTheme ? 1 : 0, state->accentColor, state->panelbarVisible ? 1 : 0,
                    state->panelbarFullWidth ? 1 : 0, state->panelbarPosition, state->panelbarMaxMode,
                    state->panelbarHeight, state->panelbarTitleMode, state->panelbarShowDate ? 1 : 0,
                    state->notificationsDnd ? 1 : 0, state->notifTimeoutMs, state->desktopIcons ? 1 : 0,
                    state->desktopSingleClick ? 1 : 0, state->desktopIconSize, state->desktopShowHidden ? 1 : 0,
                    state->wallpaperMode, state->wallpaperFit, wpEnc[0] ? wpEnc : "-", state->windowButtonPos,
                    state->windowSnap ? 1 : 0, state->highContrast ? 1 : 0, state->reduceTransparency ? 1 : 0,
                    state->transparentPanel, state->clock24h ? 1 : 0, iconEnc, cursorEnc, state->cursorSize, fontEnc, state->fontSize);
}

static void XdeIpc_ParseStateLine(const char* lineStart, XdeSettingsState* st) {
    XdeIpc_DefaultState(st);
    char copy[XDE_IPC_BUF_SIZE];
    snprintf(copy, sizeof(copy), "%s", lineStart);
    char* savePtr = NULL;
    char* tok = strtok_r(copy, " \t", &savePtr);
    if (!tok || strcmp(tok, "STATE") != 0) {
        return;
    }
    while ((tok = strtok_r(NULL, " \t", &savePtr)) != NULL) {
        char* eq = strchr(tok, '=');
        if (!eq) {
            continue;
        }
        *eq = '\0';
        const char* k = tok;
        const char* v = eq + 1;
        int iv = atoi(v);
        if (strcmp(k, "dark") == 0) {
            st->darkTheme = (iv != 0);
        } else if (strcmp(k, "accent") == 0) {
            st->accentColor = iv;
        } else if (strcmp(k, "panelbar") == 0) {
            st->panelbarVisible = (iv != 0);
        } else if (strcmp(k, "full") == 0) {
            st->panelbarFullWidth = (iv != 0);
        } else if (strcmp(k, "pos") == 0) {
            st->panelbarPosition = iv;
        } else if (strcmp(k, "maxmode") == 0) {
            st->panelbarMaxMode = iv;
        } else if (strcmp(k, "height") == 0) {
            st->panelbarHeight = iv;
        } else if (strcmp(k, "titles") == 0) {
            st->panelbarTitleMode = iv;
        } else if (strcmp(k, "date") == 0) {
            st->panelbarShowDate = (iv != 0);
        } else if (strcmp(k, "dnd") == 0) {
            st->notificationsDnd = (iv != 0);
        } else if (strcmp(k, "notifms") == 0) {
            st->notifTimeoutMs = iv;
        } else if (strcmp(k, "deskicons") == 0) {
            st->desktopIcons = (iv != 0);
        } else if (strcmp(k, "deskclick") == 0) {
            st->desktopSingleClick = (iv != 0);
        } else if (strcmp(k, "desksize") == 0) {
            st->desktopIconSize = iv;
        } else if (strcmp(k, "deskhidden") == 0) {
            st->desktopShowHidden = (iv != 0);
        } else if (strcmp(k, "wpmode") == 0) {
            st->wallpaperMode = iv;
        } else if (strcmp(k, "wpfit") == 0) {
            st->wallpaperFit = iv;
        } else if (strcmp(k, "wppath") == 0) {
            if (strcmp(v, "-") == 0) {
                st->wallpaperPath[0] = '\0';
            } else {
                XdeIpc_DecodeStr(v, st->wallpaperPath, sizeof(st->wallpaperPath));
            }
        } else if (strcmp(k, "winbtns") == 0) {
            st->windowButtonPos = iv;
        } else if (strcmp(k, "winsnap") == 0) {
            st->windowSnap = (iv != 0);
        } else if (strcmp(k, "hc") == 0) {
            st->highContrast = (iv != 0);
        } else if (strcmp(k, "glass") == 0) {
            st->transparentPanel = iv != 0;
        } else if (strcmp(k, "rtrans") == 0) {
            st->reduceTransparency = (iv != 0);
        } else if (strcmp(k, "clock24") == 0) {
            st->clock24h = (iv != 0);
        } else if (strcmp(k, "icon") == 0) {
            XdeIpc_DecodeStr(v, st->iconTheme, sizeof(st->iconTheme));
        } else if (strcmp(k, "cursor") == 0) {
            XdeIpc_DecodeStr(v, st->cursorTheme, sizeof(st->cursorTheme));
        } else if (strcmp(k, "csize") == 0) {
            st->cursorSize = iv;
        } else if (strcmp(k, "font") == 0) {
            XdeIpc_DecodeStr(v, st->fontName, sizeof(st->fontName));
        } else if (strcmp(k, "fsize") == 0) {
            st->fontSize = iv;
        }
    }
    XdeIpc_SanitizeState(st);
}

void XdeIpc_DefaultState(XdeSettingsState* state) {
    if (!state) {
        return;
    }
    memset(state, 0, sizeof(*state));
    state->darkTheme = false;
    state->accentColor = XDE_ACCENT_TEAL;
    state->panelbarVisible = true;
    state->panelbarFullWidth = false;
    state->panelbarPosition = XDE_PANELBAR_POS_BOTTOM;
    state->panelbarMaxMode = XDE_PANELBAR_MAX_STAY;
    state->panelbarHeight = 40;
    state->panelbarTitleMode = XDE_PANELBAR_TITLES_ACTIVE;
    state->panelbarShowDate = true;
    state->notificationsDnd = false;
    state->notifTimeoutMs = 5000;
    state->desktopIcons = true;
    state->desktopSingleClick = false;
    state->desktopIconSize = 1;
    state->desktopShowHidden = false;
    state->wallpaperMode = XDE_WP_DEFAULT;
    state->wallpaperFit = XDE_WPFIT_FILL;
    state->wallpaperPath[0] = '\0';
    state->windowButtonPos = 0;
    state->windowSnap = true;
    state->highContrast = false;
    state->reduceTransparency = false;
    state->clock24h = true;
    snprintf(state->iconTheme, sizeof(state->iconTheme), "Adwaita");
    snprintf(state->cursorTheme, sizeof(state->cursorTheme), "Adwaita");
    state->cursorSize = 24;
    snprintf(state->fontName, sizeof(state->fontName), "Google Sans");
    state->fontSize = 13;
}

static void XdeIpc_TrimNewlines(char* s) {
    size_t len = strlen(s);
    while (len > 0 && (s[len - 1] == '\n' || s[len - 1] == '\r')) {
        s[--len] = '\0';
    }
}

bool XdeIpc_LoadState(XdeSettingsState* state) {
    if (!state) {
        return false;
    }
    XdeIpc_DefaultState(state);

    char path[512];
    XdeIpc_GetConfigPath(path, sizeof(path));
    FILE* fp = fopen(path, "r");
    if (!fp) {
        return false;
    }

    char line[512];
    while (fgets(line, sizeof(line), fp)) {
        XdeIpc_TrimNewlines(line);
        int val = 0;
        if (sscanf(line, "dark_theme=%d", &val) == 1) {
            state->darkTheme = (val != 0);
        } else if (sscanf(line, "accent_color=%d", &val) == 1) {
            state->accentColor = val;
        } else if (sscanf(line, "panelbar_visible=%d", &val) == 1) {
            state->panelbarVisible = (val != 0);
        } else if (sscanf(line, "panelbar_full_width=%d", &val) == 1) {
            state->panelbarFullWidth = (val != 0);
        } else if (sscanf(line, "panelbar_position=%d", &val) == 1) {
            state->panelbarPosition = val;
        } else if (sscanf(line, "panelbar_max_mode=%d", &val) == 1) {
            state->panelbarMaxMode = val;
        } else if (sscanf(line, "panelbar_height=%d", &val) == 1) {
            state->panelbarHeight = val;
        } else if (sscanf(line, "panelbar_title_mode=%d", &val) == 1) {
            state->panelbarTitleMode = val;
        } else if (sscanf(line, "panelbar_show_date=%d", &val) == 1) {
            state->panelbarShowDate = (val != 0);
        } else if (sscanf(line, "notifications_dnd=%d", &val) == 1) {
            state->notificationsDnd = (val != 0);
        } else if (sscanf(line, "notif_timeout_ms=%d", &val) == 1) {
            state->notifTimeoutMs = val;
        } else if (sscanf(line, "desktop_icons=%d", &val) == 1) {
            state->desktopIcons = (val != 0);
        } else if (sscanf(line, "desktop_single_click=%d", &val) == 1) {
            state->desktopSingleClick = (val != 0);
        } else if (sscanf(line, "desktop_icon_size=%d", &val) == 1) {
            state->desktopIconSize = val;
        } else if (sscanf(line, "desktop_show_hidden=%d", &val) == 1) {
            state->desktopShowHidden = (val != 0);
        } else if (sscanf(line, "wallpaper_mode=%d", &val) == 1) {
            state->wallpaperMode = val;
        } else if (sscanf(line, "wallpaper_fit=%d", &val) == 1) {
            state->wallpaperFit = val;
        } else if (strncmp(line, "wallpaper_path=", 15) == 0) {
            snprintf(state->wallpaperPath, sizeof(state->wallpaperPath), "%s", line + 15);
        } else if (sscanf(line, "window_button_pos=%d", &val) == 1) {
            state->windowButtonPos = val;
        } else if (sscanf(line, "window_snap=%d", &val) == 1) {
            state->windowSnap = (val != 0);
        } else if (sscanf(line, "high_contrast=%d", &val) == 1) {
            state->highContrast = (val != 0);
        } else if (sscanf(line, "transparent_panel=%d", &val) == 1) {
            state->transparentPanel = val != 0;
        } else if (sscanf(line, "reduce_transparency=%d", &val) == 1) {
            state->reduceTransparency = (val != 0);
        } else if (sscanf(line, "clock_24h=%d", &val) == 1) {
            state->clock24h = (val != 0);
        } else if (strncmp(line, "icon_theme=", 11) == 0) {
            snprintf(state->iconTheme, sizeof(state->iconTheme), "%s", line + 11);
        } else if (strncmp(line, "cursor_theme=", 13) == 0) {
            snprintf(state->cursorTheme, sizeof(state->cursorTheme), "%s", line + 13);
        } else if (sscanf(line, "cursor_size=%d", &val) == 1) {
            state->cursorSize = val;
        } else if (strncmp(line, "font_name=", 10) == 0) {
            snprintf(state->fontName, sizeof(state->fontName), "%s", line + 10);
        } else if (sscanf(line, "font_size=%d", &val) == 1) {
            state->fontSize = val;
        }
    }
    fclose(fp);
    XdeIpc_SanitizeState(state);
    return true;
}

bool XdeIpc_SaveState(const XdeSettingsState* state) {
    if (!state) {
        return false;
    }

    XdeSettingsState clean = *state;
    XdeIpc_SanitizeState(&clean);

    char path[512];
    XdeIpc_GetConfigPath(path, sizeof(path));
    XdeIpc_EnsureParentDir(path);

    char tmpPath[540];
    FILE* fp = XdeAtomicFile_Open(path, tmpPath, sizeof(tmpPath));
    if (!fp) {
        return false;
    }
    fprintf(fp,
            "dark_theme=%d\naccent_color=%d\npanelbar_visible=%d\npanelbar_full_width=%d\npanelbar_position=%d\n"
            "panelbar_max_mode=%d\npanelbar_height=%d\npanelbar_title_mode=%d\npanelbar_show_date=%d\n"
            "notifications_dnd=%d\nnotif_timeout_ms=%d\ndesktop_icons=%d\ndesktop_single_click=%d\n"
            "desktop_icon_size=%d\ndesktop_show_hidden=%d\nwallpaper_mode=%d\nwallpaper_fit=%d\n"
            "wallpaper_path=%s\nwindow_button_pos=%d\nwindow_snap=%d\nhigh_contrast=%d\n"
            "transparent_panel=%d\nreduce_transparency=%d\nclock_24h=%d\nicon_theme=%s\ncursor_theme=%s\ncursor_size=%d\n"
            "font_name=%s\nfont_size=%d\n",
            clean.darkTheme ? 1 : 0, clean.accentColor, clean.panelbarVisible ? 1 : 0,
            clean.panelbarFullWidth ? 1 : 0, clean.panelbarPosition, clean.panelbarMaxMode, clean.panelbarHeight,
            clean.panelbarTitleMode, clean.panelbarShowDate ? 1 : 0, clean.notificationsDnd ? 1 : 0,
            clean.notifTimeoutMs, clean.desktopIcons ? 1 : 0, clean.desktopSingleClick ? 1 : 0, clean.desktopIconSize,
            clean.desktopShowHidden ? 1 : 0, clean.wallpaperMode, clean.wallpaperFit, clean.wallpaperPath,
            clean.windowButtonPos, clean.windowSnap ? 1 : 0, clean.highContrast ? 1 : 0,
            clean.transparentPanel, clean.reduceTransparency ? 1 : 0, clean.clock24h ? 1 : 0, clean.iconTheme, clean.cursorTheme,
            clean.cursorSize, clean.fontName, clean.fontSize);
    return XdeAtomicFile_Commit(fp, tmpPath, path, true);
}

static bool XdeIpc_WriteAllNonBlocking(int fd, const char* data, size_t len) {
    if (fd < 0 || !data || len == 0) {
        return false;
    }
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = send(fd, data + sent, len - sent, MSG_NOSIGNAL);
        if (n > 0) {
            sent += (size_t)n;
        } else if (n < 0 && errno == EINTR) {
            continue;
        } else {
            return false;
        }
    }
    return true;
}

bool XdeIpcServer_Init(XdeIpcServer* s) {
    if (!s) {
        return false;
    }
    memset(s, 0, sizeof(*s));
    s->serverFd = -1;
    for (int i = 0; i < XDE_IPC_MAX_CLIENTS; i++) {
        s->clientFds[i] = -1;
    }

    XdeIpc_GetSocketPath(s->socketPath, sizeof(s->socketPath));
    unlink(s->socketPath);

    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) {
        return false;
    }
    XdeIpc_SetNonBlocking(fd);

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", s->socketPath);

    if (bind(fd, (struct sockaddr*)&addr, sizeof(addr)) < 0 || listen(fd, XDE_IPC_MAX_CLIENTS) < 0) {
        close(fd);
        return false;
    }

    s->serverFd = fd;
    return true;
}

void XdeIpcServer_Destroy(XdeIpcServer* s) {
    if (!s) {
        return;
    }
    for (int i = 0; i < XDE_IPC_MAX_CLIENTS; i++) {
        if (s->clientFds[i] >= 0) {
            close(s->clientFds[i]);
            s->clientFds[i] = -1;
        }
        s->clientBufLens[i] = 0;
    }
    if (s->serverFd >= 0) {
        close(s->serverFd);
        s->serverFd = -1;
        if (s->socketPath[0]) {
            unlink(s->socketPath);
        }
    }
}

void XdeIpcServer_Accept(XdeIpcServer* s, const XdeSettingsState* state) {
    if (!s || s->serverFd < 0) {
        return;
    }

    while (1) {
        int cfd = accept(s->serverFd, NULL, NULL);
        if (cfd < 0) {
            break;
        }
        XdeIpc_SetNonBlocking(cfd);

        int slot = -1;
        for (int i = 0; i < XDE_IPC_MAX_CLIENTS; i++) {
            if (s->clientFds[i] < 0) {
                slot = i;
                break;
            }
        }
        if (slot < 0) {
            close(cfd);
            continue;
        }

        s->clientFds[slot] = cfd;
        s->clientBufLens[slot] = 0;
        if (state) {
            char msg[XDE_IPC_BUF_SIZE];
            int len = XdeIpc_FormatStateMsg(msg, sizeof(msg), state);
            if (len > 0) {
                XdeIpc_WriteAllNonBlocking(cfd, msg, (size_t)len);
            }
        }
    }
}

void XdeIpcServer_Poll(XdeIpcServer* s, XdeIpcServerMsgFn onLine, void* userdata) {
    if (!s) {
        return;
    }

    for (int i = 0; i < XDE_IPC_MAX_CLIENTS; i++) {
        int fd = s->clientFds[i];
        if (fd < 0) {
            continue;
        }

        char tmp[512];
        while (1) {
            ssize_t n = recv(fd, tmp, sizeof(tmp) - 1, 0);
            if (n < 0) {
                if (errno == EAGAIN || errno == EWOULDBLOCK) {
                    break;
                }
                close(fd);
                s->clientFds[i] = -1;
                s->clientBufLens[i] = 0;
                break;
            }
            if (n == 0) {
                close(fd);
                s->clientFds[i] = -1;
                s->clientBufLens[i] = 0;
                break;
            }

            for (ssize_t offset = 0; offset < n && s->clientFds[i] == fd; ++offset) {
                char* line = s->clientBufs[i];
                if (XdeLineBuffer_Push(line, XDE_IPC_BUF_SIZE, &s->clientBufLens[i], tmp[offset]) && onLine) {
                    onLine(fd, line, userdata);
                }
            }
        }
    }
}

void XdeIpcServer_BroadcastLine(XdeIpcServer* s, const char* line, int skipFd) {
    if (!s || !line) {
        return;
    }
    size_t len = strlen(line);
    for (int i = 0; i < XDE_IPC_MAX_CLIENTS; i++) {
        int fd = s->clientFds[i];
        if (fd < 0 || fd == skipFd) {
            continue;
        }
        if (!XdeIpc_WriteAllNonBlocking(fd, line, len)) {
            if (errno == EPIPE || errno == ECONNRESET) {
                close(fd);
                s->clientFds[i] = -1;
                s->clientBufLens[i] = 0;
            }
        }
    }
}

bool XdeIpcServer_SendTo(XdeIpcServer* s, int clientFd, const char* line) {
    if (!s || clientFd < 0 || !line) {
        return false;
    }
    for (int i = 0; i < XDE_IPC_MAX_CLIENTS; i++) {
        if (s->clientFds[i] == clientFd) {
            if (XdeIpc_WriteAllNonBlocking(clientFd, line, strlen(line))) {
                return true;
            }
            if (errno == EPIPE || errno == ECONNRESET) {
                close(clientFd);
                s->clientFds[i] = -1;
                s->clientBufLens[i] = 0;
            }
            return false;
        }
    }
    return false;
}

void XdeIpcServer_BroadcastState(XdeIpcServer* s, const XdeSettingsState* state) {
    if (!s || !state) {
        return;
    }
    char msg[XDE_IPC_BUF_SIZE];
    int len = XdeIpc_FormatStateMsg(msg, sizeof(msg), state);
    if (len > 0) {
        XdeIpcServer_BroadcastLine(s, msg, -1);
    }
}

void XdeIpcClient_Init(XdeIpcClient* c) {
    if (!c) {
        return;
    }
    memset(c, 0, sizeof(*c));
    c->fd = -1;
    XdeIpc_GetSocketPath(c->socketPath, sizeof(c->socketPath));
}

void XdeIpcClient_Destroy(XdeIpcClient* c) {
    if (!c) {
        return;
    }
    if (c->fd >= 0) {
        close(c->fd);
        c->fd = -1;
    }
    c->bufLen = 0;
}

bool XdeIpcClient_EnsureConnected(XdeIpcClient* c) {
    if (!c) {
        return false;
    }
    if (c->fd >= 0) {
        return true;
    }

    unsigned long long now = XdeIpc_NowMs();
    if (c->lastConnectAttemptMs != 0 && (now - c->lastConnectAttemptMs) < 400ULL) {
        return false;
    }
    c->lastConnectAttemptMs = now;

    if (!c->socketPath[0]) {
        XdeIpc_GetSocketPath(c->socketPath, sizeof(c->socketPath));
    }

    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) {
        return false;
    }

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", c->socketPath);

    if (connect(fd, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
        close(fd);
        return false;
    }

    XdeIpc_SetNonBlocking(fd);
    c->fd = fd;
    c->bufLen = 0;
    return true;
}

bool XdeIpcClient_SendLine(XdeIpcClient* c, const char* line) {
    if (!c || !line) {
        return false;
    }
    if (!XdeIpcClient_EnsureConnected(c)) {
        return false;
    }

    if (XdeIpc_WriteAllNonBlocking(c->fd, line, strlen(line))) {
        return true;
    }

    close(c->fd);
    c->fd = -1;
    c->bufLen = 0;
    c->lastConnectAttemptMs = 0;

    if (!XdeIpcClient_EnsureConnected(c)) {
        return false;
    }
    if (XdeIpc_WriteAllNonBlocking(c->fd, line, strlen(line))) {
        return true;
    }
    XdeIpcClient_Destroy(c);
    return false;
}

bool XdeIpcClient_PollEx(XdeIpcClient* c, XdeIpcStateFn onState, XdeIpcAudioFn onAudio, XdeIpcClientLineFn onLine,
                         void* userdata) {
    if (!c) {
        return false;
    }
    if (!XdeIpcClient_EnsureConnected(c)) {
        return false;
    }

    bool anyMsg = false;
    char tmp[512];
    while (c->fd >= 0) {
        ssize_t n = recv(c->fd, tmp, sizeof(tmp) - 1, 0);
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                break;
            }
            close(c->fd);
            c->fd = -1;
            c->bufLen = 0;
            break;
        }
        if (n == 0) {
            close(c->fd);
            c->fd = -1;
            c->bufLen = 0;
            break;
        }

        const char* lineStart = c->buf;
        for (ssize_t offset = 0; offset < n && c->fd >= 0; ++offset) {
            if (!XdeLineBuffer_Push(c->buf, XDE_IPC_BUF_SIZE, &c->bufLen, tmp[offset])) {
                continue;
            }
            int pct = -1, muted = 0;
            if (strncmp(lineStart, "STATE ", 6) == 0) {
                anyMsg = true;
                if (onState) {
                    XdeSettingsState st;
                    XdeIpc_ParseStateLine(lineStart, &st);
                    onState(&st, userdata);
                }
            } else if (sscanf(lineStart, "AUDIO pct=%d muted=%d", &pct, &muted) == 2) {
                anyMsg = true;
                if (onAudio) {
                    onAudio(pct, muted != 0, userdata);
                }
            } else if (lineStart[0] != '\0' && onLine) {
                anyMsg = true;
                onLine(lineStart, userdata);
            }
        }
    }

    return anyMsg;
}

bool XdeIpcClient_Poll(XdeIpcClient* c, XdeIpcStateFn onState, XdeIpcAudioFn onAudio, void* userdata) {
    return XdeIpcClient_PollEx(c, onState, onAudio, NULL, userdata);
}
