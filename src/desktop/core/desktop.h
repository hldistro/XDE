#ifndef DESKTOP_CORE_H
#define DESKTOP_CORE_H

#include "../../common/xde_ipc.h"
#include "../../common/xde_widget_ipc.h"
#include "../config.h"
#include <stdbool.h>
#include <stdint.h>
#include <sys/types.h>
#include <xcb/xcb.h>
#include <xcb/xcb_cursor.h>
#include <xcb/xcb_ewmh.h>
#include <xcb/xcb_keysyms.h>

typedef struct {
    int16_t x;
    int16_t y;
    uint16_t width;
    uint16_t height;
} DesktopRect;

typedef struct DesktopClient {
    xcb_window_t window;           /* X11 window ID of the client */
    xcb_window_t frame;            /* Decoration frame window (XCB_NONE if undecorated) */
    DesktopRect rect;              /* Current window geometry */
    DesktopRect savedRect;         /* Geometry before floating/resize */
    bool floating;                 /* Whether the client is floating */
    bool fullscreen;               /* Whether the client is fullscreen */
    bool maximized;                /* Whether the client is maximized */
    bool maxHorz;                  /* Maximized horizontally only */
    bool maxVert;                  /* Maximized vertically only */
    bool shaded;                   /* Window shaded (rolled up) */
    bool minimized;                /* Window minimized */
    bool hiddenByShowDesktop;      /* Hidden by show-desktop mode */
    uint32_t decorations;          /* Decoration and interaction flags */
    bool mapped;                   /* Currently mapped on screen */
    bool userPositioned;           /* User-positioned (vs auto-placed) */
    int hoverButton;               /* Button under cursor during drag */
    int ignoreUnmap;               /* Suppress unmap handling countdown */
    uint64_t mappedAtMs;           /* Timestamp when window was mapped */
    uint64_t focusSeq;             /* Focus sequence number */
    char title[256];               /* Window title (UTF-8) */
    char resClass[64];             /* WM_CLASS resource class */
    void* iconSurface;             /* Cairo surface for window icon */
    struct DesktopClient* prev;    /* Previous client in focus list */
    struct DesktopClient* next;    /* Next client in focus list */
} DesktopClient;

typedef enum { DESKTOP_DRAG_NONE = 0, DESKTOP_DRAG_MOVE, DESKTOP_DRAG_RESIZE } DesktopDragMode;

typedef enum {
    DESKTOP_RESIZE_NONE = 0,
    DESKTOP_RESIZE_LEFT = 1 << 0,
    DESKTOP_RESIZE_RIGHT = 1 << 1,
    DESKTOP_RESIZE_BOTTOM = 1 << 2,
    DESKTOP_RESIZE_TOP = 1 << 3
} DesktopResizeEdge;

typedef struct {
    DesktopDragMode mode;
    DesktopClient* client;
    int16_t startX;
    int16_t startY;
    DesktopRect origRect;
    uint32_t resizeEdges;
} DesktopDragState;

typedef struct {
    xcb_connection_t* conn;        /* XCB connection to the X server */
    xcb_screen_t* screen;          /* Current X screen */
    xcb_visualtype_t* visualType;  /* Visual type of the screen */
    int screenIdx;                 /* Index of the current screen */
    xcb_window_t root;             /* Root window ID */
    xcb_window_t wmCheckWin;       /* _NET_SUPPORTING_WM_CHECK window */
    xcb_ewmh_connection_t ewmh;    /* EWMH connection state */
    bool ewmhReady;                /* Whether EWMH is initialized */
    xcb_key_symbols_t* keysyms;    /* XKB key symbol table */
    xcb_cursor_context_t* cursorCtx; /* Cursor context */
    xcb_cursor_t normalCursor;     /* Default cursor */
    xcb_atom_t wmProtocols;        /* WM_PROTOCOLS atom */
    xcb_atom_t wmDeleteWindow;     /* WM_DELETE_WINDOW atom */
    xcb_atom_t wmChangeState;      /* WM_CHANGE_STATE atom */
    xcb_atom_t atomReduceTransparency;
    xcb_atom_t atomPanelGlass;
    xcb_atom_t wmStateAtom;        /* WM_STATE atom */
    xcb_atom_t atomMotifWmHints;   /* _MOTIF_WM_HINTS atom */
    xcb_atom_t atomGtkFrameExtents; /* _GTK_FRAME_EXTENTS atom */
    xcb_atom_t atomNetFrameExtents; /* _NET_FRAME_EXTENTS atom */
    xcb_atom_t atomNetWmIcon;      /* _NET_WM_ICON atom */
    xcb_atom_t atomGtkAppId;       /* _GTK_APPLICATION_ID atom */
    xcb_atom_t atomUtf8String;     /* UTF8_STRING atom */
    xcb_atom_t atomXsettingsSelection; /* XSETTINGS selection atom */
    xcb_atom_t atomXsettingsSettings;  /* XSETTINGS settings atom */
    xcb_atom_t atomXkbRulesNames;      /* _XKB_RULES_NAMES atom */
    xcb_atom_t atomManager;        /* MANAGER atom */
    xcb_window_t xsettingsWin;     /* XSETTINGS owner window */
    uint32_t xsettingsSerial;      /* XSETTINGS change serial */
    char lastXkbFixLayout[128];    /* Last layout string auto-toggle ran for */
    char lastXkbFixOptions[256];   /* Last options string auto-toggle ran for */
    bool running;                  /* Main loop running flag */
    bool restartRequested;         /* Whether WM restart was requested */
    uint32_t strutTop;             /* Top panel strut offset */
    uint32_t strutBottom;          /* Bottom panel strut offset */
    uint32_t strutLeft;            /* Left panel strut offset */
    uint32_t strutRight;           /* Right panel strut offset */
    DesktopClient* clients;        /* Head of the client list */
    DesktopClient* focused;        /* Currently focused client */
    uint64_t focusSeqCounter;      /* Focus sequence counter */
    DesktopDragState drag;         /* Current drag operation state */
    pid_t compositorPid;           /* PID of the compositor process */
    pid_t desktopPid;              /* PID of the desktop icons/background process */
    pid_t panelbarPid;             /* PID of the panelbar process */
    pid_t notifydPid;              /* PID of the notification daemon */
    pid_t clipboardPid;            /* PID of the clipboard manager daemon */
    pid_t spotlightPid;            /* PID of the spotlight process */
    pid_t xsettingsdPid;           /* PID of xsettingsd */
    XdeSettingsState settings;     /* Current settings state */
    XdeIpcServer ipc;              /* IPC server state */
    XdeWidgetBroker widgetBroker;  /* Widget JSON IPC broker */
    int panelbarIpcFd;             /* File descriptor for panelbar IPC client */
    bool panelbarFullscreenHidden; /* Whether panelbar is hidden by fullscreen */
    bool panelbarMaximizedActive;  /* Whether any visible window is maximized */
    bool altTabActive;             /* Whether Alt-Tab switcher is active */
} DesktopState;

bool Desktop_Init(DesktopState* d);
void Desktop_Run(DesktopState* d);
void Desktop_Cleanup(DesktopState* d);
void Desktop_RestartCompositor(DesktopState* d);
bool Desktop_SendPanelbarIpc(DesktopState* d, const char* line);
void Desktop_UpdateFullscreenState(DesktopState* d);
void Desktop_EnsureXkbSwitchOption(DesktopState* d);
uint64_t Desktop_NowMs(void);

#endif
