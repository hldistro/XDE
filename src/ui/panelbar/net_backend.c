#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE

#include "net_backend.h"
#include <SDL3/SDL.h>
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>

typedef enum {
    NET_CMD_NONE = 0,
    NET_CMD_REFRESH,
    NET_CMD_WIFI_RADIO,
    NET_CMD_ETH_CONNECT,
    NET_CMD_WIFI_CONNECT,
    NET_CMD_WIFI_DISCONNECT
} NetCmdType;

typedef struct {
    NetCmdType type;
    bool flag;
    char ssid[96];
    char password[128];
} NetCommand;

static SDL_Mutex* g_netMutex = NULL;
static SDL_Condition* g_netCond = NULL;
static SDL_Thread* g_netThread = NULL;
static SDL_AtomicInt g_netQuit = {0};
static NetSnapshot g_netSnap = {.wifiLevel = -1};
static NetCommand g_pendingCmd = {0};
static NetCmdType g_activeType;
static unsigned int g_passwordRevision;

static bool ReadLine(const char* path, char* out, size_t outSize) {
    FILE* f = fopen(path, "r");
    if (!f)
        return false;
    bool ok = fgets(out, (int)outSize, f) != NULL;
    fclose(f);
    if (!ok)
        return false;
    size_t len = strlen(out);
    while (len > 0 && (out[len - 1] == '\n' || out[len - 1] == '\r')) {
        out[--len] = '\0';
    }
    return true;
}

static bool RunProcCapture(const char* const* args, char* out, size_t outSize, int* outExit) {
    if (out && outSize > 0)
        out[0] = '\0';
    if (outExit)
        *outExit = -1;

    if (SDL_GetAtomicInt(&g_netQuit))
        return false;

    SDL_PropertiesID props = SDL_CreateProperties();
    if (props == 0)
        return false;
    SDL_Environment* env = SDL_CreateEnvironment(true);
    if (env) {
        SDL_SetEnvironmentVariable(env, "LC_ALL", "C", true);
        SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ENVIRONMENT_POINTER, env);
    }
    SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, (void*)args);
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDIN_NUMBER, SDL_PROCESS_STDIO_NULL);
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_APP);
    if (outExit && out) {
        SDL_SetBooleanProperty(props, SDL_PROP_PROCESS_CREATE_STDERR_TO_STDOUT_BOOLEAN, true);
    } else {
        SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDERR_NUMBER, SDL_PROCESS_STDIO_NULL);
    }

    SDL_Process* proc = SDL_CreateProcessWithProperties(props);
    SDL_DestroyProperties(props);
    SDL_DestroyEnvironment(env);
    if (!proc)
        return false;

    SDL_IOStream* stream = SDL_GetProcessOutput(proc);
    size_t used = 0;
    int code = -1;
    for (;;) {
        if (!stream || SDL_GetAtomicInt(&g_netQuit)) {
            if (SDL_KillProcess(proc, true)) {
                SDL_WaitProcess(proc, true, NULL);
            }
            break;
        }
        bool exited = SDL_WaitProcess(proc, false, &code);
        char buffer[4096];
        size_t read = SDL_ReadIO(stream, buffer, sizeof(buffer));
        if (read && out && outSize > 0) {
            size_t available = outSize - used - 1;
            size_t copy = read < available ? read : available;
            memcpy(out + used, buffer, copy);
            used += copy;
            out[used] = '\0';
        }
        if (!read) {
            if (exited) {
                break;
            }
            SDL_Delay(10);
        }
    }
    SDL_DestroyProcess(proc);
    if (outExit) {
        *outExit = code;
    }
    return code == 0;
}

static void LookupIpv4(const char* iface, char* out, size_t outSize) {
    out[0] = '\0';
    if (!iface || !iface[0])
        return;
    struct ifaddrs* ifas = NULL;
    if (getifaddrs(&ifas) != 0)
        return;
    for (struct ifaddrs* ifa = ifas; ifa; ifa = ifa->ifa_next) {
        if (!ifa->ifa_addr || ifa->ifa_addr->sa_family != AF_INET)
            continue;
        if (strcmp(ifa->ifa_name, iface) != 0)
            continue;
        const struct sockaddr_in* sin = (const struct sockaddr_in*)ifa->ifa_addr;
        inet_ntop(AF_INET, &sin->sin_addr, out, (socklen_t)outSize);
        break;
    }
    freeifaddrs(ifas);
}

static int SignalToLevel(int sig) {
    if (sig >= 70)
        return 3;
    if (sig >= 45)
        return 2;
    if (sig >= 20)
        return 1;
    return 0;
}

static SDL_EnumerationResult SDLCALL ScanIfaceCb(void* userdata, const char* dirname, const char* fname) {
    (void)dirname;
    NetSnapshot* s = (NetSnapshot*)userdata;
    char path[256], buf[64];
    SDL_PathInfo info;

    snprintf(path, sizeof(path), "/sys/class/net/%s/device", fname);
    if (!SDL_GetPathInfo(path, &info))
        return SDL_ENUM_CONTINUE;

    snprintf(path, sizeof(path), "/sys/class/net/%s/type", fname);
    if (!ReadLine(path, buf, sizeof(buf)) || atoi(buf) != 1)
        return SDL_ENUM_CONTINUE;

    snprintf(path, sizeof(path), "/sys/class/net/%s/operstate", fname);
    bool isUp = ReadLine(path, buf, sizeof(buf)) && strcmp(buf, "up") == 0;

    snprintf(path, sizeof(path), "/sys/class/net/%s/wireless", fname);
    bool isWifi = SDL_GetPathInfo(path, &info);

    if (isWifi) {
        if (!s->hasWifiAdapter || isUp) {
            s->hasWifiAdapter = true;
            SDL_strlcpy(s->wifiIface, fname, sizeof(s->wifiIface));
            s->wifiUp = isUp;
        }
    } else {
        if (!s->hasEthAdapter || isUp) {
            s->hasEthAdapter = true;
            SDL_strlcpy(s->ethIface, fname, sizeof(s->ethIface));
            s->ethUp = isUp;
            snprintf(path, sizeof(path), "/sys/class/net/%s/carrier", fname);
            s->ethCarrier = ReadLine(path, buf, sizeof(buf)) && atoi(buf) == 1;
            snprintf(path, sizeof(path), "/sys/class/net/%s/speed", fname);
            if (isUp && ReadLine(path, buf, sizeof(buf))) {
                int spd = atoi(buf);
                s->ethSpeedMbps = spd > 0 ? spd : 0;
            } else {
                s->ethSpeedMbps = 0;
            }
        }
    }
    return SDL_ENUM_CONTINUE;
}

static int ReadSysfsWifiLevel(const char* iface) {
    FILE* f = fopen("/proc/net/wireless", "r");
    if (!f)
        return 3;
    char line[256];
    int lvl = 3;
    while (fgets(line, sizeof(line), f)) {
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
                    lvl = 3;
                else if (link >= 35.0)
                    lvl = 2;
                else if (link >= 18.0)
                    lvl = 1;
                else
                    lvl = 0;
            }
            break;
        }
    }
    fclose(f);
    return lvl;
}

static void ParseNmcliField(const char** cursor, char* out, size_t outSize) {
    size_t j = 0;
    const char* p = *cursor;
    while (*p && *p != '\n') {
        if (*p == '\\' && p[1] != '\0' && p[1] != '\n') {
            if (j + 1 < outSize)
                out[j++] = p[1];
            p += 2;
        } else if (*p == ':') {
            p++;
            break;
        } else {
            if (j + 1 < outSize)
                out[j++] = *p;
            p++;
        }
    }
    out[j] = '\0';
    *cursor = p;
}

static void CollectManagedWifiDevice(NetSnapshot* s) {
    char out[4096];
    const char* args[] = {"nmcli", "-t", "-f", "DEVICE,TYPE,STATE", "device", "status", NULL};
    if (!RunProcCapture(args, out, sizeof(out), NULL)) {
        return;
    }

    bool foundManaged = false;
    const char* p = out;
    while (*p) {
        char device[64], type[16], state[48];
        ParseNmcliField(&p, device, sizeof(device));
        ParseNmcliField(&p, type, sizeof(type));
        ParseNmcliField(&p, state, sizeof(state));
        while (*p == '\n' || *p == '\r') {
            p++;
        }
        if (strcmp(type, "wifi") != 0 || !device[0]) {
            continue;
        }
        s->hasWifiAdapter = true;
        if (strcmp(state, "unmanaged") == 0) {
            continue;
        }
        bool connected = strncmp(state, "connected", 9) == 0;
        if (!foundManaged || connected) {
            SDL_strlcpy(s->wifiIface, device, sizeof(s->wifiIface));
            s->wifiUp = connected;
            foundManaged = true;
        }
        if (connected) {
            break;
        }
    }
}

static void AddOrUpdateWifi(NetSnapshot* s, const NetWifiNetwork* cand) {
    if (!cand->ssid[0])
        return;
    for (int i = 0; i < s->wifiCount; i++) {
        if (strcmp(s->wifiList[i].ssid, cand->ssid) == 0) {
            if (cand->inUse || (!s->wifiList[i].inUse && cand->signal > s->wifiList[i].signal)) {
                s->wifiList[i] = *cand;
            }
            return;
        }
    }
    if (s->wifiCount < NET_MAX_WIFI_NETWORKS) {
        s->wifiList[s->wifiCount++] = *cand;
    } else {
        int minIdx = -1;
        for (int i = 0; i < s->wifiCount; i++) {
            if (!s->wifiList[i].inUse && (minIdx < 0 || s->wifiList[i].signal < s->wifiList[minIdx].signal)) {
                minIdx = i;
            }
        }
        if (minIdx >= 0 && (cand->inUse || cand->signal > s->wifiList[minIdx].signal)) {
            s->wifiList[minIdx] = *cand;
        }
    }
}

static int CompareWifiRows(const void* a, const void* b) {
    const NetWifiNetwork* wa = (const NetWifiNetwork*)a;
    const NetWifiNetwork* wb = (const NetWifiNetwork*)b;
    if (wa->inUse != wb->inUse)
        return wb->inUse ? 1 : -1;
    return wb->signal - wa->signal;
}

static void CollectSnapshot(NetSnapshot* s, bool rescan) {
    bool keepNeedPw = s->needPassword;
    char keepPwSsid[96];
    char keepErr[128];
    SDL_strlcpy(keepPwSsid, s->passwordSsid, sizeof(keepPwSsid));
    SDL_strlcpy(keepErr, s->statusError, sizeof(keepErr));

    memset(s, 0, sizeof(*s));
    s->wifiLevel = -1;
    s->needPassword = keepNeedPw;
    SDL_strlcpy(s->passwordSsid, keepPwSsid, sizeof(s->passwordSsid));
    SDL_strlcpy(s->statusError, keepErr, sizeof(s->statusError));

    SDL_EnumerateDirectory("/sys/class/net", ScanIfaceCb, s);
    if (s->ethUp)
        LookupIpv4(s->ethIface, s->ethIpv4, sizeof(s->ethIpv4));
    char out[16384];
    const char* radioArgs[] = {"nmcli", "radio", "wifi", NULL};
    if (RunProcCapture(radioArgs, out, sizeof(out), NULL)) {
        s->nmcliAvailable = true;
        s->wifiRadioOn = (strncmp(out, "enabled", 7) == 0);
        CollectManagedWifiDevice(s);
    } else {
        s->wifiRadioOn = s->wifiUp;
    }
    if (s->wifiUp) {
        LookupIpv4(s->wifiIface, s->wifiIpv4, sizeof(s->wifiIpv4));
        s->wifiLevel = ReadSysfsWifiLevel(s->wifiIface);
    }

    if (s->nmcliAvailable && s->hasWifiAdapter && s->wifiRadioOn) {
        const char* scanArgs[] = {"nmcli",
                                  "--wait", "12",
                                  "-t",
                                  "-f",
                                  "IN-USE,SSID,SIGNAL,SECURITY",
                                  "device",
                                  "wifi",
                                  "list",
                                  "--rescan", rescan ? "yes" : "no",
                                  NULL};
        if (RunProcCapture(scanArgs, out, sizeof(out), NULL)) {
            const char* p = out;
            while (*p) {
                char inUseStr[8], sigStr[16], secStr[48];
                NetWifiNetwork row;
                memset(&row, 0, sizeof(row));
                ParseNmcliField(&p, inUseStr, sizeof(inUseStr));
                ParseNmcliField(&p, row.ssid, sizeof(row.ssid));
                ParseNmcliField(&p, sigStr, sizeof(sigStr));
                ParseNmcliField(&p, secStr, sizeof(secStr));
                while (*p == '\n' || *p == '\r')
                    p++;

                row.inUse = (inUseStr[0] == '*');
                row.signal = atoi(sigStr);
                if (row.signal < 0)
                    row.signal = 0;
                if (row.signal > 100)
                    row.signal = 100;
                row.level = SignalToLevel(row.signal);
                row.secured = (secStr[0] != '\0' && strcmp(secStr, "--") != 0);
                SDL_strlcpy(row.secLabel, row.secured ? "Secured" : "Open", sizeof(row.secLabel));
                if (row.inUse) {
                    SDL_strlcpy(s->activeSsid, row.ssid, sizeof(s->activeSsid));
                    s->wifiLevel = row.level;
                }
                AddOrUpdateWifi(s, &row);
            }
            if (s->wifiCount > 1) {
                qsort(s->wifiList, (size_t)s->wifiCount, sizeof(NetWifiNetwork), CompareWifiRows);
            }
        } else if (rescan && !s->statusError[0]) {
            SDL_strlcpy(s->statusError, "Could not scan for Wi-Fi networks.", sizeof(s->statusError));
        }
    }
}

static void UpdateActionState(NetSnapshot* state, const NetCommand* cmd) {
    state->scanning = cmd->type == NET_CMD_REFRESH && cmd->flag;
    state->busy = state->scanning || (cmd->type != NET_CMD_NONE && cmd->type != NET_CMD_REFRESH);
    SDL_strlcpy(state->connectingSsid, cmd->type == NET_CMD_WIFI_CONNECT ? cmd->ssid : "",
                sizeof(state->connectingSsid));
}

static void ConnectWifi(NetSnapshot* state, const NetCommand* cmd) {
    const char* args[12] = {"nmcli", "--wait", "20", "device", "wifi", "connect", cmd->ssid};
    size_t i = 7;
    if (cmd->password[0]) {
        args[i++] = "password";
        args[i++] = cmd->password;
    }
    if (state->wifiIface[0]) {
        args[i++] = "ifname";
        args[i] = state->wifiIface;
    }

    char diagnostic[512];
    int code;
    bool connected = RunProcCapture(args, diagnostic, sizeof(diagnostic), &code);
    state->needPassword = false;
    state->passwordSsid[0] = '\0';
    if (connected) {
        return;
    }

    bool secured = cmd->password[0] != '\0';
    for (int j = 0; j < state->wifiCount; j++) {
        if (state->wifiList[j].secured && strcmp(state->wifiList[j].ssid, cmd->ssid) == 0) {
            secured = true;
            break;
        }
    }
    const char* error = "Could not connect to the Wi-Fi network.";
    if (code == 3) {
        error = "Connection timed out. Try again.";
    } else if (code == 8 || code == -1) {
        error = "NetworkManager is unavailable.";
    } else if (code == 10) {
        error = "Network or adapter not found. Refresh and try again.";
    } else if (strstr(diagnostic, "Not authorized") || strstr(diagnostic, "Permission denied") ||
               strstr(diagnostic, "Insufficient privileges")) {
        error = "NetworkManager denied permission to connect.";
    } else if (secured || strstr(diagnostic, "Secrets were required") || strstr(diagnostic, "password is required")) {
        state->needPassword = true;
        SDL_strlcpy(state->passwordSsid, cmd->ssid, sizeof(state->passwordSsid));
        error = cmd->password[0] ? "Could not connect. Check the password and try again." : "";
    }
    SDL_strlcpy(state->statusError, error, sizeof(state->statusError));
}

static int SDLCALL NetWorkerThread(void* userdata) {
    (void)userdata;
    for (;;) {
        SDL_LockMutex(g_netMutex);
        while (!SDL_GetAtomicInt(&g_netQuit) && g_pendingCmd.type == NET_CMD_NONE &&
               SDL_WaitConditionTimeout(g_netCond, g_netMutex, 4000)) {
        }
        if (SDL_GetAtomicInt(&g_netQuit)) {
            SDL_UnlockMutex(g_netMutex);
            break;
        }
        NetCommand cmd = g_pendingCmd;
        g_pendingCmd = (NetCommand){0};
        if (cmd.type == NET_CMD_NONE) {
            cmd.type = NET_CMD_REFRESH;
        }
        g_activeType = cmd.type;
        UpdateActionState(&g_netSnap, &cmd);
        unsigned int revision = g_passwordRevision;
        NetSnapshot local = g_netSnap;
        SDL_UnlockMutex(g_netMutex);

        bool rescan = cmd.type == NET_CMD_REFRESH && cmd.flag;
        if (cmd.type != NET_CMD_REFRESH || rescan) {
            local.statusError[0] = '\0';
        }
        if (cmd.type == NET_CMD_WIFI_RADIO) {
            const char* args[] = {"nmcli", "--wait", "12", "radio", "wifi", cmd.flag ? "on" : "off", NULL};
            if (RunProcCapture(args, NULL, 0, NULL)) {
                rescan = cmd.flag;
                local.needPassword = false;
            } else {
                SDL_strlcpy(local.statusError, "Could not change the Wi-Fi state.", sizeof(local.statusError));
            }
        } else if (cmd.type == NET_CMD_ETH_CONNECT && local.ethIface[0]) {
            const char* args[] = {"nmcli", "--wait", "20", "device", cmd.flag ? "connect" : "disconnect",
                                  local.ethIface, NULL};
            if (!RunProcCapture(args, NULL, 0, NULL)) {
                SDL_strlcpy(local.statusError, "Ethernet action failed.", sizeof(local.statusError));
            }
        } else if (cmd.type == NET_CMD_WIFI_DISCONNECT && local.wifiIface[0]) {
            const char* args[] = {"nmcli", "--wait", "12", "device", "disconnect", local.wifiIface, NULL};
            if (!RunProcCapture(args, NULL, 0, NULL)) {
                SDL_strlcpy(local.statusError, "Could not disconnect from Wi-Fi.", sizeof(local.statusError));
            }
            local.needPassword = false;
        } else if (cmd.type == NET_CMD_WIFI_CONNECT && cmd.ssid[0]) {
            ConnectWifi(&local, &cmd);
        }
        SDL_zeroa(cmd.password);

        if (SDL_GetAtomicInt(&g_netQuit)) {
            break;
        }
        CollectSnapshot(&local, rescan);

        SDL_LockMutex(g_netMutex);
        if (cmd.type == NET_CMD_REFRESH && revision != g_passwordRevision) {
            local.needPassword = false;
            local.passwordSsid[0] = '\0';
            local.statusError[0] = '\0';
        }
        g_activeType = NET_CMD_NONE;
        UpdateActionState(&local, &g_pendingCmd);
        g_netSnap = local;
        SDL_UnlockMutex(g_netMutex);
    }
    return 0;
}

static void QueueCommand(NetCommand cmd) {
    if (!g_netMutex || !g_netThread) {
        return;
    }
    SDL_LockMutex(g_netMutex);
    bool background = cmd.type == NET_CMD_REFRESH && !cmd.flag;
    bool activeAction = g_activeType != NET_CMD_NONE && g_activeType != NET_CMD_REFRESH;
    bool pendingAction = g_pendingCmd.type != NET_CMD_NONE && g_pendingCmd.type != NET_CMD_REFRESH;
    if (!activeAction && !pendingAction &&
        (!background || (g_activeType == NET_CMD_NONE && g_pendingCmd.type == NET_CMD_NONE))) {
        g_pendingCmd = cmd;
        UpdateActionState(&g_netSnap, &cmd);
        if (g_netSnap.busy) {
            g_netSnap.statusError[0] = '\0';
        }
        SDL_SignalCondition(g_netCond);
    }
    SDL_UnlockMutex(g_netMutex);
}

void NetBackend_Init(void) {
    if (g_netMutex)
        return;
    SDL_SetAtomicInt(&g_netQuit, 0);
    g_netMutex = SDL_CreateMutex();
    g_netCond = SDL_CreateCondition();
    if (g_netMutex && g_netCond) {
        g_netThread = SDL_CreateThread(NetWorkerThread, "PanelNetWorker", NULL);
    }
    if (!g_netThread) {
        SDL_DestroyCondition(g_netCond);
        SDL_DestroyMutex(g_netMutex);
        g_netCond = NULL;
        g_netMutex = NULL;
        return;
    }
    NetBackend_RequestRefresh(false);
}

void NetBackend_Cleanup(void) {
    if (!g_netMutex)
        return;
    SDL_SetAtomicInt(&g_netQuit, 1);
    SDL_LockMutex(g_netMutex);
    SDL_SignalCondition(g_netCond);
    SDL_UnlockMutex(g_netMutex);
    if (g_netThread) {
        SDL_WaitThread(g_netThread, NULL);
        g_netThread = NULL;
    }
    SDL_DestroyCondition(g_netCond);
    SDL_DestroyMutex(g_netMutex);
    g_netCond = NULL;
    g_netMutex = NULL;
    g_activeType = NET_CMD_NONE;
    g_netSnap = (NetSnapshot){.wifiLevel = -1};
    g_pendingCmd = (NetCommand){0};
}

void NetBackend_GetSnapshot(NetSnapshot* out) {
    if (!out)
        return;
    if (!g_netMutex) {
        *out = (NetSnapshot){.wifiLevel = -1};
        return;
    }
    SDL_LockMutex(g_netMutex);
    *out = g_netSnap;
    SDL_UnlockMutex(g_netMutex);
}

void NetBackend_ClearPasswordPrompt(void) {
    if (!g_netMutex)
        return;
    SDL_LockMutex(g_netMutex);
    g_netSnap.needPassword = false;
    g_netSnap.passwordSsid[0] = '\0';
    g_netSnap.statusError[0] = '\0';
    g_passwordRevision++;
    SDL_UnlockMutex(g_netMutex);
}

void NetBackend_RequestRefresh(bool rescan) {
    QueueCommand((NetCommand){.type = NET_CMD_REFRESH, .flag = rescan});
}

void NetBackend_RequestWifiRadio(bool enable) {
    QueueCommand((NetCommand){.type = NET_CMD_WIFI_RADIO, .flag = enable});
}

void NetBackend_RequestEthConnect(bool connect) {
    QueueCommand((NetCommand){.type = NET_CMD_ETH_CONNECT, .flag = connect});
}

void NetBackend_RequestWifiConnect(const char* ssid, const char* password) {
    NetCommand cmd = {.type = NET_CMD_WIFI_CONNECT};
    if (ssid)
        SDL_strlcpy(cmd.ssid, ssid, sizeof(cmd.ssid));
    if (password)
        SDL_strlcpy(cmd.password, password, sizeof(cmd.password));
    QueueCommand(cmd);
}

void NetBackend_RequestWifiDisconnect(void) {
    QueueCommand((NetCommand){.type = NET_CMD_WIFI_DISCONNECT});
}
