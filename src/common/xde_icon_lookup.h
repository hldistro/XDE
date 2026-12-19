#ifndef XDE_ICON_LOOKUP_H
#define XDE_ICON_LOOKUP_H

#include <stdbool.h>
#include <stddef.h>

typedef struct XdeDesktopIconIndex XdeDesktopIconIndex;

XdeDesktopIconIndex* XdeIconLookup_CreateIndex(void);
void XdeIconLookup_DestroyIndex(XdeDesktopIconIndex* index);

bool XdeIconLookup_FindFile(XdeDesktopIconIndex* index, const char* resClass, const char* resName, const char* gtkAppId,
                            bool allowXpm, char* outPath, size_t outSize);

bool XdeIconLookup_FindAppInfo(XdeDesktopIconIndex* index, const char* resClass, const char* resName,
                               const char* gtkAppId, char* outName, size_t outNameSize, char* outExec,
                               size_t outExecSize);

#endif
