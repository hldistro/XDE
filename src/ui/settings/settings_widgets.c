#include "settings_common.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define SETTINGS_STR_ARENA_SIZE (128 * 1024)
static char g_strArena[SETTINGS_STR_ARENA_SIZE];
static size_t g_strArenaPos = 0;

void Settings_BeginStringFrame(void) {
    g_strArenaPos = 0;
}

static const char* Settings_ArenaAllocCopy(const char* str, size_t len) {
    if (!str) {
        return "";
    }
    if (len >= SETTINGS_STR_ARENA_SIZE - g_strArenaPos) {
        return "";
    }
    char* dst = g_strArena + g_strArenaPos;
    memcpy(dst, str, len);
    dst[len] = '\0';
    g_strArenaPos += len + 1;
    return dst;
}

Clay_String Settings_DynamicString(const char* str) {
    if (!str) {
        str = "";
    }
    size_t len = strlen(str);
    const char* copy = Settings_ArenaAllocCopy(str, len);
    return (Clay_String){.isStaticallyAllocated = false, .length = copy[0] ? (int32_t)len : 0, .chars = copy};
}

const char* Settings_Fmt(const char* fmt, ...) {
    char tmp[1024];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    if (n < 0) {
        return "";
    }
    size_t len = (size_t)n < sizeof(tmp) ? (size_t)n : sizeof(tmp) - 1;
    return Settings_ArenaAllocCopy(tmp, len);
}

typedef struct {
    Clay_ElementId id;
    Clay_ElementId scroll;
    SettingsTextInput* input;
} SettingsFocusItem;

static SettingsFocusItem g_focusItems[768];
static size_t g_focusCount;
static Clay_ElementId g_focusId;
static Clay_ElementId g_focusScroll;
static SDL_Keycode g_controlKey;
static float g_availableWidth;

void Settings_BeginControls(float availableWidth, SDL_Keycode key) {
    g_focusCount = 0;
    g_focusScroll = (Clay_ElementId){0};
    g_availableWidth = availableWidth;
    g_controlKey = key;
}

void Settings_UseScrollContainer(Clay_ElementId id) {
    g_focusScroll = id;
}

bool Settings_CompactRows(void) {
    return g_availableWidth < 570.0f;
}

void Settings_FocusId(Clay_ElementId id) {
    g_focusId = id;
}

bool Settings_HasFocus(Clay_ElementId id) {
    return id.id && id.id == g_focusId.id;
}

Clay_BorderWidth Settings_FocusBorder(Clay_ElementId id) {
    return Settings_HasFocus(id) ? (Clay_BorderWidth){2, 2, 2, 2, 0} : (Clay_BorderWidth){0};
}

void Settings_FocusNext(SettingsState* s, bool backwards) {
    if (!g_focusCount) {
        return;
    }
    size_t index = backwards ? g_focusCount - 1 : 0;
    for (size_t i = 0; i < g_focusCount; i++) {
        if (Settings_HasFocus(g_focusItems[i].id)) {
            index = (i + g_focusCount + (backwards ? g_focusCount - 1 : 1)) % g_focusCount;
            break;
        }
    }

    Settings_UnfocusAllInputs(s);
    const SettingsFocusItem* target = &g_focusItems[index];
    Settings_FocusId(target->id);
    if (target->input) {
        target->input->focused = true;
        target->input->cursor = strlen(target->input->buf);
        target->input->anchor = target->input->cursor;
    }
    if (!target->scroll.id) {
        return;
    }
    Clay_ScrollContainerData scroll = Clay_GetScrollContainerData(target->scroll);
    Clay_ElementData viewport = Clay_GetElementData(target->scroll);
    Clay_ElementData element = Clay_GetElementData(target->id);
    if (!scroll.found || !scroll.scrollPosition || !viewport.found || !element.found) {
        return;
    }
    float top = viewport.boundingBox.y + 8.0f;
    float bottom = viewport.boundingBox.y + viewport.boundingBox.height - 8.0f;
    float targetBottom = element.boundingBox.y + element.boundingBox.height;
    if (element.boundingBox.y < top) {
        scroll.scrollPosition->y += top - element.boundingBox.y;
    } else if (targetBottom > bottom) {
        scroll.scrollPosition->y -= targetBottom - bottom;
    }
    float minOffset = SDL_min(0.0f, scroll.scrollContainerDimensions.height - scroll.contentDimensions.height);
    scroll.scrollPosition->y = SDL_clamp(scroll.scrollPosition->y, minOffset, 0.0f);
}

UiMouseState Settings_ControlMouse(Clay_ElementId id, UiMouseState mouse) {
    if (g_focusCount < SDL_arraysize(g_focusItems)) {
        g_focusItems[g_focusCount++] = (SettingsFocusItem){.id = id, .scroll = g_focusScroll};
    }
    mouse.keyboardFocused = Settings_HasFocus(id);
    mouse.activate = mouse.keyboardFocused &&
                     (g_controlKey == SDLK_RETURN || g_controlKey == SDLK_KP_ENTER || g_controlKey == SDLK_SPACE);
    mouse.adjust = mouse.keyboardFocused ? (g_controlKey == SDLK_RIGHT) - (g_controlKey == SDLK_LEFT) : 0;
    if (mouse.activate || mouse.adjust) {
        g_controlKey = 0;
    }
    return mouse;
}

bool Settings_ActionButton(Clay_ElementId id, Clay_String label, ButtonVariant variant, ButtonState* state,
                           UiMouseState mouse) {
    return Button(id, label, variant, state, Settings_ControlMouse(id, mouse));
}

SettingsColors Settings_ComputeColors(const SettingsState* s, float theme) {
    unsigned char r, g, b;
    XdeIpc_GetAccentRgb(s->accentColor, &r, &g, &b);
    Clay_Color chosen = {r, g, b, 255};
    bool high = s->highContrastSwitch.checked;
    Clay_Color lightAccent = Ui_LerpColor(chosen, (Clay_Color){0, 0, 0, 255}, high ? 0.65f : 0.46f);
    Clay_Color darkAccent = high ? UI_DARK(ON_ACCENT) : Ui_DarkInk(UI_DARK(ACCENT));
    Clay_Color surface = Ui_LerpColor((Clay_Color){255, 255, 255, 255},
                                      high ? UI_DARK(BACKGROUND) : UI_DARK(RAISED), theme);
    Clay_Color text = Ui_LerpColor(high ? (Clay_Color){0, 0, 0, 255} : (Clay_Color){26, 34, 47, 255},
                                   high ? UI_DARK(ON_ACCENT) : UI_DARK(TEXT), theme);
    Clay_Color muted = Ui_LerpColor(high ? (Clay_Color){38, 42, 49, 255} : (Clay_Color){78, 89, 107, 255},
                                    high ? UI_DARK(TEXT) : UI_DARK(MUTED), theme);
    Clay_Color lightActive = Ui_LerpColor((Clay_Color){255, 255, 255, 255}, chosen, .18f);
    return (SettingsColors){
        .windowBg = Ui_LerpColor((Clay_Color){246, 248, 252, 255}, UI_DARK(BACKGROUND), theme),
        .sidebarBg = Ui_LerpColor((Clay_Color){234, 239, 247, 255}, UI_DARK(SURFACE), theme),
        .cardBg = surface,
        .border = Ui_LerpColor(high ? (Clay_Color){55, 61, 70, 255} : (Clay_Color){211, 220, 233, 255},
                              high ? UI_DARK(MUTED) : UI_DARK(BORDER), theme),
        .divider = Ui_LerpColor((Clay_Color){224, 230, 239, 255}, UI_DARK(BORDER), theme),
        .text = text,
        .muted = muted,
        .navHover = Ui_LerpColor((Clay_Color){223, 230, 241, 255}, UI_DARK(SELECTION), theme),
        .navActive = Ui_LerpColor(lightActive, UI_DARK(ACCENT), theme),
        .navTextActive = Ui_LerpColor(text, UI_DARK(ON_ACCENT), theme),
        .accent = Ui_LerpColor(lightAccent, darkAccent, theme),
        .danger = Ui_LerpColor((Clay_Color){154, 30, 48, 255}, Ui_DarkInk(UI_DARK(DANGER)), theme),
    };
}

void Settings_Note(const char* title, const char* detail, const SettingsColors* c) {
    CLAY_AUTO_ID({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                             .layoutDirection = CLAY_TOP_TO_BOTTOM,
                             .padding = {.left = 14, .right = 14, .top = 12, .bottom = 12}},
                  .cornerRadius = CLAY_CORNER_RADIUS(9),
                  .backgroundColor = c->cardBg,
                  .border = {.width = {.left = 3, .right = 1, .top = 1, .bottom = 1}, .color = c->border}}) {
        Settings_RowText(Settings_DynamicString(title), Settings_DynamicString(detail), c);
    }
}

void Settings_Divider(Clay_Color color) {
    CLAY_AUTO_ID({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0), .height = CLAY_SIZING_FIXED(1)}},
                  .backgroundColor = color}) {
    }
}

void Settings_SectionHeader(const char* title, const SettingsColors* c) {
    CLAY_AUTO_ID({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .padding = {.top = 4, .left = 2}}}) {
        CLAY_TEXT(Settings_DynamicString(title),
                  CLAY_TEXT_CONFIG({.fontId = FONT_ID_GOOGLE_SANS, .fontSize = 13, .textColor = c->text}));
    }
}

void Settings_RowText(Clay_String title, Clay_String subtitle, const SettingsColors* c) {
    CLAY_AUTO_ID(
        {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = 2}}) {
        CLAY_TEXT(title, CLAY_TEXT_CONFIG({.fontId = FONT_ID_GOOGLE_SANS, .fontSize = 15, .textColor = c->text}));
        if (subtitle.length) {
            CLAY_TEXT(subtitle, CLAY_TEXT_CONFIG({.fontId = FONT_ID_GOOGLE_SANS, .fontSize = 13, .textColor = c->muted}));
        }
    }
}

void Settings_InfoRow(Clay_String title, Clay_String subtitle, Clay_String value, const SettingsColors* c) {
    bool stack = value.length > (Settings_CompactRows() ? 22 : 52);
    CLAY_AUTO_ID({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                             .layoutDirection = stack ? CLAY_TOP_TO_BOTTOM : CLAY_LEFT_TO_RIGHT,
                             .padding = {.top = 12, .bottom = 12},
                             .childGap = stack ? 5 : 12,
                             .childAlignment = {.y = stack ? CLAY_ALIGN_Y_TOP : CLAY_ALIGN_Y_CENTER}}}) {
        Settings_RowText(title, subtitle, c);
        if (value.length) {
            CLAY_TEXT(value, CLAY_TEXT_CONFIG({.fontId = FONT_ID_GOOGLE_SANS, .fontSize = 13, .textColor = c->accent}));
        }
    }
}

bool Settings_SegmentedRow(Clay_ElementId rowId, int idBase, Clay_String title, Clay_String subtitle,
                           const Clay_String* labels, int count, int activeIdx, SettingsState* s, int slotOffset,
                           const SettingsColors* c, UiMouseState mouse, int* outPicked) {
    int clickedIdx = -1;
    bool stack = Settings_CompactRows() || count >= 5;
    int perLine = g_availableWidth < 490.0f && count > 3 ? 3 : count;
    CLAY(rowId, {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                            .layoutDirection = stack ? CLAY_TOP_TO_BOTTOM : CLAY_LEFT_TO_RIGHT,
                            .padding = {.top = 12, .bottom = 12},
                            .childGap = stack ? 8 : 14,
                            .childAlignment = {.y = stack ? CLAY_ALIGN_Y_TOP : CLAY_ALIGN_Y_CENTER}}}) {
        Settings_RowText(title, subtitle, c);
        CLAY(CLAY_IDI("SegGroup", idBase),
             {.layout = {.layoutDirection = CLAY_TOP_TO_BOTTOM,
                         .padding = {.left = 3, .right = 3, .top = 3, .bottom = 3},
                         .childGap = 2},
              .cornerRadius = CLAY_CORNER_RADIUS(9),
              .backgroundColor = c->windowBg,
              .border = {.width = {.left = 1, .right = 1, .top = 1, .bottom = 1}, .color = c->divider}}) {
            for (int first = 0; first < count; first += perLine) {
                CLAY_AUTO_ID({.layout = {.childGap = 2}}) {
                    for (int i = first; i < count && i < first + perLine; i++) {
                        int slot = (slotOffset + i) % SETTINGS_SEG_SLOTS;
                        Clay_ElementId optId = CLAY_IDI("SegOpt", idBase * 16 + i);
                        UiMouseState control = Settings_ControlMouse(optId, mouse);
                        bool hovered = Clay_PointerOver(optId);
                        if (Ui_UpdateClickState(hovered, &s->segPressed[slot], mouse) || control.activate) {
                            clickedIdx = i;
                        } else if (control.adjust) {
                            clickedIdx = (i + control.adjust + count) % count;
                            Settings_FocusId(CLAY_IDI("SegOpt", idBase * 16 + clickedIdx));
                        }
                        bool active = i == activeIdx;
                        Clay_BorderWidth border = Settings_FocusBorder(optId);
                        if (active && !border.left) {
                            border = (Clay_BorderWidth){1, 1, 1, 1, 0};
                        }
                        CLAY(optId, {.layout = {.sizing = {.height = CLAY_SIZING_FIT(32)},
                                                 .padding = {.left = 10, .right = 10, .top = 5, .bottom = 5},
                                                 .childAlignment = {.x = CLAY_ALIGN_X_CENTER, .y = CLAY_ALIGN_Y_CENTER}},
                                      .cornerRadius = CLAY_CORNER_RADIUS(6),
                                      .backgroundColor = active ? c->navActive : (hovered ? c->navHover : c->windowBg),
                                      .border = {.width = border, .color = c->accent}}) {
                            CLAY_TEXT(labels[i], CLAY_TEXT_CONFIG({.fontId = FONT_ID_GOOGLE_SANS, .fontSize = 13,
                                                                   .textColor = active ? c->navTextActive : c->muted}));
                        }
                    }
                }
            }
        }
    }
    if (outPicked) {
        *outPicked = clickedIdx;
    }
    return clickedIdx >= 0 && clickedIdx != activeIdx;
}

bool Settings_SwitchRow(Clay_ElementId rowId, Clay_ElementId switchId, const char* title, const char* subtitle,
                        SwitchState* sw, const SettingsColors* c, UiMouseState mouse) {
    bool toggled = false;
    UiMouseState control = Settings_ControlMouse(rowId, mouse);
    bool hovered = Clay_PointerOver(rowId);
    bool onSwitch = Clay_PointerOver(switchId);
    if (hovered && !onSwitch && mouse.pressed) {
        sw->rowActive = true;
    }
    control.activate |= mouse.released && sw->rowActive && hovered && !onSwitch;
    if (mouse.released || !mouse.down) {
        sw->rowActive = false;
    }
    CLAY(rowId, {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                            .padding = {.top = 12, .bottom = 12},
                            .childGap = 12,
                            .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}},
                 .cornerRadius = CLAY_CORNER_RADIUS(7),
                 .border = {.width = Settings_FocusBorder(rowId), .color = c->accent}}) {
        Settings_RowText(Settings_DynamicString(title), Settings_DynamicString(subtitle), c);
        toggled = Switch(switchId, sw, control);
    }
    return toggled;
}

bool Settings_SliderRow(Clay_ElementId rowId, Clay_ElementId sliderId, const char* title, const char* subtitle,
                        const char* valueLabel, float sliderWidth, SliderState* sl, const SettingsColors* c,
                        UiMouseState mouse) {
    bool changed = false;
    bool stack = Settings_CompactRows();
    CLAY(rowId, {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                            .layoutDirection = stack ? CLAY_TOP_TO_BOTTOM : CLAY_LEFT_TO_RIGHT,
                            .padding = {.top = 12, .bottom = 12},
                            .childGap = stack ? 8 : 14,
                            .childAlignment = {.y = stack ? CLAY_ALIGN_Y_TOP : CLAY_ALIGN_Y_CENTER}}}) {
        Settings_RowText(Settings_DynamicString(title), Settings_DynamicString(subtitle), c);
        CLAY_AUTO_ID({.layout = {.childGap = 10, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
            changed = Slider(sliderId, sliderWidth, sl, Settings_ControlMouse(sliderId, mouse));
            if (valueLabel && valueLabel[0]) {
                CLAY_AUTO_ID({.layout = {.sizing = {.width = CLAY_SIZING_FIT(56)},
                                         .childAlignment = {.x = CLAY_ALIGN_X_RIGHT, .y = CLAY_ALIGN_Y_CENTER}}}) {
                    CLAY_TEXT(Settings_DynamicString(valueLabel),
                              CLAY_TEXT_CONFIG({.fontId = FONT_ID_GOOGLE_SANS, .fontSize = 13, .textColor = c->text}));
                }
            }
        }
    }
    return changed;
}

bool Settings_ButtonRow(Clay_ElementId rowId, Clay_ElementId btnId, const char* title, const char* subtitle,
                        const char* btnLabel, ButtonVariant variant, ButtonState* btn, const SettingsColors* c,
                        UiMouseState mouse) {
    bool clicked = false;
    bool stack = g_availableWidth < 350.0f;
    CLAY(rowId, {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                            .layoutDirection = stack ? CLAY_TOP_TO_BOTTOM : CLAY_LEFT_TO_RIGHT,
                            .padding = {.top = 12, .bottom = 12},
                            .childGap = 12,
                            .childAlignment = {.y = stack ? CLAY_ALIGN_Y_TOP : CLAY_ALIGN_Y_CENTER}}}) {
        Settings_RowText(Settings_DynamicString(title), Settings_DynamicString(subtitle), c);
        clicked = Settings_ActionButton(btnId, Settings_DynamicString(btnLabel), variant, btn, mouse);
    }
    return clicked;
}

bool Settings_ChoiceRow(Clay_ElementId rowId, int slotIdx, const char* title, const char* subtitle, const char* badge,
                        bool selected, SettingsState* s, const SettingsColors* c, UiMouseState mouse) {
    int slot = (slotIdx >= 0 && slotIdx < 256) ? slotIdx : 0;
    bool hovered = Clay_PointerOver(rowId);
    UiMouseState control = Settings_ControlMouse(rowId, mouse);
    bool clicked = Ui_UpdateClickState(hovered, &s->rowPressed[slot], mouse) || control.activate;
    float dt = Ui_ClampDt(mouse.deltaTime);
    s->rowHover[slot] = Ui_Damp(s->rowHover[slot], hovered ? 1.0f : 0.0f, 18.0f, dt);

    Clay_Color rowBg = selected
                           ? (Clay_Color){c->accent.r, c->accent.g, c->accent.b, 26.0f}
                           : (Clay_Color){c->navHover.r, c->navHover.g, c->navHover.b, 180.0f * s->rowHover[slot]};

    CLAY(rowId, {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                            .padding = {.left = 10, .right = 10, .top = 9, .bottom = 9},
                            .childGap = 10,
                            .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}},
                 .cornerRadius = CLAY_CORNER_RADIUS(7),
                 .backgroundColor = rowBg,
                 .border = {.width = Settings_FocusBorder(rowId), .color = c->accent}}) {
        Clay_Color dotBorder = selected ? c->accent : c->border;
        CLAY(CLAY_ID_LOCAL("RadioOuter"),
             {.layout = {.sizing = {.width = CLAY_SIZING_FIXED(16), .height = CLAY_SIZING_FIXED(16)},
                         .childAlignment = {.x = CLAY_ALIGN_X_CENTER, .y = CLAY_ALIGN_Y_CENTER}},
              .cornerRadius = CLAY_CORNER_RADIUS(8),
              .border = {.width = {.left = 2, .right = 2, .top = 2, .bottom = 2}, .color = dotBorder}}) {
            if (selected) {
                CLAY(CLAY_ID_LOCAL("RadioInner"),
                     {.layout = {.sizing = {.width = CLAY_SIZING_FIXED(8), .height = CLAY_SIZING_FIXED(8)}},
                      .cornerRadius = CLAY_CORNER_RADIUS(4),
                      .backgroundColor = c->accent}) {
                }
            }
        }
        Settings_RowText(Settings_DynamicString(title), Settings_DynamicString(subtitle), c);
        if (badge && badge[0]) {
            CLAY_TEXT(Settings_DynamicString(badge),
                      CLAY_TEXT_CONFIG({.fontId = FONT_ID_GOOGLE_SANS,
                                        .fontSize = 12,
                                        .textColor = selected ? c->accent : c->muted,
                                        .wrapMode = CLAY_TEXT_WRAP_WORDS}));
        }
    }
    return clicked;
}

static SettingsTextInput* Settings_AllInputs(SettingsState* s, int idx) {
    SettingsTextInput* list[] = {&s->searchInput, &s->wpPathInput,    &s->wifiPassInput,     &s->proxyHttpInput,
                                 &s->proxyHttpsInput, &s->proxySocksInput,  &s->proxyIgnoreInput,
                                 &s->proxyPacInput,  &s->appsSearchInput,   &s->tzSearchInput,
                                 &s->autostartNameInput, &s->autostartCmdInput};
    if (idx < 0 || idx >= (int)SDL_arraysize(list)) {
        return NULL;
    }
    return list[idx];
}

void Settings_UnfocusAllInputs(SettingsState* s) {
    if (!s) {
        return;
    }
    for (int i = 0;; i++) {
        SettingsTextInput* inp = Settings_AllInputs(s, i);
        if (!inp) {
            break;
        }
        inp->focused = false;
    }
}

SettingsTextInput* Settings_GetActiveTextInput(SettingsState* s) {
    if (!s) {
        return NULL;
    }
    for (int i = 0;; i++) {
        SettingsTextInput* inp = Settings_AllInputs(s, i);
        if (!inp) {
            break;
        }
        if (inp->focused) {
            return inp;
        }
    }
    return NULL;
}

static size_t Settings_NextCharacter(const char* text, size_t i) {
    if (text[i]) {
        do {
            i++;
        } while (((unsigned char)text[i] & 0xC0) == 0x80);
    }
    return i;
}

static size_t Settings_PreviousCharacter(const char* text, size_t i) {
    if (i) {
        do {
            i--;
        } while (i && ((unsigned char)text[i] & 0xC0) == 0x80);
    }
    return i;
}

static void Settings_ClampCursor(SettingsTextInput* input) {
    size_t length = strlen(input->buf);
    input->cursor = SDL_min(input->cursor, length);
    input->anchor = SDL_min(input->anchor, length);
    input->viewStart = SDL_min(input->viewStart, length);
}

static void Settings_InputText(const char* text, size_t start, size_t end, const SettingsColors* c, bool selected) {
    if (end <= start) {
        return;
    }
    CLAY_AUTO_ID({.backgroundColor = selected ? c->navActive : (Clay_Color){0}}) {
        CLAY_TEXT(((Clay_String){.chars = Settings_ArenaAllocCopy(text + start, end - start),
                                 .length = (int32_t)(end - start)}),
                  CLAY_TEXT_CONFIG({.fontId = FONT_ID_GOOGLE_SANS, .fontSize = 14, .textColor = selected ? c->navTextActive : c->text,
                                    .wrapMode = CLAY_TEXT_WRAP_NONE}));
    }
}

bool Settings_TextInputBox(Clay_ElementId id, SettingsTextInput* input, const char* placeholder, bool maskChars,
                           float width, SettingsState* s, const SettingsColors* c, UiMouseState mouse) {
    Settings_ClampCursor(input);
    UiMouseState control = Settings_ControlMouse(id, mouse);
    if (g_focusCount && g_focusItems[g_focusCount - 1].id.id == id.id) {
        g_focusItems[g_focusCount - 1].input = input;
    }
    bool hovered = Clay_PointerOver(id);
    Clay_ElementData elem = Clay_GetElementData(id);
    char masked[SETTINGS_TEXT_INPUT_MAX];
    const char* display = input->buf;
    if (maskChars) {
        size_t length = strlen(input->buf);
        memset(masked, '*', length);
        masked[length] = '\0';
        display = masked;
    }
    if (Ui_UpdateClickState(hovered, &input->active, mouse) || (control.activate && !input->focused)) {
        bool wasFocused = input->focused;
        Settings_UnfocusAllInputs(s);
        Settings_FocusId(id);
        input->focused = true;
        size_t cursor = 0;
        if (elem.found && !control.activate) {
            cursor = wasFocused ? input->viewStart : 0;
            float x = mouse.x - elem.boundingBox.x - 12.0f;
            size_t start = cursor;
            while (input->buf[cursor]) {
                size_t next = Settings_NextCharacter(input->buf, cursor);
                float left = Settings_TextWidth(display + start, cursor - start, 14);
                float right = Settings_TextWidth(display + start, next - start, 14);
                if (x < (left + right) * 0.5f) {
                    break;
                }
                cursor = next;
            }
        } else {
            cursor = strlen(input->buf);
        }
        input->anchor = input->cursor = cursor;
    } else if (mouse.pressed && !hovered) {
        input->focused = false;
    }

    size_t start = input->focused ? SDL_min(input->viewStart, input->cursor) : 0;
    float available = elem.found ? elem.boundingBox.width - 26.0f : width - 26.0f;
    if (input->focused && available > 0) {
        while (start < input->cursor && Settings_TextWidth(display + start, input->cursor - start, 14) > available) {
            start = Settings_NextCharacter(input->buf, start);
        }
    }
    input->viewStart = start;

    Clay_Color border = input->focused || Settings_HasFocus(id) ? c->accent : c->border;
    Clay_SizingAxis wSizing = width > 0 ? CLAY_SIZING_FIXED(SDL_min(width, g_availableWidth - 60)) : CLAY_SIZING_GROW(0);
    CLAY(id, {.layout = {.sizing = {.width = wSizing, .height = CLAY_SIZING_FIT(38)},
                         .padding = {.left = 11, .right = 11, .top = 6, .bottom = 6},
                         .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}},
              .clip = {.horizontal = true},
              .cornerRadius = CLAY_CORNER_RADIUS(8),
              .backgroundColor = input->focused ? c->cardBg : c->windowBg,
              .border = {.width = {.left = 1, .right = 1, .top = 1, .bottom = 1}, .color = border}}) {
        size_t length = strlen(display);
        if (!input->focused) {
            CLAY_TEXT(Settings_DynamicString(length ? display : placeholder),
                      CLAY_TEXT_CONFIG({.fontId = FONT_ID_GOOGLE_SANS, .fontSize = 14,
                                        .textColor = length ? c->text : c->muted, .wrapMode = CLAY_TEXT_WRAP_NONE}));
        } else if (input->cursor != input->anchor) {
            size_t first = SDL_max(start, SDL_min(input->cursor, input->anchor));
            size_t last = SDL_max(input->cursor, input->anchor);
            Settings_InputText(display, start, first, c, false);
            Settings_InputText(display, first, last, c, true);
            Settings_InputText(display, last, length, c, false);
        } else {
            Settings_InputText(display, start, input->cursor, c, false);
            CLAY_AUTO_ID({.layout = {.sizing = {.width = CLAY_SIZING_FIXED(1), .height = CLAY_SIZING_FIXED(17)}},
                          .backgroundColor = c->accent}) {}
            Settings_InputText(display, input->cursor, length, c, false);
            if (!length) {
                CLAY_TEXT(Settings_DynamicString(placeholder),
                          CLAY_TEXT_CONFIG({.fontId = FONT_ID_GOOGLE_SANS, .fontSize = 14, .textColor = c->muted,
                                            .wrapMode = CLAY_TEXT_WRAP_NONE}));
            }
        }
    }
    return input->focused;
}

static void Settings_ReplaceSelection(SettingsTextInput* input, const char* replacement) {
    size_t start = SDL_min(input->cursor, input->anchor);
    size_t end = SDL_max(input->cursor, input->anchor);
    size_t tail = strlen(input->buf + end);
    size_t capacity = sizeof(input->buf) - 1 - start - tail;
    size_t size = SDL_min(strlen(replacement), capacity);
    while (size && ((unsigned char)replacement[size] & 0xC0) == 0x80) {
        size--;
    }
    memmove(input->buf + start + size, input->buf + end, tail + 1);
    memcpy(input->buf + start, replacement, size);
    input->cursor = input->anchor = start + size;
}

void Settings_HandleTextEvent(SettingsState* s, const SDL_Event* ev) {
    SettingsTextInput* input = Settings_GetActiveTextInput(s);
    if (!input) {
        return;
    }
    Settings_ClampCursor(input);
    if (ev->type == SDL_EVENT_TEXT_INPUT) {
        Settings_ReplaceSelection(input, ev->text.text);
        return;
    }
    SDL_Keycode key = ev->key.key;
    bool ctrl = (ev->key.mod & SDL_KMOD_CTRL) != 0;
    bool shift = (ev->key.mod & SDL_KMOD_SHIFT) != 0;
    size_t first = SDL_min(input->cursor, input->anchor);
    size_t last = SDL_max(input->cursor, input->anchor);
    if (key == SDLK_LEFT || key == SDLK_RIGHT || key == SDLK_HOME || key == SDLK_END) {
        if (key == SDLK_HOME) {
            input->cursor = 0;
        } else if (key == SDLK_END) {
            input->cursor = strlen(input->buf);
        } else if (key == SDLK_LEFT) {
            input->cursor = (!shift && first != last) ? first : Settings_PreviousCharacter(input->buf, input->cursor);
        } else {
            input->cursor = (!shift && first != last) ? last : Settings_NextCharacter(input->buf, input->cursor);
        }
        if (!shift) {
            input->anchor = input->cursor;
        }
    } else if (key == SDLK_BACKSPACE || key == SDLK_DELETE) {
        if (first == last) {
            input->anchor = key == SDLK_BACKSPACE ? Settings_PreviousCharacter(input->buf, first)
                                                 : Settings_NextCharacter(input->buf, first);
        }
        Settings_ReplaceSelection(input, "");
    } else if (key == SDLK_ESCAPE) {
        input->focused = false;
    } else if (ctrl && (key == SDLK_A || key == SDLK_U)) {
        input->anchor = 0;
        input->cursor = strlen(input->buf);
        if (key == SDLK_U) {
            Settings_ReplaceSelection(input, "");
        }
    } else if (ctrl && (key == SDLK_C || key == SDLK_X) && first != last && input != &s->wifiPassInput) {
        char selection[SETTINGS_TEXT_INPUT_MAX];
        memcpy(selection, input->buf + first, last - first);
        selection[last - first] = '\0';
        if (SDL_SetClipboardText(selection) && key == SDLK_X) {
            Settings_ReplaceSelection(input, "");
        }
    } else if (ctrl && key == SDLK_V) {
        char* clipboard = SDL_GetClipboardText();
        if (clipboard) {
            for (char* ch = clipboard; *ch; ch++) {
                if (*ch == '\n' || *ch == '\r' || *ch == '\t') {
                    *ch = ' ';
                }
            }
            Settings_ReplaceSelection(input, clipboard);
            SDL_free(clipboard);
        }
    }
}
