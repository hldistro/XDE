#include "config_edit.h"

#include <ctype.h>
#include <lauxlib.h>
#include <string.h>

typedef struct {
    const char* start;
    const char* end;
} Token;

static const char* LongBracketEnd(const char* p) {
    if (*p != '[')
        return NULL;
    const char* open = p + 1;
    while (*open == '=')
        open++;
    if (*open != '[')
        return NULL;
    size_t level = (size_t)(open - p - 1);
    for (p = strchr(open + 1, ']'); p; p = strchr(p + 1, ']')) {
        size_t equals = strspn(p + 1, "=");
        if (equals == level && p[equals + 1] == ']')
            return p + equals + 2;
    }
    return open + strlen(open);
}

/* Only structural tokens matter. Braces and keywords in Lua strings and
   comments must stay opaque, including long brackets with arbitrary levels. */
static Token NextToken(const char* p) {
    for (;;) {
        while (isspace((unsigned char)*p))
            p++;
        if (p[0] != '-' || p[1] != '-')
            break;
        p += 2;
        const char* end = LongBracketEnd(p);
        p = end ? end : p + strcspn(p, "\r\n");
    }
    const char* start = p;
    const char* longEnd = LongBracketEnd(p);
    if (longEnd) {
        p = longEnd;
    } else if (*p == '"' || *p == '\'') {
        char quote = *p++;
        while (*p && *p != quote) {
            if (*p == '\\' && p[1])
                p++;
            p++;
        }
        if (*p)
            p++;
    } else if (isalnum((unsigned char)*p) || *p == '_') {
        do {
            p++;
        } while (isalnum((unsigned char)*p) || *p == '_');
    } else if (*p) {
        p++;
    }
    return (Token){start, p};
}

static bool Is(Token t, const char* text) {
    size_t len = (size_t)(t.end - t.start);
    return len == strlen(text) && memcmp(t.start, text, len) == 0;
}

/* The source has already passed the Lua compiler. Skip balanced expressions
   and function bodies so only actual top-level field separators are examined. */
static bool OpensGroup(Token t) {
    return Is(t, "{") || Is(t, "(") || Is(t, "[") || Is(t, "function") ||
           Is(t, "if") || Is(t, "do") || Is(t, "repeat");
}

static Token GroupEnd(Token t) {
    if (!OpensGroup(t))
        return t;
    size_t depth = 1;
    while (depth) {
        t = NextToken(t.end);
        if (t.start == t.end)
            break;
        if (OpensGroup(t))
            depth++;
        else if (Is(t, "}") || Is(t, ")") || Is(t, "]") || Is(t, "end") || Is(t, "until"))
            depth--;
    }
    return t;
}

static Token ConfigTable(const char* source) {
    /* Accept a returned literal, a returned variable, or the global config. */
    Token name = NextToken("config");
    Token none = {source, source};
    for (Token t = NextToken(source); t.start != t.end; t = NextToken(GroupEnd(t).end)) {
        if (Is(t, "return")) {
            Token value = NextToken(t.end);
            Token tail = NextToken(GroupEnd(value).end);
            if (Is(tail, ";"))
                tail = NextToken(tail.end);
            if (tail.start != tail.end)
                return none;
            if (Is(value, "{"))
                return value;
            name = value;
            break;
        }
    }

    Token found = none;
    Token prev = none;
    for (Token t = NextToken(source); t.start != t.end; t = NextToken(GroupEnd(t).end)) {
        size_t len = (size_t)(t.end - t.start);
        if (!Is(prev, ".") && len == (size_t)(name.end - name.start) && !memcmp(t.start, name.start, len)) {
            Token equals = NextToken(t.end);
            if (Is(equals, "=")) {
                Token value = NextToken(equals.end);
                if (found.start != found.end || !Is(value, "{"))
                    return none;
                found = value;
            }
        }
        prev = t;
    }
    return found;
}

bool Showcase_FindBlurTable(const char* source, const char** begin, const char** end) {
    lua_State* L = luaL_newstate();
    if (!L)
        return false;
    bool valid = luaL_loadbufferx(L, source, strlen(source), "compositor.lua", "t") == LUA_OK;
    lua_close(L);
    if (!valid)
        return false;

    Token root = ConfigTable(source);
    if (root.start == root.end)
        return false;

    *begin = *end = root.end;
    Token t = NextToken(root.end);
    while (t.start != t.end && !Is(t, "}")) {
        bool blurKey = Is(t, "blur");
        Token equals = NextToken(t.end);
        if (Is(t, "[")) {
            Token key = equals;
            Token close = NextToken(key.end);
            blurKey = (Is(key, "'blur'") || Is(key, "\"blur\"")) && Is(close, "]");
            equals = NextToken(close.end);
        }
        if (blurKey && Is(equals, "=")) {
            Token value = NextToken(equals.end);
            if (!Is(value, "{") || *begin != *end)
                return false;
            /* Keep the original separator, trailing comment and any following fields. */
            Token close = GroupEnd(value);
            if (close.start == close.end)
                return false;
            *begin = value.start;
            *end = close.end;
            t = NextToken(close.end);
            if (!Is(t, "}") && !Is(t, ",") && !Is(t, ";"))
                return false;
        } else {
            while (t.start != t.end && !Is(t, "}") && !Is(t, ",") && !Is(t, ";"))
                t = NextToken(GroupEnd(t).end);
        }
        if (!Is(t, "}"))
            t = NextToken(t.end);
    }
    return Is(t, "}");
}

bool Showcase_CheckLuaFile(const char* path) {
    lua_State* L = luaL_newstate();
    if (!L)
        return false;
    bool valid = luaL_loadfilex(L, path, "t") == LUA_OK;
    lua_close(L);
    return valid;
}
