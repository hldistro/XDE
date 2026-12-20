#include "system_status.h"
#include "../common/xde_xkb.h"
#include <SDL3/SDL.h>
#include <X11/XKBlib.h>
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    bool ethUp;
    bool wifiUp;
    bool hasWifiAdapter;
    int wifiLevel;
    char wifiIface[64];
    Uint64 lastPollMs;
} SystemNetState;

typedef struct {
    Display* display;
    char code[8];
    int activeIndex;
    int count;
    int xkbGroupCount;
    SystemLayoutInfo layouts[SYSTEM_MAX_LAYOUTS];
    Uint64 lastPollMs;
} SystemLayoutState;

typedef struct {
    SDL_AtomicInt available;
    SDL_AtomicInt percent;
    SDL_AtomicInt muted;
    SDL_AtomicInt pendingPercent;
    SDL_AtomicInt pendingMute;
    SDL_AtomicInt quit;
    SDL_Mutex* mutex;
    SDL_Condition* cond;
    SDL_Thread* thread;
} SystemVolumeState;

static SystemNetState g_net = {.wifiLevel = -1};
static SystemLayoutState g_layout = {
    .code = "EN",
    .activeIndex = 0,
    .count = 2,
    .layouts = {{.code = "EN", .name = "English (US)", .group = 0}, {.code = "RU", .name = "Русский", .group = 1}}};
static SystemVolumeState g_vol = {0};
static bool g_initialized = false;

static void NormalizeLayoutCode(const char* raw, char* out, size_t outSize) {
    if (!raw || !raw[0]) {
        SDL_strlcpy(out, "EN", outSize);
        return;
    }

    char clean[32];
    size_t len = 0;
    while (raw[len] && raw[len] != '(' && raw[len] != ':' && raw[len] != ',' && len + 1 < sizeof(clean)) {
        clean[len] = (char)tolower((unsigned char)raw[len]);
        len++;
    }
    clean[len] = '\0';

    if (strcmp(clean, "us") == 0 || strcmp(clean, "gb") == 0 || strncmp(clean, "eng", 3) == 0) {
        SDL_strlcpy(out, "EN", outSize);
        return;
    }

    size_t j = 0;
    for (size_t i = 0; clean[i] && j < 2 && j + 1 < outSize; i++) {
        if (isalpha((unsigned char)clean[i])) {
            out[j++] = (char)toupper((unsigned char)clean[i]);
        }
    }
    out[j] = '\0';
    if (j == 0) {
        SDL_strlcpy(out, "EN", outSize);
    }
}

static void FormatLayoutDisplayName(const char* raw, const char* code, char* out, size_t outSize) {
    static const struct {
        const char* key;
        const char* displayName;
    } nameMap[] = {{"us", "English (US)"}, {"gb", "English (UK)"}, {"en", "English"},    {"eng", "English"},
                   {"ru", "Русский"},      {"rus", "Русский"},     {"ua", "Українська"}, {"uk", "Українська"},
                   {"de", "Deutsch"},      {"fr", "Français"},     {"es", "Español"},    {"it", "Italiano"},
                   {"pt", "Português"},    {"pl", "Polski"},       {"tr", "Türkçe"},     {"az", "Azərbaycan"},
                   {"jp", "日本語"},       {"kr", "한국어"},       {"cn", "中文"}};

    if (raw && raw[0]) {
        char clean[32];
        size_t len = 0;
        while (raw[len] && raw[len] != '(' && raw[len] != ':' && raw[len] != ',' && len + 1 < sizeof(clean)) {
            clean[len] = (char)tolower((unsigned char)raw[len]);
            len++;
        }
        clean[len] = '\0';

        for (size_t i = 0; i < SDL_arraysize(nameMap); i++) {
            if (strcmp(clean, nameMap[i].key) == 0) {
                SDL_strlcpy(out, nameMap[i].displayName, outSize);
                return;
            }
        }
        if (strstr(raw, "English") || strstr(raw, "english")) {
            SDL_strlcpy(out, "English (US)", outSize);
            return;
        }
        if (strstr(raw, "Russian") || strstr(raw, "russian")) {
            SDL_strlcpy(out, "Русский", outSize);
            return;
        }
        if (len > 2) {
            SDL_strlcpy(out, raw, outSize);
            return;
        }
    }

    if (code && strcmp(code, "RU") == 0) {
        SDL_strlcpy(out, "Русский", outSize);
    } else if (code && strcmp(code, "EN") == 0) {
        SDL_strlcpy(out, "English (US)", outSize);
    } else {
        SDL_strlcpy(out, (code && code[0]) ? code : "EN", outSize);
    }
}

static void FillLayoutEntry(const char* raw, unsigned int group, SystemLayoutInfo* out) {
    NormalizeLayoutCode(raw, out->code, sizeof(out->code));
    FormatLayoutDisplayName(raw, out->code, out->name, sizeof(out->name));
    out->group = group;
}

static int ReadRulesLayouts(Display* dpy, SystemLayoutInfo* outLayouts, int maxLayouts) {
    Atom prop = XInternAtom(dpy, "_XKB_RULES_NAMES", True);
    if (prop == None) {
        return 0;
    }

    Atom actualType = None;
    int actualFormat = 0;
    unsigned long nitems = 0;
    unsigned long bytesAfter = 0;
    unsigned char* data = NULL;
    int status = XGetWindowProperty(dpy, DefaultRootWindow(dpy), prop, 0, 1024, False, XA_STRING, &actualType,
                                    &actualFormat, &nitems, &bytesAfter, &data);
    if (status != Success || !data || actualFormat != 8 || nitems == 0) {
        if (data)
            XFree(data);
        return 0;
    }

    const char* ptr = (const char*)data;
    const char* end = ptr + nitems;
    const char* layouts = NULL;
    for (int field = 0; field < 5 && ptr < end; field++) {
        if (field == 2) {
            layouts = ptr;
            break;
        }
        ptr += strlen(ptr) + 1;
    }

    int count = 0;
    if (layouts && layouts[0]) {
        unsigned int idx = 0;
        const char* tok = layouts;
        while (*tok && count < maxLayouts) {
            const char* comma = strchr(tok, ',');
            size_t tokLen = comma ? (size_t)(comma - tok) : strlen(tok);
            if (tokLen > 0) {
                char buf[32];
                size_t copyLen = tokLen < sizeof(buf) - 1 ? tokLen : sizeof(buf) - 1;
                memcpy(buf, tok, copyLen);
                buf[copyLen] = '\0';
                FillLayoutEntry(buf, idx, &outLayouts[count]);
                count++;
            }
            if (!comma)
                break;
            tok = comma + 1;
            idx++;
        }
    }

    XFree(data);
    return count;
}

static int ReadXkbGroupNames(Display* dpy, SystemLayoutInfo* outLayouts, int maxLayouts) {
    XkbDescPtr xkb = XkbAllocKeyboard();
    if (!xkb) {
        return 0;
    }

    int count = 0;
    if (XkbGetNames(dpy, XkbGroupNamesMask, xkb) == Success && xkb->names) {
        for (unsigned int i = 0; i < XkbNumKbdGroups && count < maxLayouts; i++) {
            if (xkb->names->groups[i] != None) {
                char* atomName = XGetAtomName(dpy, xkb->names->groups[i]);
                if (atomName) {
                    FillLayoutEntry(atomName, i, &outLayouts[count]);
                    count++;
                    XFree(atomName);
                }
            }
        }
    }

    XkbFreeKeyboard(xkb, XkbGroupNamesMask, True);
    return count;
}

static void EnsureFallbackLayouts(SystemLayoutInfo* layouts, int* count, int maxLayouts) {
    if (*count == 0) {
        FillLayoutEntry("us", 0, &layouts[0]);
        FillLayoutEntry("ru", 1, &layouts[1]);
        *count = 2;
        return;
    }
    if (*count == 1 && maxLayouts >= 2) {
        if (strcmp(layouts[0].code, "RU") == 0) {
            FillLayoutEntry("us", 1, &layouts[1]);
        } else {
            FillLayoutEntry("ru", 1, &layouts[1]);
        }
        *count = 2;
    }
}

static void PollLayout(void) {
    if (!g_layout.display) {
        return;
    }
    Uint64 nowMs = SDL_GetTicks();
    if (g_layout.lastPollMs != 0 && (nowMs - g_layout.lastPollMs) < 150) {
        return;
    }
    g_layout.lastPollMs = nowMs;

    XkbStateRec state;
    if (XkbGetState(g_layout.display, XkbUseCoreKbd, &state) != Success) {
        return;
    }

    SystemLayoutInfo parsed[SYSTEM_MAX_LAYOUTS];
    int realCount = ReadRulesLayouts(g_layout.display, parsed, SYSTEM_MAX_LAYOUTS);
    if (realCount <= 0) {
        realCount = ReadXkbGroupNames(g_layout.display, parsed, SYSTEM_MAX_LAYOUTS);
    }

    g_layout.xkbGroupCount = realCount;
    int totalCount = realCount;
    EnsureFallbackLayouts(parsed, &totalCount, SYSTEM_MAX_LAYOUTS);

    for (int i = 0; i < totalCount; i++) {
        g_layout.layouts[i] = parsed[i];
    }
    g_layout.count = totalCount;

    int activeIdx = 0;
    if (realCount > 0) {
        for (int i = 0; i < realCount; i++) {
            if (g_layout.layouts[i].group == state.group) {
                activeIdx = i;
                break;
            }
        }
    } else if (g_layout.activeIndex >= 0 && g_layout.activeIndex < totalCount) {
        activeIdx = g_layout.activeIndex;
    }

    g_layout.activeIndex = activeIdx;
    SDL_strlcpy(g_layout.code, g_layout.layouts[activeIdx].code, sizeof(g_layout.code));
}

static bool ReadSysfsLine(const char* path, char* out, size_t outSize) {
    FILE* f = fopen(path, "r");
    if (!f) {
        return false;
    }
    bool ok = fgets(out, (int)outSize, f) != NULL;
    fclose(f);
    if (!ok) {
        return false;
    }
    size_t len = strlen(out);
    while (len > 0 && (out[len - 1] == '\n' || out[len - 1] == '\r')) {
        out[--len] = '\0';
    }
    return true;
}

static SDL_EnumerationResult SDLCALL InspectNetIface(void* userdata, const char* dirname, const char* fname) {
    (void)dirname;
    SystemNetState* state = (SystemNetState*)userdata;

    char path[256];
    SDL_PathInfo info;

    snprintf(path, sizeof(path), "/sys/class/net/%s/device", fname);
    if (!SDL_GetPathInfo(path, &info)) {
        return SDL_ENUM_CONTINUE;
    }

    char buf[32];
    snprintf(path, sizeof(path), "/sys/class/net/%s/type", fname);
    if (!ReadSysfsLine(path, buf, sizeof(buf)) || atoi(buf) != 1) {
        return SDL_ENUM_CONTINUE;
    }

    snprintf(path, sizeof(path), "/sys/class/net/%s/operstate", fname);
    if (!ReadSysfsLine(path, buf, sizeof(buf))) {
        return SDL_ENUM_CONTINUE;
    }
    bool isUp = strcmp(buf, "up") == 0;

    snprintf(path, sizeof(path), "/sys/class/net/%s/wireless", fname);
    bool isWifi = SDL_GetPathInfo(path, &info);

    if (isWifi) {
        state->hasWifiAdapter = true;
        if (isUp) {
            state->wifiUp = true;
            SDL_strlcpy(state->wifiIface, fname, sizeof(state->wifiIface));
        }
    } else if (isUp) {
        state->ethUp = true;
    }

    return SDL_ENUM_CONTINUE;
}

static int ReadWifiLevel(const char* iface) {
    FILE* f = fopen("/proc/net/wireless", "r");
    if (!f) {
        return 3;
    }

    char line[256];
    int level = 3;
    while (fgets(line, sizeof(line), f) != NULL) {
        char* colon = strchr(line, ':');
        if (!colon)
            continue;
        *colon = '\0';
        const char* name = line;
        while (*name == ' ' || *name == '\t')
            name++;
        if (strcmp(name, iface) == 0) {
            double link = 0.0;
            if (sscanf(colon + 1, "%*x %lf", &link) == 1) {
                if (link >= 52.0)
                    level = 3;
                else if (link >= 35.0)
                    level = 2;
                else if (link >= 18.0)
                    level = 1;
                else
                    level = 0;
            }
            break;
        }
    }

    fclose(f);
    return level;
}

static void PollNetwork(void) {
    Uint64 nowMs = SDL_GetTicks();
    if (g_net.lastPollMs != 0 && (nowMs - g_net.lastPollMs) < 2000) {
        return;
    }
    g_net.lastPollMs = nowMs;

    g_net.ethUp = false;
    g_net.wifiUp = false;
    g_net.hasWifiAdapter = false;
    g_net.wifiIface[0] = '\0';

    SDL_EnumerateDirectory("/sys/class/net", InspectNetIface, &g_net);
    g_net.wifiLevel = g_net.wifiUp ? ReadWifiLevel(g_net.wifiIface) : -1;
}

static bool RunCommandCapture(const char* const* args, char* out, size_t outSize) {
    SDL_PropertiesID props = SDL_CreateProperties();
    if (props == 0)
        return false;
    SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, (void*)args);
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDIN_NUMBER, SDL_PROCESS_STDIO_NULL);
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_APP);
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDERR_NUMBER, SDL_PROCESS_STDIO_NULL);

    SDL_Process* proc = SDL_CreateProcessWithProperties(props);
    SDL_DestroyProperties(props);
    if (!proc)
        return false;

    size_t dataSize = 0;
    int exitCode = -1;
    void* data = SDL_ReadProcess(proc, &dataSize, &exitCode);
    SDL_DestroyProcess(proc);
    if (!data || exitCode != 0) {
        if (data)
            SDL_free(data);
        return false;
    }

    size_t copyLen = dataSize < outSize - 1 ? dataSize : outSize - 1;
    memcpy(out, data, copyLen);
    out[copyLen] = '\0';
    SDL_free(data);
    return true;
}

static bool ParseFirstPercent(const char* str, int* outPercent) {
    const char* pctSign = strchr(str, '%');
    if (!pctSign)
        return false;
    const char* start = pctSign;
    while (start > str && isdigit((unsigned char)start[-1]))
        start--;
    if (start == pctSign)
        return false;
    int val = atoi(start);
    if (val < 0)
        val = 0;
    if (val > 100)
        val = 100;
    *outPercent = val;
    return true;
}

static bool QueryVolume(int* outPercent, bool* outMuted) {
    char buf[512];

    const char* const wpctlArgs[] = {"wpctl", "get-volume", "@DEFAULT_AUDIO_SINK@", NULL};
    if (RunCommandCapture(wpctlArgs, buf, sizeof(buf))) {
        const char* volPos = strstr(buf, "Volume:");
        double level = 0.0;
        if (volPos && sscanf(volPos + 7, "%lf", &level) == 1) {
            int pct = (int)SDL_round(level * 100.0);
            if (pct < 0)
                pct = 0;
            if (pct > 100)
                pct = 100;
            *outPercent = pct;
            *outMuted = (strstr(buf, "[MUTED]") != NULL);
            return true;
        }
    }

    const char* const pactlVolArgs[] = {"pactl", "get-sink-volume", "@DEFAULT_SINK@", NULL};
    if (RunCommandCapture(pactlVolArgs, buf, sizeof(buf)) && ParseFirstPercent(buf, outPercent)) {
        const char* const pactlMuteArgs[] = {"pactl", "get-sink-mute", "@DEFAULT_SINK@", NULL};
        *outMuted = RunCommandCapture(pactlMuteArgs, buf, sizeof(buf)) && (strstr(buf, "yes") != NULL);
        return true;
    }

    const char* const amixerArgs[] = {"amixer", "get", "Master", NULL};
    if (RunCommandCapture(amixerArgs, buf, sizeof(buf)) && ParseFirstPercent(buf, outPercent)) {
        *outMuted = (strstr(buf, "[off]") != NULL);
        return true;
    }

    return false;
}

static void ApplyPendingVolume(void) {
    char discard[128];
    int setPct = SDL_SetAtomicInt(&g_vol.pendingPercent, -1);
    if (setPct >= 0) {
        if (setPct > 100)
            setPct = 100;
        char wpArg[16];
        snprintf(wpArg, sizeof(wpArg), "%.2f", (double)setPct / 100.0);
        const char* const wpArgs[] = {"wpctl", "set-volume", "@DEFAULT_AUDIO_SINK@", wpArg, NULL};
        if (!RunCommandCapture(wpArgs, discard, sizeof(discard))) {
            char paArg[16];
            snprintf(paArg, sizeof(paArg), "%d%%", setPct);
            const char* const paArgs[] = {"pactl", "set-sink-volume", "@DEFAULT_SINK@", paArg, NULL};
            RunCommandCapture(paArgs, discard, sizeof(discard));
        }
    }

    int setMute = SDL_SetAtomicInt(&g_vol.pendingMute, -1);
    if (setMute >= 0) {
        const char* flag = setMute ? "1" : "0";
        const char* const wpArgs[] = {"wpctl", "set-mute", "@DEFAULT_AUDIO_SINK@", flag, NULL};
        if (!RunCommandCapture(wpArgs, discard, sizeof(discard))) {
            const char* const paArgs[] = {"pactl", "set-sink-mute", "@DEFAULT_SINK@", flag, NULL};
            RunCommandCapture(paArgs, discard, sizeof(discard));
        }
    }
}

static int SDLCALL VolumeThread(void* userdata) {
    (void)userdata;
    while (!SDL_GetAtomicInt(&g_vol.quit)) {
        ApplyPendingVolume();

        int pct = 0;
        bool muted = false;
        bool available = QueryVolume(&pct, &muted);
        SDL_SetAtomicInt(&g_vol.available, available);
        if (available) {
            if (SDL_GetAtomicInt(&g_vol.pendingPercent) < 0) {
                SDL_SetAtomicInt(&g_vol.percent, pct);
            }
            if (SDL_GetAtomicInt(&g_vol.pendingMute) < 0) {
                SDL_SetAtomicInt(&g_vol.muted, muted ? 1 : 0);
            }
        }

        SDL_LockMutex(g_vol.mutex);
        if (!SDL_GetAtomicInt(&g_vol.quit) && SDL_GetAtomicInt(&g_vol.pendingPercent) < 0 &&
            SDL_GetAtomicInt(&g_vol.pendingMute) < 0) {
            SDL_WaitConditionTimeout(g_vol.cond, g_vol.mutex, 500);
        }
        SDL_UnlockMutex(g_vol.mutex);
    }
    return 0;
}

void SystemStatus_Init(void) {
    if (g_initialized)
        return;
    g_initialized = true;

    g_layout.display = XOpenDisplay(NULL);
    SDL_SetAtomicInt(&g_vol.available, 0);
    SDL_SetAtomicInt(&g_vol.percent, 50);
    SDL_SetAtomicInt(&g_vol.muted, 0);
    SDL_SetAtomicInt(&g_vol.pendingPercent, -1);
    SDL_SetAtomicInt(&g_vol.pendingMute, -1);
    SDL_SetAtomicInt(&g_vol.quit, 0);

    g_vol.mutex = SDL_CreateMutex();
    g_vol.cond = SDL_CreateCondition();
    if (g_vol.mutex && g_vol.cond) {
        g_vol.thread = SDL_CreateThread(VolumeThread, "SystemStatusVol", NULL);
    }

    PollNetwork();
    PollLayout();
}

void SystemStatus_Cleanup(void) {
    if (!g_initialized)
        return;
    g_initialized = false;

    SDL_SetAtomicInt(&g_vol.quit, 1);
    if (g_vol.mutex && g_vol.cond) {
        SDL_LockMutex(g_vol.mutex);
        SDL_SignalCondition(g_vol.cond);
        SDL_UnlockMutex(g_vol.mutex);
    }
    if (g_vol.thread) {
        SDL_WaitThread(g_vol.thread, NULL);
        g_vol.thread = NULL;
    }
    if (g_vol.cond) {
        SDL_DestroyCondition(g_vol.cond);
        g_vol.cond = NULL;
    }
    if (g_vol.mutex) {
        SDL_DestroyMutex(g_vol.mutex);
        g_vol.mutex = NULL;
    }
    if (g_layout.display) {
        XCloseDisplay(g_layout.display);
        g_layout.display = NULL;
    }
}

void SystemStatus_Poll(void) {
    PollNetwork();
    PollLayout();
}

void SystemStatus_GetSnapshot(SystemStatusSnapshot* out) {
    if (!out)
        return;
    out->ethUp = g_net.ethUp;
    out->wifiUp = g_net.wifiUp;
    out->hasWifiAdapter = g_net.hasWifiAdapter;
    out->wifiLevel = g_net.wifiLevel;
    out->audioAvailable = SDL_GetAtomicInt(&g_vol.available) != 0;
    out->volumePercent = SDL_GetAtomicInt(&g_vol.percent);
    out->volumeMuted = SDL_GetAtomicInt(&g_vol.muted) != 0;
    SDL_strlcpy(out->layoutCode, g_layout.code, sizeof(out->layoutCode));
    out->activeLayoutIndex = g_layout.activeIndex;
    out->layoutCount = g_layout.count;
    for (int i = 0; i < g_layout.count && i < SYSTEM_MAX_LAYOUTS; i++) {
        out->layouts[i] = g_layout.layouts[i];
    }
}

bool SystemStatus_SetLayoutGroup(int index) {
    if (index < 0 || index >= g_layout.count) {
        return false;
    }

    if (g_layout.display) {
        if (index >= g_layout.xkbGroupCount && g_layout.xkbGroupCount <= 1) {
            const char* pair = (strcmp(g_layout.layouts[0].code, "RU") == 0) ? "ru,us" : "us,ru";
            char existingOpts[256] = {0};
            Atom rulesAtom = XInternAtom(g_layout.display, "_XKB_RULES_NAMES", True);
            if (rulesAtom != None) {
                Atom actualType = None;
                int actualFmt = 0;
                unsigned long nItems = 0, bytesAfter = 0;
                unsigned char* prop = NULL;
                if (XGetWindowProperty(g_layout.display, DefaultRootWindow(g_layout.display), rulesAtom, 0, 256,
                                       False, XA_STRING, &actualType, &actualFmt, &nItems, &bytesAfter,
                                       &prop) == Success &&
                    prop && actualType == XA_STRING && actualFmt == 8) {
                    XdeXkb_ExtractRulesFields((const char*)prop, (size_t)nItems, NULL, 0, existingOpts,
                                              sizeof(existingOpts));
                }
                if (prop) {
                    XFree(prop);
                }
            }

            char discard[128];
            const char* const argsWithToggle[] = {"setxkbmap", "-layout", pair, "-option", XDE_XKB_DEFAULT_TOGGLE,
                                                  NULL};
            const char* const argsPlain[] = {"setxkbmap", "-layout", pair, NULL};
            const char* const* args = XdeXkb_HasGroupOption(existingOpts) ? argsPlain : argsWithToggle;
            if (RunCommandCapture(args, discard, sizeof(discard))) {
                g_layout.xkbGroupCount = 2;
                g_layout.layouts[index].group = (unsigned int)index;
            }
        }
        if (index < g_layout.xkbGroupCount) {
            XkbLockGroup(g_layout.display, XkbUseCoreKbd, g_layout.layouts[index].group);
            XSync(g_layout.display, False);
        }
    }

    g_layout.activeIndex = index;
    SDL_strlcpy(g_layout.code, g_layout.layouts[index].code, sizeof(g_layout.code));
    g_layout.lastPollMs = SDL_GetTicks();
    return true;
}

void SystemStatus_SetVolume(int percent) {
    if (percent < 0)
        percent = 0;
    if (percent > 100)
        percent = 100;
    SDL_SetAtomicInt(&g_vol.percent, percent);
    SDL_SetAtomicInt(&g_vol.pendingPercent, percent);
    if (g_vol.mutex && g_vol.cond) {
        SDL_LockMutex(g_vol.mutex);
        SDL_SignalCondition(g_vol.cond);
        SDL_UnlockMutex(g_vol.mutex);
    }
}

void SystemStatus_SetMuted(bool muted) {
    int m = muted ? 1 : 0;
    SDL_SetAtomicInt(&g_vol.muted, m);
    SDL_SetAtomicInt(&g_vol.pendingMute, m);
    if (g_vol.mutex && g_vol.cond) {
        SDL_LockMutex(g_vol.mutex);
        SDL_SignalCondition(g_vol.cond);
        SDL_UnlockMutex(g_vol.mutex);
    }
}

void SystemStatus_ForceAudioSync(int percent, bool muted) {
    if (percent >= 0) {
        if (percent > 100)
            percent = 100;
        SDL_SetAtomicInt(&g_vol.percent, percent);
    }
    SDL_SetAtomicInt(&g_vol.muted, muted ? 1 : 0);
    if (g_vol.mutex && g_vol.cond) {
        SDL_LockMutex(g_vol.mutex);
        SDL_SignalCondition(g_vol.cond);
        SDL_UnlockMutex(g_vol.mutex);
    }
}
