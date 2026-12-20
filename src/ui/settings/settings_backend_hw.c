#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE

#include "backend_util.h"
#include "../../common/xde_atomic_file.h"
#include "../../common/xde_xkb.h"
#include "../asset_path.h"
#include <errno.h>
#include "settings_backend.h"

#include <X11/XKBlib.h>
#include <X11/Xlib.h>
#include <ctype.h>
#include <dirent.h>
#include <math.h>
#include <strings.h>
#include <sys/utsname.h>

/* ── System Info ─────────────────────────────────────────────────────────── */

void Backend_GetSysInfo(SettingsSysInfo* out, bool forceRefresh) {
    if (!out || (out->loaded && !forceRefresh)) {
        return;
    }
    memset(out, 0, sizeof(*out));
    out->loaded = true;
    snprintf(out->osName, sizeof(out->osName), "Linux");
    snprintf(out->cpuModel, sizeof(out->cpuModel), "Unknown CPU");
    snprintf(out->gpuName, sizeof(out->gpuName), "Integrated / X11");
    snprintf(out->productModel, sizeof(out->productModel), "PC Workstation");

    struct utsname uts;
    if (uname(&uts) == 0) {
        snprintf(out->kernel, sizeof(out->kernel), "%s", uts.release);
        snprintf(out->arch, sizeof(out->arch), "%s", uts.machine);
        snprintf(out->hostname, sizeof(out->hostname), "%s", uts.nodename);
    }

    FILE* fp = fopen("/etc/os-release", "r");
    if (fp) {
        char line[256];
        while (fgets(line, sizeof(line), fp)) {
            if (strncmp(line, "PRETTY_NAME=", 12) == 0) {
                char* val = line + 12;
                BackendUtil_TrimRight(val);
                if (val[0] == '"') {
                    val++;
                    size_t l = strlen(val);
                    if (l > 0 && val[l - 1] == '"') {
                        val[l - 1] = '\0';
                    }
                }
                snprintf(out->osName, sizeof(out->osName), "%s", val);
                break;
            }
        }
        fclose(fp);
    }

    fp = fopen("/proc/cpuinfo", "r");
    if (fp) {
        char line[256];
        int cores = 0;
        bool gotModel = false;
        while (fgets(line, sizeof(line), fp)) {
            if (strncmp(line, "processor", 9) == 0) {
                cores++;
            } else if (!gotModel && strncmp(line, "model name", 10) == 0) {
                char* colon = strchr(line, ':');
                if (colon) {
                    colon++;
                    while (*colon == ' ' || *colon == '\t') {
                        colon++;
                    }
                    BackendUtil_TrimRight(colon);
                    snprintf(out->cpuModel, sizeof(out->cpuModel), "%s", colon);
                    gotModel = true;
                }
            }
        }
        fclose(fp);
        out->cpuCores = cores > 0 ? cores : 1;
    }

    fp = fopen("/proc/meminfo", "r");
    if (fp) {
        char line[256];
        unsigned long long memTotalKb = 0, memAvailKb = 0;
        while (fgets(line, sizeof(line), fp)) {
            unsigned long long v = 0;
            if (sscanf(line, "MemTotal: %llu kB", &v) == 1) {
                memTotalKb = v;
            } else if (sscanf(line, "MemAvailable: %llu kB", &v) == 1) {
                memAvailKb = v;
            }
        }
        fclose(fp);
        out->memTotalGb = (double)memTotalKb / (1024.0 * 1024.0);
        out->memAvailGb = (double)memAvailKb / (1024.0 * 1024.0);
    }

    char dmi[128];
    if (BackendUtil_ReadLine("/sys/class/dmi/id/product_name", dmi, sizeof(dmi)) && dmi[0]) {
        snprintf(out->productModel, sizeof(out->productModel), "%s", dmi);
    }

    fp = fopen("/proc/uptime", "r");
    if (fp) {
        double upSec = 0.0;
        if (fscanf(fp, "%lf", &upSec) == 1) {
            int mins = (int)(upSec / 60.0);
            int hrs = mins / 60;
            mins %= 60;
            if (hrs > 0) {
                snprintf(out->uptimeStr, sizeof(out->uptimeStr), "%dh %dm", hrs, mins);
            } else {
                snprintf(out->uptimeStr, sizeof(out->uptimeStr), "%dm", mins);
            }
        }
        fclose(fp);
    }

    if (XdeSystemTheme_HasCommand("lspci")) {
        char lspciOut[2048];
        const char* const args[] = {"lspci", NULL};
        if (BackendUtil_RunCapture(args, lspciOut, sizeof(lspciOut), NULL)) {
            char* line = strtok(lspciOut, "\n");
            while (line) {
                if (strstr(line, "VGA compatible controller") || strstr(line, "3D controller") ||
                    strstr(line, "Display controller")) {
                    char* colon = strchr(line, ':');
                    if (colon) {
                        colon = strchr(colon + 1, ':');
                    }
                    if (colon) {
                        colon++;
                        while (*colon == ' ') {
                            colon++;
                        }
                        char* rev = strstr(colon, " (rev ");
                        if (rev) {
                            *rev = '\0';
                        }
                        snprintf(out->gpuName, sizeof(out->gpuName), "%s", colon);
                        break;
                    }
                }
                line = strtok(NULL, "\n");
            }
        }
    }
}

/* ── Compositor Lua Config ───────────────────────────────────────────────── */

static void Backend_GetUserCompConfigPath(char* out, size_t outSize) {
    char cfgDir[512];
    BackendUtil_GetConfigDir(cfgDir, sizeof(cfgDir));
    snprintf(out, outSize, "%s/xde/compositor.lua", cfgDir);
}

bool Backend_LoadCompConfig(SettingsCompConfig* out) {
    if (!out) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    out->vsync = true;
    out->targetFps = 120;
    out->defaultOpacity = 1.0f;
    out->cornerRadius = 10;
    out->borderWidth = 0;
    out->blurEnabled = true;
    out->animEnabled = true;
    out->animDurationMs = 240;

    char userPath[512];
    Backend_GetUserCompConfigPath(userPath, sizeof(userPath));
    const char* readPath = userPath;
    if (access(userPath, R_OK) != 0) {
        if (access("config/compositor.lua", R_OK) == 0) {
            readPath = "config/compositor.lua";
        }
    }
    snprintf(out->configPath, sizeof(out->configPath), "%s", userPath);

    FILE* fp = fopen(readPath, "r");
    if (!fp) {
        out->loaded = true;
        return false;
    }

    char line[512];
    bool inBlur = false;
    bool inAnims = false;
    while (fgets(line, sizeof(line), fp)) {
        char* p = line;
        while (*p == ' ' || *p == '\t') {
            p++;
        }
        if (strstr(p, "blur = {")) {
            inBlur = true;
        } else if (strstr(p, "animations = {")) {
            inAnims = true;
        } else if (inBlur && p[0] == '}') {
            inBlur = false;
        } else if (inAnims && p[0] == '}' && strchr(p, '{') == NULL) {
            inAnims = false;
        }

        if (!inBlur && !inAnims) {
            if (strncmp(p, "vsync", 5) == 0) {
                out->vsync = (strstr(p, "true") != NULL);
            } else if (strncmp(p, "target_fps", 10) == 0) {
                int v = 0;
                if (sscanf(p, "target_fps = %d", &v) == 1) {
                    out->targetFps = v;
                }
            } else if (strncmp(p, "default_opacity", 15) == 0) {
                float f = 1.0f;
                if (sscanf(p, "default_opacity = %f", &f) == 1) {
                    out->defaultOpacity = f;
                }
            } else if (strncmp(p, "corner_radius", 13) == 0) {
                int v = 10;
                if (sscanf(p, "corner_radius = %d", &v) == 1) {
                    out->cornerRadius = v;
                }
            } else if (strncmp(p, "border_width", 12) == 0) {
                int v = 0;
                if (sscanf(p, "border_width = %d", &v) == 1) {
                    out->borderWidth = v;
                }
            }
        } else if (inBlur) {
            if (strncmp(p, "enabled", 7) == 0) {
                out->blurEnabled = (strstr(p, "true") != NULL);
            }
        } else if (inAnims) {
            if (strncmp(p, "window_open", 11) == 0) {
                out->animEnabled = (strstr(p, "enabled = true") != NULL);
                const char* dur = strstr(p, "duration = ");
                if (dur) {
                    int ms = 240;
                    if (sscanf(dur, "duration = %d", &ms) == 1) {
                        out->animDurationMs = ms;
                    }
                }
            }
        }
    }
    fclose(fp);
    out->loaded = true;
    return true;
}

bool Backend_SaveCompConfig(const SettingsCompConfig* cfg, bool* outNeedRestart) {
    if (!cfg) {
        return false;
    }
    char userPath[512];
    Backend_GetUserCompConfigPath(userPath, sizeof(userPath));
    if (outNeedRestart) {
        *outNeedRestart = false;
    }
    FILE* in = fopen(userPath, "r");
    bool creating = !in;
    if (creating) {
        if (errno != ENOENT) {
            return false;
        }
        char templatePath[768];
        Ui_ResolveAssetPath("config/compositor.lua", templatePath, sizeof(templatePath));
        in = fopen(templatePath, "r");
    }

    BackendUtil_EnsureParentDir(userPath);
    char tmpPath[540];
    FILE* out = XdeAtomicFile_Open(userPath, tmpPath, sizeof(tmpPath));
    if (!out) {
        if (in) {
            fclose(in);
        }
        return false;
    }
    if (!in) {
        fprintf(out,
                "config = {\n"
                "\tvsync = %s,\n"
                "\ttarget_fps = %d,\n"
                "\tdefault_opacity = %.2f,\n"
                "\tcorner_radius = %d,\n"
                "\tborder_width = %d,\n"
                "\tanimations = {\n"
                "\t\twindow_open = { enabled = %s, duration = %d, easing = \"smooth_out\" },\n"
                "\t\twindow_close = { enabled = %s, duration = %d, easing = \"smooth_close\" },\n"
                "\t\twindow_minimize = { enabled = %s, duration = %d, easing = \"smooth_close\" },\n"
                "\t\twindow_unminimize = { enabled = %s, duration = %d, easing = \"smooth_out\" },\n"
                "\t\tworkspace_switch = { enabled = %s, duration = %d, easing = \"smooth\" },\n"
                "\t\tgeometry_change = { enabled = %s, duration = %d, easing = \"smooth_out\" },\n"
                "\t},\n"
                "\tblur = {\n"
                "\t\tenabled = %s,\n"
                "\t\tmethod = \"dual_kawase\",\n"
                "\t\titerations = 3,\n"
                "\t\toffset = 2.0,\n"
                "\t},\n"
                "}\nreturn config\n",
                cfg->vsync ? "true" : "false", cfg->targetFps, cfg->defaultOpacity, cfg->cornerRadius,
                cfg->borderWidth, cfg->animEnabled ? "true" : "false", cfg->animDurationMs,
                cfg->animEnabled ? "true" : "false", (int)(cfg->animDurationMs * 0.8),
                cfg->animEnabled ? "true" : "false", cfg->animDurationMs, cfg->animEnabled ? "true" : "false",
                cfg->animDurationMs, cfg->animEnabled ? "true" : "false", cfg->animDurationMs + 40,
                cfg->animEnabled ? "true" : "false", cfg->animDurationMs, cfg->blurEnabled ? "true" : "false");
        bool saved = XdeAtomicFile_Commit(out, tmpPath, userPath, true);
        if (saved && outNeedRestart) {
            *outNeedRestart = creating;
        }
        return saved;
    }

    bool inBlur = false;
    bool inAnims = false;
    char* s = NULL;
    size_t capacity = 0;
    while (getline(&s, &capacity, in) >= 0) {
        char* p = s;
        while (*p == ' ' || *p == '\t') {
            p++;
        }
        if (strstr(p, "blur = {")) {
            inBlur = true;
            fputs(s, out);
        } else if (strstr(p, "animations = {")) {
            inAnims = true;
            fputs(s, out);
        } else if (inBlur && p[0] == '}') {
            inBlur = false;
            fputs(s, out);
        } else if (inAnims && p[0] == '}' && strchr(p, '{') == NULL) {
            inAnims = false;
            fputs(s, out);
        } else if (!inBlur && !inAnims && strncmp(p, "vsync", 5) == 0) {
            fprintf(out, "\tvsync = %s,\n", cfg->vsync ? "true" : "false");
        } else if (!inBlur && !inAnims && strncmp(p, "target_fps", 10) == 0) {
            fprintf(out, "\ttarget_fps = %d,\n", cfg->targetFps);
        } else if (!inBlur && !inAnims && strncmp(p, "default_opacity", 15) == 0) {
            fprintf(out, "\tdefault_opacity = %.2f,\n", cfg->defaultOpacity);
        } else if (!inBlur && !inAnims && strncmp(p, "corner_radius", 13) == 0) {
            fprintf(out, "\tcorner_radius = %d,\n", cfg->cornerRadius);
        } else if (!inBlur && !inAnims && strncmp(p, "border_width", 12) == 0) {
            fprintf(out, "\tborder_width = %d,\n", cfg->borderWidth);
        } else if (inBlur && strncmp(p, "enabled", 7) == 0) {
            fprintf(out, "\t\tenabled = %s,\n", cfg->blurEnabled ? "true" : "false");
        } else if (inAnims && (strstr(p, "enabled =") != NULL) && strstr(p, "duration =") != NULL) {
            char keyName[48] = {0};
            char easingName[48] = "smooth_out";
            sscanf(p, "%47[^ =]", keyName);
            const char* eas = strstr(p, "easing = \"");
            if (eas) {
                sscanf(eas, "easing = \"%47[^\"]\"", easingName);
            }
            fprintf(out, "\t\t%s = { enabled = %s, duration = %d, easing = \"%s\" },\n", keyName,
                    cfg->animEnabled ? "true" : "false", cfg->animDurationMs, easingName);
        } else {
            fputs(s, out);
        }
    }
    free(s);
    bool complete = feof(in) && !ferror(in);
    fclose(in);
    bool saved = XdeAtomicFile_Commit(out, tmpPath, userPath, complete);
    if (saved && outNeedRestart) {
        *outNeedRestart = creating;
    }
    return saved;
}

/* ── Appearance Scanners & Appliers ──────────────────────────────────────── */

static void Backend_AddUniqueStr(char arr[][64], int* count, int maxCount, const char* val) {
    if (!val || !val[0] || *count >= maxCount) {
        return;
    }
    for (int i = 0; i < *count; i++) {
        if (strcmp(arr[i], val) == 0) {
            return;
        }
    }
    snprintf(arr[*count], 64, "%s", val);
    (*count)++;
}

static void Backend_ScanIconDir(SettingsAppearanceCatalog* cat, const char* baseDir) {
    DIR* dir = opendir(baseDir);
    if (!dir) {
        return;
    }
    struct dirent* ent;
    while ((ent = readdir(dir)) != NULL) {
        if (ent->d_name[0] == '.') {
            continue;
        }
        char cursorsDir[600];
        snprintf(cursorsDir, sizeof(cursorsDir), "%s/%s/cursors", baseDir, ent->d_name);
        if (access(cursorsDir, F_OK) == 0) {
            Backend_AddUniqueStr(cat->cursorThemes, &cat->cursorCount, BACKEND_MAX_THEMES, ent->d_name);
        }
        char indexTheme[600];
        snprintf(indexTheme, sizeof(indexTheme), "%s/%s/index.theme", baseDir, ent->d_name);
        if (access(indexTheme, F_OK) == 0 && strstr(ent->d_name, "cursor") == NULL) {
            Backend_AddUniqueStr(cat->iconThemes, &cat->iconCount, BACKEND_MAX_THEMES, ent->d_name);
        }
    }
    closedir(dir);
}

static void Backend_ScanWallpaperDir(SettingsAppearanceCatalog* cat, const char* baseDir) {
    DIR* dir = opendir(baseDir);
    if (!dir) {
        return;
    }
    struct dirent* ent;
    while ((ent = readdir(dir)) != NULL && cat->wallpaperCount < BACKEND_MAX_WALLPAPERS) {
        if (ent->d_name[0] == '.') {
            continue;
        }
        const char* dot = strrchr(ent->d_name, '.');
        if (!dot) {
            continue;
        }
        if (strcasecmp(dot, ".png") == 0 || strcasecmp(dot, ".jpg") == 0 || strcasecmp(dot, ".jpeg") == 0 ||
            strcasecmp(dot, ".webp") == 0) {
            snprintf(cat->wallpapers[cat->wallpaperCount], 256, "%s/%s", baseDir, ent->d_name);
            cat->wallpaperCount++;
        }
    }
    closedir(dir);
}

void Backend_LoadAppearanceCatalog(SettingsAppearanceCatalog* out, bool forceRefresh) {
    if (!out || (out->loaded && !forceRefresh)) {
        return;
    }
    memset(out, 0, sizeof(*out));
    out->loaded = true;
    out->fontAntialias = true;
    out->fontHinting = 1;

    char home[512];
    BackendUtil_GetHome(home, sizeof(home));

    char path[640];
    snprintf(path, sizeof(path), "%s/.local/share/icons", home);
    Backend_ScanIconDir(out, path);
    snprintf(path, sizeof(path), "%s/.icons", home);
    Backend_ScanIconDir(out, path);
    Backend_ScanIconDir(out, "/usr/local/share/icons");
    Backend_ScanIconDir(out, "/usr/share/icons");

    if (out->iconCount == 0) {
        Backend_AddUniqueStr(out->iconThemes, &out->iconCount, BACKEND_MAX_THEMES, "Adwaita");
        Backend_AddUniqueStr(out->iconThemes, &out->iconCount, BACKEND_MAX_THEMES, "hicolor");
    }
    if (out->cursorCount == 0) {
        Backend_AddUniqueStr(out->cursorThemes, &out->cursorCount, BACKEND_MAX_THEMES, "Adwaita");
    }

    snprintf(path, sizeof(path), "%s/Pictures/Wallpapers", home);
    Backend_ScanWallpaperDir(out, path);
    snprintf(path, sizeof(path), "%s/Pictures", home);
    Backend_ScanWallpaperDir(out, path);
    Backend_ScanWallpaperDir(out, "/usr/share/backgrounds");
    Backend_ScanWallpaperDir(out, "/usr/share/wallpapers");

    Backend_AddUniqueStr(out->fonts, &out->fontCount, BACKEND_MAX_FONTS, "Google Sans");
    Backend_AddUniqueStr(out->fonts, &out->fontCount, BACKEND_MAX_FONTS, "Sans");
    if (XdeSystemTheme_HasCommand("fc-list")) {
        char fcOut[8192];
        const char* const args[] = {"fc-list", ":", "family", NULL};
        if (BackendUtil_RunCapture(args, fcOut, sizeof(fcOut), NULL)) {
            char* line = strtok(fcOut, "\n");
            while (line && out->fontCount < BACKEND_MAX_FONTS) {
                char* comma = strchr(line, ',');
                if (comma) {
                    *comma = '\0';
                }
                BackendUtil_TrimRight(line);
                if (line[0]) {
                    Backend_AddUniqueStr(out->fonts, &out->fontCount, BACKEND_MAX_FONTS, line);
                }
                line = strtok(NULL, "\n");
            }
        }
    }
}

static void Backend_UpsertIniLine(const char* path, const char* key, const char* fullLine) {
    FILE* in = fopen(path, "r");
    if (!in && errno != ENOENT) {
        return;
    }
    bool hasSection = false;
    bool complete = true;
    char* line = NULL;
    size_t capacity = 0;
    if (in && strstr(path, ".ini")) {
        while (getline(&line, &capacity, in) >= 0) {
            if (strncmp(line, "[Settings]", 10) == 0) {
                hasSection = true;
                break;
            }
        }
        complete = (hasSection || feof(in)) && !ferror(in) && fseek(in, 0, SEEK_SET) == 0;
    }

    BackendUtil_EnsureParentDir(path);
    char temporary[1024];
    FILE* out = complete ? XdeAtomicFile_Open(path, temporary, sizeof(temporary)) : NULL;
    if (out) {
        if (!hasSection && strstr(path, ".ini")) {
            fputs("[Settings]\n", out);
        }
        bool replaced = false;
        size_t keyLength = strlen(key);
        bool newline = true;
        ssize_t length;
        while (in && (length = getline(&line, &capacity, in)) >= 0) {
            if (strncmp(line, key, keyLength) == 0 && line[keyLength] == '=') {
                fputs(fullLine, out);
                replaced = true;
                newline = true;
            } else {
                fwrite(line, 1, (size_t)length, out);
                newline = length > 0 && line[length - 1] == '\n';
            }
        }
        if (!replaced) {
            if (!newline) {
                fputc('\n', out);
            }
            fputs(fullLine, out);
        }
        XdeAtomicFile_Commit(out, temporary, path, !in || (feof(in) && !ferror(in)));
    }
    free(line);
    if (in) {
        fclose(in);
    }
}

void Backend_ApplyAppearance(const SettingsState* s, const SettingsAppearanceCatalog* cat) {
    if (!s) {
        return;
    }
    char cfgDir[512], home[512], path[640], line[256];
    BackendUtil_GetConfigDir(cfgDir, sizeof(cfgDir));
    BackendUtil_GetHome(home, sizeof(home));

    char fontFull[96];
    snprintf(fontFull, sizeof(fontFull), "%s %d", s->fontName, s->fontSize);

    const char* hintStyles[] = {"hintnone", "hintslight", "hintmedium", "hintfull"};
    int hintIdx = cat ? cat->fontHinting : 1;
    if (hintIdx < 0 || hintIdx > 3) {
        hintIdx = 1;
    }
    bool aa = cat ? cat->fontAntialias : true;

    const char* gtkDirs[] = {"gtk-3.0", "gtk-4.0"};
    for (int i = 0; i < 2; i++) {
        snprintf(path, sizeof(path), "%s/%s/settings.ini", cfgDir, gtkDirs[i]);
        snprintf(line, sizeof(line), "gtk-icon-theme-name=%s\n", s->iconTheme);
        Backend_UpsertIniLine(path, "gtk-icon-theme-name", line);
        snprintf(line, sizeof(line), "gtk-cursor-theme-name=%s\n", s->cursorTheme);
        Backend_UpsertIniLine(path, "gtk-cursor-theme-name", line);
        snprintf(line, sizeof(line), "gtk-cursor-theme-size=%d\n", s->cursorSize);
        Backend_UpsertIniLine(path, "gtk-cursor-theme-size", line);
        snprintf(line, sizeof(line), "gtk-font-name=%s\n", fontFull);
        Backend_UpsertIniLine(path, "gtk-font-name", line);
    }

    char xsetPath[512];
    XdeSystemTheme_GetXsettingsdConfigPath(xsetPath, sizeof(xsetPath));
    BackendUtil_EnsureParentDir(xsetPath);
    FILE* xfp = fopen(xsetPath, "w");
    if (xfp) {
        fprintf(xfp,
                "Net/ThemeName \"%s\"\n"
                "Net/IconThemeName \"%s\"\n"
                "Gtk/CursorThemeName \"%s\"\n"
                "Gtk/CursorThemeSize %d\n"
                "Gtk/FontName \"%s\"\n"
                "Xft/Antialias %d\n"
                "Xft/Hinting %d\n"
                "Xft/HintStyle \"%s\"\n",
                XdeSystemTheme_GetGtkThemeName(s->darkThemeSwitch.checked), s->iconTheme, s->cursorTheme, s->cursorSize, fontFull,
                aa ? 1 : 0, hintIdx > 0 ? 1 : 0, hintStyles[hintIdx]);
        fclose(xfp);
    }

    snprintf(path, sizeof(path), "%s/.Xresources", home);
    FILE* xres = fopen(path, "w");
    if (xres) {
        fprintf(xres, "Xcursor.theme: %s\nXcursor.size: %d\n", s->cursorTheme, s->cursorSize);
        fclose(xres);
        if (XdeSystemTheme_HasCommand("xrdb")) {
            const char* const args[] = {"xrdb", "-merge", path, NULL};
            BackendUtil_RunDetached(args);
        }
    }

    if (XdeSystemTheme_HasCommand("gsettings")) {
        const char* const a1[] = {"gsettings", "set", "org.gnome.desktop.interface", "icon-theme", s->iconTheme, NULL};
        const char* const a2[] = {"gsettings", "set", "org.gnome.desktop.interface", "cursor-theme", s->cursorTheme, NULL};
        char csz[16];
        snprintf(csz, sizeof(csz), "%d", s->cursorSize);
        const char* const a3[] = {"gsettings", "set", "org.gnome.desktop.interface", "cursor-size", csz, NULL};
        const char* const a4[] = {"gsettings", "set", "org.gnome.desktop.interface", "font-name", fontFull, NULL};
        BackendUtil_RunDetached(a1);
        BackendUtil_RunDetached(a2);
        BackendUtil_RunDetached(a3);
        BackendUtil_RunDetached(a4);
    }
}

int Backend_PickWallpaperDialog(char* outPath, size_t outSize) {
    const char* const zenity[] = {"zenity", "--file-selection", "--title=Choose a background image",
                                  "--file-filter=Images | *.png *.jpg *.jpeg *.webp *.bmp", NULL};
    const char* const kdialog[] = {"kdialog", "--getopenfilename", ".", "*.png *.jpg *.jpeg *.webp *.bmp", NULL};
    const char* const* args = XdeSystemTheme_HasCommand("zenity") ? zenity
                              : XdeSystemTheme_HasCommand("kdialog") ? kdialog : NULL;
    if (!args || !outPath || !outSize) {
        return -1;
    }
    int exitCode;
    if (BackendUtil_RunCapture(args, outPath, outSize, &exitCode)) {
        BackendUtil_TrimRight(outPath);
        return outPath[0] ? 1 : 0;
    }
    return exitCode == 1 ? 0 : -1;
}

/* ── Displays (xrandr) ───────────────────────────────────────────────────── */

static const char* BACKEND_ROT_NAMES[4] = {"normal", "left", "inverted", "right"};

static int Backend_ParseRotation(const char* tok) {
    if (!tok) {
        return 0;
    }
    if (strcmp(tok, "left") == 0) {
        return 1;
    }
    if (strcmp(tok, "inverted") == 0) {
        return 2;
    }
    if (strcmp(tok, "right") == 0) {
        return 3;
    }
    return 0;
}

void Backend_RefreshDisplays(SettingsDisplayState* st) {
    if (!st) {
        return;
    }
    int prevSel = st->selectedIdx;
    bool prevNl = st->nightLightEnabled;
    int prevTemp = st->nightLightTempK > 0 ? st->nightLightTempK : 4500;
    memset(st, 0, sizeof(*st));
    st->loaded = true;
    st->nightLightEnabled = prevNl;
    st->nightLightTempK = prevTemp;

    /* Check sysfs backlight */
    DIR* blDir = opendir("/sys/class/backlight");
    if (blDir) {
        struct dirent* ent;
        while ((ent = readdir(blDir)) != NULL) {
            if (ent->d_name[0] == '.') {
                continue;
            }
            char maxPath[320], curPath[320], b1[32], b2[32];
            snprintf(maxPath, sizeof(maxPath), "/sys/class/backlight/%s/max_brightness", ent->d_name);
            snprintf(curPath, sizeof(curPath), "/sys/class/backlight/%s/brightness", ent->d_name);
            if (BackendUtil_ReadLine(maxPath, b1, sizeof(b1)) && BackendUtil_ReadLine(curPath, b2, sizeof(b2))) {
                int mx = atoi(b1);
                int cur = atoi(b2);
                if (mx > 0) {
                    st->hasSysBacklight = true;
                    snprintf(st->backlightPath, sizeof(st->backlightPath), "/sys/class/backlight/%s", ent->d_name);
                    st->sysBrightnessPct = (int)((double)cur * 100.0 / (double)mx + 0.5);
                    break;
                }
            }
        }
        closedir(blDir);
    }

    char xout[16384];
    const char* const args[] = {"xrandr", "--query", NULL};
    if (!BackendUtil_RunCapture(args, xout, sizeof(xout), NULL)) {
        return;
    }

    SettingsDisplayOutput* curOut = NULL;
    char* saveLine = NULL;
    for (char* line = strtok_r(xout, "\n", &saveLine); line; line = strtok_r(NULL, "\n", &saveLine)) {
        if (line[0] != ' ' && line[0] != '\t') {
            curOut = NULL;
            if (strstr(line, " connected") && st->outputCount < BACKEND_MAX_DISPLAYS) {
                curOut = &st->outputs[st->outputCount++];
                memset(curOut, 0, sizeof(*curOut));
                curOut->brightness = 1.0f;
                curOut->activeModeIdx = -1;
                sscanf(line, "%31s", curOut->name);
                curOut->primary = (strstr(line, " primary ") != NULL);
                /* Check rotation before '(' */
                char* paren = strchr(line, '(');
                if (paren) {
                    char head[256];
                    size_t hlen = (size_t)(paren - line);
                    if (hlen >= sizeof(head)) {
                        hlen = sizeof(head) - 1;
                    }
                    memcpy(head, line, hlen);
                    head[hlen] = '\0';
                    BackendUtil_TrimRight(head);
                    const char* lastSpace = strrchr(head, ' ');
                    if (lastSpace) {
                        curOut->rotation = Backend_ParseRotation(lastSpace + 1);
                    }
                }
                /* Parse current WxH */
                const char* plus = strchr(line, '+');
                if (plus) {
                    const char* sp = plus;
                    while (sp > line && sp[-1] != ' ') {
                        sp--;
                    }
                    sscanf(sp, "%dx%d", &curOut->currentW, &curOut->currentH);
                }
            }
        } else if (curOut && curOut->modeCount < BACKEND_MAX_MODES) {
            char modeStr[32] = {0};
            if (sscanf(line, " %31s", modeStr) == 1 && strchr(modeStr, 'x') != NULL) {
                int idx = curOut->modeCount++;
                snprintf(curOut->modes[idx], 32, "%s", modeStr);
                if (strchr(line, '*') != NULL) {
                    curOut->activeModeIdx = idx;
                    const char* p = line + strlen(modeStr);
                    float hz = 0.0f;
                    while (*p) {
                        if (isdigit((unsigned char)*p) && sscanf(p, "%f", &hz) == 1) {
                            const char* after = p;
                            while (*after && !isspace((unsigned char)*after)) {
                                after++;
                            }
                            if (memchr(p, '*', (size_t)(after - p)) != NULL) {
                                curOut->currentHz = hz;
                                break;
                            }
                        }
                        p++;
                    }
                }
            }
        }
    }

    st->selectedIdx = (prevSel >= 0 && prevSel < st->outputCount) ? prevSel : 0;
}

bool Backend_ApplyDisplayMode(SettingsDisplayState* st, int outputIdx, int modeIdx, int rotation, bool makePrimary) {
    if (!st || outputIdx < 0 || outputIdx >= st->outputCount) {
        return false;
    }
    SettingsDisplayOutput* out = &st->outputs[outputIdx];
    const char* modeArg = (modeIdx >= 0 && modeIdx < out->modeCount) ? out->modes[modeIdx] : NULL;
    const char* rotArg = BACKEND_ROT_NAMES[(rotation >= 0 && rotation < 4) ? rotation : 0];

    const char* args[12];
    int k = 0;
    args[k++] = "xrandr";
    args[k++] = "--output";
    args[k++] = out->name;
    if (modeArg) {
        args[k++] = "--mode";
        args[k++] = modeArg;
    }
    args[k++] = "--rotate";
    args[k++] = rotArg;
    if (makePrimary) {
        args[k++] = "--primary";
    }
    args[k] = NULL;

    char discard[256];
    bool ok = BackendUtil_RunCapture(args, discard, sizeof(discard), NULL);
    if (ok) {
        Backend_RefreshDisplays(st);
    }
    return ok;
}

void Backend_ApplyDisplayBrightness(SettingsDisplayState* st, float norm) {
    if (!st) {
        return;
    }
    if (norm < 0.25f) {
        norm = 0.25f;
    }
    if (norm > 1.0f) {
        norm = 1.0f;
    }
    if (st->selectedIdx >= 0 && st->selectedIdx < st->outputCount) {
        st->outputs[st->selectedIdx].brightness = norm;
        char bStr[16];
        snprintf(bStr, sizeof(bStr), "%.2f", norm);
        const char* const args[] = {"xrandr", "--output", st->outputs[st->selectedIdx].name, "--brightness", bStr, NULL};
        BackendUtil_RunDetached(args);
    }
    if (st->hasSysBacklight) {
        char maxPath[320], curPath[320], b1[32];
        snprintf(maxPath, sizeof(maxPath), "%s/max_brightness", st->backlightPath);
        snprintf(curPath, sizeof(curPath), "%s/brightness", st->backlightPath);
        if (BackendUtil_ReadLine(maxPath, b1, sizeof(b1))) {
            int mx = atoi(b1);
            int target = (int)(norm * (float)mx + 0.5f);
            if (target < 1) {
                target = 1;
            }
            FILE* fp = fopen(curPath, "w");
            if (fp) {
                fprintf(fp, "%d\n", target);
                fclose(fp);
            }
            st->sysBrightnessPct = (int)(norm * 100.0f + 0.5f);
        }
    }
}

void Backend_ApplyNightLight(SettingsDisplayState* st, bool enabled, int tempK) {
    if (!st) {
        return;
    }
    st->nightLightEnabled = enabled;
    st->nightLightTempK = tempK;
    float r = 1.0f, g = 1.0f, b = 1.0f;
    if (enabled) {
        /* Simple warm color temperature curve 3000K..6500K */
        float t = (float)(tempK - 3000) / 3500.0f;
        if (t < 0.0f) {
            t = 0.0f;
        }
        if (t > 1.0f) {
            t = 1.0f;
        }
        r = 1.0f;
        g = 0.72f + 0.28f * t;
        b = 0.45f + 0.55f * t;
    }
    char gammaStr[48];
    snprintf(gammaStr, sizeof(gammaStr), "%.2f:%.2f:%.2f", r, g, b);
    for (int i = 0; i < st->outputCount; i++) {
        const char* const args[] = {"xrandr", "--output", st->outputs[i].name, "--gamma", gammaStr, NULL};
        BackendUtil_RunDetached(args);
    }
}

/* ── Input (Keyboard, Mouse, AccessX) ────────────────────────────────────── */

static void Backend_ReadPointerDeviceProps(SettingsPointerDevice* dev) {
    char cmdOut[4096];
    char idStr[16];
    snprintf(idStr, sizeof(idStr), "%d", dev->id);
    const char* const args[] = {"xinput", "list-props", idStr, NULL};
    if (!BackendUtil_RunCapture(args, cmdOut, sizeof(cmdOut), NULL)) {
        return;
    }
    char* savePtr = NULL;
    for (char* line = strtok_r(cmdOut, "\n", &savePtr); line; line = strtok_r(NULL, "\n", &savePtr)) {
        char* colon = strchr(line, ':');
        if (!colon) {
            continue;
        }
        const char* val = colon + 1;
        while (*val == ' ' || *val == '\t') {
            val++;
        }
        if (strstr(line, "libinput Accel Speed (")) {
            dev->hasAccelSpeed = true;
            dev->accelSpeed = (float)atof(val);
        } else if (strstr(line, "libinput Accel Profile Enabled (")) {
            int a = 0, b = 0;
            if (sscanf(val, "%d, %d", &a, &b) == 2) {
                dev->hasAccelProfile = true;
                dev->flatProfile = (b != 0);
            }
        } else if (strstr(line, "libinput Natural Scrolling Enabled (")) {
            dev->hasNaturalScroll = true;
            dev->naturalScroll = (atoi(val) != 0);
        } else if (strstr(line, "libinput Tapping Enabled (")) {
            dev->hasTapping = true;
            dev->tapping = (atoi(val) != 0);
            dev->isTouchpad = true;
        } else if (strstr(line, "libinput Left Handed Enabled (")) {
            dev->hasLeftHanded = true;
            dev->leftHanded = (atoi(val) != 0);
        }
    }
}

void Backend_RefreshInput(SettingsInputState* st) {
    if (!st) {
        return;
    }
    int prevSel = st->selectedPointer;
    memset(st, 0, sizeof(*st));
    st->loaded = true;
    st->repeatDelayMs = 660;
    st->repeatRate = 25;
    st->switchOption = -1;
    char layout[2048];
    const char* const query[] = {"setxkbmap", "-query", NULL};
    st->canSetLayout = BackendUtil_RunCapture(query, layout, sizeof(layout), NULL);
    if (st->canSetLayout) {
        char* state = NULL;
        for (char* line = strtok_r(layout, "\n", &state); line; line = strtok_r(NULL, "\n", &state)) {
            if (sscanf(line, "layout: %63s", st->activeLayouts) != 1) {
                sscanf(line, "options: %511s", st->layoutOptions);
            }
        }
        const char* const toggles[] = {"grp:alt_shift_toggle", "grp:win_space_toggle", "grp:ctrl_shift_toggle",
                                       "grp:caps_toggle"};
        for (int i = 0; i < (int)SDL_arraysize(toggles); i++) {
            if (strstr(st->layoutOptions, toggles[i])) {
                st->switchOption = i;
                break;
            }
        }
    }

    /* Query xset q for repeat delay/rate */
    char xsetOut[4096];
    const char* const xsetArgs[] = {"xset", "q", NULL};
    st->canSetRepeat = BackendUtil_RunCapture(xsetArgs, xsetOut, sizeof(xsetOut), NULL);
    if (st->canSetRepeat) {
        const char* rep = strstr(xsetOut, "auto repeat delay:");
        if (rep) {
            int d = 660, r = 25;
            if (sscanf(rep, "auto repeat delay: %d repeat rate: %d", &d, &r) == 2) {
                st->repeatDelayMs = d;
                st->repeatRate = r;
            }
        }
    }

    /* Query XkbControls for Sticky/Slow/Bounce keys */
    Display* dpy = XOpenDisplay(NULL);
    if (dpy) {
        XkbDescPtr xkb = XkbGetKeyboard(dpy, XkbAllComponentsMask, XkbUseCoreKbd);
        if (xkb && XkbGetControls(dpy, XkbAllControlsMask, xkb) == Success && xkb->ctrls) {
            st->hasAccessX = true;
            unsigned int en = xkb->ctrls->enabled_ctrls;
            st->stickyKeys = (en & XkbStickyKeysMask) != 0;
            st->slowKeys = (en & XkbSlowKeysMask) != 0;
            st->bounceKeys = (en & XkbBounceKeysMask) != 0;
            st->accessXBell = (en & XkbAccessXFeedbackMask) != 0;
        }
        if (xkb) {
            XkbFreeKeyboard(xkb, 0, True);
        }
        XCloseDisplay(dpy);
    }

    /* Query xinput list for pointer devices */
    char xiOut[4096];
    const char* const xiArgs[] = {"xinput", "list", "--short", NULL};
    if (BackendUtil_RunCapture(xiArgs, xiOut, sizeof(xiOut), NULL)) {
        char* savePtr = NULL;
        for (char* line = strtok_r(xiOut, "\n", &savePtr); line; line = strtok_r(NULL, "\n", &savePtr)) {
            if (!strstr(line, "slave  pointer") || strstr(line, "XTEST")) {
                continue;
            }
            if (st->pointerCount >= BACKEND_MAX_POINTERS) {
                break;
            }
            char* idTok = strstr(line, "id=");
            if (!idTok) {
                continue;
            }
            int devId = atoi(idTok + 3);
            char* nameStart = line;
            while (*nameStart && ((unsigned char)*nameStart & 0x80 || *nameStart == ' ' || *nameStart == '\t' ||
                                  *nameStart == '|')) {
                nameStart++;
            }
            size_t nameLen = (size_t)(idTok - nameStart);
            if (nameLen > 95) {
                nameLen = 95;
            }
            SettingsPointerDevice* dev = &st->pointers[st->pointerCount];
            memset(dev, 0, sizeof(*dev));
            dev->id = devId;
            memcpy(dev->name, nameStart, nameLen);
            dev->name[nameLen] = '\0';
            BackendUtil_TrimRight(dev->name);
            if (strcasestr(dev->name, "touchpad") || strcasestr(dev->name, "synaptics") ||
                strcasestr(dev->name, "elan")) {
                dev->isTouchpad = true;
            }
            Backend_ReadPointerDeviceProps(dev);
            if (dev->hasAccelSpeed || dev->hasNaturalScroll || dev->hasTapping || dev->hasLeftHanded) {
                st->pointerCount++;
            }
        }
    }
    st->selectedPointer = (prevSel >= 0 && prevSel < st->pointerCount) ? prevSel : 0;
}

bool Backend_ApplyKeyboardRepeat(int delayMs, int rate) {
    char delay[16], speed[16], response[64];
    snprintf(delay, sizeof(delay), "%d", delayMs);
    snprintf(speed, sizeof(speed), "%d", rate);
    const char* const args[] = {"xset", "r", "rate", delay, speed, NULL};
    return BackendUtil_RunCapture(args, response, sizeof(response), NULL);
}

bool Backend_ApplyKeyboardLayouts(SettingsInputState* state, const char* layouts, int switchOpt) {
    static const char* const toggles[] = {"grp:alt_shift_toggle", "grp:win_space_toggle",
                                         "grp:ctrl_shift_toggle", "grp:caps_toggle"};
    char response[128];
    const char* args[256] = {"setxkbmap", "-layout", layouts};
    int count = 3;
    char options[sizeof(state->layoutOptions)];
    int effectiveSwitch = switchOpt;
    if (effectiveSwitch < 0 && XdeXkb_NeedsDefaultToggle(layouts, state->layoutOptions)) {
        effectiveSwitch = 0;
    }
    if (effectiveSwitch >= 0 && effectiveSwitch < (int)SDL_arraysize(toggles)) {
        args[count++] = "-option";
        args[count++] = "";
        SDL_strlcpy(options, state->layoutOptions, sizeof(options));
        char* save = NULL;
        for (char* option = strtok_r(options, ",", &save); option && count < 250; option = strtok_r(NULL, ",", &save)) {
            if (!strncmp(option, "grp:", 4)) {
                continue;
            }
            args[count++] = "-option";
            args[count++] = option;
        }
        args[count++] = "-option";
        args[count++] = toggles[effectiveSwitch];
    }
    args[count] = NULL;
    if (!BackendUtil_RunCapture(args, response, sizeof(response), NULL)) {
        return false;
    }
    Backend_RefreshInput(state);
    return true;
}

bool Backend_ApplyAccessX(SettingsInputState* st) {
    Display* dpy = XOpenDisplay(NULL);
    if (!dpy) {
        return false;
    }
    bool applied = false;
    XkbDescPtr xkb = XkbGetKeyboard(dpy, XkbAllComponentsMask, XkbUseCoreKbd);
    if (xkb && XkbGetControls(dpy, XkbAllControlsMask, xkb) == Success && xkb->ctrls) {
        unsigned int mask = XkbStickyKeysMask | XkbSlowKeysMask | XkbBounceKeysMask | XkbAccessXFeedbackMask;
        xkb->ctrls->enabled_ctrls &= ~mask;
        if (st->stickyKeys) {
            xkb->ctrls->enabled_ctrls |= XkbStickyKeysMask;
        }
        if (st->slowKeys) {
            xkb->ctrls->enabled_ctrls |= XkbSlowKeysMask;
        }
        if (st->bounceKeys) {
            xkb->ctrls->enabled_ctrls |= XkbBounceKeysMask;
        }
        if (st->accessXBell) {
            xkb->ctrls->enabled_ctrls |= XkbAccessXFeedbackMask;
        }
        applied = XkbSetControls(dpy, XkbControlsEnabledMask, xkb);
        XSync(dpy, False);
    }
    if (xkb) {
        XkbFreeKeyboard(xkb, 0, True);
    }
    XCloseDisplay(dpy);
    return applied;
}

void Backend_ApplyPointerProps(const SettingsPointerDevice* dev) {
    if (!dev) {
        return;
    }
    char idStr[16];
    snprintf(idStr, sizeof(idStr), "%d", dev->id);
    if (dev->hasAccelSpeed) {
        char val[16];
        snprintf(val, sizeof(val), "%.2f", dev->accelSpeed);
        const char* const args[] = {"xinput", "set-prop", idStr, "libinput Accel Speed", val, NULL};
        BackendUtil_RunDetached(args);
    }
    if (dev->hasAccelProfile) {
        const char* const args[] = {"xinput", "set-prop", idStr, "libinput Accel Profile Enabled",
                                    dev->flatProfile ? "0" : "1", dev->flatProfile ? "1" : "0", NULL};
        BackendUtil_RunDetached(args);
    }
    if (dev->hasNaturalScroll) {
        const char* const args[] = {"xinput", "set-prop", idStr, "libinput Natural Scrolling Enabled",
                                    dev->naturalScroll ? "1" : "0", NULL};
        BackendUtil_RunDetached(args);
    }
    if (dev->hasTapping) {
        const char* const args[] = {"xinput", "set-prop", idStr, "libinput Tapping Enabled", dev->tapping ? "1" : "0",
                                    NULL};
        BackendUtil_RunDetached(args);
    }
    if (dev->hasLeftHanded) {
        const char* const args[] = {"xinput", "set-prop", idStr, "libinput Left Handed Enabled",
                                    dev->leftHanded ? "1" : "0", NULL};
        BackendUtil_RunDetached(args);
    }
}

/* ── Audio Sinks & Mic ───────────────────────────────────────────────────── */

void Backend_RefreshAudioExtra(SettingsAudioExtra* st) {
    if (!st) {
        return;
    }
    memset(st, 0, sizeof(*st));
    st->loaded = true;

    char defSink[128] = {0};
    const char* const defArgs[] = {"pactl", "get-default-sink", NULL};
    if (BackendUtil_RunCapture(defArgs, defSink, sizeof(defSink), NULL)) {
        BackendUtil_TrimRight(defSink);
    }

    char sinksOut[4096];
    const char* const sinksArgs[] = {"pactl", "list", "short", "sinks", NULL};
    if (BackendUtil_RunCapture(sinksArgs, sinksOut, sizeof(sinksOut), NULL)) {
        char* savePtr = NULL;
        for (char* line = strtok_r(sinksOut, "\n", &savePtr); line && st->sinkCount < BACKEND_MAX_SINKS;
             line = strtok_r(NULL, "\n", &savePtr)) {
            char idx[16], name[96];
            if (sscanf(line, "%15s %95s", idx, name) == 2) {
                SettingsAudioSink* sk = &st->sinks[st->sinkCount++];
                snprintf(sk->id, sizeof(sk->id), "%s", name);
                const char* pretty = strrchr(name, '.');
                snprintf(sk->label, sizeof(sk->label), "%s", pretty ? pretty + 1 : name);
                sk->isDefault = (defSink[0] && strcmp(defSink, name) == 0);
            }
        }
    }

    char buf[256];
    const char* const wpOutputArgs[] = {"wpctl", "get-volume", "@DEFAULT_AUDIO_SINK@", NULL};
    st->hasOutput = st->sinkCount > 0 || BackendUtil_RunCapture(wpOutputArgs, buf, sizeof(buf), NULL);
    const char* const wpSrcArgs[] = {"wpctl", "get-volume", "@DEFAULT_AUDIO_SOURCE@", NULL};
    if (BackendUtil_RunCapture(wpSrcArgs, buf, sizeof(buf), NULL)) {
        const char* v = strstr(buf, "Volume:");
        double lvl = 0.0;
        if (v && sscanf(v + 7, "%lf", &lvl) == 1) {
            st->hasMic = true;
            st->micVolumePct = SDL_clamp((int)(lvl * 100.0 + 0.5), 0, 100);
            st->micMuted = strstr(buf, "[MUTED]") != NULL;
            return;
        }
    }

    const char* const paVolume[] = {"pactl", "get-source-volume", "@DEFAULT_SOURCE@", NULL};
    if (BackendUtil_RunCapture(paVolume, buf, sizeof(buf), NULL)) {
        const char* percent = strchr(buf, '%');
        if (percent) {
            while (percent > buf && isdigit((unsigned char)percent[-1])) {
                percent--;
            }
            st->hasMic = true;
            st->micVolumePct = SDL_clamp(atoi(percent), 0, 100);
            const char* const paMute[] = {"pactl", "get-source-mute", "@DEFAULT_SOURCE@", NULL};
            st->micMuted = BackendUtil_RunCapture(paMute, buf, sizeof(buf), NULL) && strstr(buf, "yes");
        }
    }
}

bool Backend_SetDefaultSink(const char* sinkId) {
    char discard[128];
    const char* const args[] = {"pactl", "set-default-sink", sinkId, NULL};
    return sinkId && sinkId[0] && BackendUtil_RunCapture(args, discard, sizeof(discard), NULL);
}

bool Backend_SetMicVolume(int pct) {
    pct = SDL_clamp(pct, 0, 100);
    char wpArg[16], paArg[16], discard[64];
    snprintf(wpArg, sizeof(wpArg), "%.2f", (double)pct / 100.0);
    snprintf(paArg, sizeof(paArg), "%d%%", pct);
    const char* const wp[] = {"wpctl", "set-volume", "@DEFAULT_AUDIO_SOURCE@", wpArg, NULL};
    const char* const pa[] = {"pactl", "set-source-volume", "@DEFAULT_SOURCE@", paArg, NULL};
    return BackendUtil_RunCapture(wp, discard, sizeof(discard), NULL) ||
           BackendUtil_RunCapture(pa, discard, sizeof(discard), NULL);
}

bool Backend_SetMicMute(bool muted) {
    const char* flag = muted ? "1" : "0";
    char discard[64];
    const char* const wp[] = {"wpctl", "set-mute", "@DEFAULT_AUDIO_SOURCE@", flag, NULL};
    const char* const pa[] = {"pactl", "set-source-mute", "@DEFAULT_SOURCE@", flag, NULL};
    return BackendUtil_RunCapture(wp, discard, sizeof(discard), NULL) ||
           BackendUtil_RunCapture(pa, discard, sizeof(discard), NULL);
}

void Backend_PlayTestSound(void) {
    const char* snd = "/usr/share/sounds/freedesktop/stereo/message.oga";
    if (access(snd, R_OK) != 0) {
        snd = "/usr/share/sounds/freedesktop/stereo/bell.oga";
    }
    if (access(snd, R_OK) == 0 && XdeSystemTheme_HasCommand("pw-play")) {
        const char* const args[] = {"pw-play", snd, NULL};
        BackendUtil_RunDetached(args);
    } else if (access(snd, R_OK) == 0 && XdeSystemTheme_HasCommand("paplay")) {
        const char* const args[] = {"paplay", snd, NULL};
        BackendUtil_RunDetached(args);
    }
}

/* ── Bluetooth, Printers & Scanners, Camera ──────────────────────────────── */

void Backend_RefreshBluetooth(SettingsBtState* st) {
    if (!st) {
        return;
    }
    memset(st, 0, sizeof(*st));
    st->hasBluetoothctl = XdeSystemTheme_HasCommand("bluetoothctl");

    DIR* d = opendir("/sys/class/bluetooth");
    if (d) {
        struct dirent* ent;
        while ((ent = readdir(d)) != NULL) {
            if (strncmp(ent->d_name, "hci", 3) == 0) {
                st->hasAdapter = true;
                break;
            }
        }
        closedir(d);
    }

    char rfOut[512];
    const char* const rfArgs[] = {"rfkill", "list", "bluetooth", NULL};
    if (BackendUtil_RunCapture(rfArgs, rfOut, sizeof(rfOut), NULL) && rfOut[0]) {
        st->hasAdapter = true;
        st->radioOn = (strstr(rfOut, "Soft blocked: yes") == NULL && strstr(rfOut, "Hard blocked: yes") == NULL);
    }

    if (st->hasBluetoothctl) {
        const char* const show[] = {"bluetoothctl", "--timeout", "4", "show", NULL};
        char info[2048];
        if (BackendUtil_RunCapture(show, info, sizeof(info), NULL) && strstr(info, "Controller")) {
            st->hasAdapter = true;
            st->radioOn = strstr(info, "Powered: yes") != NULL;
        }
    }

    if (!st->hasAdapter) {
        snprintf(st->statusMsg, sizeof(st->statusMsg), "No Bluetooth adapter detected");
        return;
    }

    if (st->hasBluetoothctl && st->radioOn) {
        char btOut[2048];
        const char* const args[] = {"bluetoothctl", "--timeout", "4", "devices", "Paired", NULL};
        if (BackendUtil_RunCapture(args, btOut, sizeof(btOut), NULL)) {
            char* savePtr = NULL;
            for (char* line = strtok_r(btOut, "\n", &savePtr); line && st->deviceCount < BACKEND_MAX_BT_DEVS;
                 line = strtok_r(NULL, "\n", &savePtr)) {
                char mac[32] = {0}, name[64] = {0};
                if (sscanf(line, "Device %31s %63[^\n]", mac, name) >= 1) {
                    SettingsBtDevice* dev = &st->devices[st->deviceCount++];
                    snprintf(dev->mac, sizeof(dev->mac), "%s", mac);
                    snprintf(dev->name, sizeof(dev->name), "%s", name[0] ? name : mac);
                    dev->paired = true;
                    char details[2048];
                    const char* const info[] = {"bluetoothctl", "--timeout", "3", "info", dev->mac, NULL};
                    dev->connected = BackendUtil_RunCapture(info, details, sizeof(details), NULL) &&
                                     strstr(details, "Connected: yes");
                }
            }
        }
    }
    snprintf(st->statusMsg, sizeof(st->statusMsg), st->radioOn ? "Bluetooth radio is on" : "Bluetooth radio is off");
}

bool Backend_SetBluetoothRadio(SettingsBtState* st, bool on) {
    char response[128];
    const char* const unblock[] = {"rfkill", "unblock", "bluetooth", NULL};
    if (on) {
        BackendUtil_RunCapture(unblock, response, sizeof(response), NULL);
    }
    const char* const power[] = {"bluetoothctl", "--timeout", "4", "power", on ? "on" : "off", NULL};
    bool ok = BackendUtil_RunCapture(power, response, sizeof(response), NULL);
    Backend_RefreshBluetooth(st);
    return ok && st->radioOn == on;
}

bool Backend_BtConnect(SettingsBtState* st, const char* mac, bool connect) {
    char response[256];
    const char* const args[] = {"bluetoothctl", "--timeout", "8", connect ? "connect" : "disconnect", mac, NULL};
    bool ok = mac && *mac && BackendUtil_RunCapture(args, response, sizeof(response), NULL);
    Backend_RefreshBluetooth(st);
    return ok;
}

static SettingsPrintersState g_printerResults;
static SDL_AtomicInt g_printersReady;

static int SDLCALL Backend_PrintersWorker(void* userdata) {
    (void)userdata;
    SettingsPrintersState* st = &g_printerResults;
    char buf[4096];

    if (st->hasLpstat) {
        const char* const defArgs[] = {"lpstat", "-d", NULL};
        if (BackendUtil_RunCapture(defArgs, buf, sizeof(buf), NULL)) {
            char* colon = strchr(buf, ':');
            if (colon) {
                colon++;
                while (*colon == ' ') {
                    colon++;
                }
                BackendUtil_TrimRight(colon);
                snprintf(st->defaultPrinter, sizeof(st->defaultPrinter), "%s", colon);
            }
        }
        const char* const listArgs[] = {"lpstat", "-p", NULL};
        if (BackendUtil_RunCapture(listArgs, buf, sizeof(buf), NULL)) {
            char* savePtr = NULL;
            for (char* line = strtok_r(buf, "\n", &savePtr); line && st->printerCount < BACKEND_MAX_PRINTERS;
                 line = strtok_r(NULL, "\n", &savePtr)) {
                char pname[64] = {0};
                if (sscanf(line, "printer %63s", pname) == 1) {
                    snprintf(st->printers[st->printerCount++], 64, "%s", pname);
                }
            }
        }
    }

    if (st->hasScanimage) {
        const char* const scanArgs[] = {"scanimage", "-L", NULL};
        if (BackendUtil_RunCapture(scanArgs, buf, sizeof(buf), NULL)) {
            char* savePtr = NULL;
            for (char* line = strtok_r(buf, "\n", &savePtr); line && st->scannerCount < BACKEND_MAX_PRINTERS;
                 line = strtok_r(NULL, "\n", &savePtr)) {
                if (strncmp(line, "device ", 7) == 0) {
                    snprintf(st->scanners[st->scannerCount++], 96, "%s", line);
                }
            }
        }
    }
    st->loaded = true;
    st->busy = false;
    SDL_SetAtomicInt(&g_printersReady, 1);
    return 0;
}

void Backend_PollPrinters(SettingsPrintersState* st) {
    if (st->busy && SDL_GetAtomicInt(&g_printersReady)) {
        *st = g_printerResults;
    }
}

void Backend_RefreshPrintersAsync(SettingsPrintersState* st) {
    if (!st || st->busy) {
        return;
    }
    memset(&g_printerResults, 0, sizeof(g_printerResults));
    g_printerResults.hasLpstat = st->hasLpstat = XdeSystemTheme_HasCommand("lpstat");
    g_printerResults.hasScanimage = st->hasScanimage = XdeSystemTheme_HasCommand("scanimage");
    st->busy = true;
    SDL_SetAtomicInt(&g_printersReady, 0);
    SDL_Thread* th = SDL_CreateThread(Backend_PrintersWorker, "PrintersScan", NULL);
    if (th) {
        SDL_DetachThread(th);
    } else {
        st->busy = false;
        st->loaded = true;
    }
}

bool Backend_SetDefaultPrinter(const char* name) {
    const char* const args[] = {"lpoptions", "-d", name, NULL};
    char output[128];
    return name && *name && BackendUtil_RunCapture(args, output, sizeof(output), NULL);
}

void Backend_RefreshCameras(SettingsDevicePrivState* st) {
    if (!st) {
        return;
    }
    st->loaded = true;
    st->cameraCount = 0;
    DIR* d = opendir("/sys/class/video4linux");
    if (d) {
        struct dirent* ent;
        while ((ent = readdir(d)) != NULL && st->cameraCount < 8) {
            if (ent->d_name[0] == '.') {
                continue;
            }
            char npath[320], cname[96];
            snprintf(npath, sizeof(npath), "/sys/class/video4linux/%s/name", ent->d_name);
            if (BackendUtil_ReadLine(npath, cname, sizeof(cname))) {
                snprintf(st->cameras[st->cameraCount++], 96, "%s (%s)", cname, ent->d_name);
            }
        }
        closedir(d);
    }
}

/* ── Keybinds ────────────────────────────────────────────────────────────── */

static const SettingsKeybindEntry DEFAULT_KEYBIND_SPECS[] = {
    {"terminal", "Launch Terminal", "Open default terminal emulator", "Super+Return", ""},
    {"spotlight", "Spotlight Launcher", "Open application & command search", "Alt+Space", ""},
    {"alttab_next", "Switch Windows", "Cycle open windows forward", "Alt+Tab", ""},
    {"settings", "Open Settings", "Launch xde-settings", "Super+i", ""},
    {"close", "Close Window", "Close currently focused window", "Super+q", ""},
    {"show_desktop", "Show Desktop", "Minimize or restore all windows", "Super+d", ""},
    {"snap_left", "Tile Left Half", "Snap window to left half of screen", "Super+Left", ""},
    {"snap_right", "Tile Right Half", "Snap window to right half of screen", "Super+Right", ""},
    {"maximize", "Maximize Window", "Toggle maximize on focused window", "Super+Up", ""},
    {"fullscreen", "Toggle Fullscreen", "Fullscreen focused window", "Super+f", ""},
    {"focus_next", "Focus Next Window", "Move focus to next window", "Super+j", ""},
    {"focus_prev", "Focus Previous Window", "Move focus to previous window", "Super+k", ""},
    {"restart_comp", "Restart Compositor", "Reload xde-compositor", "Super+Shift+c", ""},
    {"restart_wm", "Restart Window Manager", "Hot-restart xde-wm", "Super+Shift+r", ""},
    {"screenshot", "Screenshot Region", "Select an area and copy to clipboard", "PrintScreen", ""},
    {"screenshot_full", "Screenshot Full Screen", "Copy full screen to clipboard", "Shift+PrintScreen", ""},
    {"clipboard", "Clipboard History", "Open clipboard manager", "Super+v", ""},
};

void Backend_LoadKeybinds(SettingsKeybindEntry* entries, int* outCount) {
    int count = (int)SDL_arraysize(DEFAULT_KEYBIND_SPECS);
    if (count > BACKEND_MAX_KEYBINDS) {
        count = BACKEND_MAX_KEYBINDS;
    }
    for (int i = 0; i < count; i++) {
        entries[i] = DEFAULT_KEYBIND_SPECS[i];
        snprintf(entries[i].combo, sizeof(entries[i].combo), "%s", entries[i].defaultCombo);
    }
    if (outCount) {
        *outCount = count;
    }

    char cfgDir[512], path[640];
    BackendUtil_GetConfigDir(cfgDir, sizeof(cfgDir));
    snprintf(path, sizeof(path), "%s/xde/keybinds.conf", cfgDir);
    FILE* fp = fopen(path, "r");
    if (!fp) {
        return;
    }
    char line[256];
    while (fgets(line, sizeof(line), fp)) {
        BackendUtil_TrimRight(line);
        char* eq = strchr(line, '=');
        if (!eq) {
            continue;
        }
        *eq = '\0';
        for (int i = 0; i < count; i++) {
            if (strcmp(entries[i].actionId, line) == 0 && eq[1]) {
                snprintf(entries[i].combo, sizeof(entries[i].combo), "%s", eq + 1);
            }
        }
    }
    fclose(fp);
}

bool Backend_SaveKeybinds(const SettingsKeybindEntry* entries, int count) {
    char cfgDir[512], path[640];
    BackendUtil_GetConfigDir(cfgDir, sizeof(cfgDir));
    snprintf(path, sizeof(path), "%s/xde/keybinds.conf", cfgDir);
    BackendUtil_EnsureParentDir(path);
    FILE* fp = fopen(path, "w");
    if (!fp) {
        return false;
    }
    for (int i = 0; i < count; i++) {
        fprintf(fp, "%s=%s\n", entries[i].actionId, entries[i].combo);
    }
    fclose(fp);
    return true;
}

bool Backend_ResetKeybinds(SettingsKeybindEntry* entries, int count) {
    for (int i = 0; i < count; i++) {
        snprintf(entries[i].combo, sizeof(entries[i].combo), "%s", entries[i].defaultCombo);
    }
    if (Backend_SaveKeybinds(entries, count)) {
        return true;
    }
    Backend_LoadKeybinds(entries, &count);
    return false;
}
