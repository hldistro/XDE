#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE
#define CLAY_IMPLEMENTATION

#include "clay.h"
#include "common/xde_atomic_file.h"
#include "common/xde_line_buffer.h"
#include "common/xde_palette.h"
#include "compositor/ipc/socket_path.h"
#include "ui/asset_path.h"
#include "ui/fonts.h"
#include "ui/widgets/button/button.h"
#include "ui/widgets/slider/slider.h"
#include "ui/widgets/switch/switch.h"
#include "ui/widgets/ui_common.h"

#include <SDL3/SDL.h>
#include <SDL3_ttf/SDL_ttf.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <cjson/cJSON.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include "clay_renderer_SDL3.c"

#define SHOWCASE_WIN_TITLE "Blur Showcase"
#define SHOWCASE_WIN_CLASS "xde-blur-showcase"
#define SHOWCASE_INIT_W 1140
#define SHOWCASE_INIT_H 674
#define SHOWCASE_MIN_W 820
#define SHOWCASE_MIN_H 534
#define SHOWCASE_HEADER_H 46
#define SHOWCASE_FOOTER_H 228
#define SHOWCASE_STAGE_PAD 12
#define SHOWCASE_STAGE_GAP 12
#define SHOWCASE_GRIP_SIZE 22
#define SHOWCASE_IPC_BUF 4096

typedef enum {
    BLUR_NONE = 0,
    BLUR_DUAL_KAWASE = 1,
    BLUR_GAUSSIAN = 2,
    BLUR_BOX = 3,
    BLUR_PROGRESSIVE = 4,
    BLUR_LIQUID_GLASS = 5,
    BLUR_MODE_COUNT = 6
} BlurMode;

typedef struct {
    int iterations;
    float offset;
    int radius;
    float deviation;
    int passes;
    int downsample;

    float progAngle;
    float progStart;
    float progEnd;
    float progSigmaMin;
    float progSigmaMax;
    float progCurve;

    float glassIor;
    float glassThickness;
    float glassBevel;
    int glassProfile; /* 0=squircle, 1=circle */
    float glassDispersion;
    float glassFrost;
    float glassSpecular;
    float glassSaturation;
} BlurParams;

typedef struct {
    int x;
    int y;
    int w;
    int h;
    int cornerRadius;
    BlurMode mode;
    BlurParams params;
} SentRegion;

typedef struct {
    SDL_Window* window;
    Clay_SDL3RendererData rendererData;
    void* clayMem;
    Window xid;
    int winW;
    int winH;

    int ipcFd;
    char ipcPath[108];
    char customSocket[256];
    char customConfig[512];
    char ipcReadBuf[SHOWCASE_IPC_BUF];
    int ipcReadLen;
    uint64_t nextConnectMs;
    bool syncedFromComp;
    uint64_t syncRetryAtMs[3];
    int syncRetryIdx;

    BlurMode selected;
    BlurParams params[BLUR_MODE_COUNT];
    bool singleMode;
    bool liveGlobal;
    int tintPercent;
    int cornerRadius;

    SentRegion lastSent[BLUR_MODE_COUNT];
    int lastSentCount;
    bool regionsForceSend;
    bool globalDirty;

    bool running;
    bool dirty;
    bool headerHovered;
    bool draggingWindow;
    bool resizingWindow;
    float dragStartGlobalX;
    float dragStartGlobalY;
    int dragStartWinX;
    int dragStartWinY;
    int dragStartWinW;
    int dragStartWinH;

    char statusMsg[128];
    uint64_t statusUntilMs;

    ButtonState btnAll;
    ButtonState btnSingle;
    ButtonState btnApply;
    ButtonState btnSave;
    ButtonState btnReset;
    ButtonState btnClose;
    ButtonState btnModes[BLUR_MODE_COUNT];
    ButtonState btnCompareKawase;
    ButtonState btnGlassProfile;
    SwitchState swLiveGlobal;

    SliderState slIterations;
    SliderState slOffset;
    SliderState slRadius;
    SliderState slSigma;
    SliderState slPasses;
    SliderState slDownsample;
    SliderState slProgAngle;
    SliderState slProgStart;
    SliderState slProgEnd;
    SliderState slProgSigmaMin;
    SliderState slProgSigmaMax;
    SliderState slProgCurve;
    SliderState slGlassIor;
    SliderState slGlassThickness;
    SliderState slGlassBevel;
    SliderState slGlassDispersion;
    SliderState slGlassFrost;
    SliderState slGlassSpecular;
    SliderState slGlassSaturation;
    SliderState slTint;
    SliderState slCorners;
} ShowcaseApp;

static volatile sig_atomic_t g_quitSignal = 0;

static void HandleSignal(int sig) {
    (void)sig;
    g_quitSignal = 1;
}

static const char* BlurMode_Id(BlurMode mode) {
    switch (mode) {
    case BLUR_NONE:
        return "none";
    case BLUR_DUAL_KAWASE:
        return "dual_kawase";
    case BLUR_GAUSSIAN:
        return "gaussian";
    case BLUR_BOX:
        return "box";
    case BLUR_PROGRESSIVE:
        return "progressive";
    case BLUR_LIQUID_GLASS:
        return "liquid_glass";
    default:
        return "dual_kawase";
    }
}

static const char* BlurMode_Label(BlurMode mode) {
    switch (mode) {
    case BLUR_NONE:
        return "None";
    case BLUR_DUAL_KAWASE:
        return "Dual Kawase";
    case BLUR_GAUSSIAN:
        return "Gaussian";
    case BLUR_BOX:
        return "Box";
    case BLUR_PROGRESSIVE:
        return "Progressive";
    case BLUR_LIQUID_GLASS:
        return "Liquid Glass";
    default:
        return "Dual Kawase";
    }
}

static bool BlurMode_Parse(const char* name, BlurMode* out) {
    if (!name || !out) {
        return false;
    }
    if (strcmp(name, "none") == 0) {
        *out = BLUR_NONE;
        return true;
    }
    if (strcmp(name, "dual_kawase") == 0 || strcmp(name, "kawase") == 0) {
        *out = BLUR_DUAL_KAWASE;
        return true;
    }
    if (strcmp(name, "gaussian") == 0) {
        *out = BLUR_GAUSSIAN;
        return true;
    }
    if (strcmp(name, "box") == 0) {
        *out = BLUR_BOX;
        return true;
    }
    if (strcmp(name, "progressive") == 0) {
        *out = BLUR_PROGRESSIVE;
        return true;
    }
    if (strcmp(name, "liquid_glass") == 0 || strcmp(name, "glass") == 0) {
        *out = BLUR_LIQUID_GLASS;
        return true;
    }
    return false;
}

static void ResetModeParams(ShowcaseApp* app, BlurMode mode) {
    BlurParams* p = &app->params[mode];
    p->iterations = 3;
    p->offset = 2.0f;
    p->deviation = 6.0f;
    p->downsample = 1;
    if (mode == BLUR_BOX) {
        p->radius = 10;
        p->passes = 2;
    } else {
        p->radius = 12;
        p->passes = 1;
    }
    p->progAngle = 90.0f;
    p->progStart = 0.0f;
    p->progEnd = 1.0f;
    p->progSigmaMin = 0.0f;
    p->progSigmaMax = 24.0f;
    p->progCurve = 1.5f;
    p->glassIor = 1.50f;
    p->glassThickness = 22.0f;
    p->glassBevel = 28.0f;
    p->glassProfile = 0;
    p->glassDispersion = 0.035f;
    p->glassFrost = 6.0f;
    p->glassSpecular = 0.55f;
    p->glassSaturation = 1.20f;
}

static void ResetAllParams(ShowcaseApp* app) {
    for (int i = 0; i < BLUR_MODE_COUNT; i++) {
        ResetModeParams(app, (BlurMode)i);
    }
    app->tintPercent = 14;
    app->cornerRadius = 12;
}

static int ClampInt(int v, int lo, int hi) {
    if (v < lo) {
        return lo;
    }
    if (v > hi) {
        return hi;
    }
    return v;
}

static float ClampFloat(float v, float lo, float hi) {
    if (v < lo) {
        return lo;
    }
    if (v > hi) {
        return hi;
    }
    return v;
}

static float NormFromInt(int v, int lo, int hi) {
    if (hi <= lo) {
        return 0.0f;
    }
    return ClampFloat((float)(v - lo) / (float)(hi - lo), 0.0f, 1.0f);
}

static int IntFromNorm(float norm, int lo, int hi) {
    return ClampInt(lo + (int)lroundf(ClampFloat(norm, 0.0f, 1.0f) * (float)(hi - lo)), lo, hi);
}

static float NormFromFloat(float v, float lo, float hi) {
    if (hi <= lo) {
        return 0.0f;
    }
    return ClampFloat((v - lo) / (hi - lo), 0.0f, 1.0f);
}

static float FloatFromNorm(float norm, float lo, float hi, float step) {
    float raw = lo + ClampFloat(norm, 0.0f, 1.0f) * (hi - lo);
    if (step > 0.0f) {
        raw = roundf(raw / step) * step;
    }
    return ClampFloat(raw, lo, hi);
}

static void SyncSlidersFromMode(ShowcaseApp* app) {
    BlurMode m = app->selected;
    const BlurParams* p = &app->params[m];
    if (!app->slIterations.dragging) {
        app->slIterations.value = NormFromInt(p->iterations, 1, 6);
    }
    if (!app->slOffset.dragging) {
        app->slOffset.value = NormFromFloat(p->offset, 0.2f, 6.0f);
    }
    if (!app->slRadius.dragging) {
        int maxR = (m == BLUR_BOX) ? 40 : 30;
        app->slRadius.value = NormFromInt(p->radius, 1, maxR);
    }
    if (!app->slSigma.dragging) {
        app->slSigma.value = NormFromFloat(p->deviation, 0.5f, 20.0f);
    }
    if (!app->slPasses.dragging) {
        int maxP = (m == BLUR_BOX) ? 5 : 4;
        app->slPasses.value = NormFromInt(p->passes, 1, maxP);
    }
    if (!app->slDownsample.dragging) {
        app->slDownsample.value = NormFromInt(p->downsample, 1, 4);
    }
    if (!app->slProgAngle.dragging) {
        app->slProgAngle.value = NormFromFloat(p->progAngle, 0.0f, 360.0f);
    }
    if (!app->slProgStart.dragging) {
        app->slProgStart.value = NormFromFloat(p->progStart, 0.0f, 1.0f);
    }
    if (!app->slProgEnd.dragging) {
        app->slProgEnd.value = NormFromFloat(p->progEnd, 0.0f, 1.0f);
    }
    if (!app->slProgSigmaMin.dragging) {
        app->slProgSigmaMin.value = NormFromFloat(p->progSigmaMin, 0.0f, 20.0f);
    }
    if (!app->slProgSigmaMax.dragging) {
        app->slProgSigmaMax.value = NormFromFloat(p->progSigmaMax, 0.5f, 50.0f);
    }
    if (!app->slProgCurve.dragging) {
        app->slProgCurve.value = NormFromFloat(p->progCurve, 0.5f, 3.0f);
    }
    if (!app->slGlassIor.dragging) {
        app->slGlassIor.value = NormFromFloat(p->glassIor, 1.05f, 2.20f);
    }
    if (!app->slGlassThickness.dragging) {
        app->slGlassThickness.value = NormFromFloat(p->glassThickness, 2.0f, 60.0f);
    }
    if (!app->slGlassBevel.dragging) {
        app->slGlassBevel.value = NormFromFloat(p->glassBevel, 4.0f, 80.0f);
    }
    if (!app->slGlassDispersion.dragging) {
        app->slGlassDispersion.value = NormFromFloat(p->glassDispersion, 0.0f, 0.15f);
    }
    if (!app->slGlassFrost.dragging) {
        app->slGlassFrost.value = NormFromFloat(p->glassFrost, 0.0f, 30.0f);
    }
    if (!app->slGlassSpecular.dragging) {
        app->slGlassSpecular.value = NormFromFloat(p->glassSpecular, 0.0f, 1.50f);
    }
    if (!app->slGlassSaturation.dragging) {
        app->slGlassSaturation.value = NormFromFloat(p->glassSaturation, 0.80f, 1.80f);
    }
    if (!app->slTint.dragging) {
        app->slTint.value = NormFromInt(app->tintPercent, 0, 60);
    }
    if (!app->slCorners.dragging) {
        app->slCorners.value = NormFromInt(app->cornerRadius, 0, 28);
    }
}

static void SetStatus(ShowcaseApp* app, const char* msg) {
    snprintf(app->statusMsg, sizeof(app->statusMsg), "%s", msg ? msg : "");
    app->statusUntilMs = SDL_GetTicks() + 2800;
    app->dirty = true;
}

static Clay_String DynStr(const char* s) {
    return (Clay_String){.isStaticallyAllocated = false, .length = (int32_t)strlen(s), .chars = s};
}

static Clay_Dimensions Showcase_MeasureText(Clay_StringSlice text, Clay_TextElementConfig* config, void* userData) {
    TTF_Font** fonts = (TTF_Font**)userData;
    TTF_Font* font = fonts ? fonts[config->fontId] : NULL;
    if (!font || !text.chars || text.length <= 0) {
        return (Clay_Dimensions){0, 0};
    }
    int width = 0;
    int height = 0;
    TTF_SetFontSize(font, config->fontSize);
    TTF_GetStringSize(font, text.chars, text.length, &width, &height);
    return (Clay_Dimensions){(float)width, (float)height};
}

static void HandleClayErrors(Clay_ErrorData errorData) {
    fprintf(stderr, "[xde-blur-showcase] clay: %.*s\n", errorData.errorText.length, errorData.errorText.chars);
}

static void ConfigureX11Window(ShowcaseApp* app) {
    if (!app->window) {
        return;
    }
    SDL_PropertiesID props = SDL_GetWindowProperties(app->window);
    Display* dpy = (Display*)SDL_GetPointerProperty(props, SDL_PROP_WINDOW_X11_DISPLAY_POINTER, NULL);
    Window xid = (Window)SDL_GetNumberProperty(props, SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0);
    app->xid = xid;
    if (!dpy || !xid) {
        return;
    }
    XClassHint* hint = XAllocClassHint();
    if (hint) {
        hint->res_name = SHOWCASE_WIN_CLASS;
        hint->res_class = SHOWCASE_WIN_CLASS;
        XSetClassHint(dpy, xid, hint);
        XFree(hint);
    }
    XFlush(dpy);
}

static void ScheduleRegionRetries(ShowcaseApp* app, uint64_t nowMs) {
    app->syncRetryAtMs[0] = nowMs + 80;
    app->syncRetryAtMs[1] = nowMs + 250;
    app->syncRetryAtMs[2] = nowMs + 600;
    app->syncRetryIdx = 0;
}

static void Ipc_Disconnect(ShowcaseApp* app) {
    if (app->ipcFd >= 0) {
        close(app->ipcFd);
        app->ipcFd = -1;
        app->ipcReadLen = 0;
        app->dirty = true;
    }
}

static bool Ipc_SendRaw(ShowcaseApp* app, const char* msg) {
    if (app->ipcFd < 0 || !msg) {
        return false;
    }
    size_t len = strlen(msg);
    size_t off = 0;
    while (off < len) {
        ssize_t n = send(app->ipcFd, msg + off, len - off, MSG_DONTWAIT | MSG_NOSIGNAL);
        if (n > 0) {
            off += (size_t)n;
        } else if (n < 0 && errno == EINTR) {
            continue;
        } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            return false;
        } else {
            Ipc_Disconnect(app);
            return false;
        }
    }
    return true;
}

static void Ipc_EnsureConnected(ShowcaseApp* app, uint64_t nowMs) {
    if (app->ipcFd >= 0 || nowMs < app->nextConnectMs) {
        return;
    }
    app->nextConnectMs = nowMs + 500;

    if (!vane_socket_path(app->ipcPath, sizeof(app->ipcPath), app->customSocket[0] ? app->customSocket : NULL)) {
        return;
    }

    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        return;
    }

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", app->ipcPath);

    if (connect(fd, (struct sockaddr*)&addr, sizeof(addr)) != 0) {
        close(fd);
        return;
    }

    app->ipcFd = fd;
    app->ipcReadLen = 0;
    app->regionsForceSend = true;
    app->lastSentCount = -1;
    app->dirty = true;
    ScheduleRegionRetries(app, nowMs);
    Ipc_SendRaw(app, "{\"event\":\"blur_get\"}\n");
}

static void Ipc_HandleLine(ShowcaseApp* app, const char* line) {
    if (!line || !line[0]) {
        return;
    }
    cJSON* root = cJSON_Parse(line);
    if (!root) {
        return;
    }
    const cJSON* ev = cJSON_GetObjectItemCaseSensitive(root, "event");
    if (cJSON_IsString(ev) && ev->valuestring && strcmp(ev->valuestring, "blur_state") == 0) {
        const cJSON* methodItem = cJSON_GetObjectItemCaseSensitive(root, "method");
        BlurMode mode = BLUR_DUAL_KAWASE;
        if (cJSON_IsString(methodItem) && BlurMode_Parse(methodItem->valuestring, &mode)) {
            BlurParams* p = &app->params[mode];
            const cJSON* it = cJSON_GetObjectItemCaseSensitive(root, "iterations");
            if (cJSON_IsNumber(it)) {
                p->iterations = ClampInt(it->valueint, 1, 6);
            }
            it = cJSON_GetObjectItemCaseSensitive(root, "offset");
            if (cJSON_IsNumber(it)) {
                p->offset = ClampFloat((float)it->valuedouble, 0.2f, 6.0f);
            }
            it = cJSON_GetObjectItemCaseSensitive(root, "radius");
            if (cJSON_IsNumber(it)) {
                p->radius = ClampInt(it->valueint, 1, mode == BLUR_BOX ? 40 : 30);
            }
            it = cJSON_GetObjectItemCaseSensitive(root, "deviation");
            if (cJSON_IsNumber(it)) {
                p->deviation = ClampFloat((float)it->valuedouble, 0.5f, 20.0f);
            }
            it = cJSON_GetObjectItemCaseSensitive(root, "passes");
            if (cJSON_IsNumber(it)) {
                p->passes = ClampInt(it->valueint, 1, mode == BLUR_BOX ? 5 : 4);
            }
            it = cJSON_GetObjectItemCaseSensitive(root, "downsample");
            if (cJSON_IsNumber(it)) {
                p->downsample = ClampInt(it->valueint, 1, 4);
            }
            it = cJSON_GetObjectItemCaseSensitive(root, "prog_angle");
            if (cJSON_IsNumber(it)) {
                p->progAngle = ClampFloat((float)it->valuedouble, 0.0f, 360.0f);
            }
            it = cJSON_GetObjectItemCaseSensitive(root, "prog_start");
            if (cJSON_IsNumber(it)) {
                p->progStart = ClampFloat((float)it->valuedouble, 0.0f, 1.0f);
            }
            it = cJSON_GetObjectItemCaseSensitive(root, "prog_end");
            if (cJSON_IsNumber(it)) {
                p->progEnd = ClampFloat((float)it->valuedouble, 0.0f, 1.0f);
            }
            it = cJSON_GetObjectItemCaseSensitive(root, "prog_sigma_min");
            if (cJSON_IsNumber(it)) {
                p->progSigmaMin = ClampFloat((float)it->valuedouble, 0.0f, 20.0f);
            }
            it = cJSON_GetObjectItemCaseSensitive(root, "prog_sigma_max");
            if (cJSON_IsNumber(it)) {
                p->progSigmaMax = ClampFloat((float)it->valuedouble, 0.5f, 50.0f);
            }
            it = cJSON_GetObjectItemCaseSensitive(root, "prog_curve");
            if (cJSON_IsNumber(it)) {
                p->progCurve = ClampFloat((float)it->valuedouble, 0.5f, 3.0f);
            }
            it = cJSON_GetObjectItemCaseSensitive(root, "glass_ior");
            if (cJSON_IsNumber(it)) {
                p->glassIor = ClampFloat((float)it->valuedouble, 1.05f, 2.20f);
            }
            it = cJSON_GetObjectItemCaseSensitive(root, "glass_thickness");
            if (cJSON_IsNumber(it)) {
                p->glassThickness = ClampFloat((float)it->valuedouble, 2.0f, 60.0f);
            }
            it = cJSON_GetObjectItemCaseSensitive(root, "glass_bevel");
            if (cJSON_IsNumber(it)) {
                p->glassBevel = ClampFloat((float)it->valuedouble, 4.0f, 80.0f);
            }
            it = cJSON_GetObjectItemCaseSensitive(root, "glass_profile");
            if (cJSON_IsString(it) && it->valuestring) {
                p->glassProfile = (strcmp(it->valuestring, "circle") == 0) ? 1 : 0;
            }
            it = cJSON_GetObjectItemCaseSensitive(root, "glass_dispersion");
            if (cJSON_IsNumber(it)) {
                p->glassDispersion = ClampFloat((float)it->valuedouble, 0.0f, 0.15f);
            }
            it = cJSON_GetObjectItemCaseSensitive(root, "glass_frost");
            if (cJSON_IsNumber(it)) {
                p->glassFrost = ClampFloat((float)it->valuedouble, 0.0f, 30.0f);
            }
            it = cJSON_GetObjectItemCaseSensitive(root, "glass_specular");
            if (cJSON_IsNumber(it)) {
                p->glassSpecular = ClampFloat((float)it->valuedouble, 0.0f, 1.50f);
            }
            it = cJSON_GetObjectItemCaseSensitive(root, "glass_saturation");
            if (cJSON_IsNumber(it)) {
                p->glassSaturation = ClampFloat((float)it->valuedouble, 0.80f, 1.80f);
            }
            if (!app->syncedFromComp) {
                app->syncedFromComp = true;
                app->selected = mode;
                SyncSlidersFromMode(app);
            }
            app->regionsForceSend = true;
            app->dirty = true;
        }
    }
    cJSON_Delete(root);
}

static void Ipc_Poll(ShowcaseApp* app) {
    if (app->ipcFd < 0) {
        return;
    }
    char buf[1024];
    for (;;) {
        ssize_t n = recv(app->ipcFd, buf, sizeof(buf), 0);
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                break;
            }
            if (errno == EINTR) {
                continue;
            }
            Ipc_Disconnect(app);
            return;
        }
        if (n == 0) {
            Ipc_Disconnect(app);
            return;
        }
        for (ssize_t i = 0; i < n; i++) {
            if (XdeLineBuffer_Push(app->ipcReadBuf, sizeof(app->ipcReadBuf), &app->ipcReadLen, buf[i])) {
                Ipc_HandleLine(app, app->ipcReadBuf);
            }
        }
    }
}

static bool Ipc_SendBlurSet(ShowcaseApp* app, BlurMode mode) {
    if (app->ipcFd < 0) {
        return false;
    }
    const BlurParams* p = &app->params[mode];
    char buf[1024];
    int n = snprintf(buf, sizeof(buf),
                     "{\"event\":\"blur_set\",\"enabled\":%s,\"method\":\"%s\",\"iterations\":%d,\"offset\":%.2f,"
                     "\"radius\":%d,\"deviation\":%.2f,\"passes\":%d,\"downsample\":%d,"
                     "\"prog_angle\":%.1f,\"prog_start\":%.2f,\"prog_end\":%.2f,\"prog_sigma_min\":%.1f,"
                     "\"prog_sigma_max\":%.1f,\"prog_curve\":%.2f,"
                     "\"glass_ior\":%.2f,\"glass_thickness\":%.1f,\"glass_bevel\":%.1f,\"glass_profile\":\"%s\","
                     "\"glass_dispersion\":%.3f,\"glass_frost\":%.1f,\"glass_specular\":%.2f,\"glass_saturation\":%.2f}\n",
                     mode == BLUR_NONE ? "false" : "true", BlurMode_Id(mode), p->iterations, p->offset, p->radius,
                     p->deviation, p->passes, p->downsample, p->progAngle, p->progStart, p->progEnd, p->progSigmaMin,
                     p->progSigmaMax, p->progCurve, p->glassIor, p->glassThickness, p->glassBevel,
                     p->glassProfile == 1 ? "circle" : "squircle", p->glassDispersion, p->glassFrost, p->glassSpecular,
                     p->glassSaturation);
    if (n <= 0 || (size_t)n >= sizeof(buf)) {
        return false;
    }
    return Ipc_SendRaw(app, buf);
}

static void Ipc_SendBlurClear(ShowcaseApp* app) {
    if (app->ipcFd < 0 || !app->xid) {
        return;
    }
    char buf[128];
    snprintf(buf, sizeof(buf), "{\"event\":\"blur_regions_clear\",\"window_id\":%lu}\n", (unsigned long)app->xid);
    Ipc_SendRaw(app, buf);
}

static bool SentRegion_Equals(const SentRegion* a, const SentRegion* b) {
    return a->x == b->x && a->y == b->y && a->w == b->w && a->h == b->h && a->cornerRadius == b->cornerRadius &&
           a->mode == b->mode && a->params.iterations == b->params.iterations &&
           fabsf(a->params.offset - b->params.offset) < 0.005f && a->params.radius == b->params.radius &&
           fabsf(a->params.deviation - b->params.deviation) < 0.005f && a->params.passes == b->params.passes &&
           a->params.downsample == b->params.downsample &&
           fabsf(a->params.progAngle - b->params.progAngle) < 0.05f &&
           fabsf(a->params.progStart - b->params.progStart) < 0.005f &&
           fabsf(a->params.progEnd - b->params.progEnd) < 0.005f &&
           fabsf(a->params.progSigmaMin - b->params.progSigmaMin) < 0.05f &&
           fabsf(a->params.progSigmaMax - b->params.progSigmaMax) < 0.05f &&
           fabsf(a->params.progCurve - b->params.progCurve) < 0.005f &&
           fabsf(a->params.glassIor - b->params.glassIor) < 0.005f &&
           fabsf(a->params.glassThickness - b->params.glassThickness) < 0.05f &&
           fabsf(a->params.glassBevel - b->params.glassBevel) < 0.05f &&
           a->params.glassProfile == b->params.glassProfile &&
           fabsf(a->params.glassDispersion - b->params.glassDispersion) < 0.0005f &&
           fabsf(a->params.glassFrost - b->params.glassFrost) < 0.05f &&
           fabsf(a->params.glassSpecular - b->params.glassSpecular) < 0.005f &&
           fabsf(a->params.glassSaturation - b->params.glassSaturation) < 0.005f;
}

static void Ipc_SyncRegions(ShowcaseApp* app, const SentRegion* regions, int count) {
    if (app->ipcFd < 0 || !app->xid) {
        return;
    }
    bool same = !app->regionsForceSend && count == app->lastSentCount;
    if (same) {
        for (int i = 0; i < count; i++) {
            if (!SentRegion_Equals(&regions[i], &app->lastSent[i])) {
                same = false;
                break;
            }
        }
    }
    if (same) {
        return;
    }

    char buf[SHOWCASE_IPC_BUF];
    int pos = snprintf(buf, sizeof(buf), "{\"event\":\"blur_regions\",\"window_id\":%lu,\"regions\":[",
                       (unsigned long)app->xid);
    if (pos <= 0 || (size_t)pos >= sizeof(buf)) {
        return;
    }
    for (int i = 0; i < count; i++) {
        const SentRegion* r = &regions[i];
        const BlurParams* p = &r->params;
        int wrote = 0;
        if (r->mode == BLUR_NONE) {
            wrote = snprintf(buf + pos, sizeof(buf) - (size_t)pos,
                             "%s{\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,\"corner_radius\":%d,\"method\":\"none\"}",
                             i > 0 ? "," : "", r->x, r->y, r->w, r->h, r->cornerRadius);
        } else if (r->mode == BLUR_DUAL_KAWASE) {
            wrote = snprintf(buf + pos, sizeof(buf) - (size_t)pos,
                             "%s{\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,\"corner_radius\":%d,\"method\":\"dual_kawase\","
                             "\"iterations\":%d,\"offset\":%.2f}",
                             i > 0 ? "," : "", r->x, r->y, r->w, r->h, r->cornerRadius, p->iterations, p->offset);
        } else if (r->mode == BLUR_GAUSSIAN) {
            wrote = snprintf(buf + pos, sizeof(buf) - (size_t)pos,
                             "%s{\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,\"corner_radius\":%d,\"method\":\"gaussian\","
                             "\"radius\":%d,\"deviation\":%.2f,\"passes\":%d,\"downsample\":%d}",
                             i > 0 ? "," : "", r->x, r->y, r->w, r->h, r->cornerRadius, p->radius, p->deviation,
                             p->passes, p->downsample);
        } else if (r->mode == BLUR_BOX) {
            wrote = snprintf(buf + pos, sizeof(buf) - (size_t)pos,
                             "%s{\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,\"corner_radius\":%d,\"method\":\"box\","
                             "\"radius\":%d,\"passes\":%d,\"downsample\":%d}",
                             i > 0 ? "," : "", r->x, r->y, r->w, r->h, r->cornerRadius, p->radius, p->passes,
                             p->downsample);
        } else if (r->mode == BLUR_PROGRESSIVE) {
            wrote = snprintf(buf + pos, sizeof(buf) - (size_t)pos,
                             "%s{\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,\"corner_radius\":%d,\"method\":\"progressive\","
                             "\"prog_angle\":%.1f,\"prog_start\":%.2f,\"prog_end\":%.2f,\"prog_sigma_min\":%.1f,"
                             "\"prog_sigma_max\":%.1f,\"prog_curve\":%.2f}",
                             i > 0 ? "," : "", r->x, r->y, r->w, r->h, r->cornerRadius, p->progAngle, p->progStart,
                             p->progEnd, p->progSigmaMin, p->progSigmaMax, p->progCurve);
        } else {
            wrote = snprintf(buf + pos, sizeof(buf) - (size_t)pos,
                             "%s{\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,\"corner_radius\":%d,\"method\":\"liquid_glass\","
                             "\"glass_ior\":%.2f,\"glass_thickness\":%.1f,\"glass_bevel\":%.1f,"
                             "\"glass_profile\":\"%s\",\"glass_dispersion\":%.3f,\"glass_frost\":%.1f,"
                             "\"glass_specular\":%.2f,\"glass_saturation\":%.2f}",
                             i > 0 ? "," : "", r->x, r->y, r->w, r->h, r->cornerRadius, p->glassIor, p->glassThickness,
                             p->glassBevel, p->glassProfile == 1 ? "circle" : "squircle", p->glassDispersion,
                             p->glassFrost, p->glassSpecular, p->glassSaturation);
        }
        if (wrote <= 0 || (size_t)(pos + wrote) >= sizeof(buf) - 4) {
            return;
        }
        pos += wrote;
    }
    pos += snprintf(buf + pos, sizeof(buf) - (size_t)pos, "]}\n");
    if (Ipc_SendRaw(app, buf)) {
        app->lastSentCount = count;
        for (int i = 0; i < count; i++) {
            app->lastSent[i] = regions[i];
        }
        app->regionsForceSend = false;
    }
}

static bool EnsureParentDirs(const char* filePath) {
    char copy[512];
    snprintf(copy, sizeof(copy), "%s", filePath);
    for (char* p = copy + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            if (mkdir(copy, 0755) != 0 && errno != EEXIST) {
                return false;
            }
            *p = '/';
        }
    }
    return true;
}

static void ResolveConfigPath(const ShowcaseApp* app, char* out, size_t outSize) {
    if (app->customConfig[0]) {
        snprintf(out, outSize, "%s", app->customConfig);
        return;
    }
    const char* xdg = getenv("XDG_CONFIG_HOME");
    const char* home = getenv("HOME");
    if (xdg && xdg[0]) {
        snprintf(out, outSize, "%s/xde/compositor.lua", xdg);
    } else if (home && home[0]) {
        snprintf(out, outSize, "%s/.config/xde/compositor.lua", home);
    } else {
        snprintf(out, outSize, "config/compositor.lua");
    }
}

static void WriteBlurBlock(FILE* out, BlurMode mode, const BlurParams* p) {
    fprintf(out,
            "\tblur = {\n"
            "\t\tenabled = %s,\n"
            "\t\tmethod = \"%s\",\n"
            "\t\titerations = %d,\n"
            "\t\toffset = %.2f,\n"
            "\t\tradius = %d,\n"
            "\t\tdeviation = %.2f,\n"
            "\t\tpasses = %d,\n"
            "\t\tdownsample = %d,\n"
            "\t\tprog_angle = %.1f,\n"
            "\t\tprog_start = %.2f,\n"
            "\t\tprog_end = %.2f,\n"
            "\t\tprog_sigma_min = %.1f,\n"
            "\t\tprog_sigma_max = %.1f,\n"
            "\t\tprog_curve = %.2f,\n"
            "\t\tglass_ior = %.2f,\n"
            "\t\tglass_thickness = %.1f,\n"
            "\t\tglass_bevel = %.1f,\n"
            "\t\tglass_profile = \"%s\",\n"
            "\t\tglass_dispersion = %.3f,\n"
            "\t\tglass_frost = %.1f,\n"
            "\t\tglass_specular = %.2f,\n"
            "\t\tglass_saturation = %.2f,\n"
            "\t},\n",
            mode == BLUR_NONE ? "false" : "true", BlurMode_Id(mode), p->iterations, p->offset, p->radius, p->deviation,
            p->passes, p->downsample, p->progAngle, p->progStart, p->progEnd, p->progSigmaMin, p->progSigmaMax,
            p->progCurve, p->glassIor, p->glassThickness, p->glassBevel,
            p->glassProfile == 1 ? "circle" : "squircle", p->glassDispersion, p->glassFrost, p->glassSpecular,
            p->glassSaturation);
}

static bool SaveBlurToConfig(ShowcaseApp* app) {
    char targetPath[512];
    ResolveConfigPath(app, targetPath, sizeof(targetPath));
    if (!EnsureParentDirs(targetPath)) {
        SetStatus(app, "Save failed: cannot create config dir");
        return false;
    }

    FILE* in = fopen(targetPath, "r");
    if (!in && errno == ENOENT) {
        char tmplPath[768];
        Ui_ResolveAssetPath("config/compositor.lua", tmplPath, sizeof(tmplPath));
        in = fopen(tmplPath, "r");
    }

    char tmpPath[560];
    FILE* out = XdeAtomicFile_Open(targetPath, tmpPath, sizeof(tmpPath));
    if (!out) {
        if (in) {
            fclose(in);
        }
        SetStatus(app, "Save failed: cannot open config file");
        return false;
    }

    const BlurMode mode = app->selected;
    const BlurParams* p = &app->params[mode];

    if (!in) {
        fputs("config = {\n", out);
        WriteBlurBlock(out, mode, p);
        fputs("}\n\nreturn config\n", out);
        bool ok = XdeAtomicFile_Commit(out, tmpPath, targetPath, true);
        SetStatus(app, ok ? "Saved compositor.lua" : "Save failed");
        return ok;
    }

    char* line = NULL;
    size_t cap = 0;
    bool inBlur = false;
    bool wroteBlur = false;
    int braceDepth = 0;
    while (getline(&line, &cap, in) >= 0) {
        if (!inBlur) {
            const char* trim = line;
            while (*trim == ' ' || *trim == '\t') {
                trim++;
            }
            if (strncmp(trim, "blur", 4) == 0 && (trim[4] == ' ' || trim[4] == '\t' || trim[4] == '=') &&
                strchr(trim, '{') != NULL) {
                inBlur = true;
                braceDepth = 0;
                for (const char* c = trim; *c; c++) {
                    if (*c == '{') {
                        braceDepth++;
                    } else if (*c == '}') {
                        braceDepth--;
                    }
                }
                WriteBlurBlock(out, mode, p);
                wroteBlur = true;
                if (braceDepth <= 0) {
                    inBlur = false;
                }
                continue;
            }
            if (!wroteBlur && strncmp(trim, "rules", 5) == 0 && strchr(trim, '{') != NULL) {
                WriteBlurBlock(out, mode, p);
                fputc('\n', out);
                wroteBlur = true;
            }
            fputs(line, out);
        } else {
            for (const char* c = line; *c; c++) {
                if (*c == '{') {
                    braceDepth++;
                } else if (*c == '}') {
                    braceDepth--;
                }
            }
            if (braceDepth <= 0) {
                inBlur = false;
            }
        }
    }
    free(line);
    bool complete = feof(in) && !ferror(in);
    fclose(in);

    bool ok = XdeAtomicFile_Commit(out, tmpPath, targetPath, complete && wroteBlur);
    if (ok) {
        char msg[128];
        snprintf(msg, sizeof(msg), "Saved %s to compositor.lua", BlurMode_Label(mode));
        SetStatus(app, msg);
    } else {
        SetStatus(app, "Save failed: blur block not updated");
    }
    return ok;
}

static void SelectMode(ShowcaseApp* app, BlurMode mode) {
    if (mode < 0 || mode >= BLUR_MODE_COUNT) {
        return;
    }
    if (app->selected != mode) {
        app->selected = mode;
        SyncSlidersFromMode(app);
        app->regionsForceSend = true;
        if (app->liveGlobal) {
            app->globalDirty = true;
        }
        app->dirty = true;
    }
}

static void FormatParamSummary(BlurMode mode, const BlurParams* p, char* out, size_t outSize) {
    switch (mode) {
    case BLUR_NONE:
        snprintf(out, outSize, "Unblurred reference");
        break;
    case BLUR_DUAL_KAWASE:
        snprintf(out, outSize, "iter %d \xC2\xB7 off %.1f", p->iterations, p->offset);
        break;
    case BLUR_GAUSSIAN:
        snprintf(out, outSize, "r %d \xC2\xB7 \xCF\x83 %.1f \xC2\xB7 p %d \xC2\xB7 ds %d", p->radius, p->deviation, p->passes,
                 p->downsample);
        break;
    case BLUR_BOX:
        snprintf(out, outSize, "r %d \xC2\xB7 p %d \xC2\xB7 ds %d", p->radius, p->passes, p->downsample);
        break;
    case BLUR_PROGRESSIVE:
        snprintf(out, outSize, "%.0f\xC2\xB0 \xC2\xB7 \xCF\x83 %.0f\xE2\x86\x92%.0f \xC2\xB7 c %.1f", p->progAngle,
                 p->progSigmaMin, p->progSigmaMax, p->progCurve);
        break;
    case BLUR_LIQUID_GLASS:
        snprintf(out, outSize, "ior %.2f \xC2\xB7 %s \xC2\xB7 d %.3f \xC2\xB7 f %.0f", p->glassIor,
                 p->glassProfile == 1 ? "circ" : "sq", p->glassDispersion, p->glassFrost);
        break;
    default:
        out[0] = '\0';
        break;
    }
}

static void RenderParamSlider(const char* labelId, const char* sliderId, const char* label, const char* valueText,
                              float width, SliderState* state, UiMouseState mouse, bool* outChanged,
                              Clay_Color textCol, Clay_Color mutedCol) {
    CLAY(CLAY_SID(DynStr(labelId)), {.layout = {.sizing = {CLAY_SIZING_FIXED(width), CLAY_SIZING_FIT(0)},
                                        .layoutDirection = CLAY_TOP_TO_BOTTOM,
                                        .childGap = 6}}) {
        CLAY(CLAY_ID_LOCAL("Row"), {.layout = {.sizing = {CLAY_SIZING_FIXED(width), CLAY_SIZING_FIT(0)},
                                               .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
            CLAY_TEXT(DynStr(label),
                      CLAY_TEXT_CONFIG({.fontId = FONT_ID_GOOGLE_SANS, .fontSize = 13, .textColor = mutedCol}));
            CLAY(CLAY_ID_LOCAL("Spacer"), {.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(1)}}}) {}
            CLAY_TEXT(DynStr(valueText),
                      CLAY_TEXT_CONFIG({.fontId = FONT_ID_GOOGLE_SANS, .fontSize = 13, .textColor = textCol}));
        }
        if (Slider(CLAY_SID(DynStr(sliderId)), width, state, mouse)) {
            if (outChanged) {
                *outChanged = true;
            }
        }
    }
}

static void RenderResizeGrip(SDL_Renderer* renderer, int winW, int winH) {
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(renderer, XDE_RGB(XDE_DARK_MUTED), 130);
    for (int i = 0; i < 3; i++) {
        float off = 5.0f + (float)i * 4.5f;
        SDL_RenderLine(renderer, (float)winW - off, (float)winH - 4.0f, (float)winW - 4.0f, (float)winH - off);
    }
}

static void RenderFrame(ShowcaseApp* app, float dt, UiMouseState mouse) {
    uint64_t nowMs = SDL_GetTicks();
    mouse.deltaTime = dt;
    mouse.theme = 1.0f;

    Clay_Color barBg = {20, 22, 27, 245};
    Clay_Color borderCol = {XDE_RGB(XDE_DARK_BORDER), 175};
    Clay_Color subtleBorder = {XDE_RGB(XDE_DARK_TEXT), 52};
    Clay_Color accentCol = UI_DARK(ACCENT);
    Clay_Color dangerCol = UI_DARK(DANGER);
    Clay_Color textCol = UI_DARK(TEXT);
    Clay_Color mutedCol = UI_DARK(MUTED);
    Clay_Color pillBg = {16, 17, 21, 188};
    Clay_Color paneTint = {16, 17, 21, (float)ClampInt((int)lroundf((float)app->tintPercent * 2.55f), 0, 180)};

    static char summaryBufs[BLUR_MODE_COUNT][96];
    static char valIter[16];
    static char valOff[16];
    static char valRad[16];
    static char valSig[16];
    static char valPass[16];
    static char valDs[16];
    static char valTint[16];
    static char valCorner[16];
    static char valPAngle[16];
    static char valPStart[16];
    static char valPEnd[16];
    static char valPSMin[16];
    static char valPSMax[16];
    static char valPCurve[16];
    static char valGIor[16];
    static char valGThick[16];
    static char valGBevel[16];
    static char valGDisp[16];
    static char valGFrost[16];
    static char valGSpec[16];
    static char valGSat[16];

    for (int i = 0; i < BLUR_MODE_COUNT; i++) {
        FormatParamSummary((BlurMode)i, &app->params[i], summaryBufs[i], sizeof(summaryBufs[i]));
    }

    BlurParams* active = &app->params[app->selected];
    snprintf(valIter, sizeof(valIter), "%d", active->iterations);
    snprintf(valOff, sizeof(valOff), "%.1f", active->offset);
    snprintf(valRad, sizeof(valRad), "%d px", active->radius);
    snprintf(valSig, sizeof(valSig), "%.1f", active->deviation);
    snprintf(valPass, sizeof(valPass), "%d", active->passes);
    snprintf(valDs, sizeof(valDs), "%dx", active->downsample);
    snprintf(valPAngle, sizeof(valPAngle), "%.0f\xC2\xB0", active->progAngle);
    snprintf(valPStart, sizeof(valPStart), "%.2f", active->progStart);
    snprintf(valPEnd, sizeof(valPEnd), "%.2f", active->progEnd);
    snprintf(valPSMin, sizeof(valPSMin), "%.1f px", active->progSigmaMin);
    snprintf(valPSMax, sizeof(valPSMax), "%.1f px", active->progSigmaMax);
    snprintf(valPCurve, sizeof(valPCurve), "%.2f", active->progCurve);
    snprintf(valGIor, sizeof(valGIor), "%.2f", active->glassIor);
    snprintf(valGThick, sizeof(valGThick), "%.0f px", active->glassThickness);
    snprintf(valGBevel, sizeof(valGBevel), "%.0f px", active->glassBevel);
    snprintf(valGDisp, sizeof(valGDisp), "%.3f", active->glassDispersion);
    snprintf(valGFrost, sizeof(valGFrost), "%.1f px", active->glassFrost);
    snprintf(valGSpec, sizeof(valGSpec), "%.2f", active->glassSpecular);
    snprintf(valGSat, sizeof(valGSat), "%.2f", active->glassSaturation);
    snprintf(valTint, sizeof(valTint), "%d%%", app->tintPercent);
    snprintf(valCorner, sizeof(valCorner), "%d px", app->cornerRadius);

    bool showStatus = app->statusMsg[0] != '\0' && nowMs < app->statusUntilMs;
    bool connected = app->ipcFd >= 0;
    Clay_Color statusDot = connected ? accentCol : dangerCol;
    const char* statusLabel = connected ? "Connected" : "Offline";

    bool clickedAll = false;
    bool clickedSingle = false;
    bool toggledLive = false;
    bool clickedApply = false;
    bool clickedSave = false;
    bool clickedReset = false;
    bool clickedClose = false;
    bool clickedCompareKawase = false;
    bool clickedGlassProfile = false;
    int clickedMode = -1;
    bool paramChanged = false;
    bool surfaceChanged = false;
    bool overHeaderControl = false;

    Clay_SetLayoutDimensions((Clay_Dimensions){(float)app->winW, (float)app->winH});
    Clay_BeginLayout();

    CLAY(CLAY_ID("ShowcaseRoot"),
         {.layout = {.sizing = {CLAY_SIZING_FIXED((float)app->winW), CLAY_SIZING_FIXED((float)app->winH)},
                     .layoutDirection = CLAY_TOP_TO_BOTTOM}}) {
        CLAY(CLAY_ID("ShowcaseHeader"),
             {.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(SHOWCASE_HEADER_H)},
                         .padding = {.left = 14, .right = 10},
                         .childGap = 8,
                         .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}},
              .backgroundColor = barBg,
              .border = {.width = {.bottom = 1}, .color = borderCol}}) {
            CLAY_TEXT(CLAY_STRING("Blur Showcase"),
                      CLAY_TEXT_CONFIG({.fontId = FONT_ID_GOOGLE_SANS, .fontSize = 15, .textColor = textCol}));

            CLAY(CLAY_ID("IpcPill"), {.layout = {.padding = {.left = 8, .right = 8, .top = 3, .bottom = 3},
                                                 .childGap = 6,
                                                 .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}},
                                      .cornerRadius = CLAY_CORNER_RADIUS(10),
                                      .backgroundColor = {XDE_RGB(XDE_DARK_BACKGROUND), 190}}) {
                CLAY(CLAY_ID("IpcDot"),
                     {.layout = {.sizing = {CLAY_SIZING_FIXED(7), CLAY_SIZING_FIXED(7)}},
                      .cornerRadius = CLAY_CORNER_RADIUS(4),
                      .backgroundColor = statusDot}) {}
                CLAY_TEXT(DynStr(statusLabel),
                          CLAY_TEXT_CONFIG({.fontId = FONT_ID_GOOGLE_SANS, .fontSize = 12, .textColor = mutedCol}));
            }

            CLAY(CLAY_ID("HeaderSpacer"), {.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(1)}}}) {}

            if (Clay_PointerOver(CLAY_ID("BtnModeAll")) || Clay_PointerOver(CLAY_ID("BtnModeSingle")) ||
                Clay_PointerOver(CLAY_ID("SwLiveGlobal")) || Clay_PointerOver(CLAY_ID("BtnApply")) ||
                Clay_PointerOver(CLAY_ID("BtnSave")) || Clay_PointerOver(CLAY_ID("BtnClose"))) {
                overHeaderControl = true;
            }

            clickedAll = Button(CLAY_ID("BtnModeAll"), CLAY_STRING("All (6)"),
                                !app->singleMode ? BUTTON_VARIANT_DARK : BUTTON_VARIANT_OUTLINE, &app->btnAll, mouse);
            clickedSingle = Button(CLAY_ID("BtnModeSingle"), CLAY_STRING("Single"),
                                   app->singleMode ? BUTTON_VARIANT_DARK : BUTTON_VARIANT_OUTLINE, &app->btnSingle,
                                   mouse);

            CLAY(CLAY_ID("LiveWrap"), {.layout = {.padding = {.left = 6, .right = 2},
                                                  .childGap = 6,
                                                  .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
                CLAY_TEXT(CLAY_STRING("Live"),
                          CLAY_TEXT_CONFIG({.fontId = FONT_ID_GOOGLE_SANS, .fontSize = 12, .textColor = mutedCol}));
                toggledLive = Switch(CLAY_ID("SwLiveGlobal"), &app->swLiveGlobal, mouse);
            }

            clickedApply = Button(CLAY_ID("BtnApply"), CLAY_STRING("Apply"), BUTTON_VARIANT_SURFACE, &app->btnApply,
                                  mouse);
            clickedSave =
                Button(CLAY_ID("BtnSave"), CLAY_STRING("Save"), BUTTON_VARIANT_DARK, &app->btnSave, mouse);
            clickedClose =
                Button(CLAY_ID("BtnClose"), CLAY_STRING("x"), BUTTON_VARIANT_OUTLINE, &app->btnClose, mouse);
        }

        CLAY(CLAY_ID("ShowcaseStage"),
             {.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)},
                         .layoutDirection = CLAY_TOP_TO_BOTTOM,
                         .padding = {.left = SHOWCASE_STAGE_PAD,
                                     .right = SHOWCASE_STAGE_PAD,
                                     .top = SHOWCASE_STAGE_PAD,
                                     .bottom = SHOWCASE_STAGE_PAD},
                         .childGap = SHOWCASE_STAGE_GAP}}) {
            if (app->singleMode) {
                BlurMode m = app->selected;
                CLAY(CLAY_ID("ShowcasePaneSingle"),
                     {.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)},
                                 .padding = {.left = 12, .right = 12, .top = 12, .bottom = 12}},
                      .cornerRadius = CLAY_CORNER_RADIUS((float)app->cornerRadius),
                      .backgroundColor = paneTint,
                      .border = {.width = {.left = 2, .right = 2, .top = 2, .bottom = 2}, .color = accentCol}}) {
                    CLAY(CLAY_ID("SingleLabelPill"),
                         {.layout = {.padding = {.left = 10, .right = 12, .top = 6, .bottom = 7},
                                     .layoutDirection = CLAY_TOP_TO_BOTTOM,
                                     .childGap = 2},
                          .cornerRadius = CLAY_CORNER_RADIUS(8),
                          .backgroundColor = pillBg}) {
                        CLAY_TEXT(DynStr(BlurMode_Label(m)),
                                  CLAY_TEXT_CONFIG({.fontId = FONT_ID_GOOGLE_SANS,
                                                    .fontSize = 14,
                                                    .textColor = textCol}));
                        CLAY_TEXT(DynStr(summaryBufs[m]),
                                  CLAY_TEXT_CONFIG({.fontId = FONT_ID_GOOGLE_SANS,
                                                    .fontSize = 12,
                                                    .textColor = mutedCol}));
                    }
                }
            } else {
                static const char* const paneTitles[BLUR_MODE_COUNT] = {
                    "1 None",
                    "2 Dual Kawase",
                    "3 Gaussian",
                    "4 Box",
                    "5 Progressive",
                    "6 Liquid Glass",
                };
                for (int row = 0; row < 2; row++) {
                    CLAY(CLAY_IDI("StageRow", row),
                         {.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)},
                                     .childGap = SHOWCASE_STAGE_GAP}}) {
                        for (int col = 0; col < 3; col++) {
                            int i = row * 3 + col;
                            bool isSel = (i == (int)app->selected);
                            Clay_ElementId paneId = CLAY_IDI("ShowcasePane", i);
                            if (Clay_PointerOver(paneId) && mouse.pressed) {
                                clickedMode = i;
                            }
                            uint16_t bw = isSel ? 2 : 1;
                            CLAY(paneId,
                                 {.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)},
                                             .padding = {.left = 10, .right = 10, .top = 10, .bottom = 10}},
                                  .cornerRadius = CLAY_CORNER_RADIUS((float)app->cornerRadius),
                                  .backgroundColor = paneTint,
                                  .border = {.width = {.left = bw, .right = bw, .top = bw, .bottom = bw},
                                             .color = isSel ? accentCol : subtleBorder}}) {
                                CLAY(CLAY_IDI("PanePill", i),
                                     {.layout = {.padding = {.left = 10, .right = 12, .top = 6, .bottom = 7},
                                                 .layoutDirection = CLAY_TOP_TO_BOTTOM,
                                                 .childGap = 2},
                                      .cornerRadius = CLAY_CORNER_RADIUS(8),
                                      .backgroundColor = pillBg}) {
                                    CLAY_TEXT(DynStr(paneTitles[i]),
                                              CLAY_TEXT_CONFIG({.fontId = FONT_ID_GOOGLE_SANS,
                                                                .fontSize = 13,
                                                                .textColor = isSel ? accentCol : textCol}));
                                    CLAY_TEXT(DynStr(summaryBufs[i]),
                                              CLAY_TEXT_CONFIG({.fontId = FONT_ID_GOOGLE_SANS,
                                                                .fontSize = 11,
                                                                .textColor = mutedCol}));
                                }
                            }
                        }
                    }
                }
            }
        }

        CLAY(CLAY_ID("ShowcaseFooter"),
             {.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(SHOWCASE_FOOTER_H)},
                         .padding = {.left = 14, .right = 14, .top = 10, .bottom = 10},
                         .layoutDirection = CLAY_TOP_TO_BOTTOM,
                         .childGap = 8},
              .backgroundColor = barBg,
              .border = {.width = {.top = 1}, .color = borderCol}}) {
            CLAY(CLAY_ID("FooterModeRow"),
                 {.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)},
                             .childGap = 8,
                             .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
                for (int i = 0; i < BLUR_MODE_COUNT; i++) {
                    bool isSel = (i == (int)app->selected);
                    if (Button(CLAY_IDI("BtnModeTab", i), DynStr(BlurMode_Label((BlurMode)i)),
                               isSel ? BUTTON_VARIANT_DARK : BUTTON_VARIANT_OUTLINE, &app->btnModes[i], mouse)) {
                        clickedMode = i;
                    }
                }
                clickedReset =
                    Button(CLAY_ID("BtnReset"), CLAY_STRING("Reset"), BUTTON_VARIANT_OUTLINE, &app->btnReset, mouse);

                CLAY(CLAY_ID("FooterStatusSpacer"),
                     {.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(1)}}}) {}
                if (showStatus) {
                    CLAY_TEXT(DynStr(app->statusMsg),
                              CLAY_TEXT_CONFIG({.fontId = FONT_ID_GOOGLE_SANS,
                                                .fontSize = 12,
                                                .textColor = accentCol}));
                }
            }

            float innerW = (float)(app->winW - 28);
            const float paramGap = 24.0f;
            CLAY(CLAY_ID("FooterParamsRow"),
                 {.layout = {.sizing = {CLAY_SIZING_FIXED(innerW), CLAY_SIZING_FIXED(104)},
                             .layoutDirection = CLAY_TOP_TO_BOTTOM,
                             .childGap = 10,
                             .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
                if (app->selected == BLUR_NONE) {
                    CLAY(CLAY_ID("NoneRow"),
                         {.layout = {.sizing = {CLAY_SIZING_FIXED(innerW), CLAY_SIZING_FIXED(46)},
                                     .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
                        CLAY_TEXT(CLAY_STRING("No blur pass (sharp reference behind pane)"),
                                  CLAY_TEXT_CONFIG({.fontId = FONT_ID_GOOGLE_SANS,
                                                    .fontSize = 13,
                                                    .textColor = mutedCol}));
                        CLAY(CLAY_ID("NoneSpacer"), {.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(1)}}}) {}
                        clickedCompareKawase = Button(CLAY_ID("BtnJumpKawase"), CLAY_STRING("Tune Dual Kawase"),
                                                      BUTTON_VARIANT_SURFACE, &app->btnCompareKawase, mouse);
                    }
                } else if (app->selected == BLUR_DUAL_KAWASE) {
                    CLAY(CLAY_ID("DkRow"),
                         {.layout = {.sizing = {CLAY_SIZING_FIXED(innerW), CLAY_SIZING_FIXED(46)},
                                     .childGap = (uint16_t)paramGap,
                                     .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
                        float w = (innerW - paramGap) * 0.5f;
                        RenderParamSlider("LblIter", "SlIter", "Iterations", valIter, w, &app->slIterations, mouse,
                                          &paramChanged, textCol, mutedCol);
                        RenderParamSlider("LblOff", "SlOff", "Offset", valOff, w, &app->slOffset, mouse, &paramChanged,
                                          textCol, mutedCol);
                    }
                } else if (app->selected == BLUR_GAUSSIAN) {
                    CLAY(CLAY_ID("GaussRow"),
                         {.layout = {.sizing = {CLAY_SIZING_FIXED(innerW), CLAY_SIZING_FIXED(46)},
                                     .childGap = (uint16_t)paramGap,
                                     .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
                        float w = (innerW - paramGap * 3.0f) * 0.25f;
                        RenderParamSlider("LblGRad", "SlGRad", "Radius", valRad, w, &app->slRadius, mouse,
                                          &paramChanged, textCol, mutedCol);
                        RenderParamSlider("LblGSig", "SlGSig", "Sigma", valSig, w, &app->slSigma, mouse, &paramChanged,
                                          textCol, mutedCol);
                        RenderParamSlider("LblGPass", "SlGPass", "Passes", valPass, w, &app->slPasses, mouse,
                                          &paramChanged, textCol, mutedCol);
                        RenderParamSlider("LblGDs", "SlGDs", "Downsample", valDs, w, &app->slDownsample, mouse,
                                          &paramChanged, textCol, mutedCol);
                    }
                } else if (app->selected == BLUR_BOX) {
                    CLAY(CLAY_ID("BoxRow"),
                         {.layout = {.sizing = {CLAY_SIZING_FIXED(innerW), CLAY_SIZING_FIXED(46)},
                                     .childGap = (uint16_t)paramGap,
                                     .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
                        float w = (innerW - paramGap * 2.0f) / 3.0f;
                        RenderParamSlider("LblBRad", "SlBRad", "Radius", valRad, w, &app->slRadius, mouse,
                                          &paramChanged, textCol, mutedCol);
                        RenderParamSlider("LblBPass", "SlBPass", "Passes", valPass, w, &app->slPasses, mouse,
                                          &paramChanged, textCol, mutedCol);
                        RenderParamSlider("LblBDs", "SlBDs", "Downsample", valDs, w, &app->slDownsample, mouse,
                                          &paramChanged, textCol, mutedCol);
                    }
                } else if (app->selected == BLUR_PROGRESSIVE) {
                    float w = (innerW - paramGap * 2.0f) / 3.0f;
                    CLAY(CLAY_ID("ProgRowA"),
                         {.layout = {.sizing = {CLAY_SIZING_FIXED(innerW), CLAY_SIZING_FIXED(42)},
                                     .childGap = (uint16_t)paramGap,
                                     .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
                        RenderParamSlider("LblPAngle", "SlPAngle", "Angle", valPAngle, w, &app->slProgAngle, mouse,
                                          &paramChanged, textCol, mutedCol);
                        RenderParamSlider("LblPStart", "SlPStart", "Start", valPStart, w, &app->slProgStart, mouse,
                                          &paramChanged, textCol, mutedCol);
                        RenderParamSlider("LblPEnd", "SlPEnd", "End", valPEnd, w, &app->slProgEnd, mouse, &paramChanged,
                                          textCol, mutedCol);
                    }
                    CLAY(CLAY_ID("ProgRowB"),
                         {.layout = {.sizing = {CLAY_SIZING_FIXED(innerW), CLAY_SIZING_FIXED(42)},
                                     .childGap = (uint16_t)paramGap,
                                     .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
                        RenderParamSlider("LblPSMin", "SlPSMin", "Sigma min", valPSMin, w, &app->slProgSigmaMin, mouse,
                                          &paramChanged, textCol, mutedCol);
                        RenderParamSlider("LblPSMax", "SlPSMax", "Sigma max", valPSMax, w, &app->slProgSigmaMax, mouse,
                                          &paramChanged, textCol, mutedCol);
                        RenderParamSlider("LblPCurve", "SlPCurve", "Curve", valPCurve, w, &app->slProgCurve, mouse,
                                          &paramChanged, textCol, mutedCol);
                    }
                } else if (app->selected == BLUR_LIQUID_GLASS) {
                    float w = (innerW - paramGap * 3.0f) * 0.25f;
                    CLAY(CLAY_ID("GlassRowA"),
                         {.layout = {.sizing = {CLAY_SIZING_FIXED(innerW), CLAY_SIZING_FIXED(52)},
                                     .childGap = (uint16_t)paramGap,
                                     .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
                        RenderParamSlider("LblGIor", "SlGIor", "IOR", valGIor, w, &app->slGlassIor, mouse,
                                          &paramChanged, textCol, mutedCol);
                        RenderParamSlider("LblGThick", "SlGThick", "Thickness", valGThick, w, &app->slGlassThickness,
                                          mouse, &paramChanged, textCol, mutedCol);
                        RenderParamSlider("LblGBevel", "SlGBevel", "Bevel", valGBevel, w, &app->slGlassBevel, mouse,
                                          &paramChanged, textCol, mutedCol);
                        CLAY(CLAY_ID("GlassProfileBox"),
                             {.layout = {.sizing = {CLAY_SIZING_FIXED(w), CLAY_SIZING_FIT(0)},
                                         .layoutDirection = CLAY_TOP_TO_BOTTOM,
                                         .childGap = 4}}) {
                            CLAY_TEXT(CLAY_STRING("Bevel profile"),
                                      CLAY_TEXT_CONFIG({.fontId = FONT_ID_GOOGLE_SANS,
                                                        .fontSize = 12,
                                                        .textColor = mutedCol}));
                            clickedGlassProfile =
                                Button(CLAY_ID("BtnGlassProfile"),
                                       active->glassProfile == 1 ? CLAY_STRING("Circle") : CLAY_STRING("Squircle"),
                                       BUTTON_VARIANT_SURFACE, &app->btnGlassProfile, mouse);
                        }
                    }
                    CLAY(CLAY_ID("GlassRowB"),
                         {.layout = {.sizing = {CLAY_SIZING_FIXED(innerW), CLAY_SIZING_FIXED(42)},
                                     .childGap = (uint16_t)paramGap,
                                     .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
                        RenderParamSlider("LblGDisp", "SlGDisp", "Dispersion", valGDisp, w, &app->slGlassDispersion,
                                          mouse, &paramChanged, textCol, mutedCol);
                        RenderParamSlider("LblGFrost", "SlGFrost", "Frost", valGFrost, w, &app->slGlassFrost, mouse,
                                          &paramChanged, textCol, mutedCol);
                        RenderParamSlider("LblGSpec", "SlGSpec", "Specular", valGSpec, w, &app->slGlassSpecular, mouse,
                                          &paramChanged, textCol, mutedCol);
                        RenderParamSlider("LblGSat", "SlGSat", "Saturation", valGSat, w, &app->slGlassSaturation, mouse,
                                          &paramChanged, textCol, mutedCol);
                    }
                }
            }

            CLAY(CLAY_ID("FooterSurfaceRow"),
                 {.layout = {.sizing = {CLAY_SIZING_FIXED(innerW), CLAY_SIZING_FIT(0)},
                             .padding = {.right = 10},
                             .childGap = 20,
                             .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
                float sw = SDL_clamp((innerW - 380.0f) * 0.5f, 110.0f, 176.0f);
                RenderParamSlider("LblTint", "SlTint", "Glass tint", valTint, sw, &app->slTint, mouse, &surfaceChanged,
                                  textCol, mutedCol);
                RenderParamSlider("LblCorner", "SlCorner", "Corners", valCorner, sw, &app->slCorners, mouse,
                                  &surfaceChanged, textCol, mutedCol);
                CLAY(CLAY_ID("HintSpacer"), {.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(1)}}}) {}
                CLAY_TEXT(CLAY_STRING("1-6 mode \xC2\xB7 V split \xC2\xB7 G live \xC2\xB7 S save \xC2\xB7 R reset \xC2\xB7 Esc"),
                          CLAY_TEXT_CONFIG({.fontId = FONT_ID_GOOGLE_SANS, .fontSize = 11, .textColor = mutedCol}));
            }
        }
    }

    Clay_RenderCommandArray cmds = Clay_EndLayout(Ui_ClampDt(dt));

    SentRegion regions[BLUR_MODE_COUNT];
    int regionCount = 0;
    if (app->singleMode) {
        Clay_ElementData d = Clay_GetElementData(CLAY_ID("ShowcasePaneSingle"));
        if (d.found && d.boundingBox.width > 1.0f && d.boundingBox.height > 1.0f) {
            regions[regionCount++] = (SentRegion){
                .x = (int)lroundf(d.boundingBox.x),
                .y = (int)lroundf(d.boundingBox.y),
                .w = (int)lroundf(d.boundingBox.width),
                .h = (int)lroundf(d.boundingBox.height),
                .cornerRadius = app->cornerRadius,
                .mode = app->selected,
                .params = app->params[app->selected],
            };
        }
    } else {
        for (int i = 0; i < BLUR_MODE_COUNT; i++) {
            Clay_ElementData d = Clay_GetElementData(CLAY_IDI("ShowcasePane", i));
            if (d.found && d.boundingBox.width > 1.0f && d.boundingBox.height > 1.0f) {
                regions[regionCount++] = (SentRegion){
                    .x = (int)lroundf(d.boundingBox.x),
                    .y = (int)lroundf(d.boundingBox.y),
                    .w = (int)lroundf(d.boundingBox.width),
                    .h = (int)lroundf(d.boundingBox.height),
                    .cornerRadius = app->cornerRadius,
                    .mode = (BlurMode)i,
                    .params = app->params[i],
                };
            }
        }
    }

    app->headerHovered = (mouse.y >= 0.0f && mouse.y < SHOWCASE_HEADER_H && !overHeaderControl);

    if (clickedClose) {
        app->running = false;
    }
    if (clickedAll) {
        app->singleMode = false;
        app->regionsForceSend = true;
        app->dirty = true;
    }
    if (clickedSingle) {
        app->singleMode = true;
        app->regionsForceSend = true;
        app->dirty = true;
    }
    if (toggledLive) {
        app->liveGlobal = app->swLiveGlobal.checked;
        if (app->liveGlobal) {
            app->globalDirty = true;
            SetStatus(app, "Live global sync ON");
        } else {
            SetStatus(app, "Live global sync OFF");
        }
    }
    if (clickedApply) {
        if (Ipc_SendBlurSet(app, app->selected)) {
            char msg[96];
            snprintf(msg, sizeof(msg), "Applied %s globally", BlurMode_Label(app->selected));
            SetStatus(app, msg);
        } else {
            SetStatus(app, "IPC offline: cannot apply");
        }
    }
    if (clickedSave) {
        SaveBlurToConfig(app);
    }
    if (clickedReset) {
        ResetModeParams(app, app->selected);
        SyncSlidersFromMode(app);
        app->regionsForceSend = true;
        if (app->liveGlobal) {
            app->globalDirty = true;
        }
        SetStatus(app, "Reset current mode defaults");
    }
    if (clickedCompareKawase) {
        SelectMode(app, BLUR_DUAL_KAWASE);
    } else if (clickedMode >= 0 && clickedMode < BLUR_MODE_COUNT) {
        SelectMode(app, (BlurMode)clickedMode);
    }

    if (clickedGlassProfile) {
        BlurParams* gp = &app->params[BLUR_LIQUID_GLASS];
        gp->glassProfile = (gp->glassProfile == 1) ? 0 : 1;
        app->regionsForceSend = true;
        if (app->liveGlobal) {
            app->globalDirty = true;
        }
        app->dirty = true;
    }

    if (paramChanged) {
        BlurMode m = app->selected;
        BlurParams* p = &app->params[m];
        bool effChanged = false;
        if (m == BLUR_DUAL_KAWASE) {
            int iter = IntFromNorm(app->slIterations.value, 1, 6);
            float off = FloatFromNorm(app->slOffset.value, 0.2f, 6.0f, 0.1f);
            effChanged = (iter != p->iterations || fabsf(off - p->offset) > 0.005f);
            p->iterations = iter;
            p->offset = off;
        } else if (m == BLUR_GAUSSIAN) {
            int rad = IntFromNorm(app->slRadius.value, 1, 30);
            float sig = FloatFromNorm(app->slSigma.value, 0.5f, 20.0f, 0.1f);
            int pass = IntFromNorm(app->slPasses.value, 1, 4);
            int ds = IntFromNorm(app->slDownsample.value, 1, 4);
            effChanged = (rad != p->radius || fabsf(sig - p->deviation) > 0.005f || pass != p->passes ||
                          ds != p->downsample);
            p->radius = rad;
            p->deviation = sig;
            p->passes = pass;
            p->downsample = ds;
        } else if (m == BLUR_BOX) {
            int rad = IntFromNorm(app->slRadius.value, 1, 40);
            int pass = IntFromNorm(app->slPasses.value, 1, 5);
            int ds = IntFromNorm(app->slDownsample.value, 1, 4);
            effChanged = (rad != p->radius || pass != p->passes || ds != p->downsample);
            p->radius = rad;
            p->passes = pass;
            p->downsample = ds;
        } else if (m == BLUR_PROGRESSIVE) {
            float ang = FloatFromNorm(app->slProgAngle.value, 0.0f, 360.0f, 1.0f);
            float st = FloatFromNorm(app->slProgStart.value, 0.0f, 1.0f, 0.01f);
            float en = FloatFromNorm(app->slProgEnd.value, 0.0f, 1.0f, 0.01f);
            float smin = FloatFromNorm(app->slProgSigmaMin.value, 0.0f, 20.0f, 0.5f);
            float smax = FloatFromNorm(app->slProgSigmaMax.value, 0.5f, 50.0f, 0.5f);
            float crv = FloatFromNorm(app->slProgCurve.value, 0.5f, 3.0f, 0.05f);
            effChanged = (fabsf(ang - p->progAngle) > 0.05f || fabsf(st - p->progStart) > 0.005f ||
                          fabsf(en - p->progEnd) > 0.005f || fabsf(smin - p->progSigmaMin) > 0.05f ||
                          fabsf(smax - p->progSigmaMax) > 0.05f || fabsf(crv - p->progCurve) > 0.005f);
            p->progAngle = ang;
            p->progStart = st;
            p->progEnd = en;
            p->progSigmaMin = smin;
            p->progSigmaMax = smax;
            p->progCurve = crv;
        } else if (m == BLUR_LIQUID_GLASS) {
            float ior = FloatFromNorm(app->slGlassIor.value, 1.05f, 2.20f, 0.01f);
            float thick = FloatFromNorm(app->slGlassThickness.value, 2.0f, 60.0f, 1.0f);
            float bevel = FloatFromNorm(app->slGlassBevel.value, 4.0f, 80.0f, 1.0f);
            float disp = FloatFromNorm(app->slGlassDispersion.value, 0.0f, 0.15f, 0.002f);
            float frost = FloatFromNorm(app->slGlassFrost.value, 0.0f, 30.0f, 0.5f);
            float spec = FloatFromNorm(app->slGlassSpecular.value, 0.0f, 1.50f, 0.02f);
            float sat = FloatFromNorm(app->slGlassSaturation.value, 0.80f, 1.80f, 0.02f);
            effChanged = (fabsf(ior - p->glassIor) > 0.005f || fabsf(thick - p->glassThickness) > 0.05f ||
                          fabsf(bevel - p->glassBevel) > 0.05f || fabsf(disp - p->glassDispersion) > 0.0005f ||
                          fabsf(frost - p->glassFrost) > 0.05f || fabsf(spec - p->glassSpecular) > 0.005f ||
                          fabsf(sat - p->glassSaturation) > 0.005f);
            p->glassIor = ior;
            p->glassThickness = thick;
            p->glassBevel = bevel;
            p->glassDispersion = disp;
            p->glassFrost = frost;
            p->glassSpecular = spec;
            p->glassSaturation = sat;
        }
        if (effChanged) {
            app->regionsForceSend = true;
            if (app->liveGlobal) {
                app->globalDirty = true;
            }
            app->dirty = true;
        }
    }

    if (surfaceChanged) {
        int nextTint = IntFromNorm(app->slTint.value, 0, 60);
        int nextCorner = IntFromNorm(app->slCorners.value, 0, 28);
        if (nextTint != app->tintPercent || nextCorner != app->cornerRadius) {
            app->tintPercent = nextTint;
            app->cornerRadius = nextCorner;
            app->regionsForceSend = true;
            app->dirty = true;
        }
    }

    Ipc_SyncRegions(app, regions, regionCount);
    if (app->globalDirty) {
        app->globalDirty = false;
        Ipc_SendBlurSet(app, app->selected);
    }

    SDL_SetRenderDrawBlendMode(app->rendererData.renderer, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(app->rendererData.renderer, 0, 0, 0, 0);
    SDL_RenderClear(app->rendererData.renderer);
    SDL_Clay_RenderClayCommands(&app->rendererData, &cmds);
    RenderResizeGrip(app->rendererData.renderer, app->winW, app->winH);
    SDL_RenderPresent(app->rendererData.renderer);
}

static bool AnyAnimating(const ShowcaseApp* app) {
    ButtonState const* btns[] = {&app->btnAll,      &app->btnSingle,       &app->btnApply,        &app->btnSave,
                                 &app->btnReset,    &app->btnClose,        &app->btnCompareKawase, &app->btnGlassProfile,
                                 &app->btnModes[0], &app->btnModes[1],     &app->btnModes[2],     &app->btnModes[3],
                                 &app->btnModes[4], &app->btnModes[5]};
    for (size_t i = 0; i < sizeof(btns) / sizeof(btns[0]); i++) {
        if ((btns[i]->hoverProgress > 0.001f && btns[i]->hoverProgress < 0.999f) ||
            (btns[i]->pressProgress > 0.001f && btns[i]->pressProgress < 0.999f)) {
            return true;
        }
    }
    if (app->swLiveGlobal.toggleProgress > 0.001f && app->swLiveGlobal.toggleProgress < 0.999f) {
        return true;
    }
    SliderState const* sls[] = {
        &app->slIterations,      &app->slOffset,      &app->slRadius,         &app->slSigma,
        &app->slPasses,          &app->slDownsample,  &app->slProgAngle,      &app->slProgStart,
        &app->slProgEnd,         &app->slProgSigmaMin, &app->slProgSigmaMax,  &app->slProgCurve,
        &app->slGlassIor,        &app->slGlassThickness, &app->slGlassBevel,  &app->slGlassDispersion,
        &app->slGlassFrost,      &app->slGlassSpecular, &app->slGlassSaturation,
        &app->slTint,            &app->slCorners,
    };
    for (size_t i = 0; i < sizeof(sls) / sizeof(sls[0]); i++) {
        if (sls[i]->dragging || (sls[i]->hoverProgress > 0.001f && sls[i]->hoverProgress < 0.999f) ||
            (sls[i]->dragProgress > 0.001f && sls[i]->dragProgress < 0.999f)) {
            return true;
        }
    }
    return false;
}

static void PrintUsage(const char* prog) {
    printf("Usage: %s [options]\n\n", prog ? prog : "xde-blur-showcase");
    printf("Live showcase window for all xde-compositor blur algorithms.\n\n");
    printf("Options:\n");
    printf("  -c, --config <path>   Path to compositor.lua used by Save\n");
    printf("  -s, --socket <path>   Override compositor IPC socket path\n");
    printf("  -h, --help            Show this help message and exit\n");
}

int main(int argc, char** argv) {
    ShowcaseApp app;
    memset(&app, 0, sizeof(app));
    app.ipcFd = -1;
    app.winW = SHOWCASE_INIT_W;
    app.winH = SHOWCASE_INIT_H;
    app.selected = BLUR_DUAL_KAWASE;
    app.running = true;
    app.dirty = true;
    app.regionsForceSend = true;
    app.lastSentCount = -1;
    app.syncRetryIdx = 3;
    ResetAllParams(&app);
    SyncSlidersFromMode(&app);

    for (int i = 1; i < argc; i++) {
        if ((strcmp(argv[i], "--config") == 0 || strcmp(argv[i], "-c") == 0) && i + 1 < argc) {
            snprintf(app.customConfig, sizeof(app.customConfig), "%s", argv[++i]);
        } else if ((strcmp(argv[i], "--socket") == 0 || strcmp(argv[i], "-s") == 0) && i + 1 < argc) {
            snprintf(app.customSocket, sizeof(app.customSocket), "%s", argv[++i]);
        } else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            PrintUsage(argv[0]);
            return 0;
        } else {
            fprintf(stderr, "xde-blur-showcase: unknown option: %s\n", argv[i]);
            PrintUsage(argv[0]);
            return 1;
        }
    }

    signal(SIGTERM, HandleSignal);
    signal(SIGINT, HandleSignal);
    signal(SIGPIPE, SIG_IGN);

    if (!SDL_Init(SDL_INIT_VIDEO) || !TTF_Init()) {
        fprintf(stderr, "xde-blur-showcase: SDL/TTF init failed: %s\n", SDL_GetError());
        return 1;
    }

    SDL_WindowFlags flags = SDL_WINDOW_BORDERLESS | SDL_WINDOW_TRANSPARENT | SDL_WINDOW_RESIZABLE;
    if (!SDL_CreateWindowAndRenderer(SHOWCASE_WIN_TITLE, app.winW, app.winH, flags, &app.window,
                                     &app.rendererData.renderer)) {
        fprintf(stderr, "xde-blur-showcase: window creation failed: %s\n", SDL_GetError());
        TTF_Quit();
        SDL_Quit();
        return 1;
    }
    SDL_SetWindowMinimumSize(app.window, SHOWCASE_MIN_W, SHOWCASE_MIN_H);
    SDL_SetRenderVSync(app.rendererData.renderer, 1);
    SDL_SetRenderDrawBlendMode(app.rendererData.renderer, SDL_BLENDMODE_BLEND);
    ConfigureX11Window(&app);

    app.rendererData.textEngine = TTF_CreateRendererTextEngine(app.rendererData.renderer);
    app.rendererData.fonts = SDL_calloc(FONT_COUNT, sizeof(TTF_Font*));
    char fontPath[768];
    Ui_ResolveAssetPath("assets/fonts/GoogleSans-Regular.ttf", fontPath, sizeof(fontPath));
    app.rendererData.fonts[FONT_ID_GOOGLE_SANS] = TTF_OpenFont(fontPath, 14.0f);
    if (app.rendererData.fonts[FONT_ID_GOOGLE_SANS]) {
        TTF_SetFontHinting(app.rendererData.fonts[FONT_ID_GOOGLE_SANS], TTF_HINTING_LIGHT);
    }

    uint64_t clayMemSize = Clay_MinMemorySize();
    app.clayMem = malloc(clayMemSize);
    if (!app.clayMem) {
        fprintf(stderr, "xde-blur-showcase: out of memory\n");
        return 1;
    }
    Clay_Arena arena = Clay_CreateArenaWithCapacityAndMemory(clayMemSize, app.clayMem);
    Clay_Initialize(arena, (Clay_Dimensions){(float)app.winW, (float)app.winH}, (Clay_ErrorHandler){HandleClayErrors});
    Clay_SetMeasureTextFunction(Showcase_MeasureText, app.rendererData.fonts);

    uint64_t lastTickMs = SDL_GetTicks();
    while (app.running && !g_quitSignal) {
        uint64_t nowMs = SDL_GetTicks();
        float dt = (float)(nowMs - lastTickMs) / 1000.0f;
        lastTickMs = nowMs;

        Ipc_EnsureConnected(&app, nowMs);
        Ipc_Poll(&app);

        if (app.ipcFd >= 0 && app.syncRetryIdx < 3 && nowMs >= app.syncRetryAtMs[app.syncRetryIdx]) {
            app.syncRetryIdx++;
            app.regionsForceSend = true;
            app.dirty = true;
        }

        if (app.statusMsg[0] != '\0' && nowMs >= app.statusUntilMs) {
            app.statusMsg[0] = '\0';
            app.dirty = true;
        }

        UiMouseState mouse = {0};
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_EVENT_QUIT || ev.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) {
                app.running = false;
            } else if (ev.type == SDL_EVENT_WINDOW_RESIZED || ev.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED) {
                SDL_GetWindowSize(app.window, &app.winW, &app.winH);
                app.regionsForceSend = true;
                app.dirty = true;
            } else if (ev.type == SDL_EVENT_WINDOW_EXPOSED || ev.type == SDL_EVENT_WINDOW_SHOWN) {
                app.regionsForceSend = true;
                app.dirty = true;
                ScheduleRegionRetries(&app, nowMs);
            } else if (ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN && ev.button.button == SDL_BUTTON_LEFT) {
                mouse.pressed = true;
                app.dirty = true;
                if (ev.button.x >= (float)(app.winW - SHOWCASE_GRIP_SIZE) &&
                    ev.button.y >= (float)(app.winH - SHOWCASE_GRIP_SIZE)) {
                    app.resizingWindow = true;
                    SDL_GetGlobalMouseState(&app.dragStartGlobalX, &app.dragStartGlobalY);
                    app.dragStartWinW = app.winW;
                    app.dragStartWinH = app.winH;
                } else if (app.headerHovered && ev.button.y < SHOWCASE_HEADER_H) {
                    app.draggingWindow = true;
                    SDL_GetGlobalMouseState(&app.dragStartGlobalX, &app.dragStartGlobalY);
                    SDL_GetWindowPosition(app.window, &app.dragStartWinX, &app.dragStartWinY);
                }
            } else if (ev.type == SDL_EVENT_MOUSE_BUTTON_UP && ev.button.button == SDL_BUTTON_LEFT) {
                mouse.released = true;
                app.draggingWindow = false;
                app.resizingWindow = false;
                app.dirty = true;
            } else if (ev.type == SDL_EVENT_MOUSE_MOTION) {
                app.dirty = true;
                if (app.draggingWindow) {
                    float gx = 0.0f;
                    float gy = 0.0f;
                    SDL_GetGlobalMouseState(&gx, &gy);
                    SDL_SetWindowPosition(app.window, app.dragStartWinX + (int)lroundf(gx - app.dragStartGlobalX),
                                          app.dragStartWinY + (int)lroundf(gy - app.dragStartGlobalY));
                } else if (app.resizingWindow) {
                    float gx = 0.0f;
                    float gy = 0.0f;
                    SDL_GetGlobalMouseState(&gx, &gy);
                    int nw = app.dragStartWinW + (int)lroundf(gx - app.dragStartGlobalX);
                    int nh = app.dragStartWinH + (int)lroundf(gy - app.dragStartGlobalY);
                    if (nw < SHOWCASE_MIN_W) {
                        nw = SHOWCASE_MIN_W;
                    }
                    if (nh < SHOWCASE_MIN_H) {
                        nh = SHOWCASE_MIN_H;
                    }
                    SDL_SetWindowSize(app.window, nw, nh);
                }
            } else if (ev.type == SDL_EVENT_KEY_DOWN) {
                SDL_Keycode key = ev.key.key;
                if (key == SDLK_ESCAPE || key == SDLK_Q) {
                    app.running = false;
                } else if (key == SDLK_1) {
                    SelectMode(&app, BLUR_NONE);
                } else if (key == SDLK_2) {
                    SelectMode(&app, BLUR_DUAL_KAWASE);
                } else if (key == SDLK_3) {
                    SelectMode(&app, BLUR_GAUSSIAN);
                } else if (key == SDLK_4) {
                    SelectMode(&app, BLUR_BOX);
                } else if (key == SDLK_5) {
                    SelectMode(&app, BLUR_PROGRESSIVE);
                } else if (key == SDLK_6) {
                    SelectMode(&app, BLUR_LIQUID_GLASS);
                } else if (key == SDLK_TAB) {
                    SelectMode(&app, (BlurMode)(((int)app.selected + 1) % BLUR_MODE_COUNT));
                } else if (key == SDLK_V) {
                    app.singleMode = !app.singleMode;
                    app.regionsForceSend = true;
                    app.dirty = true;
                } else if (key == SDLK_G) {
                    app.liveGlobal = !app.liveGlobal;
                    app.swLiveGlobal.checked = app.liveGlobal;
                    if (app.liveGlobal) {
                        app.globalDirty = true;
                        SetStatus(&app, "Live global sync ON");
                    } else {
                        SetStatus(&app, "Live global sync OFF");
                    }
                } else if (key == SDLK_S) {
                    SaveBlurToConfig(&app);
                } else if (key == SDLK_R) {
                    ResetModeParams(&app, app.selected);
                    SyncSlidersFromMode(&app);
                    app.regionsForceSend = true;
                    if (app.liveGlobal) {
                        app.globalDirty = true;
                    }
                    SetStatus(&app, "Reset current mode defaults");
                }
            }
        }

        if (app.dirty || AnyAnimating(&app)) {
            float mx = 0.0f;
            float my = 0.0f;
            SDL_MouseButtonFlags btns = SDL_GetMouseState(&mx, &my);
            mouse.x = mx;
            mouse.y = my;
            mouse.down = (btns & SDL_BUTTON_LMASK) != 0;
            Clay_SetPointerState((Clay_Vector2){mx, my}, mouse.down);
            RenderFrame(&app, dt, mouse);
            app.dirty = false;
        } else {
            struct pollfd pfd;
            int timeoutMs = 20;
            if (app.ipcFd >= 0) {
                pfd.fd = app.ipcFd;
                pfd.events = POLLIN;
                pfd.revents = 0;
                poll(&pfd, 1, timeoutMs);
            } else {
                SDL_Delay((Uint32)timeoutMs);
            }
        }
    }

    Ipc_SendBlurClear(&app);
    Ipc_Disconnect(&app);

    free(app.clayMem);
    if (app.rendererData.fonts) {
        for (int i = 0; i < FONT_COUNT; i++) {
            if (app.rendererData.fonts[i]) {
                TTF_CloseFont(app.rendererData.fonts[i]);
            }
        }
        SDL_free(app.rendererData.fonts);
    }
    if (app.rendererData.textEngine) {
        TTF_DestroyRendererTextEngine(app.rendererData.textEngine);
    }
    if (app.rendererData.renderer) {
        SDL_DestroyRenderer(app.rendererData.renderer);
    }
    if (app.window) {
        SDL_DestroyWindow(app.window);
    }
    TTF_Quit();
    SDL_Quit();
    return 0;
}
