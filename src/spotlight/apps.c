#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE

#include "apps.h"
#include "../common/xde_spawn.h"
#include "../common/xde_ipc.h"
#include <ctype.h>
#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

static void TrimRight(char* s) {
    size_t len = strlen(s);
    while (len > 0 && (s[len - 1] == '\n' || s[len - 1] == '\r' || s[len - 1] == ' ' || s[len - 1] == '\t')) {
        s[--len] = '\0';
    }
}

static bool Catalog_Contains(const SpotlightCatalog* cat, const char* name, const char* execCmd) {
    for (int i = 0; i < cat->count; i++) {
        if (strcasecmp(cat->apps[i].name, name) == 0 && strcmp(cat->apps[i].execCmd, execCmd) == 0) {
            return true;
        }
    }
    return false;
}

static void Catalog_Add(SpotlightCatalog* cat, const SpotlightApp* app) {
    if (!app->name[0] || !app->execCmd[0]) {
        return;
    }
    if (Catalog_Contains(cat, app->name, app->execCmd)) {
        return;
    }
    if (cat->count >= SPOTLIGHT_MAX_APPS) {
        return;
    }
    if (cat->count >= cat->capacity) {
        int nextCap = cat->capacity > 0 ? cat->capacity * 2 : 128;
        if (nextCap > SPOTLIGHT_MAX_APPS) {
            nextCap = SPOTLIGHT_MAX_APPS;
        }
        SpotlightApp* grown = realloc(cat->apps, (size_t)nextCap * sizeof(SpotlightApp));
        if (!grown) {
            return;
        }
        cat->apps = grown;
        cat->capacity = nextCap;
    }
    cat->apps[cat->count++] = *app;
}

static void ParseDesktopFile(SpotlightCatalog* cat, const char* path) {
    FILE* fp = fopen(path, "r");
    if (!fp) {
        return;
    }

    bool inDesktopEntry = false;
    bool isApp = false;
    bool noDisplay = false;
    bool hidden = false;
    SpotlightApp app;
    memset(&app, 0, sizeof(app));
    char genericName[128] = {0};
    bool execTooLong = false;

    char line[1024];
    while (fgets(line, sizeof(line), fp)) {
        TrimRight(line);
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
        } else if (strcmp(key, "NoDisplay") == 0) {
            noDisplay = (strcasecmp(val, "true") == 0);
        } else if (strcmp(key, "Hidden") == 0) {
            hidden = (strcasecmp(val, "true") == 0);
        } else if (strcmp(key, "Terminal") == 0) {
            app.terminal = (strcasecmp(val, "true") == 0);
        } else if (strcmp(key, "Name") == 0 && !app.name[0]) {
            snprintf(app.name, sizeof(app.name), "%s", val);
        } else if (strcmp(key, "GenericName") == 0 && !genericName[0]) {
            snprintf(genericName, sizeof(genericName), "%s", val);
        } else if (strcmp(key, "Comment") == 0 && !app.comment[0]) {
            snprintf(app.comment, sizeof(app.comment), "%s", val);
        } else if (strcmp(key, "Icon") == 0 && !app.icon[0]) {
            snprintf(app.icon, sizeof(app.icon), "%s", val);
        } else if (strcmp(key, "Exec") == 0 && !app.execCmd[0]) {
            execTooLong = strlen(val) >= sizeof(app.execCmd);
            snprintf(app.execCmd, sizeof(app.execCmd), "%s", val);
        }
    }
    fclose(fp);

    if (!isApp || noDisplay || hidden || !app.name[0] || !app.execCmd[0] || execTooLong) {
        return;
    }

    snprintf(app.desktopPath, sizeof(app.desktopPath), "%s", path);
    if (!app.comment[0] && genericName[0]) {
        snprintf(app.comment, sizeof(app.comment), "%s", genericName);
    }
    Catalog_Add(cat, &app);
}

static void ScanDesktopDir(SpotlightCatalog* cat, const char* dirPath) {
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
        ParseDesktopFile(cat, fullPath);
    }
    closedir(dir);
}

static int CompareAppsByName(const void* a, const void* b) {
    const SpotlightApp* aa = (const SpotlightApp*)a;
    const SpotlightApp* bb = (const SpotlightApp*)b;
    return strcasecmp(aa->name, bb->name);
}

void Spotlight_LoadCatalog(SpotlightCatalog* cat) {
    memset(cat, 0, sizeof(*cat));

    const char* xdgData = getenv("XDG_DATA_HOME");
    const char* home = getenv("HOME");
    char userApps[768] = {0};
    if (xdgData && xdgData[0]) {
        snprintf(userApps, sizeof(userApps), "%s/applications", xdgData);
    } else if (home && home[0]) {
        snprintf(userApps, sizeof(userApps), "%s/.local/share/applications", home);
    }

    if (userApps[0]) {
        ScanDesktopDir(cat, userApps);
    }
    ScanDesktopDir(cat, "/usr/local/share/applications");
    ScanDesktopDir(cat, "/usr/share/applications");

    if (cat->count > 1) {
        qsort(cat->apps, (size_t)cat->count, sizeof(SpotlightApp), CompareAppsByName);
    }
}

void Spotlight_FreeCatalog(SpotlightCatalog* cat) {
    free(cat->apps);
    memset(cat, 0, sizeof(*cat));
}



typedef struct {
    const char* p;
    bool ok;
    bool hasOp;
} MathParser;

static void Math_SkipWs(MathParser* m) {
    while (*m->p == ' ' || *m->p == '\t')
        m->p++;
}

static double Math_ParseExpr(MathParser* m);

static double Math_ParseFactor(MathParser* m) {
    Math_SkipWs(m);
    if (*m->p == '+' || *m->p == '-') {
        char sign = *m->p++;
        double v = Math_ParseFactor(m);
        return (sign == '-') ? -v : v;
    }
    if (*m->p == '(') {
        m->p++;
        double v = Math_ParseExpr(m);
        Math_SkipWs(m);
        if (*m->p == ')') {
            m->p++;
        } else {
            m->ok = false;
        }
        return v;
    }
    if (!isdigit((unsigned char)*m->p) && *m->p != '.') {
        m->ok = false;
        return 0.0;
    }
    char* end = NULL;
    double v = strtod(m->p, &end);
    if (end == m->p) {
        m->ok = false;
        return 0.0;
    }
    m->p = end;
    return v;
}

static double Math_ParseTerm(MathParser* m) {
    double left = Math_ParseFactor(m);
    while (m->ok) {
        Math_SkipWs(m);
        char op = *m->p;
        if (op != '*' && op != '/') {
            break;
        }
        m->hasOp = true;
        m->p++;
        double right = Math_ParseFactor(m);
        if (op == '*') {
            left *= right;
        } else {
            if (fabs(right) < 1e-12) {
                m->ok = false;
                return 0.0;
            }
            left /= right;
        }
    }
    return left;
}

static double Math_ParseExpr(MathParser* m) {
    double left = Math_ParseTerm(m);
    while (m->ok) {
        Math_SkipWs(m);
        char op = *m->p;
        if (op != '+' && op != '-') {
            break;
        }
        m->hasOp = true;
        m->p++;
        double right = Math_ParseTerm(m);
        left = (op == '+') ? (left + right) : (left - right);
    }
    return left;
}

static bool EvalMathQuery(const char* query, char* outValue, size_t outSize) {
    const char* s = query;
    while (*s == ' ')
        s++;
    bool explicitEq = (*s == '=');
    if (explicitEq)
        s++;
    while (*s == ' ')
        s++;
    if (!*s) {
        return false;
    }

    MathParser m = {.p = s, .ok = true, .hasOp = false};
    double val = Math_ParseExpr(&m);
    Math_SkipWs(&m);
    if (!m.ok || *m.p != '\0' || !isfinite(val) || (!explicitEq && !m.hasOp)) {
        return false;
    }

    if (fabs(val - round(val)) < 1e-9 && fabs(val) < 1e14) {
        snprintf(outValue, outSize, "%.0f", round(val));
    } else {
        snprintf(outValue, outSize, "%.6g", val);
    }
    return true;
}



static const char* StrCaseStrLocal(const char* haystack, const char* needle) {
    if (!needle[0])
        return haystack;
    size_t nlen = strlen(needle);
    for (const char* p = haystack; *p; p++) {
        if (strncasecmp(p, needle, nlen) == 0) {
            return p;
        }
    }
    return NULL;
}

static int FuzzySubseqScore(const char* text, const char* query) {
    const char* t = text;
    const char* q = query;
    int score = 0;
    bool prevMatched = false;

    while (*t && *q) {
        if (tolower((unsigned char)*t) == tolower((unsigned char)*q)) {
            score += prevMatched ? 8 : 3;
            if (t == text || *(t - 1) == ' ' || *(t - 1) == '-' || *(t - 1) == '_') {
                score += 6;
            }
            prevMatched = true;
            q++;
        } else {
            prevMatched = false;
        }
        t++;
    }
    return (*q == '\0') ? score : -1;
}

static int ScoreApp(const SpotlightApp* app, const char* query) {
    size_t qlen = strlen(query);
    if (strncasecmp(app->name, query, qlen) == 0) {
        return 1000 - (int)strlen(app->name);
    }
    const char* sub = StrCaseStrLocal(app->name, query);
    if (sub) {
        int wordBonus = (sub == app->name || *(sub - 1) == ' ') ? 120 : 0;
        return 700 + wordBonus - (int)(sub - app->name);
    }
    if (StrCaseStrLocal(app->execCmd, query)) {
        return 450;
    }
    if (StrCaseStrLocal(app->comment, query)) {
        return 300;
    }
    int fuzzy = FuzzySubseqScore(app->name, query);
    if (fuzzy > 0) {
        return 100 + fuzzy;
    }
    return -1;
}

static bool ExecutableExistsInPath(const char* cmd) {
    if (!cmd || !cmd[0]) {
        return false;
    }
    char bin[256];
    size_t i = 0;
    while (cmd[i] && cmd[i] != ' ' && cmd[i] != '\t' && i + 1 < sizeof(bin)) {
        bin[i] = cmd[i];
        i++;
    }
    bin[i] = '\0';
    if (!bin[0]) {
        return false;
    }
    if (strchr(bin, '/')) {
        struct stat st;
        return stat(bin, &st) == 0 && S_ISREG(st.st_mode) && access(bin, X_OK) == 0;
    }

    const char* pathEnv = getenv("PATH");
    if (!pathEnv) {
        return false;
    }
    char* copy = strdup(pathEnv);
    if (!copy) {
        return false;
    }
    bool found = false;
    char* saveptr = NULL;
    for (char* dir = strtok_r(copy, ":", &saveptr); dir; dir = strtok_r(NULL, ":", &saveptr)) {
        char candidate[512];
        snprintf(candidate, sizeof(candidate), "%s/%s", dir, bin);
        struct stat st;
        if (stat(candidate, &st) == 0 && S_ISREG(st.st_mode) && access(candidate, X_OK) == 0) {
            found = true;
            break;
        }
    }
    free(copy);
    return found;
}

static int CompareResultsByScore(const void* a, const void* b) {
    const SpotlightResult* ra = (const SpotlightResult*)a;
    const SpotlightResult* rb = (const SpotlightResult*)b;
    if (rb->score != ra->score) {
        return rb->score - ra->score;
    }
    return strcasecmp(ra->title, rb->title);
}

int Spotlight_Query(const SpotlightCatalog* cat, const char* query, bool showDefaultOnEmpty,
                    SpotlightResult* outResults, int maxResults) {
    if (!outResults || maxResults <= 0) {
        return 0;
    }

    while (*query == ' ')
        query++;

    if (!query[0]) {
        if (!showDefaultOnEmpty) {
            return 0;
        }
        int n = cat->count < maxResults ? cat->count : maxResults;
        for (int i = 0; i < n; i++) {
            SpotlightResult* r = &outResults[i];
            memset(r, 0, sizeof(*r));
            r->kind = SPOTLIGHT_ITEM_APP;
            snprintf(r->title, sizeof(r->title), "%s", cat->apps[i].name);
            snprintf(r->subtitle, sizeof(r->subtitle), "%s",
                     cat->apps[i].comment[0] ? cat->apps[i].comment : cat->apps[i].execCmd);
            snprintf(r->badge, sizeof(r->badge), "App");
            snprintf(r->execCmd, sizeof(r->execCmd), "%s", cat->apps[i].execCmd);
            memcpy(r->desktopPath, cat->apps[i].desktopPath, sizeof(r->desktopPath));
            memcpy(r->icon, cat->apps[i].icon, sizeof(r->icon));
            r->terminal = cat->apps[i].terminal;
            r->score = 100 - i;
        }
        return n;
    }

    SpotlightResult matches[128];
    int count = 0;

    char calcAns[64];
    if (EvalMathQuery(query, calcAns, sizeof(calcAns)) && count < 128) {
        SpotlightResult* r = &matches[count++];
        memset(r, 0, sizeof(*r));
        r->kind = SPOTLIGHT_ITEM_CALC;
        snprintf(r->title, sizeof(r->title), "= %s", calcAns);
        snprintf(r->subtitle, sizeof(r->subtitle), "Calculator (%s)", query);
        snprintf(r->badge, sizeof(r->badge), "Calc");
        snprintf(r->execCmd, sizeof(r->execCmd), "%s", calcAns);
        r->score = 5000;
    }

    for (int i = 0; i < cat->count; i++) {
        int s = ScoreApp(&cat->apps[i], query);
        if (s > 0) {
            SpotlightResult candidate;
            memset(&candidate, 0, sizeof(candidate));
            candidate.kind = SPOTLIGHT_ITEM_APP;
            snprintf(candidate.title, sizeof(candidate.title), "%s", cat->apps[i].name);
            snprintf(candidate.subtitle, sizeof(candidate.subtitle), "%s",
                     cat->apps[i].comment[0] ? cat->apps[i].comment : cat->apps[i].execCmd);
            snprintf(candidate.badge, sizeof(candidate.badge), "App");
            snprintf(candidate.execCmd, sizeof(candidate.execCmd), "%s", cat->apps[i].execCmd);
            memcpy(candidate.desktopPath, cat->apps[i].desktopPath, sizeof(candidate.desktopPath));
            memcpy(candidate.icon, cat->apps[i].icon, sizeof(candidate.icon));
            candidate.terminal = cat->apps[i].terminal;
            candidate.score = s;

            if (count < 128) {
                matches[count++] = candidate;
            }
        }
    }

    if (ExecutableExistsInPath(query) && count < 128) {
        SpotlightResult* r = &matches[count++];
        memset(r, 0, sizeof(*r));
        r->kind = SPOTLIGHT_ITEM_CMD;
        snprintf(r->title, sizeof(r->title), "Run %s", query);
        snprintf(r->subtitle, sizeof(r->subtitle), "Execute shell command");
        snprintf(r->badge, sizeof(r->badge), "Cmd");
        snprintf(r->execCmd, sizeof(r->execCmd), "%s", query);
        r->score = (count == 1) ? 400 : 180;
    }

    if (count > 1) {
        qsort(matches, (size_t)count, sizeof(SpotlightResult), CompareResultsByScore);
    }

    int outCount = count < maxResults ? count : maxResults;
    for (int i = 0; i < outCount; i++) {
        outResults[i] = matches[i];
    }
    return outCount;
}

/* The first pass handles desktop-entry string escapes, then Exec quoting. */
static void Spotlight_UnescapeExec(const char* raw, char* value) {
    while (*raw) {
        char ch = *raw++;
        if (ch == '\\') {
            switch (*raw) {
            case 's': ch = ' '; ++raw; break;
            case 'n': ch = '\n'; ++raw; break;
            case 't': ch = '\t'; ++raw; break;
            case 'r': ch = '\r'; ++raw; break;
            case '\\': ++raw; break;
            }
        }
        *value++ = ch;
    }
    *value = '\0';
}

static bool Spotlight_ExecArgv(const SpotlightResult* res, char** args, size_t capacity,
                               char* storage, size_t storageSize) {
    char exec[sizeof(res->execCmd)];
    Spotlight_UnescapeExec(res->execCmd, exec);
    const char* input = exec;
    size_t argc = 0;
    size_t used = 0;

    while (*input) {
        while (isspace((unsigned char)*input)) {
            ++input;
        }
        if (!*input) {
            break;
        }
        if (argc + 1 >= capacity) {
            return false;
        }
        size_t start = used;
        bool quoted = false;
        bool explicitEmpty = false;
        while (*input && (quoted || !isspace((unsigned char)*input))) {
            char ch = *input++;
            const char* expansion = &ch;
            size_t length = 1;
            if (ch == '"') {
                quoted = !quoted;
                explicitEmpty = true;
                continue;
            }
            if (ch == '\\' && *input && (!quoted || strchr("\"\\`$", *input))) {
                ch = *input++;
            } else if (ch == '%') {
                char field = *input;
                if (!field) {
                    return false;
                }
                ++input;
                switch (field) {
                case '%': break;
                case 'c': expansion = res->title; length = strlen(expansion); break;
                case 'k': expansion = res->desktopPath; length = strlen(expansion); break;
                case 'f': case 'F': case 'u': case 'U':
                case 'd': case 'D': case 'n': case 'N': case 'v': case 'm':
                    continue;
                case 'i':
                    if (used != start || explicitEmpty || (*input && !isspace((unsigned char)*input))) {
                        return false;
                    }
                    if (res->icon[0]) {
                        if (argc + 2 >= capacity) {
                            return false;
                        }
                        args[argc++] = "--icon";
                        args[argc++] = (char*)res->icon;
                    }
                    continue;
                default: return false;
                }
            }
            if (length >= storageSize - used) {
                return false;
            }
            memcpy(storage + used, expansion, length);
            used += length;
        }
        if (quoted) {
            return false;
        }
        if (used != start || explicitEmpty) {
            if (used == storageSize) {
                return false;
            }
            storage[used++] = '\0';
            args[argc++] = storage + start;
        }
    }
    args[argc] = NULL;
    return argc > 0 && args[0][0];
}

void Spotlight_LaunchResult(const SpotlightResult* res) {
    if (!res || res->kind == SPOTLIGHT_ITEM_CALC || !res->execCmd[0]) {
        return;
    }

    char storage[8192];
    char* argv[260];
    if (res->kind == SPOTLIGHT_ITEM_APP &&
        !Spotlight_ExecArgv(res, argv + 2, sizeof(argv) / sizeof(argv[0]) - 2, storage, sizeof(storage))) {
        return;
    }
    if (XdeSpawn_Detach() != 0) {
        return;
    }
    if (res->kind == SPOTLIGHT_ITEM_CMD) {
        execlp("sh", "sh", "-c", res->execCmd, (char*)NULL);
    } else if (!res->terminal) {
        execvp(argv[2], argv + 2);
    } else {
        argv[1] = "-e";
        char preferred[128];
        if (XdeIpc_GetPreferredTerminal(preferred, sizeof(preferred))) {
            argv[0] = preferred;
            execvp(preferred, argv);
        }
        const char* terminals[] = {"kitty", "alacritty", "xterm", NULL};
        for (int i = 0; terminals[i]; ++i) {
            argv[0] = (char*)terminals[i];
            execvp(terminals[i], argv);
        }
    }
    _exit(127);
}
