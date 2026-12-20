#ifndef XDE_COMMON_XKB_H
#define XDE_COMMON_XKB_H

#include <stdbool.h>
#include <stddef.h>
#include <string.h>

#define XDE_XKB_DEFAULT_TOGGLE "grp:alt_shift_toggle"

static inline bool XdeXkb_IsSpace(char ch) {
    return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n';
}

/* Count non-empty comma-separated XKB layout entries (e.g. "us,ru" -> 2). */
static inline int XdeXkb_CountLayouts(const char* layouts) {
    if (!layouts) {
        return 0;
    }
    int count = 0;
    const char* p = layouts;
    while (*p) {
        while (*p && XdeXkb_IsSpace(*p)) {
            p++;
        }
        const char* start = p;
        while (*p && *p != ',') {
            p++;
        }
        const char* end = p;
        while (end > start && XdeXkb_IsSpace(end[-1])) {
            end--;
        }
        if (end > start) {
            count++;
        }
        if (*p == ',') {
            p++;
        }
    }
    return count;
}

/* Return true when options already contain any XKB layout-switch option (grp:*). */
static inline bool XdeXkb_HasGroupOption(const char* options) {
    if (!options) {
        return false;
    }
    const char* p = options;
    while (*p) {
        while (*p && XdeXkb_IsSpace(*p)) {
            p++;
        }
        const char* start = p;
        while (*p && *p != ',') {
            p++;
        }
        const char* end = p;
        while (end > start && XdeXkb_IsSpace(end[-1])) {
            end--;
        }
        if ((size_t)(end - start) > 4 && strncmp(start, "grp:", 4) == 0) {
            return true;
        }
        if (*p == ',') {
            p++;
        }
    }
    return false;
}

static inline bool XdeXkb_NeedsDefaultToggle(const char* layouts, const char* options) {
    return XdeXkb_CountLayouts(layouts) >= 2 && !XdeXkb_HasGroupOption(options);
}

/*
 * Parse the 5 NUL-delimited fields of _XKB_RULES_NAMES:
 *   rules\0model\0layout\0variant\0options\0
 */
static inline void XdeXkb_ExtractRulesFields(const char* data, size_t len, char* layoutOut, size_t layoutSize,
                                             char* optionsOut, size_t optionsSize) {
    if (layoutOut && layoutSize > 0) {
        layoutOut[0] = '\0';
    }
    if (optionsOut && optionsSize > 0) {
        optionsOut[0] = '\0';
    }
    if (!data || len == 0) {
        return;
    }

    const char* p = data;
    const char* end = data + len;
    for (int field = 0; field < 5 && p < end; field++) {
        const char* nul = (const char*)memchr(p, '\0', (size_t)(end - p));
        const char* fieldEnd = nul ? nul : end;
        size_t fieldLen = (size_t)(fieldEnd - p);

        char* dst = NULL;
        size_t dstSize = 0;
        if (field == 2) {
            dst = layoutOut;
            dstSize = layoutSize;
        } else if (field == 4) {
            dst = optionsOut;
            dstSize = optionsSize;
        }
        if (dst && dstSize > 0) {
            size_t copyLen = fieldLen < dstSize - 1 ? fieldLen : dstSize - 1;
            memcpy(dst, p, copyLen);
            dst[copyLen] = '\0';
        }

        if (!nul) {
            break;
        }
        p = nul + 1;
    }
}

#endif
