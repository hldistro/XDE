#include "settings_backend.h"
#include "settings_common.h"
#include "../wallpaper_colors.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static SettingsAppearanceCatalog g_appCat = {0};
static SettingsCompConfig g_compCfg = {0};
static bool g_compLoaded = false;

static void EnsureCompLoaded(SettingsState* s) {
    if (g_compLoaded && !s->pageEntered) {
        return;
    }
    g_compLoaded = true;
    Backend_LoadCompConfig(&g_compCfg);
    s->compBlurSwitch.checked = g_compCfg.blurEnabled;
    s->compCornerRadius = g_compCfg.cornerRadius;
    s->compBorderWidth = g_compCfg.borderWidth;
    s->compOpacitySlider.value = (g_compCfg.defaultOpacity - 0.70f) / 0.30f;
    if (s->compOpacitySlider.value < 0.0f) {
        s->compOpacitySlider.value = 0.0f;
    }
    if (s->compOpacitySlider.value > 1.0f) {
        s->compOpacitySlider.value = 1.0f;
    }
}

static void SaveAndSyncComp(SettingsState* s) {
    Backend_LoadCompConfig(&g_compCfg);
    g_compCfg.blurEnabled = s->compBlurSwitch.checked;
    g_compCfg.cornerRadius = s->compCornerRadius;
    g_compCfg.borderWidth = s->compBorderWidth;
    g_compCfg.defaultOpacity = 0.70f + s->compOpacitySlider.value * 0.30f;
    bool needRestart = false;
    if (Backend_SaveCompConfig(&g_compCfg, &needRestart)) {
        if (needRestart && !Settings_SendRawIpc("RESTART_COMPOSITOR\n")) {
            Settings_SetToast(s, "Saved. The change will take effect when the compositor restarts.");
        }
    } else {
        g_compLoaded = false;
        Settings_SetError(s, "Could not save the window style.");
    }
}

/* ── Home ────────────────────────────────────────────────────────────────── */

void Settings_RenderHomePage(SettingsState* s, const SettingsColors* c, const SystemStatusSnapshot* status,
                             UiMouseState mouse) {
    if (!s->volumeSlider.dragging) {
        s->volumeSlider.value = status->volumePercent / 100.0f;
    }
    Settings_SectionHeader("Quick settings", c);
    CLAY(CLAY_ID("HomeQuickSettings"),
         {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM,
                     .padding = {.left = 16, .right = 16, .top = 4, .bottom = 4}},
          .cornerRadius = CLAY_CORNER_RADIUS(12), .backgroundColor = c->cardBg,
          .border = {.width = {.left = 1, .right = 1, .top = 1, .bottom = 1}, .color = c->border}}) {
        if (Settings_SwitchRow(CLAY_ID("HomeRowDarkTheme"), CLAY_ID("HomeSwitchDarkTheme"), "Dark appearance",
                               "Use darker surfaces in XDE and supported apps", &s->darkThemeSwitch, c, mouse)) {
            Settings_SendStateCmd(s, Settings_Fmt("SET_THEME dark=%d\n", s->darkThemeSwitch.checked), true);
        }
        Settings_Divider(c->divider);
        if (Settings_SwitchRow(CLAY_ID("HomeRowDnd"), CLAY_ID("HomeSwitchDnd"), "Do Not Disturb",
                               "Pause notification banners while you work", &s->notificationsDndSwitch, c, mouse)) {
            Settings_SendStateCmd(s, Settings_Fmt("SET_NOTIF_DND dnd=%d\n", s->notificationsDndSwitch.checked), false);
        }
        Settings_Divider(c->divider);
        if (status->audioAvailable) {
            if (Settings_SliderRow(CLAY_ID("HomeRowVolume"), CLAY_ID("HomeSliderVolume"), "Output volume",
                                   status->volumeMuted ? "Output is muted" : "", Settings_Fmt("%d%%", status->volumePercent),
                                   150.0f, &s->volumeSlider, c, mouse)) {
                int volume = (int)SDL_roundf(s->volumeSlider.value * 100.0f);
                SystemStatus_SetVolume(volume);
                Settings_SendRawIpc(Settings_Fmt("NOTIFY_AUDIO pct=%d muted=%d\n", volume, status->volumeMuted));
            }
        } else {
            Settings_InfoRow(CLAY_STRING("Output volume"), CLAY_STRING("No audio output is available."),
                             CLAY_STRING("Unavailable"), c);
        }
    }

    Settings_SectionHeader("Shortcuts", c);
    CLAY(CLAY_ID("HomeLinks"),
         {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM,
                     .padding = {.left = 6, .right = 6, .top = 6, .bottom = 6}, .childGap = 2},
          .cornerRadius = CLAY_CORNER_RADIUS(12), .backgroundColor = c->cardBg,
          .border = {.width = {.left = 1, .right = 1, .top = 1, .bottom = 1}, .color = c->border}}) {
        Settings_PageLink(ITEM_NET_WIFI, mouse, c);
        Settings_PageLink(ITEM_DEV_DISPLAYS, mouse, c);
        Settings_PageLink(ITEM_APP_WALLPAPER, mouse, c);
        Settings_PageLink(ITEM_SYS_ABOUT, mouse, c);
    }
}

/* ── Appearance: Theme ───────────────────────────────────────────────────── */

void Settings_RenderAppearanceTheme(SettingsState* s, const SettingsColors* c, UiMouseState mouse) {
    static const char* const accentNames[] = {"Teal", "Blue", "Indigo", "Violet", "Rose", "Orange", "Green"};
    CLAY(CLAY_ID("ThemeCard"),
         {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM,
                     .padding = {.left = 16, .right = 16, .top = 4, .bottom = 10}},
          .cornerRadius = CLAY_CORNER_RADIUS(12), .backgroundColor = c->cardBg,
          .border = {.width = {.left = 1, .right = 1, .top = 1, .bottom = 1}, .color = c->border}}) {
        const Clay_String themes[] = {CLAY_STRING("Light"), CLAY_STRING("Dark")};
        int picked;
        if (Settings_SegmentedRow(CLAY_ID("ThemeMode"), 6, CLAY_STRING("Appearance"), CLAY_STRING(""), themes, 2,
                                  s->darkThemeSwitch.checked, s, 144, c, mouse, &picked)) {
            s->darkThemeSwitch.checked = picked == 1;
            Settings_SendStateCmd(s, Settings_Fmt("SET_THEME dark=%d\n", picked), true);
        }
        Settings_Divider(c->divider);
        CLAY_AUTO_ID({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                                 .layoutDirection = CLAY_TOP_TO_BOTTOM, .padding = {.top = 12}, .childGap = 8}}) {
            if (s->darkThemeSwitch.checked) {
                Settings_RowText(CLAY_STRING("Accent color"), CLAY_STRING("Dark mode uses the XDE theme accent"), c);
            } else {
                Settings_RowText(CLAY_STRING("Accent color"), CLAY_STRING("Highlights selections throughout XDE"), c);
            }
            int accentCount = s->darkThemeSwitch.checked ? 0 : XDE_ACCENT_COUNT;
            int perRow = Settings_CompactRows() ? 3 : 5;
            for (int first = 0; first < accentCount; first += perRow) {
                CLAY_AUTO_ID({.layout = {.childGap = 7}}) {
                    for (int i = first; i < accentCount && i < first + perRow; i++) {
                        unsigned char r, g, b;
                        XdeIpc_GetAccentRgb(i, &r, &g, &b);
                        Clay_ElementId id = CLAY_IDI("ThemeAccent", i);
                        UiMouseState control = Settings_ControlMouse(id, mouse);
                        bool hovered = Clay_PointerOver(id);
                        if (Ui_UpdateClickState(hovered, &s->rowPressed[i], mouse) || control.activate) {
                            s->accentColor = i;
                            Settings_SendStateCmd(s, Settings_Fmt("SET_ACCENT idx=%d\n", i), false);
                        }
                        bool selected = s->accentColor == i;
                        Clay_BorderWidth ring = Settings_FocusBorder(id);
                        if (selected && !ring.left) {
                            ring = (Clay_BorderWidth){1, 1, 1, 1, 0};
                        }
                        CLAY(id, {.layout = {.sizing = {.height = CLAY_SIZING_FIT(36)},
                                                 .padding = {.left = 9, .right = 9, .top = 5, .bottom = 5},
                                                 .childGap = 6, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}},
                                      .cornerRadius = CLAY_CORNER_RADIUS(8),
                                      .backgroundColor = selected ? c->navActive : (hovered ? c->navHover : c->windowBg),
                                      .border = {.width = ring, .color = c->accent}}) {
                            CLAY_AUTO_ID({.layout = {.sizing = {CLAY_SIZING_FIXED(12), CLAY_SIZING_FIXED(12)}},
                                          .cornerRadius = CLAY_CORNER_RADIUS(6), .backgroundColor = {r, g, b, 255}}) {}
                            CLAY_TEXT(Settings_DynamicString(accentNames[i]),
                                      CLAY_TEXT_CONFIG({.fontId = FONT_ID_GOOGLE_SANS, .fontSize = 13, .textColor = c->text}));
                        }
                    }
                }
            }
        }
        Settings_Divider(c->divider);
        const char* glassHint = s->reduceTransparencySwitch.checked || s->highContrastSwitch.checked
            ? "Paused by your accessibility settings"
            : "Show a softly blurred background through the panel and its menus";
        if (Settings_SwitchRow(CLAY_ID("ThemeTransparentRow"), CLAY_ID("ThemeTransparent"), "Transparent",
                               glassHint, &s->transparentPanelSwitch, c, mouse)) {
            Settings_SendStateCmd(s, Settings_Fmt("SET_PANEL_GLASS enabled=%d\n", s->transparentPanelSwitch.checked), false);
        }
        Settings_Divider(c->divider);
        if (Settings_ButtonRow(CLAY_ID("ThemeResetRow"), CLAY_ID("ThemeReset"), "Theme defaults",
                               "Restore light mode, teal accent and a solid panel", "Restore", BUTTON_VARIANT_OUTLINE,
                               &s->btns[0], c, mouse)) {
            s->darkThemeSwitch.checked = false;
            if (Settings_SendStateCmd(s, "SET_THEME dark=0\n", true)) {
                s->accentColor = XDE_ACCENT_TEAL;
                if (Settings_SendStateCmd(s, "SET_ACCENT idx=0\n", false)) {
                    s->transparentPanelSwitch.checked = false;
                    Settings_SendStateCmd(s, "SET_PANEL_GLASS enabled=0\n", false);
                }
            }
        }
    }
}

static struct {
    bool loaded;
    int mode;
    int fit;
    int appliedMode;
    int appliedFit;
    char appliedPath[256];
    char previewPath[256];
    SDL_Texture* image;
    const char* error;
} g_wallpaper;

void Settings_ReleaseAppearanceImages(void) {
    SDL_DestroyTexture(g_wallpaper.image);
    g_wallpaper.image = NULL;
}

static const char* Wallpaper_Name(const char* path) {
    const char* slash = strrchr(path, '/');
    return slash ? slash + 1 : path;
}

static bool Wallpaper_LoadPreview(const char* path) {
    if (g_wallpaper.image && !strcmp(g_wallpaper.previewPath, path)) {
        return true;
    }
    Settings_ReleaseAppearanceImages();
    g_wallpaper.previewPath[0] = '\0';
    if (!*path || strlen(path) >= sizeof(g_wallpaper.previewPath)) {
        return false;
    }
    g_wallpaper.image = Settings_LoadImage(path);
    if (!g_wallpaper.image) {
        return false;
    }
    SDL_strlcpy(g_wallpaper.previewPath, path, sizeof(g_wallpaper.previewPath));
    return true;
}

static void Wallpaper_SetPath(SettingsState* s, const char* path) {
    SDL_strlcpy(s->wpPathInput.buf, path, sizeof(s->wpPathInput.buf));
    s->wpPathInput.cursor = s->wpPathInput.anchor = strlen(s->wpPathInput.buf);
    s->wpPathInput.viewStart = 0;
    g_wallpaper.error = NULL;
}

static void Wallpaper_ResetDraft(SettingsState* s) {
    g_wallpaper.loaded = true;
    g_wallpaper.mode = g_wallpaper.appliedMode = s->wallpaperMode;
    g_wallpaper.fit = g_wallpaper.appliedFit = s->wallpaperFit;
    SDL_strlcpy(g_wallpaper.appliedPath, s->wallpaperPath, sizeof(g_wallpaper.appliedPath));
    Wallpaper_SetPath(s, s->wallpaperPath);
    if (s->wallpaperMode == XDE_WP_IMAGE) {
        Wallpaper_LoadPreview(s->wallpaperPath);
    }
}

static void Wallpaper_Preview(SettingsState* s, const SettingsColors* c, UiMouseState mouse) {
    CLAY(CLAY_ID("WallpaperPreview"),
         {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0), .height = CLAY_SIZING_FIXED(126)},
                     .layoutDirection = CLAY_TOP_TO_BOTTOM,
                     .childAlignment = {.x = CLAY_ALIGN_X_CENTER, .y = CLAY_ALIGN_Y_CENTER}},
          .clip = {.horizontal = true, .vertical = true},
          .backgroundColor = c->windowBg, .border = {.width = {1, 1, 1, 1, 0}, .color = c->border}}) {
        if (g_wallpaper.mode == XDE_WP_IMAGE && g_wallpaper.image && !strcmp(g_wallpaper.previewPath, s->wpPathInput.buf)) {
            float w, h;
            SDL_GetTextureSize(g_wallpaper.image, &w, &h);
            CLAY_AUTO_ID({.layout = {.sizing = {.height = CLAY_SIZING_FIXED(126.0f)}},
                          .aspectRatio = {.aspectRatio = w / h}, .image = {.imageData = g_wallpaper.image}}) {}
        } else if (g_wallpaper.mode == XDE_WP_IMAGE) {
            CLAY_TEXT(CLAY_STRING("Choose an image to preview it"),
                      CLAY_TEXT_CONFIG({.fontId = FONT_ID_GOOGLE_SANS, .fontSize = 14, .textColor = c->muted}));
        } else {
            Clay_Color top, bottom;
            Ui_WallpaperColors(g_wallpaper.mode, mouse.theme, &top, &bottom);
            for (int i = 0; i < 21; i++) {
                CLAY_AUTO_ID({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(6)}},
                              .backgroundColor = Ui_LerpColor(top, bottom, i / 20.0f)}) {}
            }
        }
    }
}

void Settings_RenderAppearanceWallpaper(SettingsState* s, const SettingsColors* c, UiMouseState mouse) {
    Backend_LoadAppearanceCatalog(&g_appCat, false);
    if (!g_wallpaper.loaded || g_wallpaper.appliedMode != s->wallpaperMode || g_wallpaper.appliedFit != s->wallpaperFit ||
        strcmp(g_wallpaper.appliedPath, s->wallpaperPath)) {
        Wallpaper_ResetDraft(s);
    }

    CLAY(CLAY_ID("WallpaperCard"),
         {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM,
                     .padding = {.left = 16, .right = 16, .top = 12, .bottom = 12}, .childGap = 6},
          .cornerRadius = CLAY_CORNER_RADIUS(12), .backgroundColor = c->cardBg,
          .border = {.width = {.left = 1, .right = 1, .top = 1, .bottom = 1}, .color = c->border}}) {
        const Clay_String modes[] = {CLAY_STRING("Default"), CLAY_STRING("Ocean"), CLAY_STRING("Sunset"),
                                     CLAY_STRING("Forest"), CLAY_STRING("Minimal"), CLAY_STRING("Image")};
        int picked;
        Wallpaper_Preview(s, c, mouse);
        if (Settings_SegmentedRow(CLAY_ID("WallpaperMode"), 10, CLAY_STRING("Background"), CLAY_STRING(""), modes,
                                  SDL_arraysize(modes), g_wallpaper.mode, s, 0, c, mouse, &picked)) {
            g_wallpaper.mode = picked;
            g_wallpaper.error = NULL;
        }
        if (g_wallpaper.mode == XDE_WP_IMAGE) {
            const Clay_String fits[] = {CLAY_STRING("Fill"), CLAY_STRING("Fit"), CLAY_STRING("Center"), CLAY_STRING("Stretch")};
            Settings_Divider(c->divider);
            if (Settings_SegmentedRow(CLAY_ID("WallpaperFit"), 11, CLAY_STRING("Image fit"), CLAY_STRING(""), fits,
                                      SDL_arraysize(fits), g_wallpaper.fit, s, 6, c, mouse, &picked)) {
                g_wallpaper.fit = picked;
            }
            Settings_RowText(CLAY_STRING("Image file"), CLAY_STRING("Choose a picture or enter its full path"), c);
            CLAY(CLAY_ID("WallpaperFile"),
                 {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .childGap = 8,
                             .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
                Settings_TextInputBox(CLAY_ID("WallpaperPath"), &s->wpPathInput, "Path to an image", false, 0, s, c, mouse);
                if (Settings_ActionButton(CLAY_ID("WallpaperBrowse"), CLAY_STRING("Browse"), BUTTON_VARIANT_OUTLINE,
                                          &s->btns[0], mouse)) {
                    char path[512];
                    int choice = Backend_PickWallpaperDialog(path, sizeof(path));
                    if (choice > 0) {
                        if (Wallpaper_LoadPreview(path)) {
                            Wallpaper_SetPath(s, path);
                        } else {
                            g_wallpaper.error = "The selected file could not be opened as an image.";
                        }
                    } else if (choice < 0) {
                        g_wallpaper.error = "File picker unavailable. Enter the full image path.";
                    }
                }
            }
        }
        if (g_wallpaper.error) {
            CLAY_TEXT(Settings_DynamicString(g_wallpaper.error),
                      CLAY_TEXT_CONFIG({.fontId = FONT_ID_GOOGLE_SANS, .fontSize = 13, .textColor = c->danger}));
        }

        bool changed = g_wallpaper.mode != s->wallpaperMode || g_wallpaper.fit != s->wallpaperFit ||
                       (g_wallpaper.mode == XDE_WP_IMAGE && strcmp(s->wpPathInput.buf, s->wallpaperPath));
        if (changed) {
            Settings_Divider(c->divider);
            CLAY_AUTO_ID({.layout = {.childGap = 8, .padding = {.top = 5}}}) {
                if (Settings_ActionButton(CLAY_ID("WallpaperApply"), CLAY_STRING("Apply background"), BUTTON_VARIANT_DARK,
                                          &s->btns[1], mouse)) {
                    bool needsImage = g_wallpaper.mode == XDE_WP_IMAGE;
                    if (needsImage && !Wallpaper_LoadPreview(s->wpPathInput.buf)) {
                        g_wallpaper.error = "Enter the path to a readable image file.";
                    } else {
                        s->wallpaperMode = g_wallpaper.mode;
                        s->wallpaperFit = g_wallpaper.fit;
                        if (needsImage) {
                            SDL_strlcpy(s->wallpaperPath, s->wpPathInput.buf, sizeof(s->wallpaperPath));
                        }
                        char encoded[768];
                        XdeIpc_EncodeStr(s->wallpaperPath, encoded, sizeof(encoded));
                        if (Settings_SendStateCmd(s, Settings_Fmt("SET_WALLPAPER mode=%d fit=%d path=%s\n",
                                                                 s->wallpaperMode, s->wallpaperFit,
                                                                 *encoded ? encoded : "-"), false)) {
                            Wallpaper_ResetDraft(s);
                            Settings_SetToast(s, "Desktop background saved.");
                        }
                    }
                }
                if (Settings_ActionButton(CLAY_ID("WallpaperDiscard"), CLAY_STRING("Discard"), BUTTON_VARIANT_OUTLINE,
                                          &s->btns[2], mouse)) {
                    Wallpaper_ResetDraft(s);
                }
            }
        }
    }

    if (g_wallpaper.mode == XDE_WP_IMAGE) {
        Settings_SectionHeader("Pictures on this device", c);
        if (!g_appCat.wallpaperCount) {
            Settings_Note("No pictures found", "Browse for an image in another folder.", c);
        }
        for (int i = 0; i < g_appCat.wallpaperCount; i++) {
            const char* path = g_appCat.wallpapers[i];
            bool selected = !strcmp(s->wpPathInput.buf, path);
            if (Settings_ChoiceRow(CLAY_IDI("WallpaperPicture", i), 20 + i, Wallpaper_Name(path), path,
                                   selected ? "Selected" : "", selected, s, c, mouse)) {
                if (Wallpaper_LoadPreview(path)) {
                    Wallpaper_SetPath(s, path);
                } else {
                    g_wallpaper.error = "The selected file could not be opened as an image.";
                    Settings_SetError(s, g_wallpaper.error);
                }
            }
        }
    }
}

/* ── Appearance: Icons ───────────────────────────────────────────────────── */

static bool SendAppearanceIpc(SettingsState* s) {
    char iEnc[128], cEnc[128], fEnc[128];
    XdeIpc_EncodeStr(s->iconTheme, iEnc, sizeof(iEnc));
    XdeIpc_EncodeStr(s->cursorTheme, cEnc, sizeof(cEnc));
    XdeIpc_EncodeStr(s->fontName, fEnc, sizeof(fEnc));
    if (!Settings_SendStateCmd(
        s, Settings_Fmt("SET_APPEARANCE icon=%s cursor=%s csize=%d font=%s fsize=%d\n", iEnc, cEnc, s->cursorSize,
                        fEnc, s->fontSize),
        false)) {
        return false;
    }
    Backend_ApplyAppearance(s, &g_appCat);
    return true;
}

void Settings_RenderAppearanceIcons(SettingsState* s, const SettingsColors* c, UiMouseState mouse) {
    Backend_LoadAppearanceCatalog(&g_appCat, false);

    Settings_Note("Desktop icon size", "Adjust the size of desktop items in Desktop Icons.", c);
    Settings_PageLink(ITEM_DESK_DESKTOP, mouse, c);

    if (!g_appCat.iconCount) {
        Settings_Note("No icon themes found", "Install an icon theme to choose it here.", c);
        return;
    }
    Settings_SectionHeader("Installed icon themes", c);
    CLAY(CLAY_ID("IconThemesCard"),
         {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                     .padding = {.left = 10, .right = 10, .top = 6, .bottom = 6},
                     .layoutDirection = CLAY_TOP_TO_BOTTOM,
                     .childGap = 2},
          .cornerRadius = CLAY_CORNER_RADIUS(10),
          .backgroundColor = c->cardBg,
          .border = {.width = {.left = 1, .right = 1, .top = 1, .bottom = 1}, .color = c->border}}) {
        int limit = g_appCat.iconCount;
        for (int i = 0; i < limit; i++) {
            const char* name = g_appCat.iconThemes[i];
            bool active = (strcmp(s->iconTheme, name) == 0);
            if (Settings_ChoiceRow(CLAY_IDI("IconThemeOpt", i), 40 + i, name, "GTK / XSettings / Desktop icon pack",
                                   active ? "Active" : "", active, s, c, mouse)) {
                snprintf(s->iconTheme, sizeof(s->iconTheme), "%s", name);
                if (SendAppearanceIpc(s)) {
                    Settings_SetToast(s, Settings_Fmt("Icon theme set to %s", name));
                }
            }
        }
    }
}

/* ── Appearance: Cursor ──────────────────────────────────────────────────── */

void Settings_RenderAppearanceCursor(SettingsState* s, const SettingsColors* c, UiMouseState mouse) {
    Backend_LoadAppearanceCatalog(&g_appCat, false);

    CLAY(CLAY_ID("CursorSizeCard"),
         {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                     .padding = {.left = 16, .right = 16, .top = 2, .bottom = 2},
                     .layoutDirection = CLAY_TOP_TO_BOTTOM},
          .cornerRadius = CLAY_CORNER_RADIUS(10),
          .backgroundColor = c->cardBg,
          .border = {.width = {.left = 1, .right = 1, .top = 1, .bottom = 1}, .color = c->border}}) {
        const Clay_String cLabels[4] = {CLAY_STRING("16 px"), CLAY_STRING("24 px"), CLAY_STRING("32 px"),
                                        CLAY_STRING("48 px")};
        const int cVals[4] = {16, 24, 32, 48};
        int curIdx = (s->cursorSize <= 18) ? 0 : ((s->cursorSize <= 28) ? 1 : ((s->cursorSize <= 40) ? 2 : 3));
        int picked = 0;
        if (Settings_SegmentedRow(CLAY_ID("RowCursorSz"), 13, CLAY_STRING("Cursor size"),
                                  CLAY_STRING("Pointer size across X11, GTK and XSettings"), cLabels, 4, curIdx, s, 14,
                                  c, mouse, &picked)) {
            s->cursorSize = cVals[picked];
            if (SendAppearanceIpc(s)) {
                Settings_SetToast(s, Settings_Fmt("Cursor size set to %d px", s->cursorSize));
            }
        }
    }

    Settings_SectionHeader("Cursor themes", c);
    if (!g_appCat.cursorCount) {
        Settings_Note("No pointer themes found", "The system pointer theme remains active.", c);
        return;
    }
    CLAY(CLAY_ID("CursorThemesCard"),
         {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                     .padding = {.left = 10, .right = 10, .top = 6, .bottom = 6},
                     .layoutDirection = CLAY_TOP_TO_BOTTOM,
                     .childGap = 2},
          .cornerRadius = CLAY_CORNER_RADIUS(10),
          .backgroundColor = c->cardBg,
          .border = {.width = {.left = 1, .right = 1, .top = 1, .bottom = 1}, .color = c->border}}) {
        int limit = g_appCat.cursorCount;
        for (int i = 0; i < limit; i++) {
            const char* name = g_appCat.cursorThemes[i];
            bool active = (strcmp(s->cursorTheme, name) == 0);
            if (Settings_ChoiceRow(CLAY_IDI("CursorThemeOpt", i), 70 + i, name, "Xcursor & GTK pointer theme",
                                   active ? "Active" : "", active, s, c, mouse)) {
                snprintf(s->cursorTheme, sizeof(s->cursorTheme), "%s", name);
                if (SendAppearanceIpc(s)) {
                    Settings_SetToast(s, Settings_Fmt("Cursor theme set to %s", name));
                }
            }
        }
    }
}

/* ── Appearance: Fonts ───────────────────────────────────────────────────── */

void Settings_RenderAppearanceFonts(SettingsState* s, const SettingsColors* c, UiMouseState mouse) {
    Backend_LoadAppearanceCatalog(&g_appCat, false);

    CLAY(CLAY_ID("FontsCfgCard"),
         {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                     .padding = {.left = 16, .right = 16, .top = 2, .bottom = 2},
                     .layoutDirection = CLAY_TOP_TO_BOTTOM},
          .cornerRadius = CLAY_CORNER_RADIUS(10),
          .backgroundColor = c->cardBg,
          .border = {.width = {.left = 1, .right = 1, .top = 1, .bottom = 1}, .color = c->border}}) {
        const Clay_String szLabels[4] = {CLAY_STRING("11 pt"), CLAY_STRING("12 pt"), CLAY_STRING("13 pt"),
                                        CLAY_STRING("15 pt")};
        const int szVals[4] = {11, 12, 13, 15};
        int curSzIdx = (s->fontSize <= 11) ? 0 : ((s->fontSize == 12) ? 1 : ((s->fontSize <= 14) ? 2 : 3));
        int picked = 0;
        if (Settings_SegmentedRow(CLAY_ID("RowFontSz"), 14, CLAY_STRING("Interface font size"),
                                  CLAY_STRING("Base font point size for system UI"), szLabels, 4, curSzIdx, s, 18, c,
                                  mouse, &picked)) {
            s->fontSize = szVals[picked];
            if (SendAppearanceIpc(s)) {
                Settings_SetToast(s, Settings_Fmt("Font size set to %d pt", s->fontSize));
            }
        }

        Settings_Divider(c->divider);

        const Clay_String hintLabels[4] = {CLAY_STRING("None"), CLAY_STRING("Slight"), CLAY_STRING("Medium"),
                                           CLAY_STRING("Full")};
        if (Settings_SegmentedRow(CLAY_ID("RowFontHint"), 15, CLAY_STRING("Font hinting"),
                                  CLAY_STRING("Grid-fitting sharpness via Xft / XSettings"), hintLabels, 4,
                                  g_appCat.fontHinting, s, 22, c, mouse, &picked)) {
            g_appCat.fontHinting = picked;
            SendAppearanceIpc(s);
        }

        Settings_Divider(c->divider);

        s->switches[0].checked = g_appCat.fontAntialias;
        if (Settings_SwitchRow(CLAY_ID("RowFontAA"), CLAY_ID("SwitchFontAA"), "Font antialiasing",
                               "Smooth subpixel edge rendering", &s->switches[0], c, mouse)) {
            g_appCat.fontAntialias = s->switches[0].checked;
            SendAppearanceIpc(s);
        }
    }

    if (!g_appCat.fontCount) {
        Settings_Note("No additional fonts found", "The bundled Settings font is still available.", c);
        return;
    }
    Settings_SectionHeader("System font families", c);
    CLAY(CLAY_ID("FontListCard"),
         {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                     .padding = {.left = 10, .right = 10, .top = 6, .bottom = 6},
                     .layoutDirection = CLAY_TOP_TO_BOTTOM,
                     .childGap = 2},
          .cornerRadius = CLAY_CORNER_RADIUS(10),
          .backgroundColor = c->cardBg,
          .border = {.width = {.left = 1, .right = 1, .top = 1, .bottom = 1}, .color = c->border}}) {
        int limit = g_appCat.fontCount;
        for (int i = 0; i < limit; i++) {
            const char* fname = g_appCat.fonts[i];
            bool active = (strcmp(s->fontName, fname) == 0);
            if (Settings_ChoiceRow(CLAY_IDI("FontFamilyOpt", i), 100 + i, fname, "Interface font family",
                                   active ? "Active" : "", active, s, c, mouse)) {
                snprintf(s->fontName, sizeof(s->fontName), "%s", fname);
                if (SendAppearanceIpc(s)) {
                    Settings_SetToast(s, Settings_Fmt("Font set to %s", fname));
                }
            }
        }
    }
}

/* ── Appearance: Window Style ────────────────────────────────────────────── */

void Settings_RenderAppearanceWindowStyle(SettingsState* s, const SettingsColors* c, UiMouseState mouse) {
    EnsureCompLoaded(s);

    CLAY(CLAY_ID("WinStyleDecorCard"),
         {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                     .padding = {.left = 16, .right = 16, .top = 2, .bottom = 2},
                     .layoutDirection = CLAY_TOP_TO_BOTTOM},
          .cornerRadius = CLAY_CORNER_RADIUS(10),
          .backgroundColor = c->cardBg,
          .border = {.width = {.left = 1, .right = 1, .top = 1, .bottom = 1}, .color = c->border}}) {
        const Clay_String btnPosLabels[2] = {CLAY_STRING("Right"), CLAY_STRING("Left")};
        int picked = 0;
        if (Settings_SegmentedRow(CLAY_ID("RowWinBtns"), 16, CLAY_STRING("Titlebar buttons"),
                                  CLAY_STRING("Placement of close, maximize and shade buttons in xde-wm"),
                                  btnPosLabels, 2, s->windowButtonPos, s, 26, c, mouse, &picked)) {
            s->windowButtonPos = picked;
            Settings_SendStateCmd(s, Settings_Fmt("SET_WIN_BTNS pos=%d\n", picked), false);
        }

        Settings_Divider(c->divider);

        if (Settings_SwitchRow(CLAY_ID("RowCompBlur"), CLAY_ID("SwitchCompBlur"), "Background blur",
                               "Dual-Kawase backdrop blur behind translucent windows", &s->compBlurSwitch, c, mouse)) {
            SaveAndSyncComp(s);
        }

        Settings_Divider(c->divider);

        const Clay_String radLabels[4] = {CLAY_STRING("0 px"), CLAY_STRING("6 px"), CLAY_STRING("10 px"),
                                          CLAY_STRING("14 px")};
        const int radVals[4] = {0, 6, 10, 14};
        int radIdx = (s->compCornerRadius <= 2) ? 0 : ((s->compCornerRadius <= 8) ? 1 : ((s->compCornerRadius <= 12) ? 2 : 3));
        if (Settings_SegmentedRow(CLAY_ID("RowCompRadius"), 17, CLAY_STRING("Corner radius"),
                                  CLAY_STRING("Window frame corner roundness in xde-compositor"), radLabels, 4,
                                  radIdx, s, 28, c, mouse, &picked)) {
            s->compCornerRadius = radVals[picked];
            SaveAndSyncComp(s);
        }

        Settings_Divider(c->divider);

        const Clay_String bwLabels[4] = {CLAY_STRING("0 px"), CLAY_STRING("1 px"), CLAY_STRING("2 px"),
                                          CLAY_STRING("3 px")};
        int bwIdx = (s->compBorderWidth < 0) ? 0 : (s->compBorderWidth > 3 ? 3 : s->compBorderWidth);
        if (Settings_SegmentedRow(CLAY_ID("RowCompBorder"), 18, CLAY_STRING("Compositor border width"),
                                  CLAY_STRING("Contour border width around windows"), bwLabels, 4, bwIdx, s, 32, c,
                                  mouse, &picked)) {
            s->compBorderWidth = picked;
            SaveAndSyncComp(s);
        }

        Settings_Divider(c->divider);

        float opVal = 0.70f + s->compOpacitySlider.value * 0.30f;
        const char* opStr = Settings_Fmt("%.0f%%", opVal * 100.0f);
        if (Settings_SliderRow(CLAY_ID("RowCompOpacity"), CLAY_ID("SliderCompOpacity"), "Default opacity",
                               "Base transparency for normal windows", opStr, 148.0f, &s->compOpacitySlider, c, mouse)) {
            SaveAndSyncComp(s);
        }
    }
}
