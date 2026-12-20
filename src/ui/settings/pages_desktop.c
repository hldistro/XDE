#define _POSIX_C_SOURCE 200809L
#include "backend_util.h"
#include "settings_backend.h"
#include "settings_common.h"

#include <stdio.h>
#include <string.h>
#include <unistd.h>

static SettingsKeybindEntry g_keybinds[BACKEND_MAX_KEYBINDS];
static int g_keybindCount = 0;
static bool g_keybindsLoaded = false;

static SettingsCompConfig g_deskCompCfg = {0};
static bool g_deskCompLoaded = false;

static void EnsureDeskCompLoaded(SettingsState* s) {
    if (g_deskCompLoaded && !s->pageEntered) {
        return;
    }
    g_deskCompLoaded = true;
    Backend_LoadCompConfig(&g_deskCompCfg);
    s->compAnimSwitch.checked = g_deskCompCfg.animEnabled;
    s->compVsyncSwitch.checked = g_deskCompCfg.vsync;
    s->compTargetFps = g_deskCompCfg.targetFps;
    s->compAnimSpeed = (g_deskCompCfg.animDurationMs <= 160) ? 0 : ((g_deskCompCfg.animDurationMs >= 300) ? 2 : 1);
}

static void SaveDeskComp(SettingsState* s) {
    Backend_LoadCompConfig(&g_deskCompCfg);
    g_deskCompCfg.animEnabled = s->compAnimSwitch.checked;
    g_deskCompCfg.vsync = s->compVsyncSwitch.checked;
    g_deskCompCfg.targetFps = s->compTargetFps;
    g_deskCompCfg.animDurationMs = (s->compAnimSpeed == 0) ? 140 : ((s->compAnimSpeed == 2) ? 340 : 240);
    bool needRestart = false;
    if (Backend_SaveCompConfig(&g_deskCompCfg, &needRestart)) {
        if (needRestart && !Settings_SendRawIpc("RESTART_COMPOSITOR\n")) {
            Settings_SetToast(s, "Saved. The change will take effect when the compositor restarts.");
        } else {
            Settings_SetToast(s, "Window options saved.");
        }
    } else {
        g_deskCompLoaded = false;
        Settings_SetError(s, "Could not save the window options.");
    }
}

/* ── Desktop: Panel / Dock ───────────────────────────────────────────────── */

void Settings_RenderDesktopPanel(SettingsState* s, const SettingsColors* c, UiMouseState mouse) {
    int picked = 0;

    Settings_SectionHeader("Layout", c);
    CLAY(CLAY_ID("PanelCardLayout"),
         {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                     .padding = {.left = 16, .right = 16, .top = 2, .bottom = 2},
                     .layoutDirection = CLAY_TOP_TO_BOTTOM},
          .cornerRadius = CLAY_CORNER_RADIUS(10),
          .backgroundColor = c->cardBg,
          .border = {.width = {.left = 1, .right = 1, .top = 1, .bottom = 1}, .color = c->border}}) {
        if (Settings_SwitchRow(CLAY_ID("RowPanelbar"), CLAY_ID("SwitchPanelbar"), "Show panel",
                               "Keep the panel visible on the desktop", &s->panelbarSwitch, c, mouse)) {
            Settings_SendStateCmd(s, Settings_Fmt("SET_PANELBAR visible=%d\n", s->panelbarSwitch.checked ? 1 : 0),
                                  false);
        }

        Settings_Divider(c->divider);

        if (Settings_SwitchRow(CLAY_ID("RowPanelbarFullWidth"), CLAY_ID("SwitchPanelbarFull"), "Full width",
                               "Extend the panel from one edge of the screen to the other", &s->panelbarFullWidthSwitch, c, mouse)) {
            Settings_SendStateCmd(
                s, Settings_Fmt("SET_PANELBAR_FULL full=%d\n", s->panelbarFullWidthSwitch.checked ? 1 : 0), false);
        }

        Settings_Divider(c->divider);

        const Clay_String posLabels[2] = {CLAY_STRING("Bottom"), CLAY_STRING("Top")};
        if (Settings_SegmentedRow(CLAY_ID("RowPanelbarPos"), 20, CLAY_STRING("Position"),
                                  CLAY_STRING("Screen edge where the panel sits"), posLabels, 2, s->panelbarPosition, s,
                                  36, c, mouse, &picked)) {
            s->panelbarPosition = picked;
            Settings_SendStateCmd(s, Settings_Fmt("SET_PANELBAR_POS pos=%d\n", picked), false);
        }

        Settings_Divider(c->divider);

        const Clay_String sizeLabels[3] = {CLAY_STRING("Compact"), CLAY_STRING("Normal"), CLAY_STRING("Large")};
        const int sizeValues[3] = {34, 40, 48};
        int sizeIdx = (s->panelbarHeight <= 36) ? 0 : ((s->panelbarHeight >= 45) ? 2 : 1);
        if (Settings_SegmentedRow(CLAY_ID("RowPanelbarSize"), 21, CLAY_STRING("Panel size"),
                                  CLAY_STRING("Height of the panelbar"), sizeLabels, 3, sizeIdx, s, 38, c, mouse,
                                  &picked)) {
            s->panelbarHeight = sizeValues[picked];
            Settings_SendStateCmd(s, Settings_Fmt("SET_PANELBAR_HEIGHT height=%d\n", s->panelbarHeight), false);
        }
    }

    Settings_SectionHeader("Behavior", c);
    CLAY(CLAY_ID("PanelCardBehavior"),
         {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                     .padding = {.left = 16, .right = 16, .top = 2, .bottom = 2},
                     .layoutDirection = CLAY_TOP_TO_BOTTOM},
          .cornerRadius = CLAY_CORNER_RADIUS(10),
          .backgroundColor = c->cardBg,
          .border = {.width = {.left = 1, .right = 1, .top = 1, .bottom = 1}, .color = c->border}}) {
        const Clay_String maxLabels[3] = {CLAY_STRING("Stay"), CLAY_STRING("Expand"), CLAY_STRING("Hide")};
        if (Settings_SegmentedRow(CLAY_ID("RowPanelbarMaxMode"), 22, CLAY_STRING("On window maximize"),
                                  CLAY_STRING("Behavior when a window is maximized"), maxLabels, 3, s->panelbarMaxMode,
                                  s, 41, c, mouse, &picked)) {
            s->panelbarMaxMode = picked;
            Settings_SendStateCmd(s, Settings_Fmt("SET_PANELBAR_MAXMODE mode=%d\n", picked), false);
        }

        Settings_Divider(c->divider);

        const Clay_String titleLabels[3] = {CLAY_STRING("Active"), CLAY_STRING("Always"), CLAY_STRING("Icons")};
        if (Settings_SegmentedRow(CLAY_ID("RowPanelbarTitles"), 23, CLAY_STRING("Taskbar titles"),
                                  CLAY_STRING("Show window titles on the taskbar"), titleLabels, 3,
                                  s->panelbarTitleMode, s, 44, c, mouse, &picked)) {
            s->panelbarTitleMode = picked;
            Settings_SendStateCmd(s, Settings_Fmt("SET_PANELBAR_TITLES mode=%d\n", picked), false);
        }

        Settings_Divider(c->divider);

        if (Settings_SwitchRow(CLAY_ID("RowPanelbarDate"), CLAY_ID("SwitchPanelbarDate"), "Show date",
                               "Display date below the clock", &s->panelbarShowDateSwitch, c, mouse)) {
            Settings_SendStateCmd(s, Settings_Fmt("SET_PANELBAR_DATE show=%d\n", s->panelbarShowDateSwitch.checked ? 1 : 0),
                                  false);
        }
    }
}

/* ── Desktop: Icons & Behavior ───────────────────────────────────────────── */

void Settings_RenderDesktopIconsPage(SettingsState* s, const SettingsColors* c, UiMouseState mouse) {
    int picked = 0;

    CLAY(CLAY_ID("DesktopIconsCard"),
         {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                     .padding = {.left = 16, .right = 16, .top = 2, .bottom = 2},
                     .layoutDirection = CLAY_TOP_TO_BOTTOM},
          .cornerRadius = CLAY_CORNER_RADIUS(10),
          .backgroundColor = c->cardBg,
          .border = {.width = {.left = 1, .right = 1, .top = 1, .bottom = 1}, .color = c->border}}) {
        if (Settings_SwitchRow(CLAY_ID("RowDesktopIcons"), CLAY_ID("SwitchDesktopIcons"), "Desktop icons",
                               "Show files and folders from ~/Desktop", &s->desktopIconsSwitch, c, mouse)) {
            Settings_SendStateCmd(s, Settings_Fmt("SET_DESKTOP_ICONS show=%d\n", s->desktopIconsSwitch.checked ? 1 : 0),
                                  false);
        }

        Settings_Divider(c->divider);

        if (Settings_SwitchRow(CLAY_ID("RowDesktopHidden"), CLAY_ID("SwitchDesktopHidden"), "Show hidden files",
                               "Display dotfiles on the desktop", &s->desktopShowHiddenSwitch, c, mouse)) {
            Settings_SendStateCmd(
                s, Settings_Fmt("SET_DESK_HIDDEN hidden=%d\n", s->desktopShowHiddenSwitch.checked ? 1 : 0), false);
        }

        Settings_Divider(c->divider);

        const Clay_String clickLabels[2] = {CLAY_STRING("Double-click"), CLAY_STRING("Single-click")};
        if (Settings_SegmentedRow(CLAY_ID("RowDesktopClick"), 24, CLAY_STRING("Click behavior"),
                                  CLAY_STRING("How to open items on the desktop"), clickLabels, 2,
                                  s->desktopSingleClick, s, 47, c, mouse, &picked)) {
            s->desktopSingleClick = picked;
            Settings_SendStateCmd(s, Settings_Fmt("SET_DESKTOP_CLICK single=%d\n", picked), false);
        }

        Settings_Divider(c->divider);

        const Clay_String szLabels[3] = {CLAY_STRING("Small"), CLAY_STRING("Medium"), CLAY_STRING("Large")};
        if (Settings_SegmentedRow(CLAY_ID("RowDesktopSz"), 25, CLAY_STRING("Icon scale"),
                                  CLAY_STRING("Size of icons on the desktop grid"), szLabels, 3, s->desktopIconSize, s,
                                  49, c, mouse, &picked)) {
            s->desktopIconSize = picked;
            Settings_SendStateCmd(s, Settings_Fmt("SET_DESK_ICON_SIZE size=%d\n", picked), false);
        }

        Settings_Divider(c->divider);

        if (Settings_ButtonRow(CLAY_ID("RowDesktopOpenDir"), CLAY_ID("BtnOpenDesktopDir"), "Desktop folder",
                               "Open ~/Desktop in default file manager", "Open Folder", BUTTON_VARIANT_OUTLINE,
                               &s->btns[0], c, mouse)) {
            char home[512], deskDir[640];
            BackendUtil_GetHome(home, sizeof(home));
            snprintf(deskDir, sizeof(deskDir), "%s/Desktop", home);
            const char* const args[] = {"xdg-open", deskDir, NULL};
            BackendUtil_RunDetached(args);
        }
    }
}

/* ── Desktop: Windows & Multitasking ─────────────────────────────────────── */

void Settings_RenderDesktopWindowsPage(SettingsState* s, const SettingsColors* c, UiMouseState mouse) {
    EnsureDeskCompLoaded(s);
    int picked = 0;

    CLAY(CLAY_ID("WindowsWmCard"),
         {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                     .padding = {.left = 16, .right = 16, .top = 2, .bottom = 2},
                     .layoutDirection = CLAY_TOP_TO_BOTTOM},
          .cornerRadius = CLAY_CORNER_RADIUS(10),
          .backgroundColor = c->cardBg,
          .border = {.width = {.left = 1, .right = 1, .top = 1, .bottom = 1}, .color = c->border}}) {
        if (Settings_SwitchRow(CLAY_ID("RowWinSnap"), CLAY_ID("SwitchWinSnap"), "Snap windows to screen edges",
                               "Drag a window to an edge to tile or maximize it", &s->windowSnapSwitch, c,
                               mouse)) {
            Settings_SendStateCmd(s, Settings_Fmt("SET_WIN_SNAP snap=%d\n", s->windowSnapSwitch.checked ? 1 : 0),
                                  false);
        }

        Settings_Divider(c->divider);

        if (Settings_SwitchRow(CLAY_ID("RowCompAnim"), CLAY_ID("SwitchCompAnim"), "Window animations",
                               "Animate opening, closing and resizing windows", &s->compAnimSwitch, c,
                               mouse)) {
            SaveDeskComp(s);
        }

        Settings_Divider(c->divider);

        const Clay_String spdLabels[3] = {CLAY_STRING("Fast"), CLAY_STRING("Normal"), CLAY_STRING("Smooth")};
        if (Settings_SegmentedRow(CLAY_ID("RowAnimSpeed"), 26, CLAY_STRING("Animation speed"),
                                  CLAY_STRING("Duration of compositor window transitions"), spdLabels, 3,
                                  s->compAnimSpeed, s, 52, c, mouse, &picked)) {
            s->compAnimSpeed = picked;
            SaveDeskComp(s);
        }
    }

    CLAY(CLAY_ID("WindowsCompPerfCard"),
         {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                     .padding = {.left = 16, .right = 16, .top = 2, .bottom = 2},
                     .layoutDirection = CLAY_TOP_TO_BOTTOM},
          .cornerRadius = CLAY_CORNER_RADIUS(10),
          .backgroundColor = c->cardBg,
          .border = {.width = {.left = 1, .right = 1, .top = 1, .bottom = 1}, .color = c->border}}) {
        if (Settings_SwitchRow(CLAY_ID("RowCompVsync"), CLAY_ID("SwitchCompVsync"), "Synchronize with the display",
                               "Reduce tearing by drawing in step with the monitor", &s->compVsyncSwitch, c, mouse)) {
            SaveDeskComp(s);
        }

        Settings_Divider(c->divider);

        const Clay_String fpsLabels[4] = {CLAY_STRING("60"), CLAY_STRING("120"), CLAY_STRING("144"),
                                          CLAY_STRING("240")};
        const int fpsVals[4] = {60, 120, 144, 240};
        int fpsIdx = (s->compTargetFps <= 75) ? 0 : ((s->compTargetFps <= 130) ? 1 : ((s->compTargetFps <= 165) ? 2 : 3));
        if (Settings_SegmentedRow(CLAY_ID("RowTargetFps"), 27, CLAY_STRING("Frame rate limit"),
                                  CLAY_STRING("Maximum frames per second for desktop effects"), fpsLabels, 4, fpsIdx, s, 55, c,
                                  mouse, &picked)) {
            s->compTargetFps = fpsVals[picked];
            SaveDeskComp(s);
        }
    }
}

/* ── Desktop: Notifications ──────────────────────────────────────────────── */

static bool Settings_SendTestNotification(void) {
    char output[128];
    const char* const args[] = {"notify-send", "-a", "XDE Settings", "Test notification",
                               "This is how a notification appears with your current settings.", NULL};
    return BackendUtil_RunCapture(args, output, sizeof(output), NULL) || Settings_SendRawIpc("NOTIFY_TEST\n");
}

void Settings_RenderNotificationsPage(SettingsState* s, const SettingsColors* c, UiMouseState mouse) {
    CLAY(CLAY_ID("NotificationsCard"),
         {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                     .padding = {.left = 16, .right = 16, .top = 2, .bottom = 2},
                     .layoutDirection = CLAY_TOP_TO_BOTTOM},
          .cornerRadius = CLAY_CORNER_RADIUS(10),
          .backgroundColor = c->cardBg,
          .border = {.width = {.left = 1, .right = 1, .top = 1, .bottom = 1}, .color = c->border}}) {
        if (Settings_SwitchRow(CLAY_ID("NotifRowDnd"), CLAY_ID("SwitchNotifDnd"), "Do Not Disturb",
                               "Silence non-critical notification banners", &s->notificationsDndSwitch, c, mouse)) {
            Settings_SendStateCmd(s, Settings_Fmt("SET_NOTIF_DND dnd=%d\n", s->notificationsDndSwitch.checked ? 1 : 0),
                                  false);
        }

        Settings_Divider(c->divider);

        const Clay_String toLabels[4] = {CLAY_STRING("3 sec"), CLAY_STRING("5 sec"), CLAY_STRING("8 sec"),
                                         CLAY_STRING("12 sec")};
        const int toVals[4] = {3000, 5000, 8000, 12000};
        int toIdx = (s->notifTimeoutMs <= 3500) ? 0
                    : ((s->notifTimeoutMs <= 6500) ? 1 : ((s->notifTimeoutMs <= 10000) ? 2 : 3));
        int picked = 0;
        if (Settings_SegmentedRow(CLAY_ID("NotifRowTimeout"), 28, CLAY_STRING("Banner duration"),
                                  CLAY_STRING("Auto-dismiss delay for normal notifications"), toLabels, 4, toIdx, s, 59,
                                  c, mouse, &picked)) {
            s->notifTimeoutMs = toVals[picked];
            Settings_SendStateCmd(s, Settings_Fmt("SET_NOTIF_TIMEOUT ms=%d\n", s->notifTimeoutMs), false);
        }

        Settings_Divider(c->divider);

        Settings_InfoRow(CLAY_STRING("Banner position"), CLAY_STRING("Banners appear beside the panel."),
                         Settings_DynamicString(s->panelbarPosition == XDE_PANELBAR_POS_BOTTOM ? "Bottom" : "Top"), c);

        Settings_Divider(c->divider);
        if (s->notificationsDndSwitch.checked) {
            Settings_InfoRow(CLAY_STRING("Test notification"), CLAY_STRING("Turn off Do Not Disturb to preview a banner."),
                             CLAY_STRING("Paused"), c);
        } else if (Settings_ButtonRow(CLAY_ID("NotifRowTest"), CLAY_ID("BtnTestNotif"), "Test notification",
                                      "Preview a banner with these settings", "Send test", BUTTON_VARIANT_OUTLINE,
                                      &s->btns[0], c, mouse) && !Settings_SendTestNotification()) {
            Settings_SetError(s, "The notification service did not accept the test.");
        }
    }
}

/* ── Desktop: Keyboard Shortcuts ─────────────────────────────────────────── */

void Settings_HandleShortcutKeyEvent(SettingsState* s, const SDL_Event* ev) {
    if (!s || s->capturingShortcutIdx < 0 || !ev || ev->type != SDL_EVENT_KEY_DOWN) {
        return;
    }
    SDL_Keycode key = ev->key.key;
    if (key == SDLK_LGUI || key == SDLK_RGUI || key == SDLK_LALT || key == SDLK_RALT || key == SDLK_LCTRL ||
        key == SDLK_RCTRL || key == SDLK_LSHIFT || key == SDLK_RSHIFT) {
        return;
    }
    if (key == SDLK_ESCAPE) {
        s->capturingShortcutIdx = -1;
        return;
    }

    const char* keyName = NULL;
    char singleChar[2] = {0, 0};
    if (key >= SDLK_A && key <= SDLK_Z) {
        singleChar[0] = (char)('a' + (key - SDLK_A));
        keyName = singleChar;
    } else if (key >= SDLK_0 && key <= SDLK_9) {
        singleChar[0] = (char)('0' + (key - SDLK_0));
        keyName = singleChar;
    } else if (key == SDLK_RETURN) {
        keyName = "Return";
    } else if (key == SDLK_SPACE) {
        keyName = "Space";
    } else if (key == SDLK_TAB) {
        keyName = "Tab";
    } else if (key == SDLK_LEFT) {
        keyName = "Left";
    } else if (key == SDLK_RIGHT) {
        keyName = "Right";
    } else if (key == SDLK_UP) {
        keyName = "Up";
    } else if (key == SDLK_DOWN) {
        keyName = "Down";
    } else if (key == SDLK_PRINTSCREEN || ev->key.scancode == SDL_SCANCODE_PRINTSCREEN) {
        keyName = "PrintScreen";
    } else if (key >= SDLK_F1 && key <= SDLK_F12) {
        keyName = Settings_Fmt("F%d", (int)(key - SDLK_F1 + 1));
    }
    if (!keyName) {
        return;
    }

    SDL_Keymod mod = ev->key.mod;
    char combo[64] = {0};
    if (mod & SDL_KMOD_GUI) {
        strcat(combo, "Super+");
    }
    if (mod & SDL_KMOD_ALT) {
        strcat(combo, "Alt+");
    }
    if (mod & SDL_KMOD_CTRL) {
        strcat(combo, "Ctrl+");
    }
    if (mod & SDL_KMOD_SHIFT) {
        strcat(combo, "Shift+");
    }
    if (strcmp(keyName, "PrintScreen") != 0 && !(mod & (SDL_KMOD_GUI | SDL_KMOD_CTRL | SDL_KMOD_ALT))) {
        Settings_SetError(s, "Include Super, Ctrl or Alt in the shortcut.");
        return;
    }
    strncat(combo, keyName, sizeof(combo) - strlen(combo) - 1);

    int idx = s->capturingShortcutIdx;
    if (idx >= 0 && idx < g_keybindCount) {
        for (int i = 0; i < g_keybindCount; i++) {
            if (i != idx && !SDL_strcasecmp(g_keybinds[i].combo, combo)) {
                Settings_SetError(s, Settings_Fmt("%s is already assigned to %s.", combo, g_keybinds[i].title));
                return;
            }
        }
        char previous[64];
        SDL_strlcpy(previous, g_keybinds[idx].combo, sizeof(previous));
        SDL_strlcpy(g_keybinds[idx].combo, combo, sizeof(g_keybinds[idx].combo));
        if (Backend_SaveKeybinds(g_keybinds, g_keybindCount)) {
            bool reloaded = Settings_SendRawIpc("RELOAD_KEYBINDS\n");
            Settings_SetToast(s, reloaded ? Settings_Fmt("%s uses %s.", g_keybinds[idx].title, combo)
                                         : "Shortcut saved for the next XDE session.");
        } else {
            SDL_strlcpy(g_keybinds[idx].combo, previous, sizeof(g_keybinds[idx].combo));
            Settings_SetError(s, "Could not save the keyboard shortcut.");
        }
    }
    s->capturingShortcutIdx = -1;
}

void Settings_RenderDesktopShortcutsPage(SettingsState* s, const SettingsColors* c, UiMouseState mouse) {
    if (!g_keybindsLoaded) {
        g_keybindsLoaded = true;
        Backend_LoadKeybinds(g_keybinds, &g_keybindCount);
    }

    Settings_Note("Edit a shortcut", "Select a shortcut and press the new keys. Press Esc to cancel.", c);
    CLAY(CLAY_ID("ShortcutsCard"),
         {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                     .padding = {.left = 16, .right = 16, .top = 2, .bottom = 2},
                     .layoutDirection = CLAY_TOP_TO_BOTTOM},
          .cornerRadius = CLAY_CORNER_RADIUS(10),
          .backgroundColor = c->cardBg,
          .border = {.width = {.left = 1, .right = 1, .top = 1, .bottom = 1}, .color = c->border}}) {
        for (int i = 0; i < g_keybindCount; i++) {
            if (i > 0) {
                Settings_Divider(c->divider);
            }
            bool capturing = (s->capturingShortcutIdx == i);
            const char* btnLbl = capturing ? "Press keys..." : g_keybinds[i].combo;
            ButtonVariant var = capturing ? BUTTON_VARIANT_DARK : BUTTON_VARIANT_OUTLINE;
            if (Settings_ButtonRow(CLAY_IDI("KbRow", i), CLAY_IDI("KbBtn", i), g_keybinds[i].title,
                                   g_keybinds[i].subtitle, btnLbl, var, &s->btns[i], c, mouse)) {
                s->capturingShortcutIdx = capturing ? -1 : i;
                Settings_UnfocusAllInputs(s);
            }
        }
    }

    CLAY(CLAY_ID("ShortcutsResetCard"),
         {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                     .padding = {.left = 16, .right = 16, .top = 2, .bottom = 2},
                     .layoutDirection = CLAY_TOP_TO_BOTTOM},
          .cornerRadius = CLAY_CORNER_RADIUS(10),
          .backgroundColor = c->cardBg,
          .border = {.width = {.left = 1, .right = 1, .top = 1, .bottom = 1}, .color = c->border}}) {
        if (Settings_ButtonRow(CLAY_ID("KbResetRow"), CLAY_ID("KbResetBtn"), "Reset shortcuts",
                               s->confirmResetAll ? "This replaces your custom XDE shortcuts." : "Restore XDE defaults",
                               s->confirmResetAll ? "Confirm reset" : "Restore defaults",
                               BUTTON_VARIANT_OUTLINE, &s->btns[30], c, mouse)) {
            s->capturingShortcutIdx = -1;
            if (s->confirmResetAll) {
                s->confirmResetAll = false;
                if (Backend_ResetKeybinds(g_keybinds, g_keybindCount)) {
                    Settings_SendRawIpc("RELOAD_KEYBINDS\n");
                    Settings_SetToast(s, "Keyboard shortcuts restored.");
                } else {
                    Settings_SetError(s, "Could not restore the shortcut defaults.");
                }
            } else {
                s->confirmResetAll = true;
            }
        }
        if (s->confirmResetAll && Settings_ActionButton(CLAY_ID("ShortcutResetCancel"), CLAY_STRING("Cancel"),
                                                        BUTTON_VARIANT_OUTLINE, &s->btns[31], mouse)) {
            s->confirmResetAll = false;
        }
    }
}
