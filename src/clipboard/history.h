#ifndef XDE_CLIPBOARD_HISTORY_H
#define XDE_CLIPBOARD_HISTORY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define CLIPBOARD_MAX_ITEMS 30
#define CLIPBOARD_MAX_TOTAL_BYTES (64U * 1024U * 1024U)
#define CLIPBOARD_MAX_ITEM_BYTES (16U * 1024U * 1024U)
#define CLIPBOARD_PREVIEW_MAX_BYTES 320

typedef enum {
    CLIP_ITEM_TEXT = 0,
    CLIP_ITEM_IMAGE = 1,
} ClipboardItemKind;

typedef void (*ClipboardEvictFn)(void* uiHandle, void* userData);

typedef struct {
    ClipboardItemKind kind;
    uint64_t hash;
    uint64_t id;
    uint8_t* data;
    size_t size;
    char preview[CLIPBOARD_PREVIEW_MAX_BYTES];
    int imgWidth;
    int imgHeight;
    void* uiHandle;
} ClipboardItem;

typedef struct {
    ClipboardItem items[CLIPBOARD_MAX_ITEMS];
    int count;
    size_t totalBytes;
    uint64_t nextId;
    uint64_t revision;
    ClipboardEvictFn evictCb;
    void* evictUserData;
} ClipboardHistory;

void ClipboardHistory_Init(ClipboardHistory* h, ClipboardEvictFn evictCb, void* evictUserData);
void ClipboardHistory_Free(ClipboardHistory* h);

bool ClipboardHistory_PushText(ClipboardHistory* h, const char* utf8, size_t len);
bool ClipboardHistory_PushImage(ClipboardHistory* h, const uint8_t* pngData, size_t len);
bool ClipboardHistory_Promote(ClipboardHistory* h, int index);
bool ClipboardHistory_Remove(ClipboardHistory* h, int index);
void ClipboardHistory_Clear(ClipboardHistory* h);

void ClipboardHistory_FormatPreview(const char* utf8, size_t len, char* out, size_t outSize);
bool ClipboardHistory_ParsePngSize(const uint8_t* data, size_t len, int* outW, int* outH);

#endif
