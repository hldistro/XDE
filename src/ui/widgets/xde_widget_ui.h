#ifndef XDE_WIDGET_UI_H
#define XDE_WIDGET_UI_H

#include "../../common/xde_icon_lookup.h"
#include "clay.h"
#include "slider/slider.h"
#include "switch/switch.h"
#include "ui_common.h"
#include <SDL3/SDL.h>
#include <SDL3_ttf/SDL_ttf.h>
#include <cjson/cJSON.h>
#include <stdbool.h>
#include <stdint.h>

#define XDE_WIDGET_MAX_NODES 64
#define XDE_WIDGET_MAX_CHILDREN 16
#define XDE_WIDGET_MAX_CONTROLS 24
#define XDE_WIDGET_ICON_CACHE_MAX 128
#define XDE_WIDGET_MAX_FONTS 32
#define XDE_WIDGET_MAX_LYRICS 256
#define XDE_WIDGET_LYRIC_VISIBLE 9

typedef enum {
    XDE_WNODE_NONE = 0,
    XDE_WNODE_COLUMN,
    XDE_WNODE_ROW,
    XDE_WNODE_BOX,
    XDE_WNODE_TEXT,
    XDE_WNODE_ICON,
    XDE_WNODE_BUTTON,
    XDE_WNODE_SWITCH,
    XDE_WNODE_SLIDER,
    XDE_WNODE_PROGRESS,
    XDE_WNODE_SPACER,
    XDE_WNODE_LYRICS
} XdeWidgetNodeType;

typedef enum {
    XDE_WSIZE_FIT = 0,
    XDE_WSIZE_GROW,
    XDE_WSIZE_FIXED
} XdeWidgetSizeMode;

typedef enum {
    XDE_WTRANS_NONE = 0,
    XDE_WTRANS_FADE,
    XDE_WTRANS_SLIDE
} XdeWidgetTransition;

typedef struct {
    XdeWidgetNodeType type;
    char id[48];
    bool visible;
    bool clickable;
    bool clip;
    bool animate;

    int childIndices[XDE_WIDGET_MAX_CHILDREN];
    int childCount;

    XdeWidgetSizeMode widthMode;
    XdeWidgetSizeMode heightMode;
    float widthVal;
    float heightVal;
    float maxWidth;
    float maxHeight;
    float gap;
    uint16_t padL, padR, padT, padB;
    int alignX;
    int alignY;

    char bgSpec[32];
    bool hasBg;
    char colorSpec[32];
    bool hasColor;
    char mutedColorSpec[32];
    bool hasMutedColor;
    char borderSpec[32];
    bool hasBorder;
    float radius;
    bool hasRadius;
    bool muted;

    char text[512];
    float fontSize;
    float mutedFontSize;
    bool bold;
    bool wrapWords;
    bool ellipsis;
    int maxLines;
    int textAlign;
    char fontFamily[64];
    char fontWeight[24];
    XdeWidgetTransition transition;

    char iconName[256];
    float iconSize;
    bool tintIcon;

    bool checked;
    double value;
    double minVal;
    double maxVal;
} XdeWidgetNode;

typedef struct {
    char id[48];
    SwitchState sw;
    SliderState sl;
    float hoverAnim;
    bool pressed;

    bool textInit;
    char curText[512];
    char prevText[512];
    float textAnim;

    bool bgInit;
    Clay_Color curBg;
    bool borderInit;
    Clay_Color curBorder;
    bool colorInit;
    Clay_Color curColor;
    bool progInit;
    float curProg;
    bool colorAnimating;
    bool lyricsInit;
    float lyricsScrollIdx;
} XdeWidgetControlState;

typedef struct {
    XdeWidgetNode nodes[XDE_WIDGET_MAX_NODES];
    int nodeCount;
    int rootIdx;
    XdeWidgetControlState controls[XDE_WIDGET_MAX_CONTROLS];
    int controlCount;
    char renderTextBuf[XDE_WIDGET_MAX_NODES][512];
    char prevRenderTextBuf[XDE_WIDGET_MAX_NODES][512];
    char lyricsLines[XDE_WIDGET_MAX_LYRICS][192];
    int lyricsCount;
    int lyricsActive;
    char lyricsRenderBuf[XDE_WIDGET_LYRIC_VISIBLE][256];
} XdeWidgetTree;

typedef struct {
    char key[320];
    SDL_Texture* tex;
    int w;
    int h;
} XdeWidgetIconCacheEntry;

typedef struct {
    char key[128];
    bool used;
    bool owned;
} XdeWidgetFontSlot;

typedef struct {
    SDL_Renderer* renderer;
    XdeDesktopIconIndex* appIndex;
    XdeWidgetIconCacheEntry icons[XDE_WIDGET_ICON_CACHE_MAX];
    int iconCount;
    TTF_Font* fonts[XDE_WIDGET_MAX_FONTS];
    XdeWidgetFontSlot fontMeta[XDE_WIDGET_MAX_FONTS];
    bool needsRelayout;
} XdeWidgetUiContext;

typedef void (*XdeWidgetEventFn)(const char* widgetId, const char* eventName, const char* controlId, bool hasValue,
                                 double value, bool isBool, void* userdata);

XdeWidgetUiContext* XdeWidgetUi_CreateContext(SDL_Renderer* renderer);
void XdeWidgetUi_InitFonts(XdeWidgetUiContext* ctx, TTF_Font* regularFont, TTF_Font* boldFont);
TTF_Font** XdeWidgetUi_GetFonts(XdeWidgetUiContext* ctx);
void XdeWidgetUi_DestroyContext(XdeWidgetUiContext* ctx);

void XdeWidgetTree_Init(XdeWidgetTree* tree);
bool XdeWidgetTree_LoadFromJson(XdeWidgetTree* tree, const cJSON* rootJson, bool defaultWrap);
bool XdeWidgetTree_ApplyPatch(XdeWidgetTree* tree, const cJSON* patchArray);

bool XdeWidgetUi_RenderTree(XdeWidgetUiContext* ctx, XdeWidgetTree* tree, const char* widgetId, uint32_t salt,
                            float availW, UiMouseState mouse, bool compactPanelMode, bool* outChildInteracted,
                            XdeWidgetEventFn onEvent, void* userdata);
bool XdeWidgetUi_IsAnimating(const XdeWidgetTree* tree);

#endif
