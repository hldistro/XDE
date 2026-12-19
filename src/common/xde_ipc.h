#ifndef XDE_COMMON_IPC_H
#define XDE_COMMON_IPC_H

#include <stdbool.h>
#include <stddef.h>

/* Root flag enables the effect; panel windows opt in with the same CARDINAL flag. */
#define XDE_PANEL_GLASS_ATOM "_XDE_PANEL_GLASS"
#define XDE_REDUCE_TRANSPARENCY_ATOM "_XDE_REDUCE_TRANSPARENCY"

static inline int XdePanelbar_SideMargin(int displayWidth) {
    return (int)(displayWidth * 0.02f);
}

#define XDE_IPC_MAX_CLIENTS 16
#define XDE_IPC_BUF_SIZE 2048

typedef enum {
    XDE_PANELBAR_POS_BOTTOM = 0,
    XDE_PANELBAR_POS_TOP = 1,
} XdePanelbarPosition;

typedef enum {
    XDE_PANELBAR_MAX_STAY = 0,
    XDE_PANELBAR_MAX_EXPAND = 1,
    XDE_PANELBAR_MAX_HIDE = 2,
} XdePanelbarMaxMode;

typedef enum {
    XDE_PANELBAR_TITLES_ACTIVE = 0,
    XDE_PANELBAR_TITLES_ALWAYS = 1,
    XDE_PANELBAR_TITLES_ICONS = 2,
} XdePanelbarTitleMode;

typedef enum {
    XDE_ACCENT_TEAL = 0,
    XDE_ACCENT_BLUE = 1,
    XDE_ACCENT_INDIGO = 2,
    XDE_ACCENT_PURPLE = 3,
    XDE_ACCENT_ROSE = 4,
    XDE_ACCENT_ORANGE = 5,
    XDE_ACCENT_GREEN = 6,
    XDE_ACCENT_COUNT = 7,
} XdeAccentPreset;

typedef enum {
    XDE_WP_DEFAULT = 0,
    XDE_WP_OCEAN = 1,
    XDE_WP_SUNSET = 2,
    XDE_WP_FOREST = 3,
    XDE_WP_MINIMAL = 4,
    XDE_WP_IMAGE = 5,
    XDE_WP_COUNT = 6,
} XdeWallpaperMode;

typedef enum {
    XDE_WPFIT_FILL = 0,
    XDE_WPFIT_FIT = 1,
    XDE_WPFIT_CENTER = 2,
    XDE_WPFIT_STRETCH = 3,
    XDE_WPFIT_COUNT = 4,
} XdeWallpaperFit;

typedef struct {
    bool darkTheme;
    int accentColor;
    bool panelbarVisible;
    bool panelbarFullWidth;
    int panelbarPosition;
    int panelbarMaxMode;
    int panelbarHeight;
    int panelbarTitleMode;
    bool panelbarShowDate;
    bool notificationsDnd;
    int notifTimeoutMs;
    bool desktopIcons;
    bool desktopSingleClick;
    int desktopIconSize;
    bool desktopShowHidden;
    int wallpaperMode;
    int wallpaperFit;
    char wallpaperPath[256];
    int windowButtonPos;
    bool windowSnap;
    bool highContrast;
    bool reduceTransparency;
    bool transparentPanel;
    bool clock24h;
    char iconTheme[64];
    char cursorTheme[64];
    int cursorSize;
    char fontName[64];
    int fontSize;
} XdeSettingsState;

typedef struct {
    int serverFd;
    int clientFds[XDE_IPC_MAX_CLIENTS];
    char clientBufs[XDE_IPC_MAX_CLIENTS][XDE_IPC_BUF_SIZE];
    int clientBufLens[XDE_IPC_MAX_CLIENTS];
    char socketPath[256];
} XdeIpcServer;

typedef struct {
    int fd;
    char buf[XDE_IPC_BUF_SIZE];
    int bufLen;
    char socketPath[256];
    unsigned long long lastConnectAttemptMs;
} XdeIpcClient;

typedef void (*XdeIpcServerMsgFn)(int clientFd, const char* line, void* userdata);
typedef void (*XdeIpcStateFn)(const XdeSettingsState* state, void* userdata);
typedef void (*XdeIpcAudioFn)(int pct, bool muted, void* userdata);
typedef void (*XdeIpcClientLineFn)(const char* line, void* userdata);

void XdeIpc_GetSocketPath(char* out, size_t outSize);
void XdeIpc_GetConfigPath(char* out, size_t outSize);
bool XdeIpc_GetPreferredTerminal(char* out, size_t outSize);

void XdeIpc_DefaultState(XdeSettingsState* state);
bool XdeIpc_LoadState(XdeSettingsState* state);
bool XdeIpc_SaveState(const XdeSettingsState* state);
void XdeIpc_SanitizeState(XdeSettingsState* state);

void XdeIpc_EncodeStr(const char* src, char* dst, size_t dstSize);
void XdeIpc_DecodeStr(const char* src, char* dst, size_t dstSize);
void XdeIpc_GetAccentRgb(int accentIdx, unsigned char* r, unsigned char* g, unsigned char* b);

bool XdeIpcServer_Init(XdeIpcServer* s);
void XdeIpcServer_Destroy(XdeIpcServer* s);
void XdeIpcServer_Accept(XdeIpcServer* s, const XdeSettingsState* state);
void XdeIpcServer_Poll(XdeIpcServer* s, XdeIpcServerMsgFn onLine, void* userdata);
void XdeIpcServer_BroadcastState(XdeIpcServer* s, const XdeSettingsState* state);
void XdeIpcServer_BroadcastLine(XdeIpcServer* s, const char* line, int skipFd);
bool XdeIpcServer_SendTo(XdeIpcServer* s, int clientFd, const char* line);

void XdeIpcClient_Init(XdeIpcClient* c);
void XdeIpcClient_Destroy(XdeIpcClient* c);
bool XdeIpcClient_EnsureConnected(XdeIpcClient* c);
bool XdeIpcClient_SendLine(XdeIpcClient* c, const char* line);
bool XdeIpcClient_Poll(XdeIpcClient* c, XdeIpcStateFn onState, XdeIpcAudioFn onAudio, void* userdata);
bool XdeIpcClient_PollEx(XdeIpcClient* c, XdeIpcStateFn onState, XdeIpcAudioFn onAudio, XdeIpcClientLineFn onLine,
                         void* userdata);

#endif
