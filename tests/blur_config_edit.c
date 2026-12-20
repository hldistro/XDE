#include "blur_showcase/config_edit.h"

#include <stdio.h>
#include <string.h>

static bool CheckRange(const char* source, const char* prefix, const char* suffix) {
    const char *begin, *end;
    if (!Showcase_FindBlurTable(source, &begin, &end))
        return prefix == NULL;
    return prefix && (size_t)(begin - source) == strlen(prefix) &&
           !strncmp(source, prefix, strlen(prefix)) && !strcmp(end, suffix);
}

int main(void) {
    const char* prefix = "local config = { nested = {blur = {}}, ['blur'] = ";
    const char* suffix = "; fps = 75 }\nreturn config";
    char source[512];
    snprintf(source, sizeof(source), "%s%s%s", prefix,
             "{ -- {\n text = [==[ } \" { ]==], inner = {1}, --[=[ } ]=]\n}", suffix);
    if (!CheckRange(source, prefix, suffix) ||
        !CheckRange("return { note='blur = {', f=function() return {blur={}} end }",
                    "return {", " note='blur = {', f=function() return {blur={}} end }") ||
        !CheckRange("config={blur={}}", "config={blur=", "}") ||
        !CheckRange("local blur = 'other'; return {[blur] = {}}",
                    "local blur = 'other'; return {", "[blur] = {}}") ||
        !CheckRange("return {blur = make_blur()}", NULL, NULL) ||
        !CheckRange("return {blur = {}, blur = {}}", NULL, NULL) ||
        !CheckRange("return {blur = {", NULL, NULL)) {
        fprintf(stderr, "Unexpected Lua edit range\n");
        return 1;
    }
    return 0;
}
