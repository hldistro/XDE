#define _POSIX_C_SOURCE 200809L
#include "xde_system_theme.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

typedef struct {
    char* data;
    size_t len;
    size_t cap;
} XdeStrBuf;

static bool StrBuf_Ensure(XdeStrBuf* b, size_t extra) {
    if (b->len + extra + 1 <= b->cap) {
        return true;
    }
    size_t newCap = b->cap ? b->cap : 512;
    while (newCap < b->len + extra + 1) {
        newCap *= 2;
    }
    char* next = realloc(b->data, newCap);
    if (!next) {
        return false;
    }
    b->data = next;
    b->cap = newCap;
    return true;
}

static bool StrBuf_AppendN(XdeStrBuf* b, const char* s, size_t n) {
    if (!StrBuf_Ensure(b, n)) {
        return false;
    }
    if (n > 0) {
        memcpy(b->data + b->len, s, n);
        b->len += n;
    }
    b->data[b->len] = '\0';
    return true;
}

static bool StrBuf_Append(XdeStrBuf* b, const char* s) {
    return StrBuf_AppendN(b, s, strlen(s));
}

static bool StrBuf_AppendLine(XdeStrBuf* b, const char* line, size_t len) {
    if (!StrBuf_AppendN(b, line, len)) {
        return false;
    }
    if (len == 0 || line[len - 1] != '\n') {
        return StrBuf_AppendN(b, "\n", 1);
    }
    return true;
}

static void XdeTheme_GetHomeDir(char* out, size_t outSize) {
    if (!out || outSize == 0)
        return;
    const char* home = getenv("HOME");
    if (home && home[0]) {
        snprintf(out, outSize, "%s", home);
        return;
    }
    snprintf(out, outSize, "/tmp");
}

static void XdeTheme_GetConfigDir(char* out, size_t outSize) {
    if (!out || outSize == 0)
        return;
    const char* xdgCfg = getenv("XDG_CONFIG_HOME");
    if (xdgCfg && xdgCfg[0]) {
        snprintf(out, outSize, "%s", xdgCfg);
        return;
    }
    char home[512];
    XdeTheme_GetHomeDir(home, sizeof(home));
    snprintf(out, outSize, "%s/.config", home);
}

static void XdeTheme_EnsureDirMode(const char* dirPath, mode_t mode) {
    if (!dirPath || !dirPath[0])
        return;
    char tmp[768];
    snprintf(tmp, sizeof(tmp), "%s", dirPath);
    size_t len = strlen(tmp);
    if (len == 0)
        return;
    for (char* p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            mkdir(tmp, mode);
            *p = '/';
        }
    }
    mkdir(tmp, mode);
}

static void XdeTheme_EnsureParentDir(const char* filePath) {
    if (!filePath)
        return;
    char tmp[768];
    snprintf(tmp, sizeof(tmp), "%s", filePath);
    char* slash = strrchr(tmp, '/');
    if (slash && slash != tmp) {
        *slash = '\0';
        XdeTheme_EnsureDirMode(tmp, 0755);
    }
}

static char* XdeTheme_ReadFile(const char* path, size_t* outLen) {
    if (outLen)
        *outLen = 0;
    FILE* fp = fopen(path, "rb");
    if (!fp) {
        return NULL;
    }
    XdeStrBuf b = {0};
    char chunk[1024];
    size_t n = 0;
    while ((n = fread(chunk, 1, sizeof(chunk), fp)) > 0) {
        if (!StrBuf_AppendN(&b, chunk, n)) {
            free(b.data);
            fclose(fp);
            return NULL;
        }
    }
    fclose(fp);
    if (!b.data) {
        StrBuf_AppendN(&b, "", 0);
    }
    if (outLen)
        *outLen = b.len;
    return b.data;
}

static bool XdeTheme_WriteFileAtomic(const char* path, const char* data, size_t len) {
    if (!path || !data)
        return false;
    XdeTheme_EnsureParentDir(path);

    char tmpPath[800];
    snprintf(tmpPath, sizeof(tmpPath), "%s.tmp.%ld", path, (long)getpid());
    FILE* fp = fopen(tmpPath, "wb");
    if (!fp) {
        return false;
    }
    size_t written = fwrite(data, 1, len, fp);
    int closeRes = fclose(fp);
    if (written != len || closeRes != 0) {
        unlink(tmpPath);
        return false;
    }
    if (rename(tmpPath, path) != 0) {
        unlink(tmpPath);
        return false;
    }
    return true;
}

static bool XdeTheme_ThemeExists(const char* themeName) {
    if (!themeName || !themeName[0])
        return false;
    char path[768];

    snprintf(path, sizeof(path), "/usr/share/themes/%s", themeName);
    if (access(path, F_OK) == 0)
        return true;

    snprintf(path, sizeof(path), "/usr/local/share/themes/%s", themeName);
    if (access(path, F_OK) == 0)
        return true;

    char home[512];
    XdeTheme_GetHomeDir(home, sizeof(home));
    snprintf(path, sizeof(path), "%s/.themes/%s", home, themeName);
    if (access(path, F_OK) == 0)
        return true;

    const char* xdgData = getenv("XDG_DATA_HOME");
    if (xdgData && xdgData[0]) {
        snprintf(path, sizeof(path), "%s/themes/%s", xdgData, themeName);
    } else {
        snprintf(path, sizeof(path), "%s/.local/share/themes/%s", home, themeName);
    }
    return access(path, F_OK) == 0;
}

const char* XdeSystemTheme_GetGtkThemeName(bool darkTheme) {
    if (darkTheme && XdeTheme_ThemeExists("Adwaita-dark")) {
        return "Adwaita-dark";
    }
    return "Adwaita";
}

void XdeSystemTheme_GetXsettingsdConfigPath(char* out, size_t outSize) {
    if (!out || outSize == 0)
        return;
    char cfgDir[512];
    XdeTheme_GetConfigDir(cfgDir, sizeof(cfgDir));
    snprintf(out, outSize, "%s/xsettingsd/xsettingsd.conf", cfgDir);
}

bool XdeSystemTheme_HasCommand(const char* cmd) {
    if (!cmd || !cmd[0])
        return false;
    if (strchr(cmd, '/')) {
        return access(cmd, X_OK) == 0;
    }
    const char* pathEnv = getenv("PATH");
    if (!pathEnv || !pathEnv[0]) {
        pathEnv = "/usr/local/bin:/usr/bin:/bin";
    }
    char* copy = strdup(pathEnv);
    if (!copy)
        return false;

    bool found = false;
    char* savePtr = NULL;
    for (char* dir = strtok_r(copy, ":", &savePtr); dir; dir = strtok_r(NULL, ":", &savePtr)) {
        if (!dir[0])
            continue;
        char full[768];
        snprintf(full, sizeof(full), "%s/%s", dir, cmd);
        if (access(full, X_OK) == 0) {
            found = true;
            break;
        }
    }
    free(copy);
    return found;
}

static void XdeTheme_SpawnDetached(void (*fn)(void* userdata), void* userdata) {
    pid_t pid = fork();
    if (pid < 0) {
        return;
    }
    if (pid == 0) {
        pid_t pid2 = fork();
        if (pid2 < 0) {
            _exit(127);
        }
        if (pid2 > 0) {
            _exit(0);
        }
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
        fn(userdata);
        _exit(0);
    }
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
}

static void XdeTheme_RunExecSync(char* const argv[]) {
    pid_t pid = fork();
    if (pid < 0) {
        return;
    }
    if (pid == 0) {
        execvp(argv[0], argv);
        _exit(127);
    }
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
}

static void XdeTheme_RestartPortalJob(void* userdata) {
    (void)userdata;
    if (XdeSystemTheme_HasCommand("systemctl")) {
        char* const argv[] = {"systemctl", "--user", "try-restart", "xdg-desktop-portal.service", NULL};
        XdeTheme_RunExecSync(argv);
    }
}

void XdeSystemTheme_EnsurePortalConfig(void) {
    char cfgDir[512];
    XdeTheme_GetConfigDir(cfgDir, sizeof(cfgDir));

    char xdePortalPath[640];
    char genericPortalPath[640];
    snprintf(xdePortalPath, sizeof(xdePortalPath), "%s/xdg-desktop-portal/xde-portals.conf", cfgDir);
    snprintf(genericPortalPath, sizeof(genericPortalPath), "%s/xdg-desktop-portal/portals.conf", cfgDir);

    if (access(xdePortalPath, F_OK) == 0 || access(genericPortalPath, F_OK) == 0) {
        return;
    }

    static const char portalCfg[] = "[preferred]\n"
                                    "default=gtk;\n"
                                    "org.freedesktop.impl.portal.Settings=gtk;kde;\n";
    if (XdeTheme_WriteFileAtomic(xdePortalPath, portalCfg, sizeof(portalCfg) - 1)) {
        XdeTheme_SpawnDetached(XdeTheme_RestartPortalJob, NULL);
    }
}

static bool XdeTheme_LineIsSection(const char* line, size_t len, const char* sectionHeader) {
    size_t start = 0;
    while (start < len && (line[start] == ' ' || line[start] == '\t')) {
        start++;
    }
    size_t end = len;
    while (end > start &&
           (line[end - 1] == '\n' || line[end - 1] == '\r' || line[end - 1] == ' ' || line[end - 1] == '\t')) {
        end--;
    }
    if (end <= start || line[start] != '[' || line[end - 1] != ']') {
        return false;
    }
    if (!sectionHeader) {
        return true;
    }
    size_t hlen = strlen(sectionHeader);
    return (end - start) == hlen && strncmp(line + start, sectionHeader, hlen) == 0;
}

static bool XdeTheme_LineMatchesIniKey(const char* line, size_t len, const char* key) {
    size_t start = 0;
    while (start < len && (line[start] == ' ' || line[start] == '\t')) {
        start++;
    }
    size_t klen = strlen(key);
    if (len - start < klen || strncmp(line + start, key, klen) != 0) {
        return false;
    }
    size_t pos = start + klen;
    while (pos < len && (line[pos] == ' ' || line[pos] == '\t')) {
        pos++;
    }
    return pos < len && line[pos] == '=';
}

static void XdeTheme_FlushGtkIniKeys(XdeStrBuf* out, const char* gtkTheme, bool darkTheme, bool* wroteTheme,
                                     bool* wrotePreferDark) {
    char buf[256];
    if (!*wroteTheme) {
        snprintf(buf, sizeof(buf), "gtk-theme-name=%s\n", gtkTheme);
        StrBuf_Append(out, buf);
        *wroteTheme = true;
    }
    if (!*wrotePreferDark) {
        snprintf(buf, sizeof(buf), "gtk-application-prefer-dark-theme=%d\n", darkTheme ? 1 : 0);
        StrBuf_Append(out, buf);
        *wrotePreferDark = true;
    }
}

static void XdeTheme_UpdateGtkIni(const char* path, const char* gtkTheme, bool darkTheme) {
    size_t existingLen = 0;
    char* existing = XdeTheme_ReadFile(path, &existingLen);

    XdeStrBuf out = {0};
    bool inSettings = false;
    bool sawSettings = false;
    bool wroteTheme = false;
    bool wrotePreferDark = false;

    if (existing) {
        const char* p = existing;
        const char* end = existing + existingLen;
        while (p < end) {
            const char* nl = memchr(p, '\n', (size_t)(end - p));
            size_t lineLen = nl ? (size_t)(nl - p) + 1 : (size_t)(end - p);

            if (XdeTheme_LineIsSection(p, lineLen, NULL)) {
                if (inSettings) {
                    XdeTheme_FlushGtkIniKeys(&out, gtkTheme, darkTheme, &wroteTheme, &wrotePreferDark);
                }
                inSettings = XdeTheme_LineIsSection(p, lineLen, "[Settings]");
                if (inSettings) {
                    sawSettings = true;
                }
                StrBuf_AppendLine(&out, p, lineLen);
            } else if (inSettings && XdeTheme_LineMatchesIniKey(p, lineLen, "gtk-theme-name")) {
                if (!wroteTheme) {
                    char line[256];
                    snprintf(line, sizeof(line), "gtk-theme-name=%s\n", gtkTheme);
                    StrBuf_Append(&out, line);
                    wroteTheme = true;
                }
            } else if (inSettings && XdeTheme_LineMatchesIniKey(p, lineLen, "gtk-application-prefer-dark-theme")) {
                if (!wrotePreferDark) {
                    char line[128];
                    snprintf(line, sizeof(line), "gtk-application-prefer-dark-theme=%d\n", darkTheme ? 1 : 0);
                    StrBuf_Append(&out, line);
                    wrotePreferDark = true;
                }
            } else {
                StrBuf_AppendLine(&out, p, lineLen);
            }

            p += lineLen;
        }
        free(existing);
    }

    if (!sawSettings) {
        if (out.len > 0) {
            StrBuf_Append(&out, "\n");
        }
        StrBuf_Append(&out, "[Settings]\n");
    }
    XdeTheme_FlushGtkIniKeys(&out, gtkTheme, darkTheme, &wroteTheme, &wrotePreferDark);

    if (out.data) {
        XdeTheme_WriteFileAtomic(path, out.data, out.len);
        free(out.data);
    }
}

static bool XdeTheme_LineMatchesFlatKey(const char* line, size_t len, const char* key, bool allowEquals) {
    size_t start = 0;
    while (start < len && (line[start] == ' ' || line[start] == '\t')) {
        start++;
    }
    size_t klen = strlen(key);
    if (len - start < klen || strncmp(line + start, key, klen) != 0) {
        return false;
    }
    size_t pos = start + klen;
    if (pos >= len)
        return false;
    if (line[pos] == ' ' || line[pos] == '\t') {
        return true;
    }
    return allowEquals && line[pos] == '=';
}

static void XdeTheme_UpdateFlatConfig(const char* path, const char* key, bool allowEquals,
                                      const char* replacementLine) {
    size_t existingLen = 0;
    char* existing = XdeTheme_ReadFile(path, &existingLen);

    XdeStrBuf out = {0};
    bool wroteKey = false;

    if (existing) {
        const char* p = existing;
        const char* end = existing + existingLen;
        while (p < end) {
            const char* nl = memchr(p, '\n', (size_t)(end - p));
            size_t lineLen = nl ? (size_t)(nl - p) + 1 : (size_t)(end - p);

            if (XdeTheme_LineMatchesFlatKey(p, lineLen, key, allowEquals)) {
                if (!wroteKey) {
                    StrBuf_Append(&out, replacementLine);
                    wroteKey = true;
                }
            } else {
                StrBuf_AppendLine(&out, p, lineLen);
            }
            p += lineLen;
        }
        free(existing);
    }

    if (!wroteKey) {
        StrBuf_Append(&out, replacementLine);
    }

    if (out.data) {
        XdeTheme_WriteFileAtomic(path, out.data, out.len);
        free(out.data);
    }
}

void XdeSystemTheme_WriteConfigs(bool darkTheme) {
    const char* gtkTheme = XdeSystemTheme_GetGtkThemeName(darkTheme);

    char cfgDir[512];
    XdeTheme_GetConfigDir(cfgDir, sizeof(cfgDir));

    char homeDir[512];
    XdeTheme_GetHomeDir(homeDir, sizeof(homeDir));

    char path[640];
    snprintf(path, sizeof(path), "%s/gtk-3.0/settings.ini", cfgDir);
    XdeTheme_UpdateGtkIni(path, gtkTheme, darkTheme);

    snprintf(path, sizeof(path), "%s/gtk-4.0/settings.ini", cfgDir);
    XdeTheme_UpdateGtkIni(path, gtkTheme, darkTheme);

    char line[256];
    snprintf(path, sizeof(path), "%s/.gtkrc-2.0", homeDir);
    snprintf(line, sizeof(line), "gtk-theme-name=\"%s\"\n", gtkTheme);
    XdeTheme_UpdateFlatConfig(path, "gtk-theme-name", true, line);

    XdeSystemTheme_GetXsettingsdConfigPath(path, sizeof(path));
    snprintf(line, sizeof(line), "Net/ThemeName \"%s\"\n", gtkTheme);
    XdeTheme_UpdateFlatConfig(path, "Net/ThemeName", false, line);
}

static void XdeTheme_ApplyRuntimeJob(void* userdata) {
    bool darkTheme = (uintptr_t)userdata != 0;
    const char* gtkTheme = XdeSystemTheme_GetGtkThemeName(darkTheme);
    const char* colorScheme = darkTheme ? "prefer-dark" : "prefer-light";
    const char* plasmaScheme = darkTheme ? "BreezeDark" : "BreezeLight";

    if (XdeSystemTheme_HasCommand("gsettings")) {
        char* const argvScheme[] = {"gsettings",        "set", "org.gnome.desktop.interface", "color-scheme",
                                    (char*)colorScheme, NULL};
        XdeTheme_RunExecSync(argvScheme);

        char* const argvTheme[] = {"gsettings", "set",           "org.gnome.desktop.interface",
                                   "gtk-theme", (char*)gtkTheme, NULL};
        XdeTheme_RunExecSync(argvTheme);
    }

    if (XdeSystemTheme_HasCommand("plasma-apply-colorscheme")) {
        const char* disp = getenv("DISPLAY");
        if (!disp || !disp[0]) {
            setenv("QT_QPA_PLATFORM", "offscreen", 0);
        }
        char* const argvPlasma[] = {"plasma-apply-colorscheme", (char*)plasmaScheme, NULL};
        XdeTheme_RunExecSync(argvPlasma);
    } else if (XdeSystemTheme_HasCommand("kwriteconfig6")) {
        char* const argvKde6[] = {"kwriteconfig6", "--file",      "kdeglobals",        "--group", "General",
                                  "--key",         "ColorScheme", (char*)plasmaScheme, NULL};
        XdeTheme_RunExecSync(argvKde6);
    } else if (XdeSystemTheme_HasCommand("kwriteconfig5")) {
        char* const argvKde5[] = {"kwriteconfig5", "--file",      "kdeglobals",        "--group", "General",
                                  "--key",         "ColorScheme", (char*)plasmaScheme, NULL};
        XdeTheme_RunExecSync(argvKde5);
    }
}

void XdeSystemTheme_ApplyAsync(bool darkTheme) {
    XdeSystemTheme_EnsurePortalConfig();
    XdeSystemTheme_WriteConfigs(darkTheme);

    char cfgDir[512];
    XdeTheme_GetConfigDir(cfgDir, sizeof(cfgDir));
    char dconfDir[640];
    snprintf(dconfDir, sizeof(dconfDir), "%s/dconf", cfgDir);
    XdeTheme_EnsureDirMode(dconfDir, 0700);

    XdeTheme_SpawnDetached(XdeTheme_ApplyRuntimeJob, (void*)(uintptr_t)(darkTheme ? 1 : 0));
}
