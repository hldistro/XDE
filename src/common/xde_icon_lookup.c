#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE

#include "xde_icon_lookup.h"
#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#define XDE_MAX_DESKTOP_APPS 512

typedef struct {
    char wmClass[64];
    char desktopId[64];
    char execBase[64];
    char name[128];
    char execCmd[512];
    char icon[128];
} XdeDesktopIconEntry;

struct XdeDesktopIconIndex {
    XdeDesktopIconEntry* entries;
    int count;
    int cap;
};

static void IconLookup_CopyStr(char* dst, size_t dstSize, const char* src) {
    if (!dst || dstSize == 0) {
        return;
    }
    if (!src) {
        dst[0] = '\0';
        return;
    }
    snprintf(dst, dstSize, "%s", src);
}

static void IconLookup_TrimRight(char* s) {
    size_t len = strlen(s);
    while (len > 0 && (s[len - 1] == '\n' || s[len - 1] == '\r' || s[len - 1] == ' ' || s[len - 1] == '\t')) {
        s[--len] = '\0';
    }
}

static void IconLookup_CleanExecLine(const char* raw, char* out, size_t outSize) {
    if (!out || outSize == 0) {
        return;
    }
    out[0] = '\0';
    if (!raw) {
        return;
    }
    size_t j = 0;
    for (size_t i = 0; raw[i] != '\0' && j + 1 < outSize; i++) {
        if (raw[i] == '%' && raw[i + 1] != '\0') {
            if (raw[i + 1] == '%') {
                out[j++] = '%';
            }
            i++;
            continue;
        }
        out[j++] = raw[i];
    }
    out[j] = '\0';
    IconLookup_TrimRight(out);
}

static void IconLookup_ExtractExecBase(const char* execLine, char* out, size_t outSize) {
    out[0] = '\0';
    if (!execLine) {
        return;
    }
    const char* p = execLine;
    while (*p == ' ' || *p == '\t') {
        p++;
    }
    if (*p == '"' || *p == '\'') {
        p++;
    }
    const char* start = p;
    while (*p && *p != ' ' && *p != '\t' && *p != '"' && *p != '\'') {
        p++;
    }
    size_t tokLen = (size_t)(p - start);
    if (tokLen == 0) {
        return;
    }
    char token[256];
    if (tokLen >= sizeof(token)) {
        tokLen = sizeof(token) - 1;
    }
    memcpy(token, start, tokLen);
    token[tokLen] = '\0';
    const char* slash = strrchr(token, '/');
    IconLookup_CopyStr(out, outSize, slash ? slash + 1 : token);
}

static void IconLookup_ParseDesktopFile(XdeDesktopIconIndex* idx, const char* path, const char* fileName) {
    if (!idx || idx->count >= XDE_MAX_DESKTOP_APPS) {
        return;
    }
    FILE* fp = fopen(path, "r");
    if (!fp) {
        return;
    }

    bool inDesktopEntry = false;
    bool isApp = false;
    XdeDesktopIconEntry entry;
    memset(&entry, 0, sizeof(entry));

    if (fileName) {
        size_t len = strlen(fileName);
        if (len > 8 && strcmp(fileName + len - 8, ".desktop") == 0) {
            size_t copyLen = len - 8;
            if (copyLen >= sizeof(entry.desktopId)) {
                copyLen = sizeof(entry.desktopId) - 1;
            }
            memcpy(entry.desktopId, fileName, copyLen);
            entry.desktopId[copyLen] = '\0';
        }
    }

    char line[1024];
    while (fgets(line, sizeof(line), fp)) {
        IconLookup_TrimRight(line);
        if (line[0] == '\0' || line[0] == '#') {
            continue;
        }
        if (line[0] == '[') {
            if (strcmp(line, "[Desktop Entry]") == 0) {
                inDesktopEntry = true;
            } else if (inDesktopEntry) {
                break;
            }
            continue;
        }
        if (!inDesktopEntry) {
            continue;
        }
        char* eq = strchr(line, '=');
        if (!eq) {
            continue;
        }
        *eq = '\0';
        const char* key = line;
        const char* val = eq + 1;

        if (strcmp(key, "Type") == 0) {
            isApp = (strcmp(val, "Application") == 0);
        } else if (strcmp(key, "Name") == 0 && !entry.name[0]) {
            IconLookup_CopyStr(entry.name, sizeof(entry.name), val);
        } else if (strcmp(key, "Icon") == 0 && !entry.icon[0]) {
            IconLookup_CopyStr(entry.icon, sizeof(entry.icon), val);
        } else if (strcmp(key, "StartupWMClass") == 0 && !entry.wmClass[0]) {
            IconLookup_CopyStr(entry.wmClass, sizeof(entry.wmClass), val);
        } else if (strcmp(key, "Exec") == 0 && !entry.execBase[0]) {
            IconLookup_ExtractExecBase(val, entry.execBase, sizeof(entry.execBase));
            IconLookup_CleanExecLine(val, entry.execCmd, sizeof(entry.execCmd));
        }
    }
    fclose(fp);

    if (!isApp || (!entry.icon[0] && !entry.execCmd[0])) {
        return;
    }

    if (idx->count >= idx->cap) {
        int nextCap = idx->cap > 0 ? idx->cap * 2 : 128;
        if (nextCap > XDE_MAX_DESKTOP_APPS) {
            nextCap = XDE_MAX_DESKTOP_APPS;
        }
        XdeDesktopIconEntry* grown = realloc(idx->entries, (size_t)nextCap * sizeof(XdeDesktopIconEntry));
        if (!grown) {
            return;
        }
        idx->entries = grown;
        idx->cap = nextCap;
    }
    idx->entries[idx->count++] = entry;
}

static void IconLookup_ScanDir(XdeDesktopIconIndex* idx, const char* dirPath) {
    DIR* dir = opendir(dirPath);
    if (!dir) {
        return;
    }
    struct dirent* ent;
    while ((ent = readdir(dir)) != NULL) {
        if (ent->d_name[0] == '.') {
            continue;
        }
        size_t len = strlen(ent->d_name);
        if (len < 8 || strcmp(ent->d_name + len - 8, ".desktop") != 0) {
            continue;
        }
        char fullPath[1024];
        snprintf(fullPath, sizeof(fullPath), "%s/%s", dirPath, ent->d_name);
        IconLookup_ParseDesktopFile(idx, fullPath, ent->d_name);
    }
    closedir(dir);
}

XdeDesktopIconIndex* XdeIconLookup_CreateIndex(void) {
    XdeDesktopIconIndex* idx = calloc(1, sizeof(XdeDesktopIconIndex));
    if (!idx) {
        return NULL;
    }
    const char* xdgData = getenv("XDG_DATA_HOME");
    const char* home = getenv("HOME");
    char userApps[768] = {0};
    if (xdgData && xdgData[0]) {
        snprintf(userApps, sizeof(userApps), "%s/applications", xdgData);
    } else if (home && home[0]) {
        snprintf(userApps, sizeof(userApps), "%s/.local/share/applications", home);
    }
    if (userApps[0]) {
        IconLookup_ScanDir(idx, userApps);
    }
    IconLookup_ScanDir(idx, "/usr/local/share/applications");
    IconLookup_ScanDir(idx, "/usr/share/applications");
    return idx;
}

void XdeIconLookup_DestroyIndex(XdeDesktopIconIndex* index) {
    if (!index) {
        return;
    }
    free(index->entries);
    free(index);
}

static bool IconLookup_PathReadable(const char* path, bool allowXpm) {
    if (!path || !path[0] || access(path, R_OK) != 0) {
        return false;
    }
    if (!allowXpm) {
        size_t len = strlen(path);
        if (len >= 4 && strcasecmp(path + len - 4, ".xpm") == 0) {
            return false;
        }
    }
    return true;
}

static bool IconLookup_TryName(const char* iconName, bool allowXpm, char* outPath, size_t outSize) {
    if (!iconName || !iconName[0]) {
        return false;
    }
    if (iconName[0] == '/') {
        if (IconLookup_PathReadable(iconName, allowXpm)) {
            IconLookup_CopyStr(outPath, outSize, iconName);
            return true;
        }
        return false;
    }

    const char* home = getenv("HOME");
    const char* exts[] = {"svg", "png", "xpm"};
    size_t extCount = allowXpm ? 3 : 2;
    const char* sizes[] = {"scalable", "48x48", "32x32", "24x24", "64x64", "128x128"};
    const char* themes[] = {"hicolor", "Papirus", "Adwaita", "breeze"};
    char path[1024];

    if (home && home[0]) {
        for (size_t s = 0; s < sizeof(sizes) / sizeof(sizes[0]); s++) {
            for (size_t e = 0; e < 2; e++) {
                snprintf(path, sizeof(path), "%s/.local/share/icons/hicolor/%s/apps/%s.%s", home, sizes[s], iconName,
                         exts[e]);
                if (IconLookup_PathReadable(path, allowXpm)) {
                    IconLookup_CopyStr(outPath, outSize, path);
                    return true;
                }
            }
        }
    }

    for (size_t t = 0; t < sizeof(themes) / sizeof(themes[0]); t++) {
        for (size_t s = 0; s < sizeof(sizes) / sizeof(sizes[0]); s++) {
            for (size_t e = 0; e < 2; e++) {
                snprintf(path, sizeof(path), "/usr/share/icons/%s/%s/apps/%s.%s", themes[t], sizes[s], iconName,
                         exts[e]);
                if (IconLookup_PathReadable(path, allowXpm)) {
                    IconLookup_CopyStr(outPath, outSize, path);
                    return true;
                }
            }
        }
    }

    const char* breezeDirs[] = {"48", "32", "24", "64"};
    for (size_t s = 0; s < sizeof(breezeDirs) / sizeof(breezeDirs[0]); s++) {
        for (size_t e = 0; e < 2; e++) {
            snprintf(path, sizeof(path), "/usr/share/icons/breeze/apps/%s/%s.%s", breezeDirs[s], iconName, exts[e]);
            if (IconLookup_PathReadable(path, allowXpm)) {
                IconLookup_CopyStr(outPath, outSize, path);
                return true;
            }
        }
    }

    for (size_t e = 0; e < extCount; e++) {
        snprintf(path, sizeof(path), "/usr/share/pixmaps/%s.%s", iconName, exts[e]);
        if (IconLookup_PathReadable(path, allowXpm)) {
            IconLookup_CopyStr(outPath, outSize, path);
            return true;
        }
    }

    return false;
}

static const XdeDesktopIconEntry* IconLookup_FindEntry(const XdeDesktopIconIndex* idx, const char* resClass,
                                                       const char* resName, const char* gtkAppId) {
    if (!idx || !idx->entries || idx->count == 0) {
        return NULL;
    }

    for (int i = 0; i < idx->count; i++) {
        const XdeDesktopIconEntry* e = &idx->entries[i];
        if (e->wmClass[0] && ((resClass && resClass[0] && strcasecmp(e->wmClass, resClass) == 0) ||
                              (resName && resName[0] && strcasecmp(e->wmClass, resName) == 0))) {
            return e;
        }
    }
    for (int i = 0; i < idx->count; i++) {
        const XdeDesktopIconEntry* e = &idx->entries[i];
        if ((gtkAppId && gtkAppId[0] && strcasecmp(e->desktopId, gtkAppId) == 0) ||
            (resClass && resClass[0] && strcasecmp(e->desktopId, resClass) == 0) ||
            (resName && resName[0] && strcasecmp(e->desktopId, resName) == 0)) {
            return e;
        }
    }
    for (int i = 0; i < idx->count; i++) {
        const XdeDesktopIconEntry* e = &idx->entries[i];
        if (e->execBase[0] && ((resName && resName[0] && strcasecmp(e->execBase, resName) == 0) ||
                               (resClass && resClass[0] && strcasecmp(e->execBase, resClass) == 0))) {
            return e;
        }
    }
    return NULL;
}

static const char* IconLookup_FromDesktopIndex(const XdeDesktopIconIndex* idx, const char* resClass,
                                               const char* resName, const char* gtkAppId) {
    const XdeDesktopIconEntry* e = IconLookup_FindEntry(idx, resClass, resName, gtkAppId);
    return (e && e->icon[0]) ? e->icon : NULL;
}

bool XdeIconLookup_FindAppInfo(XdeDesktopIconIndex* index, const char* resClass, const char* resName,
                               const char* gtkAppId, char* outName, size_t outNameSize, char* outExec,
                               size_t outExecSize) {
    if (outName && outNameSize > 0)
        outName[0] = '\0';
    if (outExec && outExecSize > 0)
        outExec[0] = '\0';

    const XdeDesktopIconEntry* e = IconLookup_FindEntry(index, resClass, resName, gtkAppId);
    if (!e) {
        return false;
    }
    if (outName && outNameSize > 0) {
        IconLookup_CopyStr(outName, outNameSize, e->name);
    }
    if (outExec && outExecSize > 0) {
        IconLookup_CopyStr(outExec, outExecSize, e->execCmd);
    }
    return e->name[0] != '\0' || e->execCmd[0] != '\0';
}

bool XdeIconLookup_FindFile(XdeDesktopIconIndex* index, const char* resClass, const char* resName, const char* gtkAppId,
                            bool allowXpm, char* outPath, size_t outSize) {
    if (!outPath || outSize == 0) {
        return false;
    }
    outPath[0] = '\0';

    const char* desktopIcon = IconLookup_FromDesktopIndex(index, resClass, resName, gtkAppId);
    if (desktopIcon && IconLookup_TryName(desktopIcon, allowXpm, outPath, outSize)) {
        return true;
    }
    if (gtkAppId && gtkAppId[0] && IconLookup_TryName(gtkAppId, allowXpm, outPath, outSize)) {
        return true;
    }
    if (resName && resName[0] && IconLookup_TryName(resName, allowXpm, outPath, outSize)) {
        return true;
    }
    if (resClass && resClass[0]) {
        if (IconLookup_TryName(resClass, allowXpm, outPath, outSize)) {
            return true;
        }
        char lowerClass[64];
        IconLookup_CopyStr(lowerClass, sizeof(lowerClass), resClass);
        for (size_t i = 0; lowerClass[i]; i++) {
            lowerClass[i] = (char)tolower((unsigned char)lowerClass[i]);
        }
        if (IconLookup_TryName(lowerClass, allowXpm, outPath, outSize)) {
            return true;
        }
    }
    return false;
}
