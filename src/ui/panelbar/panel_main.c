#define _POSIX_C_SOURCE 200809L
#define CLAY_IMPLEMENTATION
#include "../../common/xde_ipc.h"
#include "../task_switcher/task_switcher.h"
#include "../fonts.h"
#include "../system_status.h"
#include "../widgets/ui_common.h"
#include "clay.h"
#include "panel_widgets.h"
#include "panelbar.h"
#include "date_center.h"
#include "taskbar.h"

#include <SDL3/SDL.h>
#include <SDL3_ttf/SDL_ttf.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>


static volatile sig_atomic_t g_quit = 0;
static volatile sig_atomic_t g_toggleVis = 0;
static void* g_dummyClayMem = NULL;

static void HandleQuitSignal(int sig) {
    (void)sig;
    g_quit = 1;
}

static void HandleToggleSignal(int sig) {
    (void)sig;
    g_toggleVis = 1;
}

static void HandleClayErrors(Clay_ErrorData errorData) {
    SDL_LogError(SDL_LOG_CATEGORY_ERROR, "Panelbar Clay error: %s", errorData.errorText.chars);
}

static inline Clay_Dimensions DummyMeasureText(Clay_StringSlice text, Clay_TextElementConfig* config, void* userData) {
    (void)text;
    (void)config;
    (void)userData;
    return (Clay_Dimensions){0.0f, 0.0f};
}

typedef struct {
    XdeIpcClient ipc;
    XdeSettingsState settings;
    bool fullscreenHidden;
    bool maximizedActive;
    bool effectiveVisible;
    bool effectiveFullWidth;
    float targetTheme;
    float currentTheme;
} PanelIpcContext;

static void Panel_SyncState(PanelIpcContext* ctx, bool forceApply) {
    if (!ctx)
        return;
    bool hiddenByMax = (ctx->settings.panelbarMaxMode == XDE_PANELBAR_MAX_HIDE && ctx->maximizedActive);
    bool nextVisible = ctx->settings.panelbarVisible && !ctx->fullscreenHidden && !hiddenByMax;
    bool nextFullWidth = ctx->settings.panelbarFullWidth ||
                           (ctx->settings.panelbarMaxMode == XDE_PANELBAR_MAX_EXPAND && ctx->maximizedActive);

    if (forceApply || ctx->effectiveVisible != nextVisible) {
        ctx->effectiveVisible = nextVisible;
        Panelbar_SetVisible(nextVisible);
    }
    ctx->effectiveFullWidth = nextFullWidth;
    Panelbar_Configure(nextFullWidth, ctx->settings.panelbarPosition, ctx->settings.panelbarHeight,
                       ctx->settings.panelbarShowDate);
    DateCenter_Sync(&ctx->ipc, &ctx->settings);
    Panelbar_SetAppearance(ctx->settings.accentColor, ctx->settings.clock24h, ctx->settings.highContrast);
    Taskbar_SetTitleMode(ctx->settings.panelbarTitleMode);
}

static void Panel_OnIpcState(const XdeSettingsState* state, void* userdata) {
    PanelIpcContext* ctx = (PanelIpcContext*)userdata;
    if (!ctx || !state)
        return;
    ctx->targetTheme = state->darkTheme ? 1.0f : 0.0f;
    ctx->settings = *state;
    Panel_SyncState(ctx, false);
}

static void Panel_OnIpcAudio(int pct, bool muted, void* userdata) {
    (void)userdata;
    Panelbar_NotifyAudioSync(pct, muted);
}

static void Panel_OnIpcLine(const char* line, void* userdata) {
    PanelIpcContext* ctx = (PanelIpcContext*)userdata;
    int val = 0;
    if (sscanf(line, "ALTTAB_STEP dir=%d", &val) == 1) {
        AltTab_Step(val);
    } else if (sscanf(line, "ALTTAB_CLOSE commit=%d", &val) == 1) {
        AltTab_Commit(val != 0);
    } else if (sscanf(line, "FULLSCREEN active=%d", &val) == 1) {
        if (ctx) {
            ctx->fullscreenHidden = (val != 0);
            Panel_SyncState(ctx, false);
        }
    } else if (sscanf(line, "MAXIMIZED active=%d", &val) == 1) {
        if (ctx) {
            ctx->maximizedActive = (val != 0);
            Panel_SyncState(ctx, false);
        }
    }
}

static void Panel_OnAltTabDone(void* userdata) {
    PanelIpcContext* ctx = (PanelIpcContext*)userdata;
    if (!ctx)
        return;
    XdeIpcClient_SendLine(&ctx->ipc, "ALTTAB_DONE\n");
}

static void Panel_OnLocalAudioChanged(int pct, bool muted, void* userdata) {
    PanelIpcContext* ctx = (PanelIpcContext*)userdata;
    if (!ctx)
        return;
    char msg[64];
    snprintf(msg, sizeof(msg), "NOTIFY_AUDIO pct=%d muted=%d\n", pct, muted ? 1 : 0);
    XdeIpcClient_SendLine(&ctx->ipc, msg);
}

int main(void) {
    signal(SIGTERM, HandleQuitSignal);
    signal(SIGINT, HandleQuitSignal);
    signal(SIGUSR1, HandleToggleSignal);

    if (!SDL_Init(SDL_INIT_VIDEO)) {
        fprintf(stderr, "xde-panelbar: SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }
    if (!TTF_Init()) {
        fprintf(stderr, "xde-panelbar: TTF_Init failed: %s\n", SDL_GetError());
        SDL_Quit();
        return 1;
    }

    
    uint64_t memSize = Clay_MinMemorySize();
    g_dummyClayMem = malloc(memSize);
    if (g_dummyClayMem) {
        Clay_Arena arena = Clay_CreateArenaWithCapacityAndMemory(memSize, g_dummyClayMem);
        Clay_Initialize(arena, (Clay_Dimensions){100.0f, 100.0f}, (Clay_ErrorHandler){HandleClayErrors});
        Clay_SetMeasureTextFunction(DummyMeasureText, NULL);
    }

    XdeSettingsState initState;
    XdeIpc_LoadState(&initState);

    PanelIpcContext ipcCtx = {.settings = initState,
                              .fullscreenHidden = false,
                              .maximizedActive = false,
                              .effectiveVisible = initState.panelbarVisible,
                              .effectiveFullWidth = initState.panelbarFullWidth,
                              .targetTheme = initState.darkTheme ? 1.0f : 0.0f,
                              .currentTheme = initState.darkTheme ? 1.0f : 0.0f};
    XdeIpcClient_Init(&ipcCtx.ipc);
    if (XdeIpcClient_EnsureConnected(&ipcCtx.ipc)) {
        XdeIpcClient_SendLine(&ipcCtx.ipc, "HELLO panelbar\n");
    }
    int lastIpcFd = ipcCtx.ipc.fd;

    Panelbar_Init();
    Panelbar_SetAudioCallback(Panel_OnLocalAudioChanged, &ipcCtx);
    Panel_SyncState(&ipcCtx, true);
    AltTab_Init(Panelbar_GetWindow());
    AltTab_SetDoneCallback(Panel_OnAltTabDone, &ipcCtx);

    uint64_t frameIntervalNS = Ui_GetFrameIntervalNS();
    uint64_t lastTicksNS = SDL_GetTicksNS();

    Panelbar_Render(ipcCtx.currentTheme, 0.016f);
    AltTab_Render(ipcCtx.currentTheme, 0.016f);

    while (!g_quit) {
        uint64_t frameStartNS = SDL_GetTicksNS();
        XdeIpcClient_PollEx(&ipcCtx.ipc, Panel_OnIpcState, Panel_OnIpcAudio, Panel_OnIpcLine, &ipcCtx);
        PanelWidgets_PollIpc();
        if (ipcCtx.ipc.fd >= 0 && ipcCtx.ipc.fd != lastIpcFd) {
            lastIpcFd = ipcCtx.ipc.fd;
            XdeIpcClient_SendLine(&ipcCtx.ipc, "HELLO panelbar\n");
        } else if (ipcCtx.ipc.fd < 0) {
            lastIpcFd = -1;
        }

        SDL_Event ev;
        bool themeAnim = SDL_fabsf(ipcCtx.currentTheme - ipcCtx.targetTheme) > 0.001f;
        bool activeAnim = themeAnim || Panelbar_IsAnimating() || Panelbar_HasVisiblePopup() || AltTab_IsVisible();
        if (activeAnim) {
            while (SDL_PollEvent(&ev)) {
                if (ev.type == SDL_EVENT_QUIT) {
                    g_quit = 1;
                    break;
                }
                Panelbar_HandleEvent(&ev);
                AltTab_HandleEvent(&ev);
            }
        } else if (SDL_WaitEventTimeout(&ev, 25)) {
            do {
                if (ev.type == SDL_EVENT_QUIT) {
                    g_quit = 1;
                    break;
                }
                Panelbar_HandleEvent(&ev);
                AltTab_HandleEvent(&ev);
            } while (SDL_PollEvent(&ev));
        }

        XdeIpcClient_PollEx(&ipcCtx.ipc, Panel_OnIpcState, Panel_OnIpcAudio, Panel_OnIpcLine, &ipcCtx);
        if (ipcCtx.ipc.fd >= 0 && ipcCtx.ipc.fd != lastIpcFd) {
            lastIpcFd = ipcCtx.ipc.fd;
            XdeIpcClient_SendLine(&ipcCtx.ipc, "HELLO panelbar\n");
        }

        uint64_t nowNS = SDL_GetTicksNS();
        float deltaTime = (float)(nowNS - lastTicksNS) / 1e9f;
        lastTicksNS = nowNS;

        if (g_toggleVis) {
            g_toggleVis = 0;
            ipcCtx.settings.panelbarVisible = !ipcCtx.settings.panelbarVisible;
            Panel_SyncState(&ipcCtx, false);
            char msg[64];
            snprintf(msg, sizeof(msg), "SET_PANELBAR visible=%d\n", ipcCtx.settings.panelbarVisible ? 1 : 0);
            XdeIpcClient_SendLine(&ipcCtx.ipc, msg);
        }

        ipcCtx.currentTheme = Ui_Damp(ipcCtx.currentTheme, ipcCtx.targetTheme, 12.0f, deltaTime);
        float theme = ipcCtx.currentTheme;
        Panelbar_Render(theme, deltaTime);
        AltTab_Render(theme, deltaTime);

        if (activeAnim) {
            uint64_t frameEndNS = SDL_GetTicksNS();
            uint64_t elapsedNS = (frameEndNS > frameStartNS) ? (frameEndNS - frameStartNS) : 0;
            if (elapsedNS < frameIntervalNS) {
                SDL_DelayNS(frameIntervalNS - elapsedNS);
            }
        }
    }

    XdeIpcClient_Destroy(&ipcCtx.ipc);
    AltTab_Cleanup();
    Panelbar_Cleanup();
    free(g_dummyClayMem);
    TTF_Quit();
    SDL_Quit();
    return 0;
}
