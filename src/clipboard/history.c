#include "history.h"

#include <stdlib.h>
#include <string.h>

static uint64_t HashBytes(const uint8_t* data, size_t len) {
    uint64_t hash = 14695981039346656037ULL;
    for (size_t i = 0; i < len; i++) {
        hash ^= (uint64_t)data[i];
        hash *= 1099511628211ULL;
    }
    return hash;
}

static bool IsBlankByte(unsigned char ch) {
    return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n';
}

static bool IsAllWhitespace(const char* data, size_t len) {
    for (size_t i = 0; i < len; i++) {
        if (!IsBlankByte((unsigned char)data[i])) {
            return false;
        }
    }
    return true;
}

static void ReleaseItem(ClipboardHistory* h, ClipboardItem* item) {
    if (item->uiHandle && h->evictCb) {
        h->evictCb(item->uiHandle, h->evictUserData);
    }
    free(item->data);
    memset(item, 0, sizeof(*item));
}

static uint32_t ReadBe32(const uint8_t* p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

bool ClipboardHistory_ParsePngSize(const uint8_t* data, size_t len, int* outW, int* outH) {
    static const uint8_t pngSig[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    if (!data || len < 24 || memcmp(data, pngSig, sizeof(pngSig)) != 0) {
        return false;
    }
    if (memcmp(data + 12, "IHDR", 4) != 0) {
        return false;
    }
    uint32_t w = ReadBe32(data + 16);
    uint32_t h = ReadBe32(data + 20);
    if (w == 0 || h == 0 || w > 32768U || h > 32768U) {
        return false;
    }
    if (outW) {
        *outW = (int)w;
    }
    if (outH) {
        *outH = (int)h;
    }
    return true;
}

void ClipboardHistory_FormatPreview(const char* utf8, size_t len, char* out, size_t outSize) {
    if (!out || outSize == 0) {
        return;
    }
    out[0] = '\0';
    if (!utf8 || len == 0 || outSize < 5) {
        return;
    }

    size_t start = 0;
    while (start < len && IsBlankByte((unsigned char)utf8[start])) {
        start++;
    }
    size_t end = len;
    while (end > start && IsBlankByte((unsigned char)utf8[end - 1])) {
        end--;
    }

    size_t maxOut = outSize - 4; /* Reserve space for "..." + NUL. */
    size_t outLen = 0;
    int lineCount = 1;
    int consecutiveNl = 0;
    bool truncated = false;

    for (size_t i = start; i < end; i++) {
        unsigned char ch = (unsigned char)utf8[i];
        if (ch == '\0') {
            continue;
        }
        if (ch == '\r') {
            if (i + 1 < end && utf8[i + 1] == '\n') {
                i++;
            }
            ch = '\n';
        }
        if (ch == '\n') {
            consecutiveNl++;
            if (consecutiveNl > 2) {
                continue;
            }
            if (lineCount >= 3) {
                truncated = true;
                break;
            }
            if (outLen >= maxOut) {
                truncated = true;
                break;
            }
            out[outLen++] = '\n';
            lineCount++;
            continue;
        }
        consecutiveNl = 0;
        if (outLen >= maxOut) {
            truncated = true;
            break;
        }
        out[outLen++] = (char)ch;
    }

    /* Do not split a multi-byte UTF-8 sequence at the truncation boundary. */
    if (truncated) {
        while (outLen > 0 && ((unsigned char)out[outLen - 1] & 0xC0U) == 0x80U) {
            outLen--;
        }
        if (outLen > 0) {
            unsigned char lead = (unsigned char)out[outLen - 1];
            size_t need = 1;
            if ((lead & 0xE0U) == 0xC0U) {
                need = 2;
            } else if ((lead & 0xF0U) == 0xE0U) {
                need = 3;
            } else if ((lead & 0xF8U) == 0xF0U) {
                need = 4;
            }
            if (need > 1) {
                outLen--;
            }
        }
        while (outLen > 0 && IsBlankByte((unsigned char)out[outLen - 1])) {
            outLen--;
        }
        if (outLen + 3 < outSize) {
            memcpy(out + outLen, "...", 3);
            outLen += 3;
        }
    } else {
        while (outLen > 0 && IsBlankByte((unsigned char)out[outLen - 1])) {
            outLen--;
        }
    }
    out[outLen] = '\0';
}

void ClipboardHistory_Init(ClipboardHistory* h, ClipboardEvictFn evictCb, void* evictUserData) {
    if (!h) {
        return;
    }
    memset(h, 0, sizeof(*h));
    h->nextId = 1;
    h->evictCb = evictCb;
    h->evictUserData = evictUserData;
}

void ClipboardHistory_Free(ClipboardHistory* h) {
    if (!h) {
        return;
    }
    ClipboardHistory_Clear(h);
}

void ClipboardHistory_Clear(ClipboardHistory* h) {
    if (!h) {
        return;
    }
    for (int i = 0; i < h->count; i++) {
        ReleaseItem(h, &h->items[i]);
    }
    h->count = 0;
    h->totalBytes = 0;
    h->revision++;
}

static int FindDuplicate(const ClipboardHistory* h, ClipboardItemKind kind, uint64_t hash, const uint8_t* data,
                         size_t size) {
    for (int i = 0; i < h->count; i++) {
        const ClipboardItem* it = &h->items[i];
        if (it->kind == kind && it->hash == hash && it->size == size && memcmp(it->data, data, size) == 0) {
            return i;
        }
    }
    return -1;
}

bool ClipboardHistory_Promote(ClipboardHistory* h, int index) {
    if (!h || index < 0 || index >= h->count) {
        return false;
    }
    if (index == 0) {
        return true;
    }
    ClipboardItem chosen = h->items[index];
    memmove(&h->items[1], &h->items[0], (size_t)index * sizeof(ClipboardItem));
    h->items[0] = chosen;
    h->revision++;
    return true;
}

bool ClipboardHistory_Remove(ClipboardHistory* h, int index) {
    if (!h || index < 0 || index >= h->count) {
        return false;
    }
    size_t removedSize = h->items[index].size;
    ReleaseItem(h, &h->items[index]);
    if (index < h->count - 1) {
        memmove(&h->items[index], &h->items[index + 1], (size_t)(h->count - index - 1) * sizeof(ClipboardItem));
        memset(&h->items[h->count - 1], 0, sizeof(ClipboardItem));
    }
    h->count--;
    h->totalBytes = h->totalBytes >= removedSize ? h->totalBytes - removedSize : 0;
    h->revision++;
    return true;
}

static void InsertItemAtFront(ClipboardHistory* h, const ClipboardItem* item) {
    /* Evict oldest entries while full or exceeding memory cap (always allow the newest item). */
    while (h->count > 0 &&
           (h->count >= CLIPBOARD_MAX_ITEMS || h->totalBytes + item->size > CLIPBOARD_MAX_TOTAL_BYTES)) {
        int last = h->count - 1;
        size_t dropped = h->items[last].size;
        ReleaseItem(h, &h->items[last]);
        h->count--;
        h->totalBytes = h->totalBytes >= dropped ? h->totalBytes - dropped : 0;
    }

    if (h->count > 0) {
        memmove(&h->items[1], &h->items[0], (size_t)h->count * sizeof(ClipboardItem));
    }
    h->items[0] = *item;
    h->count++;
    h->totalBytes += item->size;
    h->revision++;
}

bool ClipboardHistory_PushText(ClipboardHistory* h, const char* utf8, size_t len) {
    if (!h || !utf8 || len == 0 || len > CLIPBOARD_MAX_ITEM_BYTES) {
        return false;
    }
    if (IsAllWhitespace(utf8, len)) {
        return false;
    }

    uint64_t hash = HashBytes((const uint8_t*)utf8, len);
    int dup = FindDuplicate(h, CLIP_ITEM_TEXT, hash, (const uint8_t*)utf8, len);
    if (dup >= 0) {
        return ClipboardHistory_Promote(h, dup);
    }

    uint8_t* copy = (uint8_t*)malloc(len + 1);
    if (!copy) {
        return false;
    }
    memcpy(copy, utf8, len);
    copy[len] = '\0';

    ClipboardItem item;
    memset(&item, 0, sizeof(item));
    item.kind = CLIP_ITEM_TEXT;
    item.hash = hash;
    item.id = h->nextId++;
    item.data = copy;
    item.size = len;
    ClipboardHistory_FormatPreview(utf8, len, item.preview, sizeof(item.preview));

    InsertItemAtFront(h, &item);
    return true;
}

bool ClipboardHistory_PushImage(ClipboardHistory* h, const uint8_t* pngData, size_t len) {
    if (!h || !pngData || len == 0 || len > CLIPBOARD_MAX_ITEM_BYTES) {
        return false;
    }
    int w = 0, ht = 0;
    if (!ClipboardHistory_ParsePngSize(pngData, len, &w, &ht)) {
        return false;
    }

    uint64_t hash = HashBytes(pngData, len);
    int dup = FindDuplicate(h, CLIP_ITEM_IMAGE, hash, pngData, len);
    if (dup >= 0) {
        return ClipboardHistory_Promote(h, dup);
    }

    uint8_t* copy = (uint8_t*)malloc(len);
    if (!copy) {
        return false;
    }
    memcpy(copy, pngData, len);

    ClipboardItem item;
    memset(&item, 0, sizeof(item));
    item.kind = CLIP_ITEM_IMAGE;
    item.hash = hash;
    item.id = h->nextId++;
    item.data = copy;
    item.size = len;
    item.imgWidth = w;
    item.imgHeight = ht;

    InsertItemAtFront(h, &item);
    return true;
}
