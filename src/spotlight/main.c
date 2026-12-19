#define _POSIX_C_SOURCE 200809L
#define CLAY_IMPLEMENTATION
#include "../ui/asset_path.h"
#include "apps.h"
#include "clay.h"
#include "common/xde_ipc.h"
#include "ui/fonts.h"
#include "ui/svg_icon.h"
#include "ui/widgets/ui_common.h"

#include <SDL3/SDL.h>
#include <SDL3_ttf/SDL_ttf.h>
#include <X11/Xlib.h>
#include <libgen.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "clay_renderer_SDL3.c"

#define SPOTLIGHT_WIDTH 640
#define SPOTLIGHT_SEARCH_H 64
#define SPOTLIGHT_ROW_H 52
#define SPOTLIGHT_LIST_PAD 8
#define SPOTLIGHT_QUERY_MAX 256

static volatile sig_atomic_t g_quitSignal = 0;

static void HandleSignal(int sig) {
    (void)sig;
    g_quitSignal = 1;
}

static void Spotlight_OnIpcState(const XdeSettingsState* state, void* userdata) {
    float* targetTheme = (float*)userdata;
    if (!targetTheme || !state)
        return;
    *targetTheme = state->darkTheme ? 1.0f : 0.0f;
}

static void HandleClayErrors(Clay_ErrorData errorData) {
    fprintf(stderr, "xde-spotlight Clay error: %s\n", errorData.errorText.chars);
}

static inline Clay_Dimensions Spotlight_MeasureText(Clay_StringSlice text, Clay_TextElementConfig* config,
                                                    void* userData) {
    TTF_Font** fonts = userData;
    TTF_Font* font = fonts ? fonts[config->fontId] : NULL;
    int width = 0, height = 0;
    if (!font) {
        return (Clay_Dimensions){0, 0};
    }
    TTF_SetFontSize(font, config->fontSize);
    TTF_GetStringSize(font, text.chars, text.length, &width, &height);
    return (Clay_Dimensions){(float)width, (float)height};
}

static Clay_String DynStr(const char* s) {
    return (Clay_String){.isStaticallyAllocated = false, .length = (int32_t)strlen(s), .chars = s};
}

static void FocusX11Window(SDL_Window* win) {
    if (!win) {
        return;
    }
    SDL_PropertiesID props = SDL_GetWindowProperties(win);
    Display* dpy = (Display*)SDL_GetPointerProperty(props, SDL_PROP_WINDOW_X11_DISPLAY_POINTER, NULL);
    Window xwin = (Window)SDL_GetNumberProperty(props, SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0);
    if (dpy && xwin) {
        XSetInputFocus(dpy, xwin, RevertToParent, CurrentTime);
        XRaiseWindow(dpy, xwin);
        XFlush(dpy);
    }
}

static void Utf8Backspace(char* buf, size_t* len) {
    if (*len == 0) {
        return;
    }
    size_t i = *len - 1;
    while (i > 0 && ((unsigned char)buf[i] & 0xC0u) == 0x80u) {
        i--;
    }
    *len = i;
    buf[*len] = '\0';
}

static void Utf8DeleteWord(char* buf, size_t* len) {
    while (*len > 0 && buf[*len - 1] == ' ') {
        (*len)--;
    }
    while (*len > 0 && buf[*len - 1] != ' ') {
        Utf8Backspace(buf, len);
    }
    buf[*len] = '\0';
}

static void Utf8Append(char* buf, size_t* len, size_t maxSize, const char* text) {
    if (!text) {
        return;
    }
    size_t add = strlen(text);
    if (*len + add >= maxSize) {
        return;
    }
    memcpy(buf + *len, text, add);
    *len += add;
    buf[*len] = '\0';
}

/*
 * Spotlight application entry point: launcher/search UI.
 * Initializes SDL, loads the app catalog, creates an overlay window,
 * and runs a render loop handling text input, navigation, and launching.
 */
int main(void) {
    signal(SIGTERM, HandleSignal);
    signal(SIGINT, HandleSignal);

    if (!SDL_Init(SDL_INIT_VIDEO)) {
        fprintf(stderr, "xde-spotlight: SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }
    if (!TTF_Init()) {
        fprintf(stderr, "xde-spotlight: TTF_Init failed: %s\n", SDL_GetError());
        SDL_Quit();
        return 1;
    }

    SpotlightCatalog catalog;
    Spotlight_LoadCatalog(&catalog);

    SDL_WindowFlags flags = SDL_WINDOW_BORDERLESS | SDL_WINDOW_ALWAYS_ON_TOP | SDL_WINDOW_UTILITY | SDL_WINDOW_HIDDEN;
    SDL_Window* window = NULL;
    Clay_SDL3RendererData rendererData = {0};
    if (!SDL_CreateWindowAndRenderer("Spotlight", SPOTLIGHT_WIDTH, SPOTLIGHT_SEARCH_H, flags, &window,
                                     &rendererData.renderer)) {
        fprintf(stderr, "xde-spotlight: failed to create window: %s\n", SDL_GetError());
        Spotlight_FreeCatalog(&catalog);
        TTF_Quit();
        SDL_Quit();
        return 1;
    }
    SDL_SetRenderVSync(rendererData.renderer, 1);

    
    SDL_DisplayID primary = SDL_GetPrimaryDisplay();
    SDL_Rect bounds = {0, 0, 1920, 1080};
    if (primary) {
        SDL_GetDisplayUsableBounds(primary, &bounds);
    }
    int posX = bounds.x + (bounds.w - SPOTLIGHT_WIDTH) / 2;
    int posY = bounds.y + bounds.h / 5;
    SDL_SetWindowPosition(window, posX, posY);

    rendererData.textEngine = TTF_CreateRendererTextEngine(rendererData.renderer);
    rendererData.fonts = SDL_calloc(FONT_COUNT, sizeof(TTF_Font*));
    char fontPath[768];
    Ui_ResolveAssetPath("assets/fonts/GoogleSans-Regular.ttf", fontPath, sizeof(fontPath));
    rendererData.fonts[FONT_ID_GOOGLE_SANS] = TTF_OpenFont(fontPath, 18.0f);
    if (rendererData.fonts[FONT_ID_GOOGLE_SANS]) {
        TTF_SetFontHinting(rendererData.fonts[FONT_ID_GOOGLE_SANS], TTF_HINTING_LIGHT);
    }

    char searchSvgPath[768];
    Ui_ResolveAssetPath("assets/svg/spotlight/search.svg", searchSvgPath, sizeof(searchSvgPath));
    SDL_Texture* searchIcon = Ui_LoadWhiteSvgTexture(rendererData.renderer, searchSvgPath, 18, 18);

    uint64_t clayMemSize = Clay_MinMemorySize();
    void* clayMem = malloc(clayMemSize);
    Clay_Arena arena = Clay_CreateArenaWithCapacityAndMemory(clayMemSize, clayMem);
    Clay_Initialize(arena, (Clay_Dimensions){(float)SPOTLIGHT_WIDTH, (float)SPOTLIGHT_SEARCH_H},
                    (Clay_ErrorHandler){HandleClayErrors});
    Clay_SetMeasureTextFunction(Spotlight_MeasureText, rendererData.fonts);

    SDL_ShowWindow(window);
    SDL_RaiseWindow(window);
    SDL_StartTextInput(window);
    FocusX11Window(window);

    char query[SPOTLIGHT_QUERY_MAX] = {0};
    size_t queryLen = 0;
    bool showAllWhenEmpty = false;
    SpotlightResult results[SPOTLIGHT_MAX_RESULTS];
    int resultCount = 0;
    int selectedIdx = 0;
    int currentWinH = SPOTLIGHT_SEARCH_H;
    bool rowPressed[SPOTLIGHT_MAX_RESULTS] = {0};
    float rowHover[SPOTLIGHT_MAX_RESULTS] = {0};
    float rowActive[SPOTLIGHT_MAX_RESULTS] = {0};
    bool everFocused = false;
    bool running = true;
    XdeSettingsState spotState;
    XdeIpc_LoadState(&spotState);
    XdeIpcClient ipc;
    XdeIpcClient_Init(&ipc);
    XdeIpcClient_EnsureConnected(&ipc);
    float targetTheme = spotState.darkTheme ? 1.0f : 0.0f;
    float currentTheme = targetTheme;

    uint64_t frameIntervalNS = Ui_GetFrameIntervalNS();
    uint64_t startTicks = SDL_GetTicksNS();
    uint64_t lastTicks = startTicks;
    uint64_t typeResetTicks = startTicks;
    bool prevCaretVisible = true;
    uint64_t spotAnimUntilNS = startTicks + 200000000ULL;

    while (running && !g_quitSignal) {
        XdeIpcClient_Poll(&ipc, Spotlight_OnIpcState, NULL, &targetTheme);
        bool themeAnim = SDL_fabsf(currentTheme - targetTheme) > 0.001f;
        bool rowAnim = false;
        for (int i = 0; i < resultCount; i++) {
            if ((rowHover[i] > 0.001f && rowHover[i] < 0.999f) ||
                (rowActive[i] > 0.001f && rowActive[i] < 0.999f)) {
                rowAnim = true;
                break;
            }
        }

        SDL_Event ev;
        bool hadEvent = false;
        uint64_t pollNow = SDL_GetTicksNS();
        if (pollNow >= spotAnimUntilNS && !themeAnim && !rowAnim) {
            uint64_t elapsedCaretMs = (pollNow - typeResetTicks) / 1000000ULL;
            int waitMs = (int)(500 - (elapsedCaretMs % 500));
            if (waitMs > 150)
                waitMs = 150;
            if (waitMs < 16)
                waitMs = 16;
            if (SDL_WaitEventTimeout(&ev, waitMs)) {
                hadEvent = true;
            }
        }

        XdeIpcClient_Poll(&ipc, Spotlight_OnIpcState, NULL, &targetTheme);

        uint64_t now = SDL_GetTicksNS();
        float dt = (float)(now - lastTicks) / 1e9f;
        lastTicks = now;

        currentTheme = Ui_Damp(currentTheme, targetTheme, 12.0f, dt);
        float theme = currentTheme;

        UiMouseState mouse = {.deltaTime = dt, .theme = theme};
        bool queryChanged = false;
        bool launchSelected = false;

        if (hadEvent || SDL_PollEvent(&ev)) {
            hadEvent = true;
            do {
                if (ev.type == SDL_EVENT_QUIT || ev.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) {
                    running = false;
                } else if (ev.type == SDL_EVENT_WINDOW_EXPOSED && !everFocused) {
                    FocusX11Window(window);
                } else if (ev.type == SDL_EVENT_WINDOW_FOCUS_GAINED) {
                    everFocused = true;
                } else if (ev.type == SDL_EVENT_WINDOW_FOCUS_LOST && everFocused) {
                    running = false;
                } else if (ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN && ev.button.button == SDL_BUTTON_LEFT) {
                    mouse.pressed = true;
                } else if (ev.type == SDL_EVENT_MOUSE_BUTTON_UP && ev.button.button == SDL_BUTTON_LEFT) {
                    mouse.released = true;
                } else if (ev.type == SDL_EVENT_TEXT_INPUT) {
                    Utf8Append(query, &queryLen, sizeof(query), ev.text.text);
                    queryChanged = true;
                    typeResetTicks = now;
                } else if (ev.type == SDL_EVENT_KEY_DOWN) {
                    SDL_Keycode key = ev.key.key;
                    if (key == SDLK_ESCAPE) {
                        running = false;
                    } else if (key == SDLK_BACKSPACE) {
                        if (ev.key.mod & SDL_KMOD_CTRL) {
                            Utf8DeleteWord(query, &queryLen);
                        } else {
                            Utf8Backspace(query, &queryLen);
                        }
                        queryChanged = true;
                        typeResetTicks = now;
                    } else if (key == SDLK_DOWN || (key == SDLK_TAB && !(ev.key.mod & SDL_KMOD_SHIFT))) {
                        if (queryLen == 0 && !showAllWhenEmpty) {
                            showAllWhenEmpty = true;
                            queryChanged = true;
                        } else if (resultCount > 0) {
                            selectedIdx = (selectedIdx + 1) % resultCount;
                        }
                    } else if (key == SDLK_UP || (key == SDLK_TAB && (ev.key.mod & SDL_KMOD_SHIFT))) {
                        if (resultCount > 0) {
                            selectedIdx = (selectedIdx - 1 + resultCount) % resultCount;
                        }
                    } else if (key == SDLK_RETURN || key == SDLK_KP_ENTER) {
                        if (resultCount > 0) {
                            launchSelected = true;
                        }
                    }
                }
            } while (SDL_PollEvent(&ev));
            spotAnimUntilNS = now + 260000000ULL;
        }

        bool caretVisible = (((now - typeResetTicks) / 500000000ULL) % 2ULL) == 0ULL;
        bool caretToggled = (caretVisible != prevCaretVisible);
        if (caretToggled) {
            prevCaretVisible = caretVisible;
        }

        themeAnim = SDL_fabsf(currentTheme - targetTheme) > 0.001f;
        if (now >= spotAnimUntilNS && !queryChanged && !launchSelected && !hadEvent && !caretToggled && !themeAnim &&
            !rowAnim) {
            continue;
        }

        if (queryChanged) {
            resultCount = Spotlight_Query(&catalog, query, showAllWhenEmpty, results, SPOTLIGHT_MAX_RESULTS);
            selectedIdx = 0;
            memset(rowPressed, 0, sizeof(rowPressed));
            memset(rowHover, 0, sizeof(rowHover));
            memset(rowActive, 0, sizeof(rowActive));
            rowActive[0] = 1.0f;
        }

        bool showEmptyHint = (queryLen > 0 && resultCount == 0);
        int targetH = SPOTLIGHT_SEARCH_H;
        if (resultCount > 0) {
            targetH = SPOTLIGHT_SEARCH_H + 1 + SPOTLIGHT_LIST_PAD * 2 + resultCount * SPOTLIGHT_ROW_H;
        } else if (showEmptyHint) {
            targetH = SPOTLIGHT_SEARCH_H + 1 + SPOTLIGHT_LIST_PAD * 2 + SPOTLIGHT_ROW_H;
        }

        if (targetH != currentWinH) {
            currentWinH = targetH;
            SDL_SetWindowSize(window, SPOTLIGHT_WIDTH, currentWinH);
            SDL_SyncWindow(window);
            Clay_SetLayoutDimensions((Clay_Dimensions){(float)SPOTLIGHT_WIDTH, (float)currentWinH});
        }

        float mx = 0.0f, my = 0.0f;
        SDL_MouseButtonFlags mbtn = SDL_GetMouseState(&mx, &my);
        mouse.x = mx;
        mouse.y = my;
        mouse.down = (mbtn & SDL_BUTTON_LMASK) != 0;
        Clay_SetPointerState((Clay_Vector2){mx, my}, mouse.down);
        Clay_UpdateScrollContainers(true, (Clay_Vector2){0, 0}, Ui_ClampDt(dt));

        Clay_Color bg = Ui_LerpColor((Clay_Color){246, 246, 249, 255}, UI_DARK(SURFACE), theme);
        Clay_Color border = Ui_LerpColor((Clay_Color){184, 184, 194, 255}, UI_DARK(BORDER), theme);
        Clay_Color divider = Ui_LerpColor((Clay_Color){220, 220, 228, 255}, UI_DARK(BORDER), theme);
        Clay_Color textCol = Ui_LerpColor((Clay_Color){24, 24, 30, 255}, UI_DARK(TEXT), theme);
        Clay_Color mutedCol = Ui_LerpColor((Clay_Color){110, 110, 124, 255}, UI_DARK(MUTED), theme);
        Clay_Color selBg = Ui_LerpColor((Clay_Color){0, 122, 255, 255}, UI_DARK(ACCENT), theme);
        Clay_Color selText = Ui_LerpColor((Clay_Color){255, 255, 255, 255}, UI_DARK(ON_ACCENT), theme);
        Clay_Color selSubCol = Ui_LerpColor((Clay_Color){224, 240, 255, 255}, UI_DARK(ON_ACCENT), theme);
        Clay_Color selBadgeBg = Ui_LerpColor((Clay_Color){0, 94, 196, 255}, UI_DARK(SURFACE), theme);
        Clay_Color hoverBg = Ui_LerpColor((Clay_Color){234, 234, 242, 255}, UI_DARK(SELECTION), theme);
        Clay_Color badgeBg = Ui_LerpColor((Clay_Color){228, 228, 236, 255}, UI_DARK(RAISED), theme);
        Clay_Color caretCol = Ui_LerpColor((Clay_Color){0, 122, 255, 255}, Ui_DarkInk(UI_DARK(ACCENT)), theme);

        if (searchIcon) {
            SDL_SetTextureColorMod(searchIcon, (Uint8)mutedCol.r, (Uint8)mutedCol.g, (Uint8)mutedCol.b);
        }

        Clay_BeginLayout();

        CLAY(CLAY_ID("SpotlightRoot"),
             {.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM},
              .backgroundColor = bg,
              .border = {.width = {.left = 1, .right = 1, .top = 1, .bottom = 1}, .color = border}}) {
            
            CLAY(CLAY_ID("SpotlightSearchRow"),
                 {.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(SPOTLIGHT_SEARCH_H)},
                             .padding = {.left = 20, .right = 20},
                             .childGap = 14,
                             .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
                if (searchIcon) {
                    CLAY(CLAY_ID("SpotlightSearchIcon"),
                         {.layout = {.sizing = {CLAY_SIZING_FIXED(18), CLAY_SIZING_FIXED(18)}},
                          .image = {.imageData = searchIcon}}) {
                    }
                }

                CLAY(CLAY_ID("SpotlightInputWrap"), {.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)},
                                                                .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
                                                                .childGap = 2}}) {
                    if (queryLen > 0) {
                        CLAY_TEXT(
                            DynStr(query),
                            CLAY_TEXT_CONFIG({.fontId = FONT_ID_GOOGLE_SANS, .fontSize = 20, .textColor = textCol}));
                        if (caretVisible) {
                            CLAY(CLAY_ID("SpotlightCaret"),
                                 {.layout = {.sizing = {CLAY_SIZING_FIXED(2), CLAY_SIZING_FIXED(24)}},
                                  .backgroundColor = caretCol}) {
                            }
                        }
                    } else {
                        if (caretVisible) {
                            CLAY(CLAY_ID("SpotlightCaretEmpty"),
                                 {.layout = {.sizing = {CLAY_SIZING_FIXED(2), CLAY_SIZING_FIXED(24)}},
                                  .backgroundColor = caretCol}) {
                            }
                        }
                        CLAY_TEXT(
                            CLAY_STRING("Search apps, commands, or = math..."),
                            CLAY_TEXT_CONFIG({.fontId = FONT_ID_GOOGLE_SANS, .fontSize = 18, .textColor = mutedCol}));
                    }
                }
            }

            if (resultCount > 0 || showEmptyHint) {
                CLAY(CLAY_ID("SpotlightDivider"),
                     {.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(1)}}, .backgroundColor = divider}) {
                }

                CLAY(CLAY_ID("SpotlightResults"),
                     {.layout = {
                          .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)},
                          .padding = {.left = 8, .right = 8, .top = SPOTLIGHT_LIST_PAD, .bottom = SPOTLIGHT_LIST_PAD},
                          .layoutDirection = CLAY_TOP_TO_BOTTOM}}) {
                    if (showEmptyHint) {
                        CLAY(CLAY_ID("SpotlightNoResults"),
                             {.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(SPOTLIGHT_ROW_H)},
                                         .padding = {.left = 14, .right = 14},
                                         .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
                            CLAY_TEXT(CLAY_STRING("No matching applications or commands"),
                                      CLAY_TEXT_CONFIG(
                                          {.fontId = FONT_ID_GOOGLE_SANS, .fontSize = 14, .textColor = mutedCol}));
                        }
                    } else {
                        for (int i = 0; i < resultCount; i++) {
                            Clay_ElementId rowId = CLAY_IDI("SpotlightRow", i);
                            bool hovered = Clay_PointerOver(rowId);
                            if (hovered && mouse.pressed) {
                                selectedIdx = i;
                            }
                            if (Ui_UpdateClickState(hovered, &rowPressed[i], mouse)) {
                                selectedIdx = i;
                                launchSelected = true;
                            }

                            bool isSel = (i == selectedIdx);
                            rowHover[i] = Ui_Damp(rowHover[i], hovered ? 1.0f : 0.0f, 18.0f, dt);
                            rowActive[i] = Ui_Damp(rowActive[i], isSel ? 1.0f : 0.0f, 20.0f, dt);
                            float rh = rowHover[i];
                            float ra = rowActive[i];
                            Clay_Color restOrHover = {hoverBg.r, hoverBg.g, hoverBg.b, 255.0f * rh};
                            Clay_Color rowBg = Ui_LerpColor(restOrHover, selBg, ra);
                            Clay_Color titleCol = Ui_LerpColor(textCol, selText, ra);
                            Clay_Color subCol = Ui_LerpColor(mutedCol, selSubCol, ra);
                            Clay_Color curBadgeBg = Ui_LerpColor(badgeBg, selBadgeBg, ra);
                            Clay_Color curBadgeTxt = Ui_LerpColor(mutedCol, selText, ra);

                            CLAY(rowId, {.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(SPOTLIGHT_ROW_H)},
                                                    .padding = {.left = 14, .right = 14},
                                                    .childGap = 10,
                                                    .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}},
                                         .backgroundColor = rowBg,
                                         .cornerRadius = CLAY_CORNER_RADIUS(8)}) {
                                CLAY(CLAY_IDI("SpotlightRowText", i), {.layout = {.sizing = {CLAY_SIZING_GROW(0)},
                                                                                  .layoutDirection = CLAY_TOP_TO_BOTTOM,
                                                                                  .childGap = 2}}) {
                                    CLAY_TEXT(DynStr(results[i].title),
                                              CLAY_TEXT_CONFIG(
                                                  {.fontId = FONT_ID_GOOGLE_SANS,
                                                   .fontSize = 15,
                                                   .textColor = titleCol,
                                                   .wrapMode = CLAY_TEXT_WRAP_NONE}));
                                    if (results[i].subtitle[0]) {
                                        CLAY_TEXT(DynStr(results[i].subtitle),
                                                  CLAY_TEXT_CONFIG({.fontId = FONT_ID_GOOGLE_SANS,
                                                                    .fontSize = 12,
                                                                    .textColor = subCol,
                                                                    .wrapMode = CLAY_TEXT_WRAP_NONE}));
                                    }
                                }

                                CLAY(
                                    CLAY_IDI("SpotlightBadge", i),
                                    {.layout = {.padding = {.left = 8, .right = 8, .top = 4, .bottom = 4},
                                                .childAlignment = {.x = CLAY_ALIGN_X_CENTER, .y = CLAY_ALIGN_Y_CENTER}},
                                     .backgroundColor = curBadgeBg,
                                     .cornerRadius = CLAY_CORNER_RADIUS(6)}) {
                                    CLAY_TEXT(DynStr(results[i].badge),
                                              CLAY_TEXT_CONFIG(
                                                  {.fontId = FONT_ID_GOOGLE_SANS,
                                                   .fontSize = 11,
                                                   .textColor = curBadgeTxt}));
                                }
                            }
                        }
                    }
                }
            }
        }

        Clay_RenderCommandArray cmds = Clay_EndLayout(dt);

        SDL_SetRenderDrawColor(rendererData.renderer, (Uint8)bg.r, (Uint8)bg.g, (Uint8)bg.b, (Uint8)bg.a);
        SDL_RenderClear(rendererData.renderer);
        SDL_Clay_RenderClayCommands(&rendererData, &cmds);
        SDL_RenderPresent(rendererData.renderer);
        uint64_t frameElapsedNS = SDL_GetTicksNS() - now;
        if (frameElapsedNS < frameIntervalNS / 2ULL) {
            SDL_DelayNS(frameIntervalNS - frameElapsedNS);
        }

        if (launchSelected && selectedIdx >= 0 && selectedIdx < resultCount) {
            if (results[selectedIdx].kind == SPOTLIGHT_ITEM_CALC) {
                SDL_SetClipboardText(results[selectedIdx].execCmd);
                snprintf(query, sizeof(query), "%s", results[selectedIdx].execCmd);
                queryLen = strlen(query);
                resultCount = Spotlight_Query(&catalog, query, false, results, SPOTLIGHT_MAX_RESULTS);
                selectedIdx = 0;
            } else {
                Spotlight_LaunchResult(&results[selectedIdx]);
                running = false;
            }
        }
    }

    XdeIpcClient_Destroy(&ipc);
    SDL_StopTextInput(window);
    if (searchIcon)
        SDL_DestroyTexture(searchIcon);
    if (rendererData.fonts && rendererData.fonts[FONT_ID_GOOGLE_SANS]) {
        TTF_CloseFont(rendererData.fonts[FONT_ID_GOOGLE_SANS]);
    }
    SDL_free(rendererData.fonts);
    if (rendererData.textEngine)
        TTF_DestroyRendererTextEngine(rendererData.textEngine);
    SDL_DestroyRenderer(rendererData.renderer);
    SDL_DestroyWindow(window);
    free(clayMem);
    Spotlight_FreeCatalog(&catalog);
    TTF_Quit();
    SDL_Quit();
    return 0;
}
