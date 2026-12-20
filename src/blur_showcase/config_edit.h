#ifndef SHOWCASE_CONFIG_EDIT_H
#define SHOWCASE_CONFIG_EDIT_H

#include <stdbool.h>

/* Locate the literal in a syntactically valid config. An empty range marks an insertion point. */
bool Showcase_FindBlurTable(const char* source, const char** begin, const char** end);
bool Showcase_CheckLuaFile(const char* path);

#endif
