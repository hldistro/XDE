#ifndef XDE_CLIPBOARD_X11_H
#define XDE_CLIPBOARD_X11_H

#include "history.h"

#include <X11/Xlib.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef void (*XdeClipTextFn)(const char* utf8, size_t len, void* userData);
typedef void (*XdeClipImageFn)(const uint8_t* png, size_t len, void* userData);
typedef void (*XdeClipOwnerLostFn)(void* userData);

typedef struct XdeClipCtx XdeClipCtx;

XdeClipCtx* XdeClip_Create(XdeClipTextFn onText, XdeClipImageFn onImage, XdeClipOwnerLostFn onOwnerLost,
                           void* userData);
void XdeClip_Destroy(XdeClipCtx* ctx);

int XdeClip_GetFd(const XdeClipCtx* ctx);
void XdeClip_ProcessEvents(XdeClipCtx* ctx);

/* Copy item bytes into the owned selection buffer and claim CLIPBOARD. */
bool XdeClip_ClaimItem(XdeClipCtx* ctx, const ClipboardItem* item);

/* Returns true if an INCR read or write transfer is active (caller should poll with timeout). */
bool XdeClip_HasActiveTransfer(const XdeClipCtx* ctx);

/* Seed history from the current clipboard owner once at startup (if any). */
void XdeClip_RequestCurrent(XdeClipCtx* ctx);

/* Capture the currently active/focused window (excluding excludeWin and internal daemon window). */
Window XdeClip_GetActiveWindow(XdeClipCtx* ctx, Window excludeWin);

/* Return input focus to targetWin via _NET_ACTIVE_WINDOW and XSetInputFocus. */
void XdeClip_RestoreFocus(XdeClipCtx* ctx, Window targetWin);

/* Send Ctrl+V (or Ctrl+Shift+V for terminals) to targetWin via XTest. */
bool XdeClip_SendPaste(XdeClipCtx* ctx, Window targetWin);

#endif
