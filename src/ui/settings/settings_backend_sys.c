#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE

#include "backend_util.h"
#include "settings_backend.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <ifaddrs.h>
#include <netinet/in.h>
#include <pwd.h>
#include <signal.h>
#include <strings.h>
#include <sys/statvfs.h>
#include <sys/sysmacros.h>
#include <sys/wait.h>

static int g_httpSharePid = 0;

/* ── Network Extra (VPN, Proxy, Sharing) ─────────────────────────────────── */

void Backend_RefreshVpns(SettingsVpnState* st) {
    if (!st) {
        return;
    }
    memset(st, 0, sizeof(*st));
    st->loaded = true;

    if (!XdeSystemTheme_HasCommand("nmcli")) {
        snprintf(st->statusMsg, sizeof(st->statusMsg), "NetworkManager (nmcli) not installed");
        return;
    }

    char out[8192], active[4096] = {0};
    const char* const args[] = {"nmcli", "-t", "--escape", "no", "-f", "NAME,TYPE,UUID", "connection", "show", NULL};
    if (!BackendUtil_RunCapture(args, out, sizeof(out), NULL)) {
        SDL_strlcpy(st->statusMsg, "NetworkManager is unavailable.", sizeof(st->statusMsg));
        return;
    }
    const char* const activeArgs[] = {"nmcli", "-g", "UUID", "connection", "show", "--active", NULL};
    BackendUtil_RunCapture(activeArgs, active, sizeof(active), NULL);

    char* saveLine = NULL;
    for (char* line = strtok_r(out, "\n", &saveLine); line && st->vpnCount < BACKEND_MAX_VPNS;
         line = strtok_r(NULL, "\n", &saveLine)) {
        char* uuid = strrchr(line, ':');
        if (!uuid) {
            continue;
        }
        *uuid++ = '\0';
        char* type = strrchr(line, ':');
        if (!type) {
            continue;
        }
        *type++ = '\0';
        if (!strcmp(type, "vpn") || !strcmp(type, "wireguard") || !strcmp(type, "tun")) {
            SettingsVpnProfile* profile = &st->vpns[st->vpnCount++];
            SDL_strlcpy(profile->name, line, sizeof(profile->name));
            SDL_strlcpy(profile->type, type, sizeof(profile->type));
            SDL_strlcpy(profile->uuid, uuid, sizeof(profile->uuid));
            profile->active = *uuid && strstr(active, uuid) != NULL;
        }
    }
    SDL_strlcpy(st->statusMsg, st->vpnCount ? "Profiles are managed by NetworkManager."
                                         : "Add a VPN profile in NetworkManager to use it here.", sizeof(st->statusMsg));
}

bool Backend_ToggleVpn(SettingsVpnState* st, const char* uuid, bool connect) {
    if (!st || !uuid || !*uuid) {
        return false;
    }
    char out[256];
    const char* const args[] = {"nmcli", "--wait", "8", "connection", connect ? "up" : "down", "uuid", uuid, NULL};
    bool ok = BackendUtil_RunCapture(args, out, sizeof(out), NULL);
    Backend_RefreshVpns(st);
    return ok;
}

void Backend_LoadProxy(SettingsProxyState* st) {
    if (!st) {
        return;
    }
    memset(st, 0, sizeof(*st));
    st->loaded = true;
    snprintf(st->ignoreHosts, sizeof(st->ignoreHosts), "localhost,127.0.0.1,::1");

    char cfgDir[512], path[640];
    BackendUtil_GetConfigDir(cfgDir, sizeof(cfgDir));
    snprintf(path, sizeof(path), "%s/xde/proxy.conf", cfgDir);
    FILE* fp = fopen(path, "r");
    if (!fp) {
        return;
    }
    char line[320];
    while (fgets(line, sizeof(line), fp)) {
        BackendUtil_TrimRight(line);
        if (strncmp(line, "mode=", 5) == 0) {
            st->mode = atoi(line + 5);
        } else if (strncmp(line, "http=", 5) == 0) {
            snprintf(st->httpHost, sizeof(st->httpHost), "%s", line + 5);
        } else if (strncmp(line, "https=", 6) == 0) {
            snprintf(st->httpsHost, sizeof(st->httpsHost), "%s", line + 6);
        } else if (strncmp(line, "socks=", 6) == 0) {
            snprintf(st->socksHost, sizeof(st->socksHost), "%s", line + 6);
        } else if (strncmp(line, "ignore=", 7) == 0) {
            snprintf(st->ignoreHosts, sizeof(st->ignoreHosts), "%s", line + 7);
        } else if (strncmp(line, "pac=", 4) == 0) {
            snprintf(st->pacUrl, sizeof(st->pacUrl), "%s", line + 4);
        }
    }
    fclose(fp);
}

static bool Backend_SplitHostPort(const char* input, char host[128], char port[16]) {
    const char* scheme = strstr(input, "://");
    const char* start = scheme ? scheme + 3 : input;
    const char* colon = strrchr(start, ':');
    if (!colon || colon == start || strpbrk(start, "/@?# \t\r\n'$\"")) {
        return false;
    }
    bool ipv6 = *start == '[' && colon[-1] == ']';
    size_t length = (size_t)(colon - start);
    if ((!ipv6 && memchr(start, ':', length)) || (ipv6 && length <= 2) ||
        strspn(colon + 1, "0123456789") != strlen(colon + 1) || strlen(colon + 1) > 5) {
        return false;
    }
    int number = atoi(colon + 1);
    if (number < 1 || number > 65535 || length >= 128) {
        return false;
    }
    if (ipv6) {
        start++;
        length -= 2;
    }
    memcpy(host, start, length);
    host[length] = '\0';
    snprintf(port, 16, "%d", number);
    return true;
}

bool Backend_ValidProxyEndpoint(const char* value) {
    if (!*value) {
        return true;
    }
    if (strstr(value, "://") && strncmp(value, "http://", 7) && strncmp(value, "https://", 8) &&
        strncmp(value, "socks5://", 9) && strncmp(value, "socks4://", 9)) {
        return false;
    }
    char host[128], port[16];
    return !strpbrk(value, "\n\r\t \042'$\\") && Backend_SplitHostPort(value, host, port);
}

static bool Backend_SetProxyValue(const char* schema, const char* key, const char* value) {
    const char* const args[] = {"gsettings", "set", schema, key, value, NULL};
    char output[128];
    return BackendUtil_RunCapture(args, output, sizeof(output), NULL);
}

static bool Backend_SetProxyEndpoint(const char* schema, const char* endpoint) {
    char host[128] = "", port[16] = "0";
    if (*endpoint && !Backend_SplitHostPort(endpoint, host, port)) {
        return false;
    }
    return Backend_SetProxyValue(schema, "host", host) && Backend_SetProxyValue(schema, "port", port);
}

static bool Backend_ApplyDesktopProxy(const SettingsProxyState* st) {
    if (!XdeSystemTheme_HasCommand("gsettings")) {
        return false;
    }
    const char* schema = "org.gnome.system.proxy";
    if (st->mode == 1) {
        char ignored[sizeof(st->ignoreHosts)], list[1024] = "[";
        SDL_strlcpy(ignored, st->ignoreHosts, sizeof(ignored));
        char* save = NULL;
        for (char* host = strtok_r(ignored, ",", &save); host; host = strtok_r(NULL, ",", &save)) {
            SDL_strlcat(list, list[1] ? ", '" : "'", sizeof(list));
            SDL_strlcat(list, host, sizeof(list));
            SDL_strlcat(list, "'", sizeof(list));
        }
        SDL_strlcat(list, "]", sizeof(list));
        if (!Backend_SetProxyEndpoint("org.gnome.system.proxy.http", st->httpHost) ||
            !Backend_SetProxyEndpoint("org.gnome.system.proxy.https", st->httpsHost) ||
            !Backend_SetProxyEndpoint("org.gnome.system.proxy.socks", st->socksHost) ||
            !Backend_SetProxyValue(schema, "ignore-hosts", list)) {
            return false;
        }
    } else if (st->mode == 2 && !Backend_SetProxyValue(schema, "autoconfig-url", st->pacUrl)) {
        return false;
    }
    return Backend_SetProxyValue(schema, "mode", st->mode == 1 ? "manual" : st->mode == 2 ? "auto" : "none");
}

bool Backend_ApplyProxy(const SettingsProxyState* st, bool* desktopApplied) {
    char cfg[512], path[640], envPath[640];
    BackendUtil_GetConfigDir(cfg, sizeof(cfg));
    snprintf(path, sizeof(path), "%s/xde/proxy.conf", cfg);
    snprintf(envPath, sizeof(envPath), "%s/environment.d/90-xde-proxy.conf", cfg);
    BackendUtil_EnsureParentDir(path);
    BackendUtil_EnsureParentDir(envPath);
    FILE* config = fopen(path, "w");
    if (!config) {
        return false;
    }
    bool saved = fprintf(config, "mode=%d\nhttp=%s\nhttps=%s\nsocks=%s\nignore=%s\npac=%s\n",
                         st->mode, st->httpHost, st->httpsHost, st->socksHost, st->ignoreHosts, st->pacUrl) >= 0;
    if (fclose(config) != 0 || !saved) {
        return false;
    }
    FILE* env = fopen(envPath, "w");
    if (!env) {
        return false;
    }
    if (st->mode == 1) {
        const char* endpoints[] = {st->httpHost, st->httpsHost, st->socksHost, st->ignoreHosts};
        const char* upper[] = {"HTTP_PROXY", "HTTPS_PROXY", "ALL_PROXY", "NO_PROXY"};
        const char* lower[] = {"http_proxy", "https_proxy", "all_proxy", "no_proxy"};
        for (size_t i = 0; i < SDL_arraysize(endpoints); i++) {
            if (endpoints[i][0]) {
                const char* scheme = i == 3 || strstr(endpoints[i], "://") ? "" : i == 2 ? "socks5://" : "http://";
                saved &= fprintf(env, "%s=%s%s\n%s=%s%s\n", upper[i], scheme, endpoints[i],
                                 lower[i], scheme, endpoints[i]) >= 0;
            }
        }
    }
    if (fclose(env) != 0 || !saved) {
        return false;
    }
    *desktopApplied = Backend_ApplyDesktopProxy(st);
    return true;
}

static bool Backend_IsProcActive(const char* name) {
    char buf[64];
    const char* const args[] = {"pgrep", "-x", name, NULL};
    return BackendUtil_RunCapture(args, buf, sizeof(buf), NULL) && buf[0] != '\0';
}

void Backend_RefreshSharing(SettingsSharingState* st) {
    if (!st) {
        return;
    }
    memset(st, 0, sizeof(*st));
    st->loaded = true;
    gethostname(st->hostname, sizeof(st->hostname));
    snprintf(st->localIp, sizeof(st->localIp), "127.0.0.1");

    struct ifaddrs* ifas = NULL;
    if (getifaddrs(&ifas) == 0) {
        for (struct ifaddrs* ifa = ifas; ifa; ifa = ifa->ifa_next) {
            if (!ifa->ifa_addr || ifa->ifa_addr->sa_family != AF_INET) {
                continue;
            }
            if (strcmp(ifa->ifa_name, "lo") == 0) {
                continue;
            }
            const struct sockaddr_in* sin = (const struct sockaddr_in*)ifa->ifa_addr;
            inet_ntop(AF_INET, &sin->sin_addr, st->localIp, sizeof(st->localIp));
            break;
        }
        freeifaddrs(ifas);
    }

    st->sshActive = Backend_IsProcActive("sshd");
    st->sambaActive = Backend_IsProcActive("smbd");
    st->vncActive = Backend_IsProcActive("x11vnc") || Backend_IsProcActive("wayvnc");

    char home[512];
    BackendUtil_GetHome(home, sizeof(home));
    snprintf(st->shareDir, sizeof(st->shareDir), "%s/Public", home);

    if (g_httpSharePid > 0) {
        int status = 0;
        if (waitpid(g_httpSharePid, &status, WNOHANG) != 0) {
            g_httpSharePid = 0;
        }
    }
    st->httpShareActive = (g_httpSharePid > 0);
    st->httpSharePid = g_httpSharePid;
}

bool Backend_ToggleHttpShare(SettingsSharingState* st) {
    if (!st) {
        return false;
    }
    if (g_httpSharePid > 0) {
        kill(g_httpSharePid, SIGTERM);
        int status = 0;
        waitpid(g_httpSharePid, &status, 0);
        g_httpSharePid = 0;
        st->httpShareActive = false;
        st->httpSharePid = 0;
        return true;
    }
    struct stat folder;
    if (!XdeSystemTheme_HasCommand("python3") || !strcmp(st->localIp, "127.0.0.1") ||
        lstat(st->shareDir, &folder) != 0 || !S_ISDIR(folder.st_mode)) {
        return false;
    }
    pid_t pid = fork();
    if (pid == 0) {
        setsid();
        static const char server[] =
            "import http.server, pathlib, sys\n"
            "root = pathlib.Path(sys.argv[1]).resolve()\n"
            "class Handler(http.server.SimpleHTTPRequestHandler):\n"
            " def __init__(self, *args, **kwargs):\n"
            "  super().__init__(*args, directory=str(root), **kwargs)\n"
            " def send_head(self):\n"
            "  path = pathlib.Path(self.translate_path(self.path))\n"
            "  candidates = [path, path / 'index.html', path / 'index.htm'] if path.is_dir() else [path]\n"
            "  if any(not entry.resolve().is_relative_to(root) for entry in candidates):\n"
            "   self.send_error(403)\n"
            "   return None\n"
            "  return super().send_head()\n"
            "http.server.ThreadingHTTPServer((sys.argv[2], 8088), Handler).serve_forever()\n";
        const char* const argv[] = {"python3", "-c", server, st->shareDir, st->localIp, NULL};
        execvp("python3", (char* const*)argv);
        _exit(127);
    }
    if (pid > 0) {
        g_httpSharePid = (int)pid;
        st->httpShareActive = true;
        st->httpSharePid = g_httpSharePid;
        return true;
    }
    return false;
}

/* ── Applications ────────────────────────────────────────────────────────── */

static void Backend_AddCandidate(char arr[][96], int* count, const char* name) {
    if (!name || !name[0] || *count >= BACKEND_MAX_APP_CANDIDATES) {
        return;
    }
    for (int i = 0; i < *count; i++) {
        if (strcmp(arr[i], name) == 0) {
            return;
        }
    }
    snprintf(arr[*count], 96, "%s", name);
    (*count)++;
}

void Backend_LoadDefaultApps(SettingsDefaultApps* st) {
    if (!st) {
        return;
    }
    memset(st, 0, sizeof(*st));
    st->loaded = true;
    snprintf(st->browser, sizeof(st->browser), "System default");
    snprintf(st->fileManager, sizeof(st->fileManager), "System default");
    snprintf(st->terminal, sizeof(st->terminal), "kitty");
    snprintf(st->editor, sizeof(st->editor), "System default");

    if (XdeSystemTheme_HasCommand("xdg-settings")) {
        const char* const args[] = {"xdg-settings", "get", "default-web-browser", NULL};
        char out[128];
        if (BackendUtil_RunCapture(args, out, sizeof(out), NULL)) {
            BackendUtil_TrimRight(out);
            if (out[0]) {
                snprintf(st->browser, sizeof(st->browser), "%s", out);
            }
        }
    }
    if (XdeSystemTheme_HasCommand("xdg-mime")) {
        const char* const aFm[] = {"xdg-mime", "query", "default", "inode/directory", NULL};
        char out[128];
        if (BackendUtil_RunCapture(aFm, out, sizeof(out), NULL)) {
            BackendUtil_TrimRight(out);
            if (out[0]) {
                snprintf(st->fileManager, sizeof(st->fileManager), "%s", out);
            }
        }
        const char* const aEd[] = {"xdg-mime", "query", "default", "text/plain", NULL};
        if (BackendUtil_RunCapture(aEd, out, sizeof(out), NULL)) {
            BackendUtil_TrimRight(out);
            if (out[0]) {
                snprintf(st->editor, sizeof(st->editor), "%s", out);
            }
        }
    }

    const char* browsers[] = {"firefox.desktop", "chromium.desktop", "google-chrome.desktop", "brave-browser.desktop",
                              "org.gnome.Epiphany.desktop"};
    for (size_t i = 0; i < SDL_arraysize(browsers); i++) {
        char p[256];
        snprintf(p, sizeof(p), "/usr/share/applications/%s", browsers[i]);
        if (access(p, F_OK) == 0) {
            Backend_AddCandidate(st->browserOpts, &st->browserOptCount, browsers[i]);
        }
    }
    const char* fms[] = {"thunar.desktop", "org.gnome.Nautilus.desktop", "org.kde.dolphin.desktop", "pcmanfm.desktop",
                         "nemo.desktop"};
    for (size_t i = 0; i < SDL_arraysize(fms); i++) {
        char p[256];
        snprintf(p, sizeof(p), "/usr/share/applications/%s", fms[i]);
        if (access(p, F_OK) == 0) {
            Backend_AddCandidate(st->fmOpts, &st->fmOptCount, fms[i]);
        }
    }
    const char* terms[] = {"kitty", "alacritty", "wezterm", "foot", "gnome-terminal", "konsole", "xterm"};
    for (size_t i = 0; i < SDL_arraysize(terms); i++) {
        if (XdeSystemTheme_HasCommand(terms[i])) {
            Backend_AddCandidate(st->termOpts, &st->termOptCount, terms[i]);
        }
    }

    XdeIpc_GetPreferredTerminal(st->terminal, sizeof(st->terminal));
}

bool Backend_SetDefaultApp(const char* kind, const char* desktopOrCmd) {
    if (!kind || !desktopOrCmd || !desktopOrCmd[0]) {
        return false;
    }
    char response[128];
    if (!strcmp(kind, "browser")) {
        const char* const args[] = {"xdg-settings", "set", "default-web-browser", desktopOrCmd, NULL};
        return BackendUtil_RunCapture(args, response, sizeof(response), NULL);
    }
    if (!strcmp(kind, "filemanager")) {
        const char* const args[] = {"xdg-mime", "default", desktopOrCmd, "inode/directory", NULL};
        return BackendUtil_RunCapture(args, response, sizeof(response), NULL);
    }
    if (!strcmp(kind, "terminal")) {
        char cfgDir[512], path[640];
        BackendUtil_GetConfigDir(cfgDir, sizeof(cfgDir));
        snprintf(path, sizeof(path), "%s/xde/defaults.conf", cfgDir);
        BackendUtil_EnsureParentDir(path);
        FILE* fp = fopen(path, "w");
        if (!fp) {
            return false;
        }
        bool written = fprintf(fp, "terminal=%s\n", desktopOrCmd) > 0;
        return fclose(fp) == 0 && written;
    }
    return false;
}

static void Backend_ScanAutostartDir(SettingsStartupState* st, const char* dirPath, bool isUser) {
    DIR* d = opendir(dirPath);
    if (!d) {
        return;
    }
    struct dirent* ent;
    while ((ent = readdir(d)) != NULL && st->count < BACKEND_MAX_AUTOSTART) {
        size_t len = strlen(ent->d_name);
        if (len < 8 || strcmp(ent->d_name + len - 8, ".desktop") != 0) {
            continue;
        }
        bool overridden = false;
        for (int i = 0; i < st->count; i++) {
            const char* base = strrchr(st->items[i].filePath, '/');
            overridden |= base && !strcmp(base + 1, ent->d_name);
        }
        if (overridden) {
            continue;
        }
        char full[512];
        if (snprintf(full, sizeof(full), "%s/%s", dirPath, ent->d_name) >= (int)sizeof(full)) {
            continue;
        }
        FILE* fp = fopen(full, "r");
        if (!fp) {
            continue;
        }
        SettingsAutostartEntry item;
        memset(&item, 0, sizeof(item));
        item.enabled = true;
        item.isUser = isUser;
        snprintf(item.filePath, sizeof(item.filePath), "%s", full);
        snprintf(item.name, sizeof(item.name), "%s", ent->d_name);

        char line[512];
        while (fgets(line, sizeof(line), fp)) {
            BackendUtil_TrimRight(line);
            if (strncmp(line, "Name=", 5) == 0 && line[5]) {
                snprintf(item.name, sizeof(item.name), "%s", line + 5);
            } else if (strncmp(line, "Exec=", 5) == 0 && line[5]) {
                snprintf(item.execCmd, sizeof(item.execCmd), "%s", line + 5);
            } else if (strncmp(line, "Hidden=", 7) == 0) {
                if (strcasecmp(line + 7, "true") == 0) {
                    item.enabled = false;
                }
            } else if (strncmp(line, "X-GNOME-Autostart-enabled=", 25) == 0) {
                if (strcasecmp(line + 25, "false") == 0) {
                    item.enabled = false;
                }
            }
        }
        fclose(fp);
        if (item.execCmd[0]) {
            st->items[st->count++] = item;
        }
    }
    closedir(d);
}

void Backend_RefreshStartup(SettingsStartupState* st) {
    if (!st) {
        return;
    }
    memset(st, 0, sizeof(*st));
    st->loaded = true;
    st->compRunning = Backend_IsProcActive("xde-compositor");
    st->wmRunning = Backend_IsProcActive("xde-wm");
    st->desktopRunning = Backend_IsProcActive("xde-desktop");
    st->panelRunning = Backend_IsProcActive("xde-panelbar");
    st->notifydRunning = Backend_IsProcActive("xde-notifyd");

    char cfgDir[512], userDir[640];
    BackendUtil_GetConfigDir(cfgDir, sizeof(cfgDir));
    snprintf(userDir, sizeof(userDir), "%s/autostart", cfgDir);
    Backend_ScanAutostartDir(st, userDir, true);
    Backend_ScanAutostartDir(st, "/etc/xdg/autostart", false);
}

bool Backend_SetAutostartEnabled(SettingsAutostartEntry* item, bool enabled) {
    if (!item || !item->filePath[0]) {
        return false;
    }
    const char* base = strrchr(item->filePath, '/');
    if (!base) {
        return false;
    }

    char cfgDir[512], target[640], temporary[672];
    BackendUtil_GetConfigDir(cfgDir, sizeof(cfgDir));
    snprintf(target, sizeof(target), "%s/autostart%s", cfgDir, base);
    if (strlen(target) >= sizeof(item->filePath)) {
        return false;
    }
    BackendUtil_EnsureParentDir(target);
    FILE* input = fopen(item->filePath, "r");
    if (!input) {
        return false;
    }
    snprintf(temporary, sizeof(temporary), "%s.tmp.XXXXXX", target);
    int fd = mkstemp(temporary);
    FILE* output = fd >= 0 ? fdopen(fd, "w") : NULL;
    if (!output) {
        fclose(input);
        if (fd >= 0) {
            close(fd);
            unlink(temporary);
        }
        return false;
    }

    char* line = NULL;
    size_t capacity = 0;
    bool entry = false;
    bool written = true;
    while (getline(&line, &capacity, input) >= 0) {
        if (line[0] == '[') {
            entry = !strncmp(line, "[Desktop Entry]", 15);
            written &= fputs(line, output) >= 0;
            if (entry) {
                written &= fprintf(output, "Hidden=%s\nX-GNOME-Autostart-enabled=%s\n",
                                   enabled ? "false" : "true", enabled ? "true" : "false") >= 0;
            }
        } else if (!entry || (strncmp(line, "Hidden=", 7) && strncmp(line, "X-GNOME-Autostart-enabled=", 25))) {
            written &= fputs(line, output) >= 0;
        }
    }
    free(line);
    written &= !ferror(input);
    fclose(input);
    bool closed = fclose(output) == 0;
    if (!written || !closed || rename(temporary, target) != 0) {
        unlink(temporary);
        return false;
    }
    SDL_strlcpy(item->filePath, target, sizeof(item->filePath));
    item->isUser = true;
    item->enabled = enabled;
    return true;
}

bool Backend_AddAutostart(const char* name, const char* cmd) {
    if (!name || !name[0] || !cmd || !cmd[0]) {
        return false;
    }
    char cfgDir[512], path[640], safe[96];
    BackendUtil_GetConfigDir(cfgDir, sizeof(cfgDir));
    size_t j = 0;
    for (size_t i = 0; name[i] && j + 1 < sizeof(safe); i++) {
        char ch = name[i];
        safe[j++] = isalnum((unsigned char)ch) ? (char)tolower((unsigned char)ch) : '-';
    }
    safe[j] = '\0';
    snprintf(path, sizeof(path), "%s/autostart/xde-%s.desktop", cfgDir, safe[0] ? safe : "custom");
    BackendUtil_EnsureParentDir(path);
    FILE* fp = fopen(path, "w");
    if (!fp) {
        return false;
    }
    fprintf(fp, "[Desktop Entry]\nType=Application\nName=%s\nExec=%s\nHidden=false\n", name, cmd);
    fclose(fp);
    return true;
}

void Backend_EnsureAppCatalog(SpotlightCatalog* cat) {
    if (!cat || cat->apps != NULL) {
        return;
    }
    Spotlight_LoadCatalog(cat);
}

void Backend_LaunchAppCmd(const char* execCmd, bool terminal) {
    if (!execCmd || !execCmd[0]) {
        return;
    }
    SpotlightResult res;
    memset(&res, 0, sizeof(res));
    res.kind = SPOTLIGHT_ITEM_APP;
    snprintf(res.execCmd, sizeof(res.execCmd), "%s", execCmd);
    res.terminal = terminal;
    Spotlight_LaunchResult(&res);
}

void Backend_LoadAppPermissions(SettingsAppPermsState* st) {
    memset(st, 0, sizeof(*st));
    st->loaded = true;
    char output[16000];
    const char* const args[] = {"flatpak", "list", "--app", "--columns=application,name", NULL};
    st->available = BackendUtil_RunCapture(args, output, sizeof(output), NULL);
    if (!st->available) {
        return;
    }
    char* saveLine = NULL;
    for (char* line = strtok_r(output, "\n", &saveLine); line && st->count < (int)SDL_arraysize(st->items);
         line = strtok_r(NULL, "\n", &saveLine)) {
        char* tab = strchr(line, '\t');
        char* dot = strchr(line, '.');
        if (!tab || !dot || dot >= tab) {
            continue;
        }
        *tab = '\0';
        if (!line[0] || strlen(line) >= sizeof(st->items[0].appId)) {
            continue;
        }
        bool known = false;
        for (int i = 0; i < st->count; i++) {
            known |= !strcmp(st->items[i].appId, line);
        }
        if (!known) {
            SettingsAppPermEntry* entry = &st->items[st->count++];
            SDL_strlcpy(entry->appId, line, sizeof(entry->appId));
            SDL_strlcpy(entry->name, tab[1] ? tab + 1 : line, sizeof(entry->name));
        }
    }
}

int Backend_GetPortalCameraPermission(const char* appId) {
    const char* const args[] = {"flatpak", "permission-list", "devices", "camera", NULL};
    char output[8192];
    if (!BackendUtil_RunCapture(args, output, sizeof(output), NULL)) {
        return -1;
    }
    char* saveLine = NULL;
    for (char* line = strtok_r(output, "\n", &saveLine); line; line = strtok_r(NULL, "\n", &saveLine)) {
        char table[32], object[32], app[128], permission[32];
        if (sscanf(line, "%31s %31s %127s %31s", table, object, app, permission) == 4 &&
            !strcmp(table, "devices") && !strcmp(object, "camera") && !strcmp(app, appId)) {
            return !strcmp(permission, "yes") ? 1 : !strcmp(permission, "no") ? 2 : 0;
        }
    }
    return 0;
}

bool Backend_SetPortalCameraPermission(const char* appId, int permission) {
    char output[256];
    const char* const set[] = {"flatpak", "permission-set", "devices", "camera", appId,
                               permission == 1 ? "yes" : "no", NULL};
    const char* const remove[] = {"flatpak", "permission-remove", "devices", "camera", appId, NULL};
    return BackendUtil_RunCapture(permission ? set : remove, output, sizeof(output), NULL);
}

bool Backend_GetLocationEnabled(bool* enabled) {
    const char* const args[] = {"gsettings", "get", "org.gnome.system.location", "enabled", NULL};
    char output[32];
    if (!BackendUtil_RunCapture(args, output, sizeof(output), NULL)) {
        return false;
    }
    *enabled = !strncmp(output, "true", 4);
    return true;
}

bool Backend_SetLocationEnabled(bool enabled) {
    const char* const args[] = {"gsettings", "set", "org.gnome.system.location", "enabled",
                               enabled ? "true" : "false", NULL};
    char output[64];
    return BackendUtil_RunCapture(args, output, sizeof(output), NULL);
}

/* ── Privacy ─────────────────────────────────────────────────────────────── */

static bool Backend_VisitThumbnailDir(int fd, bool clear, SettingsTelemetryState* st) {
    DIR* dir = fdopendir(fd);
    if (!dir) {
        close(fd);
        return false;
    }
    bool ok = true;
    struct dirent* item;
    while ((item = readdir(dir))) {
        if (item->d_name[0] == '.') {
            continue;
        }
        struct stat info;
        if (fstatat(fd, item->d_name, &info, AT_SYMLINK_NOFOLLOW)) {
            continue;
        }
        if (S_ISDIR(info.st_mode)) {
            int subdir = openat(fd, item->d_name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
            ok &= subdir >= 0 && Backend_VisitThumbnailDir(subdir, clear, st);
        } else if (S_ISREG(info.st_mode)) {
            if (clear) {
                ok &= unlinkat(fd, item->d_name, 0) == 0;
            } else {
                st->thumbCacheMb += (double)info.st_size / (1024.0 * 1024.0);
                st->thumbCount++;
            }
        }
    }
    closedir(dir);
    return ok;
}

static void Backend_HistoryPath(char* path, size_t size, bool thumbnails) {
    const char* base = getenv(thumbnails ? "XDG_CACHE_HOME" : "XDG_DATA_HOME");
    const char* name = thumbnails ? "thumbnails" : "recently-used.xbel";
    if (base && *base) {
        snprintf(path, size, "%s/%s", base, name);
    } else {
        char home[512];
        BackendUtil_GetHome(home, sizeof(home));
        snprintf(path, size, "%s/%s/%s", home, thumbnails ? ".cache" : ".local/share", name);
    }
}

void Backend_LoadTelemetry(SettingsTelemetryState* st) {
    memset(st, 0, sizeof(*st));
    st->loaded = true;
    const char* const getHistory[] = {"gsettings", "get", "org.gnome.desktop.privacy", "remember-recent-files", NULL};
    const char* const getAge[] = {"gsettings", "get", "org.gnome.desktop.privacy", "recent-files-max-age", NULL};
    char output[128];
    st->canSetRecentFiles = BackendUtil_RunCapture(getHistory, output, sizeof(output), NULL);
    st->recentFiles = st->canSetRecentFiles && !strncmp(output, "true", 4);
    st->retentionDays = BackendUtil_RunCapture(getAge, output, sizeof(output), NULL) ? atoi(output) : -2;

    char path[640];
    Backend_HistoryPath(path, sizeof(path), true);
    int directory = open(path, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    if (directory >= 0) {
        Backend_VisitThumbnailDir(directory, false, st);
    }
    Backend_HistoryPath(path, sizeof(path), false);
    struct stat info;
    if (!lstat(path, &info) && S_ISREG(info.st_mode)) {
        st->recentFileKb = (double)info.st_size / 1024.0;
    }
}

bool Backend_SetRecentFiles(SettingsTelemetryState* st, bool enabled) {
    const char* const args[] = {"gsettings", "set", "org.gnome.desktop.privacy", "remember-recent-files",
                               enabled ? "true" : "false", NULL};
    char output[64];
    if (!BackendUtil_RunCapture(args, output, sizeof(output), NULL)) {
        return false;
    }
    st->recentFiles = enabled;
    return true;
}

bool Backend_SetHistoryRetention(SettingsTelemetryState* st, int days) {
    char value[16], output[64];
    snprintf(value, sizeof(value), "%d", days);
    const char* const args[] = {"gsettings", "set", "org.gnome.desktop.privacy", "recent-files-max-age", value, NULL};
    if (!BackendUtil_RunCapture(args, output, sizeof(output), NULL)) {
        return false;
    }
    st->retentionDays = days;
    return true;
}

bool Backend_ClearRecentFiles(SettingsTelemetryState* st) {
    char path[640];
    Backend_HistoryPath(path, sizeof(path), false);
    bool ok = unlink(path) == 0 || errno == ENOENT;
    Backend_LoadTelemetry(st);
    return ok;
}

bool Backend_ClearThumbnails(SettingsTelemetryState* st) {
    char path[640];
    Backend_HistoryPath(path, sizeof(path), true);
    int directory = open(path, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    bool ok = directory >= 0 ? Backend_VisitThumbnailDir(directory, true, st) : errno == ENOENT;
    Backend_LoadTelemetry(st);
    return ok;
}

void Backend_RefreshFirewall(SettingsFirewallState* st) {
    if (!st) {
        return;
    }
    memset(st, 0, sizeof(*st));
    st->loaded = true;
    snprintf(st->backend, sizeof(st->backend), "None detected");
    snprintf(st->defaultPolicy, sizeof(st->defaultPolicy), "Unconfigured");

    char out[2048];
    if (XdeSystemTheme_HasCommand("firewall-cmd")) {
        snprintf(st->backend, sizeof(st->backend), "firewalld");
        const char* const args[] = {"firewall-cmd", "--state", NULL};
        st->active = BackendUtil_RunCapture(args, out, sizeof(out), NULL) && strstr(out, "running") != NULL;
        snprintf(st->defaultPolicy, sizeof(st->defaultPolicy), st->active ? "Filter (Zone default)" : "Stopped");
    } else if (XdeSystemTheme_HasCommand("ufw")) {
        snprintf(st->backend, sizeof(st->backend), "ufw");
        const char* const args[] = {"systemctl", "is-active", "ufw", NULL};
        st->active = BackendUtil_RunCapture(args, out, sizeof(out), NULL) && strstr(out, "active") != NULL;
        snprintf(st->defaultPolicy, sizeof(st->defaultPolicy), st->active ? "Running" : "Inactive");
    } else if (XdeSystemTheme_HasCommand("nft")) {
        snprintf(st->backend, sizeof(st->backend), "nftables");
        const char* const args[] = {"systemctl", "is-active", "nftables", NULL};
        st->active = BackendUtil_RunCapture(args, out, sizeof(out), NULL) && strstr(out, "active") != NULL;
        snprintf(st->defaultPolicy, sizeof(st->defaultPolicy), st->active ? "Active ruleset" : "Inactive");
    }

    if (XdeSystemTheme_HasCommand("ss")) {
        const char* const ssArgs[] = {"ss", "-tuln", "--no-header", NULL};
        if (BackendUtil_RunCapture(ssArgs, out, sizeof(out), NULL)) {
            st->socketsAvailable = true;
            int count = 0;
            size_t pos = 0;
            char* savePtr = NULL;
            for (char* line = strtok_r(out, "\n", &savePtr); line; line = strtok_r(NULL, "\n", &savePtr)) {
                count++;
                if (count <= 5) {
                    char proto[12] = {0}, state[16] = {0}, recvq[16] = {0}, sendq[16] = {0}, local[64] = {0};
                    if (sscanf(line, "%11s %15s %15s %15s %63s", proto, state, recvq, sendq, local) == 5) {
                        const char* port = strrchr(local, ':');
                        if (port && pos + 20 < sizeof(st->openPortsSummary)) {
                            pos += (size_t)snprintf(st->openPortsSummary + pos, sizeof(st->openPortsSummary) - pos,
                                                    "%s%s/%s", pos > 0 ? ", " : "", proto, port + 1);
                        }
                    }
                }
            }
            st->openPortsCount = count;
        }
    }
}

void Backend_RefreshDisks(SettingsDisksState* st) {
    if (!st) {
        return;
    }
    memset(st, 0, sizeof(*st));
    st->loaded = true;

    FILE* fp = fopen("/proc/mounts", "r");
    if (!fp) {
        return;
    }
    char line[512];
    while (fgets(line, sizeof(line), fp) && st->count < BACKEND_MAX_DISKS) {
        char dev[128], mnt[192], fs[32];
        if (sscanf(line, "%127s %191s %31s", dev, mnt, fs) != 3) {
            continue;
        }
        if (strncmp(dev, "/dev/", 5) != 0 || strstr(dev, "loop")) {
            continue;
        }
        struct statvfs vfs;
        if (statvfs(mnt, &vfs) != 0 || vfs.f_blocks == 0) {
            continue;
        }
        double totalGb = ((double)vfs.f_blocks * (double)vfs.f_frsize) / (1024.0 * 1024.0 * 1024.0);
        double freeGb = ((double)vfs.f_bavail * (double)vfs.f_frsize) / (1024.0 * 1024.0 * 1024.0);
        if (totalGb < 0.05) {
            continue;
        }
        SettingsDiskInfo* d = &st->disks[st->count++];
        snprintf(d->device, sizeof(d->device), "%s", dev);
        snprintf(d->mountpoint, sizeof(d->mountpoint), "%s", mnt);
        snprintf(d->fstype, sizeof(d->fstype), "%s", fs);
        d->totalGb = totalGb;
        d->usedGb = totalGb - freeGb;
        struct stat device;
        if (!stat(dev, &device) && S_ISBLK(device.st_mode)) {
            char sysPath[128], uuid[128];
            snprintf(sysPath, sizeof(sysPath), "/sys/dev/block/%u:%u/dm/uuid",
                     major(device.st_rdev), minor(device.st_rdev));
            d->encrypted = BackendUtil_ReadLine(sysPath, uuid, sizeof(uuid)) && !strncmp(uuid, "CRYPT-", 6);
        }
    }
    fclose(fp);
}

void Backend_RefreshAuth(SettingsAuthState* st) {
    if (!st) {
        return;
    }
    st->loaded = true;
    const char* envUser = getenv("USER");
    snprintf(st->username, sizeof(st->username), "%s", (envUser && envUser[0]) ? envUser : "user");
    SDL_strlcpy(st->passwordStatus, "Unknown", sizeof(st->passwordStatus));
    char status[256], code[8];
    const char* const password[] = {"passwd", "-S", st->username, NULL};
    if (BackendUtil_RunCapture(password, status, sizeof(status), NULL) && sscanf(status, "%*s %7s", code) == 1) {
        SDL_strlcpy(st->passwordStatus, !strcmp(code, "P") ? "Set" : !strcmp(code, "L") ? "Locked"
                                         : !strcmp(code, "NP") ? "No password" : "Unknown", sizeof(st->passwordStatus));
    }
    st->lockTool[0] = '\0';

    struct passwd* pw = getpwnam(st->username);
    st->isAdmin = false;
    if (pw) {
        gid_t groups[64];
        int ng = 64;
        if (getgrouplist(st->username, pw->pw_gid, groups, &ng) >= 0) {
            for (int i = 0; i < ng; i++) {
                struct group* gr = getgrgid(groups[i]);
                if (gr && (strcmp(gr->gr_name, "wheel") == 0 || strcmp(gr->gr_name, "sudo") == 0 ||
                           strcmp(gr->gr_name, "adm") == 0)) {
                    st->isAdmin = true;
                }
            }
        }
    }

    if (XdeSystemTheme_HasCommand("fprintd-list")) {
        char fpOut[512];
        const char* const args[] = {"fprintd-list", st->username, NULL};
        st->hasFingerprint = BackendUtil_RunCapture(args, fpOut, sizeof(fpOut), NULL) &&
                             strstr(fpOut, "has fingers") != NULL;
    }

    if (XdeSystemTheme_HasCommand("i3lock")) {
        snprintf(st->lockTool, sizeof(st->lockTool), "i3lock");
    } else if (XdeSystemTheme_HasCommand("slock")) {
        SDL_strlcpy(st->lockTool, "slock", sizeof(st->lockTool));
    } else if (XdeSystemTheme_HasCommand("xscreensaver-command")) {
        SDL_strlcpy(st->lockTool, "xscreensaver", sizeof(st->lockTool));
    }
}

bool Backend_LockScreenNow(void) {
    char output[128];
    if (XdeSystemTheme_HasCommand("i3lock")) {
        const char* const args[] = {"i3lock", "-c", "18181c", NULL};
        return BackendUtil_RunCapture(args, output, sizeof(output), NULL);
    }
    if (XdeSystemTheme_HasCommand("slock")) {
        const char* const args[] = {"slock", NULL};
        BackendUtil_RunDetached(args);
        return true;
    }
    const char* const args[] = {"xscreensaver-command", "-lock", NULL};
    return BackendUtil_RunCapture(args, output, sizeof(output), NULL);
}

/* ── Power & Battery ─────────────────────────────────────────────────────── */

void Backend_RefreshPower(SettingsPowerState* st) {
    if (!st) {
        return;
    }
    st->loaded = true;
    st->hasBattery = false;
    st->onAc = true;
    snprintf(st->batteryStatus, sizeof(st->batteryStatus), "AC Power");
    snprintf(st->governor, sizeof(st->governor), "schedutil");

    DIR* d = opendir("/sys/class/power_supply");
    if (d) {
        struct dirent* ent;
        while ((ent = readdir(d)) != NULL) {
            if (ent->d_name[0] == '.') {
                continue;
            }
            char typePath[320], typeBuf[32];
            snprintf(typePath, sizeof(typePath), "/sys/class/power_supply/%s/type", ent->d_name);
            if (!BackendUtil_ReadLine(typePath, typeBuf, sizeof(typeBuf))) {
                continue;
            }
            if (strcmp(typeBuf, "Battery") == 0) {
                char capPath[320], statPath[320], cap[32], bstat[32];
                snprintf(capPath, sizeof(capPath), "/sys/class/power_supply/%s/capacity", ent->d_name);
                snprintf(statPath, sizeof(statPath), "/sys/class/power_supply/%s/status", ent->d_name);
                if (BackendUtil_ReadLine(capPath, cap, sizeof(cap))) {
                    st->hasBattery = true;
                    st->batteryPct = atoi(cap);
                    if (BackendUtil_ReadLine(statPath, bstat, sizeof(bstat))) {
                        snprintf(st->batteryStatus, sizeof(st->batteryStatus), "%s", bstat);
                        if (strcmp(bstat, "Discharging") == 0) {
                            st->onAc = false;
                        }
                    }
                }
            }
        }
        closedir(d);
    }

    BackendUtil_ReadLine("/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor", st->governor, sizeof(st->governor));
    char profile[64];
    const char* const getProfile[] = {"powerprofilesctl", "get", NULL};
    st->hasPowerProfilesCtl = BackendUtil_RunCapture(getProfile, profile, sizeof(profile), NULL);
    if (st->hasPowerProfilesCtl) {
        BackendUtil_TrimRight(profile);
        st->activeProfile = !strcmp(profile, "power-saver") ? 0 : !strcmp(profile, "performance") ? 2 : 1;
    }

    /* Check lid state */
    st->hasLid = false;
    DIR* ld = opendir("/proc/acpi/button/lid");
    if (ld) {
        struct dirent* ent;
        while ((ent = readdir(ld)) != NULL) {
            if (ent->d_name[0] == '.') {
                continue;
            }
            char lpath[320], lbuf[64];
            snprintf(lpath, sizeof(lpath), "/proc/acpi/button/lid/%s/state", ent->d_name);
            if (BackendUtil_ReadLine(lpath, lbuf, sizeof(lbuf))) {
                st->hasLid = true;
                char* colon = strchr(lbuf, ':');
                snprintf(st->lidState, sizeof(st->lidState), "%s", colon ? colon + 1 : lbuf);
                break;
            }
        }
        closedir(ld);
    }

    char config[8192];
    const char* const logind[] = {"systemd-analyze", "cat-config", "systemd/logind.conf", NULL};
    SDL_strlcpy(st->lidBatteryAction, "System default", sizeof(st->lidBatteryAction));
    SDL_strlcpy(st->lidAcAction, "System default", sizeof(st->lidAcAction));
    if (st->hasLid && BackendUtil_RunCapture(logind, config, sizeof(config), NULL)) {
        char* saveLine = NULL;
        for (char* line = strtok_r(config, "\n", &saveLine); line; line = strtok_r(NULL, "\n", &saveLine)) {
            char action[32];
            if (sscanf(line, " HandleLidSwitch=%31s", action) == 1) {
                SDL_strlcpy(st->lidBatteryAction, action, sizeof(st->lidBatteryAction));
            } else if (sscanf(line, " HandleLidSwitchExternalPower=%31s", action) == 1) {
                SDL_strlcpy(st->lidAcAction, action, sizeof(st->lidAcAction));
            }
        }
    }

    char output[4096];
    const char* const query[] = {"xset", "q", NULL};
    st->canSetScreenTimeout = BackendUtil_RunCapture(query, output, sizeof(output), NULL);
    if (st->canSetScreenTimeout) {
        int seconds = 0;
        const char* dpms = strstr(output, "DPMS is Enabled");
        st->hasDpms = dpms || strstr(output, "DPMS is Disabled");
        const char* standby = strstr(output, "Standby:");
        const char* timeout = strstr(output, "timeout:");
        if (dpms && standby) {
            sscanf(standby, "Standby: %d", &seconds);
        } else if (timeout) {
            sscanf(timeout, "timeout: %d", &seconds);
        }
        st->screenOffMin = seconds / 60;
    }
}

bool Backend_SetPowerProfile(SettingsPowerState* st, int profile) {
    const char* const names[] = {"power-saver", "balanced", "performance"};
    if (!st->hasPowerProfilesCtl || profile < 0 || profile >= (int)SDL_arraysize(names)) {
        return false;
    }
    char output[128];
    const char* const args[] = {"powerprofilesctl", "set", names[profile], NULL};
    if (!BackendUtil_RunCapture(args, output, sizeof(output), NULL)) {
        return false;
    }
    Backend_RefreshPower(st);
    return st->hasPowerProfilesCtl && st->activeProfile == profile;
}

bool Backend_SetScreenTimeout(SettingsPowerState* st, int minutes) {
    if (!st->canSetScreenTimeout || minutes < 0 || minutes > 120) {
        return false;
    }
    char target[16], output[128];
    snprintf(target, sizeof(target), "%d", minutes * 60);
    const char* const blank[] = {"xset", "s", minutes ? target : "off", NULL};
    const char* const power[] = {"xset", "+dpms", "dpms", target, target, target, NULL};
    const char* const disable[] = {"xset", "-dpms", NULL};
    if (!BackendUtil_RunCapture(blank, output, sizeof(output), NULL) ||
        (st->hasDpms && !BackendUtil_RunCapture(minutes ? power : disable, output, sizeof(output), NULL))) {
        Backend_RefreshPower(st);
        return false;
    }
    st->screenOffMin = minutes;
    return true;
}

bool Backend_SuspendNow(void) {
    char output[128];
    const char* const args[] = {"systemctl", "suspend", NULL};
    return BackendUtil_RunCapture(args, output, sizeof(output), NULL);
}

/* ── Accessibility (Reader, Zoom) ────────────────────────────────────────── */

void Backend_LoadA11yExtra(SettingsA11yExtra* st) {
    if (!st || st->loaded) {
        return;
    }
    memset(st, 0, sizeof(*st));
    st->loaded = true;
    st->hasOrca = XdeSystemTheme_HasCommand("orca");
    st->hasSpeech = XdeSystemTheme_HasCommand("espeak-ng") || XdeSystemTheme_HasCommand("spd-say");
    st->speechRate = 1;
    st->zoomPct = Backend_GetSavedZoom();
    st->readerEnabled = Backend_IsProcActive("orca");
}

void Backend_SetScreenReader(SettingsA11yExtra* st, bool enabled) {
    if (!st) {
        return;
    }
    st->readerEnabled = enabled;
    if (XdeSystemTheme_HasCommand("gsettings")) {
        const char* const args[] = {"gsettings", "set", "org.gnome.desktop.a11y.applications",
                                    "screen-reader-enabled", enabled ? "true" : "false", NULL};
        BackendUtil_RunDetached(args);
    }
    if (st->hasOrca) {
        if (enabled) {
            const char* const args[] = {"orca", NULL};
            BackendUtil_RunDetached(args);
        } else {
            const char* const args[] = {"pkill", "-x", "orca", NULL};
            BackendUtil_RunDetached(args);
        }
    }
}

void Backend_TestSpeech(int speechRate) {
    const char* speed = (speechRate == 0) ? "125" : ((speechRate == 2) ? "220" : "170");
    if (XdeSystemTheme_HasCommand("espeak-ng")) {
        const char* const args[] = {"espeak-ng", "-s", speed, "XDE screen reader speech check", NULL};
        BackendUtil_RunDetached(args);
    } else if (XdeSystemTheme_HasCommand("spd-say")) {
        const char* const args[] = {"spd-say", "XDE screen reader speech check", NULL};
        BackendUtil_RunDetached(args);
    }
}

int Backend_GetSavedZoom(void) {
    char cfg[512], path[640], data[32];
    BackendUtil_GetConfigDir(cfg, sizeof(cfg));
    snprintf(path, sizeof(path), "%s/xde/text-scale", cfg);
    if (BackendUtil_ReadLine(path, data, sizeof(data))) {
        return SDL_clamp(atoi(data), 100, 175);
    }
    return 100;
}

bool Backend_ApplyZoomScale(SettingsA11yExtra* st, int zoomPct) {
    char cfg[512], path[640];
    BackendUtil_GetConfigDir(cfg, sizeof(cfg));
    snprintf(path, sizeof(path), "%s/xde/text-scale", cfg);
    BackendUtil_EnsureParentDir(path);
    FILE* fp = fopen(path, "w");
    if (!fp) {
        return false;
    }
    bool written = fprintf(fp, "%d\n", zoomPct) > 0;
    if (fclose(fp) != 0 || !written) {
        return false;
    }
    st->zoomPct = zoomPct;
    if (XdeSystemTheme_HasCommand("gsettings")) {
        char factor[16];
        snprintf(factor, sizeof(factor), "%.2f", (double)zoomPct / 100.0);
        const char* const args[] = {"gsettings", "set", "org.gnome.desktop.interface", "text-scaling-factor", factor,
                                    NULL};
        BackendUtil_RunDetached(args);
    }
    return true;
}

bool Backend_LaunchMagnifier(void) {
    if (XdeSystemTheme_HasCommand("xmag")) {
        const char* const args[] = {"xmag", "-mag", "3", NULL};
        BackendUtil_RunDetached(args);
        return true;
    }
    if (XdeSystemTheme_HasCommand("kmag")) {
        const char* const args[] = {"kmag", NULL};
        BackendUtil_RunDetached(args);
        return true;
    }
    return false;
}

/* ── Updates & Packages ─────────────────────────────────────────────────── */

static SettingsUpdatesState g_updateResult;
static SDL_AtomicInt g_updateReady;

void Backend_LoadUpdateStatus(SettingsUpdatesState* st) {
    if (!st->pkgManager[0]) {
        const char* manager = XdeSystemTheme_HasCommand("pacman") ? "pacman"
                            : XdeSystemTheme_HasCommand("apt") ? "apt"
                            : XdeSystemTheme_HasCommand("dnf") ? "dnf" : "";
        SDL_strlcpy(st->pkgManager, manager, sizeof(st->pkgManager));
    }
    if (st->checking && SDL_GetAtomicInt(&g_updateReady)) {
        st->checking = false;
        st->checked = true;
        st->failed = g_updateResult.failed;
        st->pendingCount = g_updateResult.pendingCount;
        SDL_strlcpy(st->previewLines, g_updateResult.previewLines, sizeof(st->previewLines));
    }
}

static int SDLCALL Backend_UpdatesWorker(void* userdata) {
    (void)userdata;
    SettingsUpdatesState* st = &g_updateResult;
    char out[32768] = {0};
    int code = -1;
    bool ok = false;

    if (XdeSystemTheme_HasCommand("checkupdates")) {
        const char* const args[] = {"checkupdates", NULL};
        ok = BackendUtil_RunCapture(args, out, sizeof(out), &code);
        if (code == 2) {
            ok = true;
            out[0] = '\0';
        }
    } else if (XdeSystemTheme_HasCommand("pacman")) {
        const char* const args[] = {"pacman", "-Qu", NULL};
        ok = BackendUtil_RunCapture(args, out, sizeof(out), &code);
        if (code == 1 && out[0] == '\0') {
            ok = true;
        }
    } else if (XdeSystemTheme_HasCommand("apt")) {
        const char* const args[] = {"apt", "list", "--upgradable", NULL};
        ok = BackendUtil_RunCapture(args, out, sizeof(out), &code);
    } else if (XdeSystemTheme_HasCommand("dnf")) {
        const char* const args[] = {"dnf", "check-update", "-q", NULL};
        BackendUtil_RunCapture(args, out, sizeof(out), &code);
        ok = (code == 0 || code == 100);
    }

    int count = 0;
    size_t pos = 0;
    st->previewLines[0] = '\0';
    if (ok && out[0]) {
        char* savePtr = NULL;
        for (char* line = strtok_r(out, "\n", &savePtr); line; line = strtok_r(NULL, "\n", &savePtr)) {
            if (strncmp(line, "Listing...", 10) == 0 || line[0] == '\0') {
                continue;
            }
            count++;
            if (count <= 6 && pos + strlen(line) + 2 < sizeof(st->previewLines)) {
                pos += (size_t)snprintf(st->previewLines + pos, sizeof(st->previewLines) - pos, "%s%s",
                                        pos > 0 ? "\n" : "", line);
            }
        }
    }
    st->pendingCount = count;
    st->failed = !ok;
    SDL_SetAtomicInt(&g_updateReady, 1);
    return 0;
}

void Backend_CheckUpdatesAsync(SettingsUpdatesState* st) {
    if (!st || st->checking) {
        return;
    }
    st->checking = true;
    SDL_SetAtomicInt(&g_updateReady, 0);
    SDL_Thread* th = SDL_CreateThread(Backend_UpdatesWorker, "UpdatesCheck", NULL);
    if (th) {
        SDL_DetachThread(th);
    } else {
        st->checking = false;
        st->checked = true;
        st->failed = true;
    }
}

void Backend_RefreshDateTime(SettingsDateTimeState* st) {
    if (!st) {
        return;
    }
    memset(st, 0, sizeof(*st));
    st->loaded = true;
    st->hasTimedatectl = XdeSystemTheme_HasCommand("timedatectl");
    snprintf(st->timezone, sizeof(st->timezone), "UTC");

    if (st->hasTimedatectl) {
        char out[1024];
        const char* const args[] = {"timedatectl", "show", "-p", "Timezone", "-p", "NTP", NULL};
        if (BackendUtil_RunCapture(args, out, sizeof(out), NULL)) {
            char* savePtr = NULL;
            for (char* line = strtok_r(out, "\n", &savePtr); line; line = strtok_r(NULL, "\n", &savePtr)) {
                if (strncmp(line, "Timezone=", 9) == 0) {
                    snprintf(st->timezone, sizeof(st->timezone), "%s", line + 9);
                } else if (strncmp(line, "NTP=", 4) == 0) {
                    st->ntpEnabled = (strcmp(line + 4, "yes") == 0);
                }
            }
        }
        char tzOut[32768];
        const char* const tzArgs[] = {"timedatectl", "list-timezones", NULL};
        if (BackendUtil_RunCapture(tzArgs, tzOut, sizeof(tzOut), NULL)) {
            char* savePtr = NULL;
            for (char* line = strtok_r(tzOut, "\n", &savePtr); line && st->tzCount < BACKEND_MAX_TIMEZONES;
                 line = strtok_r(NULL, "\n", &savePtr)) {
                if (line[0]) {
                    snprintf(st->timezones[st->tzCount++], 64, "%s", line);
                }
            }
        }
    }
}

bool Backend_SetNtp(SettingsDateTimeState* st, bool enabled) {
    if (!st || !st->hasTimedatectl) {
        return false;
    }
    const char* const args[] = {"timedatectl", "set-ntp", enabled ? "true" : "false", NULL};
    char out[128];
    if (BackendUtil_RunCapture(args, out, sizeof(out), NULL)) {
        st->ntpEnabled = enabled;
        return true;
    }
    return false;
}

bool Backend_SetTimezone(SettingsDateTimeState* st, const char* tz) {
    if (!st || !st->hasTimedatectl || !tz || !tz[0]) {
        return false;
    }
    const char* const args[] = {"timedatectl", "set-timezone", tz, NULL};
    char out[128];
    if (BackendUtil_RunCapture(args, out, sizeof(out), NULL)) {
        snprintf(st->timezone, sizeof(st->timezone), "%s", tz);
        return true;
    }
    return false;
}

void Backend_LoadLangRegion(SettingsLangRegionState* st) {
    if (!st) {
        return;
    }
    memset(st, 0, sizeof(*st));
    st->loaded = true;
    const char* lang = getenv("LANG");
    snprintf(st->currentLang, sizeof(st->currentLang), "%s", (lang && lang[0]) ? lang : "en_US.UTF-8");

    char out[8192];
    if (XdeSystemTheme_HasCommand("locale")) {
        const char* const args[] = {"locale", "-a", NULL};
        if (BackendUtil_RunCapture(args, out, sizeof(out), NULL)) {
            char* savePtr = NULL;
            for (char* line = strtok_r(out, "\n", &savePtr); line && st->localeCount < BACKEND_MAX_LOCALES;
                 line = strtok_r(NULL, "\n", &savePtr)) {
                if (strstr(line, "utf8") || strstr(line, "UTF-8")) {
                    snprintf(st->locales[st->localeCount++], 48, "%s", line);
                }
            }
        }
    }

    const char* const status[] = {"localectl", "--no-pager", "status", NULL};
    st->canSetLocale = BackendUtil_RunCapture(status, out, sizeof(out), NULL);
    if (st->canSetLocale) {
        const char* langValue = strstr(out, "LANG=");
        if (langValue) {
            sscanf(langValue + 5, "%63s", st->systemLang);
        }
    }
}

bool Backend_SetSystemLocale(SettingsLangRegionState* st, const char* newLang) {
    if (!st->canSetLocale || !newLang || !*newLang) {
        return false;
    }
    char target[96], output[256];
    snprintf(target, sizeof(target), "LANG=%s", newLang);
    const char* const args[] = {"localectl", "set-locale", target, NULL};
    if (!BackendUtil_RunCapture(args, output, sizeof(output), NULL)) {
        return false;
    }
    Backend_LoadLangRegion(st);
    return true;
}

void Backend_RefreshUsers(SettingsUsersState* st) {
    if (!st) {
        return;
    }
    memset(st, 0, sizeof(*st));
    st->loaded = true;
    uid_t myUid = getuid();

    setpwent();
    struct passwd* pw;
    while ((pw = getpwent()) != NULL && st->count < BACKEND_MAX_USERS) {
        if ((pw->pw_uid < 1000 && pw->pw_uid != myUid) || pw->pw_uid == 65534) {
            continue;
        }
        SettingsUserEntry* u = &st->users[st->count++];
        memset(u, 0, sizeof(*u));
        snprintf(u->username, sizeof(u->username), "%s", pw->pw_name);
        snprintf(u->fullName, sizeof(u->fullName), "%s", (pw->pw_gecos && pw->pw_gecos[0]) ? pw->pw_gecos : pw->pw_name);
        char* comma = strchr(u->fullName, ',');
        if (comma) {
            *comma = '\0';
        }
        u->uid = (int)pw->pw_uid;
        snprintf(u->shell, sizeof(u->shell), "%s", pw->pw_shell);

        gid_t groups[32];
        int ng = 32;
        if (getgrouplist(pw->pw_name, pw->pw_gid, groups, &ng) >= 0) {
            size_t pos = 0;
            for (int i = 0; i < ng; i++) {
                struct group* gr = getgrgid(groups[i]);
                if (!gr) {
                    continue;
                }
                if (strcmp(gr->gr_name, "wheel") == 0 || strcmp(gr->gr_name, "sudo") == 0) {
                    u->isAdmin = true;
                }
                if (pos + strlen(gr->gr_name) + 3 < sizeof(u->groups)) {
                    pos += (size_t)snprintf(u->groups + pos, sizeof(u->groups) - pos, "%s%s", pos > 0 ? ", " : "",
                                            gr->gr_name);
                }
            }
        }
    }
    endpwent();
}

void Backend_RefreshBoot(SettingsBootState* st) {
    if (!st) {
        return;
    }
    memset(st, 0, sizeof(*st));
    st->loaded = true;
    st->isUefi = (access("/sys/firmware/efi", F_OK) == 0);
    snprintf(st->firmwareMode, sizeof(st->firmwareMode), st->isUefi ? "UEFI" : "BIOS / Legacy");
    st->bootTimeoutSec = 5;

    BackendUtil_ReadLine("/proc/cmdline", st->kernelCmdline, sizeof(st->kernelCmdline));

    if (XdeSystemTheme_HasCommand("systemd-analyze")) {
        char out[512];
        const char* const args[] = {"systemd-analyze", "time", NULL};
        if (BackendUtil_RunCapture(args, out, sizeof(out), NULL)) {
            char* eq = strchr(out, '=');
            if (eq) {
                eq++;
                while (*eq == ' ') {
                    eq++;
                }
                BackendUtil_TrimRight(eq);
                snprintf(st->bootDuration, sizeof(st->bootDuration), "%s", eq);
            }
        }
    }
    if (!st->bootDuration[0]) {
        snprintf(st->bootDuration, sizeof(st->bootDuration), "Unavailable");
    }

    FILE* gfp = fopen("/etc/default/grub", "r");
    if (gfp) {
        char line[256];
        while (fgets(line, sizeof(line), gfp)) {
            int t = 0;
            if (sscanf(line, "GRUB_TIMEOUT=%d", &t) == 1) {
                st->bootTimeoutSec = t;
            }
        }
        fclose(gfp);
    }

    DIR* bd = opendir("/boot/loader/entries");
    if (bd) {
        struct dirent* ent;
        while ((ent = readdir(bd)) != NULL && st->entryCount < BACKEND_MAX_BOOT_ENTRIES) {
            if (ent->d_name[0] == '.') {
                continue;
            }
            snprintf(st->bootEntries[st->entryCount++], 96, "%s", ent->d_name);
        }
        closedir(bd);
    }
    if (st->entryCount == 0 && access("/boot/grub/grub.cfg", F_OK) == 0) {
        snprintf(st->bootEntries[st->entryCount++], 96, "GRUB2 Boot Menu (/boot/grub/grub.cfg)");
    }
}

bool Backend_RebootSystem(bool toFirmware) {
    char output[128];
    const char* const args[] = {"systemctl", "reboot", toFirmware ? "--firmware-setup" : NULL, NULL};
    return BackendUtil_RunCapture(args, output, sizeof(output), NULL);
}

void Backend_Cleanup(void) {
    if (g_httpSharePid > 0) {
        kill(g_httpSharePid, SIGTERM);
        int status = 0;
        waitpid(g_httpSharePid, &status, 0);
        g_httpSharePid = 0;
    }
}
