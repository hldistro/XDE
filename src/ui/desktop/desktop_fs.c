#define _POSIX_C_SOURCE 200809L
#define _GNU_SOURCE

#include "desktop_fs.h"
#include "../../common/xde_ipc.h"
#include "../../common/xde_spawn.h"
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <libgen.h>
#include <linux/fs.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

typedef struct {
    char name[256];
    int col;
    int row;
} DesktopSavedPos;

static void Fs_CopyStr(char* dst, size_t dstSize, const char* src) {
    if (!dst || dstSize == 0) {
        return;
    }
    if (!src) {
        dst[0] = '\0';
        return;
    }
    snprintf(dst, dstSize, "%s", src);
}

static void Fs_TrimRight(char* s) {
    size_t len = strlen(s);
    while (len > 0 && (s[len - 1] == '\n' || s[len - 1] == '\r' || s[len - 1] == ' ' || s[len - 1] == '\t')) {
        s[--len] = '\0';
    }
}

static void Fs_EnsureDir(const char* dirPath) {
    char tmp[1024];
    Fs_CopyStr(tmp, sizeof(tmp), dirPath);
    for (char* p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            mkdir(tmp, 0755);
            *p = '/';
        }
    }
    mkdir(tmp, 0755);
}

static void Fs_GetPosFilePath(char* out, size_t outSize) {
    const char* xdgCfg = getenv("XDG_CONFIG_HOME");
    const char* home = getenv("HOME");
    if (xdgCfg && xdgCfg[0]) {
        snprintf(out, outSize, "%s/xde/desktop-positions.txt", xdgCfg);
    } else if (home && home[0]) {
        snprintf(out, outSize, "%s/.config/xde/desktop-positions.txt", home);
    } else {
        snprintf(out, outSize, "/tmp/xde-desktop-positions.txt");
    }
}

static bool Fs_ParseUserDirsDesktop(char* out, size_t outSize) {
    const char* xdgCfg = getenv("XDG_CONFIG_HOME");
    const char* home = getenv("HOME");
    char cfgPath[1024] = {0};
    if (xdgCfg && xdgCfg[0]) {
        snprintf(cfgPath, sizeof(cfgPath), "%s/user-dirs.dirs", xdgCfg);
    } else if (home && home[0]) {
        snprintf(cfgPath, sizeof(cfgPath), "%s/.config/user-dirs.dirs", home);
    } else {
        return false;
    }

    FILE* fp = fopen(cfgPath, "r");
    if (!fp) {
        return false;
    }

    bool found = false;
    char line[1024];
    while (fgets(line, sizeof(line), fp)) {
        Fs_TrimRight(line);
        const char* p = line;
        while (*p == ' ' || *p == '\t') {
            p++;
        }
        if (strncmp(p, "XDG_DESKTOP_DIR=", 16) != 0) {
            continue;
        }
        const char* val = p + 16;
        size_t len = strlen(val);
        char unquoted[1024] = {0};
        if (len >= 2 && ((val[0] == '"' && val[len - 1] == '"') || (val[0] == '\'' && val[len - 1] == '\''))) {
            size_t copyLen = len - 2;
            if (copyLen >= sizeof(unquoted)) {
                copyLen = sizeof(unquoted) - 1;
            }
            memcpy(unquoted, val + 1, copyLen);
            unquoted[copyLen] = '\0';
        } else {
            Fs_CopyStr(unquoted, sizeof(unquoted), val);
        }

        if (strncmp(unquoted, "$HOME/", 6) == 0 && home && home[0]) {
            snprintf(out, outSize, "%s/%s", home, unquoted + 6);
            found = true;
        } else if (strcmp(unquoted, "$HOME") == 0 && home && home[0]) {
            Fs_CopyStr(out, outSize, home);
            found = true;
        } else if (unquoted[0] == '/') {
            Fs_CopyStr(out, outSize, unquoted);
            found = true;
        }
        break;
    }
    fclose(fp);
    return found;
}

void DesktopFs_ResolveDir(char* out, size_t outSize) {
    if (!out || outSize == 0) {
        return;
    }
    const char* envDesk = getenv("XDG_DESKTOP_DIR");
    if (envDesk && envDesk[0]) {
        Fs_CopyStr(out, outSize, envDesk);
        return;
    }

    char parsed[1024] = {0};
    if (Fs_ParseUserDirsDesktop(parsed, sizeof(parsed)) && parsed[0]) {
        struct stat st;
        if (stat(parsed, &st) == 0 && S_ISDIR(st.st_mode)) {
            Fs_CopyStr(out, outSize, parsed);
            return;
        }
    }

    const char* home = getenv("HOME");
    if (home && home[0]) {
        snprintf(out, outSize, "%s/Desktop", home);
        return;
    }
    Fs_CopyStr(out, outSize, "/tmp/Desktop");
}

static bool Fs_HasExt(const char* name, const char* ext) {
    if (!name || !ext) {
        return false;
    }
    size_t nlen = strlen(name);
    size_t elen = strlen(ext);
    return nlen > elen && strcasecmp(name + nlen - elen, ext) == 0;
}

static bool Fs_IsImageExt(const char* name) {
    return Fs_HasExt(name, ".png") || Fs_HasExt(name, ".jpg") || Fs_HasExt(name, ".jpeg") ||
           Fs_HasExt(name, ".webp") || Fs_HasExt(name, ".bmp") || Fs_HasExt(name, ".gif") ||
           Fs_HasExt(name, ".svg");
}

static void Fs_CleanExecLine(const char* raw, char* out, size_t outSize) {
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
    Fs_TrimRight(out);
}

static bool Fs_ParseDesktopFile(const char* path, const char* fileName, DesktopItem* item, bool* outHiddenFlag) {
    FILE* fp = fopen(path, "r");
    if (!fp) {
        return false;
    }

    bool inDesktopEntry = false;
    bool noDisplay = false;
    bool hidden = false;
    char typeStr[64] = {0};
    char rawExec[512] = {0};
    char localizedName[256] = {0};

    const char* lang = getenv("LC_MESSAGES");
    if (!lang || !lang[0]) {
        lang = getenv("LANG");
    }
    char langShort[16] = {0};
    if (lang && lang[0]) {
        size_t i = 0;
        while (lang[i] && lang[i] != '_' && lang[i] != '.' && lang[i] != '@' && i + 1 < sizeof(langShort)) {
            langShort[i] = lang[i];
            i++;
        }
        langShort[i] = '\0';
    }

    char locKey[32] = {0};
    if (langShort[0]) {
        snprintf(locKey, sizeof(locKey), "Name[%s]", langShort);
    }

    char line[1024];
    while (fgets(line, sizeof(line), fp)) {
        Fs_TrimRight(line);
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
            Fs_CopyStr(typeStr, sizeof(typeStr), val);
        } else if (strcmp(key, "NoDisplay") == 0) {
            noDisplay = (strcasecmp(val, "true") == 0);
        } else if (strcmp(key, "Hidden") == 0) {
            hidden = (strcasecmp(val, "true") == 0);
        } else if (strcmp(key, "Terminal") == 0) {
            item->terminal = (strcasecmp(val, "true") == 0);
        } else if (locKey[0] && strcmp(key, locKey) == 0 && !localizedName[0]) {
            Fs_CopyStr(localizedName, sizeof(localizedName), val);
        } else if (strcmp(key, "Name") == 0 && !item->displayName[0]) {
            Fs_CopyStr(item->displayName, sizeof(item->displayName), val);
        } else if (strcmp(key, "Icon") == 0 && !item->iconName[0]) {
            Fs_CopyStr(item->iconName, sizeof(item->iconName), val);
        } else if (strcmp(key, "Exec") == 0 && !rawExec[0]) {
            Fs_CopyStr(rawExec, sizeof(rawExec), val);
        } else if (strcmp(key, "URL") == 0 && !item->url[0]) {
            Fs_CopyStr(item->url, sizeof(item->url), val);
        }
    }
    fclose(fp);

    if (localizedName[0]) {
        Fs_CopyStr(item->displayName, sizeof(item->displayName), localizedName);
    }
    if (!item->displayName[0]) {
        Fs_CopyStr(item->displayName, sizeof(item->displayName), fileName);
        size_t len = strlen(item->displayName);
        if (len > 8 && strcasecmp(item->displayName + len - 8, ".desktop") == 0) {
            item->displayName[len - 8] = '\0';
        }
    }
    if (rawExec[0]) {
        Fs_CleanExecLine(rawExec, item->execCmd, sizeof(item->execCmd));
    }
    if (strcmp(typeStr, "Link") == 0 || (item->url[0] && !item->execCmd[0])) {
        item->kind = DESKTOP_ITEM_LINK;
    } else if (strcmp(typeStr, "Application") == 0 || item->execCmd[0]) {
        item->kind = DESKTOP_ITEM_APP;
    } else {
        item->kind = DESKTOP_ITEM_FILE;
    }

    if (outHiddenFlag) {
        *outHiddenFlag = (hidden || noDisplay);
    }
    return true;
}

static int Fs_LoadPositions(const char* posFile, DesktopSavedPos* out, int maxOut) {
    FILE* fp = fopen(posFile, "r");
    if (!fp) {
        return 0;
    }
    int count = 0;
    char line[512];
    while (fgets(line, sizeof(line), fp) && count < maxOut) {
        Fs_TrimRight(line);
        if (line[0] == '\0' || line[0] == '#') {
            continue;
        }
        char* tab1 = strchr(line, '\t');
        if (!tab1) {
            continue;
        }
        *tab1 = '\0';
        int col = 0, row = 0;
        if (sscanf(tab1 + 1, "%d,%d", &col, &row) == 2 && line[0]) {
            Fs_CopyStr(out[count].name, sizeof(out[count].name), line);
            out[count].col = col < 0 ? 0 : col;
            out[count].row = row < 0 ? 0 : row;
            count++;
        }
    }
    fclose(fp);
    return count;
}

void DesktopFs_SavePositions(const DesktopFsState* fs) {
    if (!fs || !fs->posFile[0]) {
        return;
    }
    char dirCopy[1024];
    Fs_CopyStr(dirCopy, sizeof(dirCopy), fs->posFile);
    Fs_EnsureDir(dirname(dirCopy));

    char tmpPath[1040];
    snprintf(tmpPath, sizeof(tmpPath), "%s.tmp", fs->posFile);
    FILE* fp = fopen(tmpPath, "w");
    if (!fp) {
        return;
    }
    for (int i = 0; i < fs->count; i++) {
        const DesktopItem* it = &fs->items[i];
        if (it->name[0]) {
            fprintf(fp, "%s\t%d,%d\n", it->name, it->gridCol, it->gridRow);
        }
    }
    fclose(fp);
    if (rename(tmpPath, fs->posFile) != 0) {
        unlink(tmpPath);
    }
}

static int Fs_CompareItems(const void* a, const void* b) {
    const DesktopItem* ia = (const DesktopItem*)a;
    const DesktopItem* ib = (const DesktopItem*)b;
    bool dirA = (ia->kind == DESKTOP_ITEM_DIR);
    bool dirB = (ib->kind == DESKTOP_ITEM_DIR);
    if (dirA != dirB) {
        return dirA ? -1 : 1;
    }
    return strcasecmp(ia->displayName, ib->displayName);
}

int DesktopFs_FindItemAtCell(const DesktopFsState* fs, int col, int row, int skipIdx) {
    if (!fs) {
        return -1;
    }
    for (int i = 0; i < fs->count; i++) {
        if (i == skipIdx) {
            continue;
        }
        if (fs->items[i].gridCol == col && fs->items[i].gridRow == row) {
            return i;
        }
    }
    return -1;
}

bool DesktopFs_FindFreeCell(const DesktopFsState* fs, int cols, int rows, int skipIdx, int* outCol, int* outRow) {
    if (cols < 1) {
        cols = 1;
    }
    if (rows < 1) {
        rows = 1;
    }
    for (int c = 0; c < cols + 32; c++) {
        for (int r = 0; r < rows; r++) {
            if (DesktopFs_FindItemAtCell(fs, c, r, skipIdx) < 0 &&
                (!fs->extOccupiedFn || !fs->extOccupiedFn(c, r, fs->extOccupiedUd))) {
                if (outCol) {
                    *outCol = c;
                }
                if (outRow) {
                    *outRow = r;
                }
                return true;
            }
        }
    }
    return false;
}

static void Fs_PlaceItems(DesktopFsState* fs, int cols, int rows) {
    if (cols < 1) {
        cols = 1;
    }
    if (rows < 1) {
        rows = 1;
    }

    for (int i = 0; i < fs->count; i++) {
        if (!fs->items[i].hasCustomPos) {
            fs->items[i].gridCol = -1;
            fs->items[i].gridRow = -1;
        } else {
            if (fs->items[i].gridCol >= cols) {
                fs->items[i].gridCol = cols - 1;
            }
            if (fs->items[i].gridRow >= rows) {
                fs->items[i].gridRow = rows - 1;
            }
            if (fs->items[i].gridCol < 0) {
                fs->items[i].gridCol = 0;
            }
            if (fs->items[i].gridRow < 0) {
                fs->items[i].gridRow = 0;
            }
            if (DesktopFs_FindItemAtCell(fs, fs->items[i].gridCol, fs->items[i].gridRow, i) >= 0 ||
                (fs->extOccupiedFn && fs->extOccupiedFn(fs->items[i].gridCol, fs->items[i].gridRow, fs->extOccupiedUd))) {
                fs->items[i].hasCustomPos = false;
                fs->items[i].gridCol = -1;
                fs->items[i].gridRow = -1;
            }
        }
    }

    for (int i = 0; i < fs->count; i++) {
        if (fs->items[i].gridCol >= 0 && fs->items[i].gridRow >= 0) {
            continue;
        }
        int fc = 0, fr = 0;
        if (DesktopFs_FindFreeCell(fs, cols, rows, i, &fc, &fr)) {
            fs->items[i].gridCol = fc;
            fs->items[i].gridRow = fr;
        }
    }
}

void DesktopFs_Init(DesktopFsState* fs) {
    memset(fs, 0, sizeof(*fs));
    fs->inotifyFd = -1;
    fs->watchFd = -1;
    DesktopFs_ResolveDir(fs->desktopDir, sizeof(fs->desktopDir));
    Fs_GetPosFilePath(fs->posFile, sizeof(fs->posFile));

    struct stat st;
    if (stat(fs->desktopDir, &st) != 0) {
        Fs_EnsureDir(fs->desktopDir);
    }

    fs->inotifyFd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (fs->inotifyFd >= 0) {
        fs->watchFd = inotify_add_watch(fs->inotifyFd, fs->desktopDir,
                                        IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO | IN_CLOSE_WRITE |
                                            IN_ATTRIB | IN_DELETE_SELF | IN_MOVE_SELF);
    }
}

void DesktopFs_Cleanup(DesktopFsState* fs) {
    if (!fs) {
        return;
    }
    if (fs->watchFd >= 0 && fs->inotifyFd >= 0) {
        inotify_rm_watch(fs->inotifyFd, fs->watchFd);
        fs->watchFd = -1;
    }
    if (fs->inotifyFd >= 0) {
        close(fs->inotifyFd);
        fs->inotifyFd = -1;
    }
    fs->count = 0;
}

bool DesktopFs_PollWatch(DesktopFsState* fs) {
    if (!fs || fs->inotifyFd < 0) {
        return false;
    }
    _Alignas(struct inotify_event) char buf[4096];
    bool changed = false;
    for (;;) {
        ssize_t n = read(fs->inotifyFd, buf, sizeof(buf));
        if (n <= 0) {
            break;
        }
        changed = true;
        size_t off = 0;
        while (off + sizeof(struct inotify_event) <= (size_t)n) {
            const struct inotify_event* ev = (const struct inotify_event*)(buf + off);
            if (ev->wd == fs->watchFd && (ev->mask & (IN_DELETE_SELF | IN_MOVE_SELF | IN_IGNORED))) {
                inotify_rm_watch(fs->inotifyFd, fs->watchFd);
                fs->watchFd = -1;
            }
            off += sizeof(struct inotify_event) + ev->len;
        }
    }
    if (fs->watchFd < 0) {
        struct timespec now;
        clock_gettime(CLOCK_MONOTONIC, &now);
        if (now.tv_sec >= fs->nextWatchRetry) {
            fs->watchFd = inotify_add_watch(fs->inotifyFd, fs->desktopDir,
                                            IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO | IN_CLOSE_WRITE |
                                                IN_ATTRIB | IN_DELETE_SELF | IN_MOVE_SELF);
            fs->nextWatchRetry = now.tv_sec + 1;
            changed |= fs->watchFd >= 0;
        }
    }
    return changed;
}

void DesktopFs_Scan(DesktopFsState* fs, int cols, int rows) {
    if (!fs) {
        return;
    }

    char prevSelected[DESKTOP_MAX_ITEMS][256];
    int prevSelCount = 0;
    for (int i = 0; i < fs->count && prevSelCount < DESKTOP_MAX_ITEMS; i++) {
        if (fs->items[i].selected) {
            Fs_CopyStr(prevSelected[prevSelCount++], sizeof(prevSelected[0]), fs->items[i].name);
        }
    }

    DesktopSavedPos saved[DESKTOP_MAX_ITEMS];
    int savedCount = Fs_LoadPositions(fs->posFile, saved, DESKTOP_MAX_ITEMS);

    fs->count = 0;

    DIR* dir = opendir(fs->desktopDir);
    if (!dir) {
        return;
    }

    struct dirent* ent;
    while ((ent = readdir(dir)) != NULL && fs->count < DESKTOP_MAX_ITEMS) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) {
            continue;
        }
        bool isDot = (ent->d_name[0] == '.');
        if (isDot && !fs->showHidden) {
            continue;
        }

        DesktopItem item;
        memset(&item, 0, sizeof(item));
        Fs_CopyStr(item.name, sizeof(item.name), ent->d_name);
        Fs_CopyStr(item.displayName, sizeof(item.displayName), ent->d_name);
        snprintf(item.fullPath, sizeof(item.fullPath), "%s/%s", fs->desktopDir, ent->d_name);
        item.isHidden = isDot;
        item.gridCol = -1;
        item.gridRow = -1;

        struct stat lst;
        if (lstat(item.fullPath, &lst) == 0 && S_ISLNK(lst.st_mode)) {
            item.isSymlink = true;
        }

        struct stat st;
        bool haveStat = stat(item.fullPath, &st) == 0;
        if (haveStat && S_ISDIR(st.st_mode)) {
            item.kind = DESKTOP_ITEM_DIR;
        } else if (Fs_HasExt(ent->d_name, ".desktop")) {
            bool entryHidden = false;
            item.displayName[0] = '\0';
            Fs_ParseDesktopFile(item.fullPath, ent->d_name, &item, &entryHidden);
            if (entryHidden && !fs->showHidden) {
                continue;
            }
        } else if (Fs_IsImageExt(ent->d_name)) {
            item.kind = DESKTOP_ITEM_IMAGE;
        } else if (haveStat && S_ISREG(st.st_mode) && (st.st_mode & (S_IXUSR | S_IXGRP | S_IXOTH)) &&
                   !Fs_HasExt(ent->d_name, ".txt") && !Fs_HasExt(ent->d_name, ".md") &&
                   !Fs_HasExt(ent->d_name, ".pdf")) {
            item.kind = DESKTOP_ITEM_EXEC;
        } else {
            item.kind = DESKTOP_ITEM_FILE;
        }

        for (int s = 0; s < savedCount; s++) {
            if (strcmp(saved[s].name, item.name) == 0) {
                item.gridCol = saved[s].col;
                item.gridRow = saved[s].row;
                item.hasCustomPos = true;
                break;
            }
        }
        for (int s = 0; s < prevSelCount; s++) {
            if (strcmp(prevSelected[s], item.name) == 0) {
                item.selected = true;
                item.selectAnim = 1.0f;
                break;
            }
        }

        fs->items[fs->count++] = item;
    }
    closedir(dir);

    if (fs->count > 1) {
        qsort(fs->items, (size_t)fs->count, sizeof(DesktopItem), Fs_CompareItems);
    }

    Fs_PlaceItems(fs, cols, rows);
}

void DesktopFs_Reflow(DesktopFsState* fs, int cols, int rows, bool sortByName) {
    if (!fs || fs->count <= 0) {
        return;
    }
    if (sortByName) {
        qsort(fs->items, (size_t)fs->count, sizeof(DesktopItem), Fs_CompareItems);
        for (int i = 0; i < fs->count; i++) {
            fs->items[i].hasCustomPos = false;
            fs->items[i].gridCol = -1;
            fs->items[i].gridRow = -1;
        }
    }
    Fs_PlaceItems(fs, cols, rows);
    if (sortByName) {
        DesktopFs_SavePositions(fs);
    }
}

static void Fs_SpawnDetached(const char* cmd, const char* cwd) {
    if (!cmd || !cmd[0]) {
        return;
    }
    pid_t pid = fork();
    if (pid == 0) {
        setsid();
        pid_t inner = fork();
        if (inner == 0) {
            if (cwd && cwd[0]) {
                if (chdir(cwd) != 0) {
                }
            }
            int devNull = open("/dev/null", O_RDWR);
            if (devNull >= 0) {
                dup2(devNull, STDIN_FILENO);
                if (devNull > STDERR_FILENO) {
                    close(devNull);
                }
            }
            char* const argv[] = {"sh", "-c", (char*)cmd, NULL};
            execvp("sh", argv);
            _exit(127);
        }
        _exit(0);
    } else if (pid > 0) {
        waitpid(pid, NULL, 0);
    }
}

static void Fs_SpawnArgvDetached(char* const argv[], const char* cwd) {
    pid_t pid = fork();
    if (pid == 0) {
        setsid();
        pid_t inner = fork();
        if (inner == 0) {
            if (cwd && cwd[0]) {
                if (chdir(cwd) != 0) {
                }
            }
            int devNull = open("/dev/null", O_RDWR);
            if (devNull >= 0) {
                dup2(devNull, STDIN_FILENO);
                if (devNull > STDERR_FILENO) {
                    close(devNull);
                }
            }
            execvp(argv[0], argv);
            _exit(127);
        }
        _exit(0);
    } else if (pid > 0) {
        waitpid(pid, NULL, 0);
    }
}

void DesktopFs_OpenItem(const DesktopItem* item) {
    if (!item) {
        return;
    }
    if (item->kind == DESKTOP_ITEM_APP && item->execCmd[0]) {
        if (item->terminal) {
            char cmd[1024];
            snprintf(cmd, sizeof(cmd),
                     "if command -v kitty >/dev/null 2>&1; then exec kitty sh -c \"$1\"; "
                     "elif command -v alacritty >/dev/null 2>&1; then exec alacritty -e sh -c \"$1\"; "
                     "else exec xterm -e sh -c \"$1\"; fi");
            char* const argv[] = {"sh", "-c", cmd, "xde-launch", (char*)item->execCmd, NULL};
            Fs_SpawnArgvDetached(argv, getenv("HOME"));
        } else {
            Fs_SpawnDetached(item->execCmd, getenv("HOME"));
        }
        return;
    }

    if (item->kind == DESKTOP_ITEM_LINK && item->url[0]) {
        char* const argv[] = {"xdg-open", (char*)item->url, NULL};
        Fs_SpawnArgvDetached(argv, NULL);
        return;
    }

    if (item->kind == DESKTOP_ITEM_EXEC) {
        char* const argv[] = {(char*)item->fullPath, NULL};
        Fs_SpawnArgvDetached(argv, getenv("HOME"));
        return;
    }

    char* const argv[] = {"xdg-open", (char*)item->fullPath, NULL};
    Fs_SpawnArgvDetached(argv, NULL);
}

static void Fs_RecordPendingPos(DesktopFsState* fs, const char* name, int col, int row) {
    if (!fs || !name || !name[0] || col < 0 || row < 0) {
        return;
    }
    if (fs->count < DESKTOP_MAX_ITEMS) {
        DesktopItem tmp;
        memset(&tmp, 0, sizeof(tmp));
        Fs_CopyStr(tmp.name, sizeof(tmp.name), name);
        tmp.gridCol = col;
        tmp.gridRow = row;
        tmp.hasCustomPos = true;
        fs->items[fs->count++] = tmp;
        DesktopFs_SavePositions(fs);
        fs->count--;
    }
}

bool DesktopFs_CreateNewFolder(DesktopFsState* fs, int prefCol, int prefRow, char* outCreatedName, size_t outSize) {
    if (!fs) {
        return false;
    }
    char name[128];
    char full[1024];
    for (int n = 0; n < 100; n++) {
        if (n == 0) {
            snprintf(name, sizeof(name), "New Folder");
        } else {
            snprintf(name, sizeof(name), "New Folder %d", n + 1);
        }
        snprintf(full, sizeof(full), "%s/%s", fs->desktopDir, name);
        if (access(full, F_OK) != 0) {
            if (mkdir(full, 0755) == 0) {
                Fs_RecordPendingPos(fs, name, prefCol, prefRow);
                if (outCreatedName && outSize > 0) {
                    Fs_CopyStr(outCreatedName, outSize, name);
                }
                return true;
            }
            return false;
        }
    }
    return false;
}

bool DesktopFs_CreateNewFile(DesktopFsState* fs, int prefCol, int prefRow, char* outCreatedName, size_t outSize) {
    if (!fs) {
        return false;
    }
    char name[128];
    char full[1024];
    for (int n = 0; n < 100; n++) {
        if (n == 0) {
            snprintf(name, sizeof(name), "New File.txt");
        } else {
            snprintf(name, sizeof(name), "New File %d.txt", n + 1);
        }
        snprintf(full, sizeof(full), "%s/%s", fs->desktopDir, name);
        if (access(full, F_OK) != 0) {
            int fd = open(full, O_CREAT | O_EXCL | O_WRONLY, 0644);
            if (fd >= 0) {
                close(fd);
                Fs_RecordPendingPos(fs, name, prefCol, prefRow);
                if (outCreatedName && outSize > 0) {
                    Fs_CopyStr(outCreatedName, outSize, name);
                }
                return true;
            }
            return false;
        }
    }
    return false;
}

bool DesktopFs_RenameItem(DesktopFsState* fs, int index, const char* newName) {
    if (!fs || index < 0 || index >= fs->count || !newName || !newName[0]) {
        return false;
    }
    if (strchr(newName, '/') != NULL || strcmp(newName, ".") == 0 || strcmp(newName, "..") == 0) {
        return false;
    }
    if (strcmp(fs->items[index].name, newName) == 0) {
        return true;
    }

    char dst[1024];
    int length = snprintf(dst, sizeof(dst), "%s/%s", fs->desktopDir, newName);
    if (length < 0 || (size_t)length >= sizeof(dst) ||
        renameat2(AT_FDCWD, fs->items[index].fullPath, AT_FDCWD, dst, RENAME_NOREPLACE) != 0) {
        return false;
    }
    Fs_CopyStr(fs->items[index].name, sizeof(fs->items[index].name), newName);
    Fs_CopyStr(fs->items[index].fullPath, sizeof(fs->items[index].fullPath), dst);
    DesktopFs_SavePositions(fs);
    return true;
}

static bool Fs_MoveToXdgTrash(const char* srcPath, const char* baseName) {
    const char* xdgData = getenv("XDG_DATA_HOME");
    const char* home = getenv("HOME");
    char trashBase[1024] = {0};
    int trashLength;
    if (xdgData && xdgData[0]) {
        trashLength = snprintf(trashBase, sizeof(trashBase), "%s/Trash", xdgData);
    } else if (home && home[0]) {
        trashLength = snprintf(trashBase, sizeof(trashBase), "%s/.local/share/Trash", home);
    } else {
        return false;
    }

    if (trashLength < 0 || (size_t)trashLength >= sizeof(trashBase)) {
        return false;
    }

    char filesDir[1050];
    char infoDir[1050];
    snprintf(filesDir, sizeof(filesDir), "%s/files", trashBase);
    snprintf(infoDir, sizeof(infoDir), "%s/info", trashBase);
    Fs_EnsureDir(filesDir);
    Fs_EnsureDir(infoDir);

    for (int n = 0; n < 1000; n++) {
        char dstName[300];
        if (n == 0) {
            Fs_CopyStr(dstName, sizeof(dstName), baseName);
        } else {
            snprintf(dstName, sizeof(dstName), "%s.%d", baseName, n);
        }
        char dstPath[1400], infoPath[1400];
        snprintf(dstPath, sizeof(dstPath), "%s/%s", filesDir, dstName);
        snprintf(infoPath, sizeof(infoPath), "%s/%s.trashinfo", infoDir, dstName);

        int fd = open(infoPath, O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, 0600);
        if (fd < 0) {
            if (errno == EEXIST) {
                continue;
            }
            return false;
        }
        FILE* fp = fdopen(fd, "w");
        if (!fp) {
            close(fd);
            unlink(infoPath);
            return false;
        }
        time_t now = time(NULL);
        struct tm date;
        char stamp[32];
        bool written = localtime_r(&now, &date) &&
                       strftime(stamp, sizeof(stamp), "%Y-%m-%dT%H:%M:%S", &date) &&
                       fputs("[Trash Info]\nPath=", fp) >= 0;
        for (const unsigned char* ch = (const unsigned char*)srcPath; written && *ch; ++ch) {
            bool literal = (*ch >= 'a' && *ch <= 'z') || (*ch >= 'A' && *ch <= 'Z') ||
                           (*ch >= '0' && *ch <= '9') || strchr("/-_.~", *ch);
            written = literal ? fputc(*ch, fp) != EOF : fprintf(fp, "%%%02X", (unsigned)*ch) >= 0;
        }
        written = written && fprintf(fp, "\nDeletionDate=%s\n", stamp) >= 0;
        bool closed = fclose(fp) == 0;
        if (!written || !closed) {
            unlink(infoPath);
            return false;
        }
        if (renameat2(AT_FDCWD, srcPath, AT_FDCWD, dstPath, RENAME_NOREPLACE) == 0) {
            return true;
        }
        int moveError = errno;
        if (unlink(infoPath) != 0 || moveError != EEXIST) {
            return false;
        }
    }
    return false;
}

bool DesktopFs_TrashItem(DesktopFsState* fs, int index) {
    if (!fs || index < 0 || index >= fs->count) {
        return false;
    }
    const char* path = fs->items[index].fullPath;
    pid_t pid = fork();
    if (pid == 0) {
        int devNull = open("/dev/null", O_RDWR);
        if (devNull >= 0) {
            dup2(devNull, STDOUT_FILENO);
            dup2(devNull, STDERR_FILENO);
            if (devNull > STDERR_FILENO) {
                close(devNull);
            }
        }
        execlp("gio", "gio", "trash", path, (char*)NULL);
        _exit(127);
    }
    if (pid > 0) {
        int status = 0;
        pid_t result;
        do {
            result = waitpid(pid, &status, 0);
        } while (result < 0 && errno == EINTR);
        if (result > 0 && WIFEXITED(status) && WEXITSTATUS(status) == 0) {
            return true;
        }
    }
    return Fs_MoveToXdgTrash(path, fs->items[index].name);
}

void DesktopFs_OpenTerminalHere(const DesktopFsState* fs) {
    const char* cwd = (fs && fs->desktopDir[0]) ? fs->desktopDir : getenv("HOME");
    if (XdeSpawn_Detach() == 0) {
        if (cwd && cwd[0]) {
            (void)chdir(cwd);
        }
        int devNull = open("/dev/null", O_RDWR);
        if (devNull >= 0) {
            dup2(devNull, STDIN_FILENO);
            if (devNull > STDERR_FILENO) {
                close(devNull);
            }
        }
        char preferred[128];
        if (XdeIpc_GetPreferredTerminal(preferred, sizeof(preferred))) {
            execlp(preferred, preferred, (char*)NULL);
        }
        const char* const fallback[] = {"kitty", "alacritty", "xterm", NULL};
        for (size_t i = 0; fallback[i]; i++) {
            execlp(fallback[i], fallback[i], (char*)NULL);
        }
        _exit(127);
    }
}

void DesktopFs_OpenFolderInManager(const DesktopFsState* fs) {
    if (!fs || !fs->desktopDir[0]) {
        return;
    }
    char* const argv[] = {"xdg-open", (char*)fs->desktopDir, NULL};
    Fs_SpawnArgvDetached(argv, fs->desktopDir);
}

void DesktopFs_LaunchSettings(void) {
    char exePath[512];
    char binPath[600];
    Fs_CopyStr(binPath, sizeof(binPath), "xde-settings");
    ssize_t len = readlink("/proc/self/exe", exePath, sizeof(exePath) - 1);
    if (len > 0) {
        exePath[len] = '\0';
        char* dir = dirname(exePath);
        char candidate[600];
        snprintf(candidate, sizeof(candidate), "%s/xde-settings", dir);
        if (access(candidate, X_OK) == 0) {
            Fs_CopyStr(binPath, sizeof(binPath), candidate);
        }
    }
    char* const argv[] = {binPath, NULL};
    Fs_SpawnArgvDetached(argv, NULL);
}
