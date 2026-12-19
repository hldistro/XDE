#include "backend_util.h"
#include "settings_backend.h"
#include "settings_common.h"

#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <time.h>

static SettingsPowerState g_power = {0};
static SettingsA11yExtra g_a11y = {0};
static SettingsInputState g_a11yInput = {0};
static SettingsSysInfo g_aboutInfo = {0};
static SettingsUpdatesState g_updates = {0};
static SettingsDateTimeState g_dt = {0};
static SettingsLangRegionState g_lang = {0};
static SettingsUsersState g_users = {0};
static SettingsBootState g_boot = {0};

/* ── Power & Battery ─────────────────────────────────────────────────────── */

void Settings_RenderPowerModesPage(SettingsState* s, const SettingsColors* c, UiMouseState mouse) {
    if (!g_power.loaded) {
        Backend_RefreshPower(&g_power);
    }
    CLAY(CLAY_ID("PowerStatusCard"),
         {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM,
                     .padding = {.left = 16, .right = 16, .top = 4, .bottom = 4}},
          .cornerRadius = CLAY_CORNER_RADIUS(12), .backgroundColor = c->cardBg,
          .border = {.width = {1, 1, 1, 1, 0}, .color = c->border}}) {
        Settings_InfoRow(CLAY_STRING("Power source"),
                         Settings_DynamicString(g_power.hasBattery ? g_power.batteryStatus : "No battery detected"),
                         Settings_DynamicString(g_power.hasBattery ? Settings_Fmt("%d%%", g_power.batteryPct) : "AC power"), c);
        Settings_Divider(c->divider);
        if (g_power.hasPowerProfilesCtl) {
            const Clay_String profiles[] = {CLAY_STRING("Power Saver"), CLAY_STRING("Balanced"), CLAY_STRING("Performance")};
            int picked;
            if (Settings_SegmentedRow(CLAY_ID("PowerProfile"), 50, CLAY_STRING("Power profile"),
                                      CLAY_STRING("Trade battery life for performance when needed."), profiles,
                                      3, g_power.activeProfile, s, 100, c, mouse, &picked)) {
                if (Backend_SetPowerProfile(&g_power, picked)) {
                    Settings_SetToast(s, "Power profile updated.");
                } else {
                    Settings_SetError(s, "This power profile is unavailable or the system denied the change.");
                }
            }
        } else {
            Settings_InfoRow(CLAY_STRING("Power profiles"), CLAY_STRING("The system power profile service is unavailable."),
                             Settings_DynamicString(g_power.governor[0] ? g_power.governor : "System-managed"), c);
        }
        Settings_Divider(c->divider);
        if (Settings_ButtonRow(CLAY_ID("PowerRefreshRow"), CLAY_ID("PowerRefresh"), "Power status", "",
                               "Refresh", BUTTON_VARIANT_OUTLINE, &s->btns[0], c, mouse)) {
            Backend_RefreshPower(&g_power);
        }
    }
}

void Settings_RenderPowerSleepPage(SettingsState* s, const SettingsColors* c, UiMouseState mouse) {
    if (!g_power.loaded) {
        Backend_RefreshPower(&g_power);
    }
    CLAY(CLAY_ID("ScreenSleep"),
         {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM,
                     .padding = {.left = 16, .right = 16, .top = 4, .bottom = 4}},
          .cornerRadius = CLAY_CORNER_RADIUS(12), .backgroundColor = c->cardBg,
          .border = {.width = {1, 1, 1, 1, 0}, .color = c->border}}) {
        if (g_power.canSetScreenTimeout) {
            const Clay_String labels[] = {CLAY_STRING("5 min"), CLAY_STRING("10 min"), CLAY_STRING("15 min"),
                                          CLAY_STRING("30 min"), CLAY_STRING("Never")};
            const int minutes[] = {5, 10, 15, 30, 0};
            int current = -1;
            for (int i = 0; i < (int)SDL_arraysize(minutes); i++) {
                if (g_power.screenOffMin == minutes[i]) {
                    current = i;
                    break;
                }
            }
            int picked;
            if (Settings_SegmentedRow(CLAY_ID("ScreenTimeout"), 51,
                                      Settings_DynamicString(g_power.hasDpms ? "Turn off display after" : "Blank display after"),
                                      Settings_DynamicString(g_power.screenOffMin
                                                                 ? Settings_Fmt("Current timeout: %d min", g_power.screenOffMin)
                                                                 : "Current timeout: Never"),
                                      labels, SDL_arraysize(labels), current, s, 104, c, mouse, &picked)) {
                if (!Backend_SetScreenTimeout(&g_power, minutes[picked])) {
                    Settings_SetError(s, "The session could not change the screen timeout.");
                }
            }
        } else {
            Settings_InfoRow(CLAY_STRING("Display timeout"), CLAY_STRING("The X11 display controls are unavailable."),
                             CLAY_STRING("System-managed"), c);
        }
        Settings_Divider(c->divider);
        if (XdeSystemTheme_HasCommand("systemctl")) {
            if (Settings_ButtonRow(CLAY_ID("SleepNowRow"), CLAY_ID("SleepNow"), "Suspend this computer",
                                   "The system controls automatic suspend and wake behavior.", "Suspend",
                                   BUTTON_VARIANT_OUTLINE, &s->btns[0], c, mouse) && !Backend_SuspendNow()) {
                Settings_SetError(s, "The system could not suspend.");
            }
        } else {
            Settings_InfoRow(CLAY_STRING("Suspend"), CLAY_STRING("Your session controls automatic sleep."),
                             CLAY_STRING("System-managed"), c);
        }
    }
}

void Settings_RenderPowerLidPage(SettingsState* s, const SettingsColors* c, UiMouseState mouse) {
    if (!g_power.loaded) {
        Backend_RefreshPower(&g_power);
    }
    if (!g_power.hasLid) {
        Settings_Note("No laptop lid sensor found", "Display timeout and manual suspend are available in Screen & Sleep.", c);
        Settings_PageLink(ITEM_PWR_SLEEP, mouse, c);
        return;
    }
    CLAY(CLAY_ID("LidStatus"),
         {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM,
                     .padding = {.left = 16, .right = 16, .top = 4, .bottom = 4}},
          .cornerRadius = CLAY_CORNER_RADIUS(12), .backgroundColor = c->cardBg,
          .border = {.width = {1, 1, 1, 1, 0}, .color = c->border}}) {
        Settings_InfoRow(CLAY_STRING("Lid sensor"), CLAY_STRING("Current state"),
                         Settings_DynamicString(g_power.lidState), c);
        Settings_Divider(c->divider);
        Settings_InfoRow(CLAY_STRING("On battery"), CLAY_STRING("System lid action"),
                         Settings_DynamicString(g_power.lidBatteryAction), c);
        Settings_Divider(c->divider);
        Settings_InfoRow(CLAY_STRING("Plugged in"), CLAY_STRING("System lid action"),
                         Settings_DynamicString(g_power.lidAcAction), c);
        Settings_Divider(c->divider);
        if (Settings_ButtonRow(CLAY_ID("LidRefreshRow"), CLAY_ID("LidRefresh"), "Lid behavior", "",
                               "Refresh", BUTTON_VARIANT_OUTLINE, &s->btns[0], c, mouse)) {
            Backend_RefreshPower(&g_power);
        }
    }
}

/* ── Accessibility ───────────────────────────────────────────────────────── */

void Settings_RenderA11yReaderPage(SettingsState* s, const SettingsColors* c, UiMouseState mouse) {
    Backend_LoadA11yExtra(&g_a11y);

    if (!g_a11y.hasOrca && !g_a11y.hasSpeech) {
        Settings_Note("Screen reader unavailable", "Install Orca for supported applications and Speech Dispatcher or eSpeak NG for a voice sample.", c);
        Settings_PageLink(ITEM_A11Y_ZOOM, mouse, c);
        return;
    }
    CLAY(CLAY_ID("ScreenReaderCard"),
         {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM,
                     .padding = {.left = 16, .right = 16, .top = 4, .bottom = 4}},
          .cornerRadius = CLAY_CORNER_RADIUS(12), .backgroundColor = c->cardBg,
          .border = {.width = {1, 1, 1, 1, 0}, .color = c->border}}) {
        if (g_a11y.hasOrca) {
            s->switches[0].checked = g_a11y.readerEnabled;
            if (Settings_SwitchRow(CLAY_ID("OrcaRow"), CLAY_ID("OrcaSwitch"), "Orca",
                                   "Read supported desktop applications aloud", &s->switches[0], c, mouse)) {
                Backend_SetScreenReader(&g_a11y, s->switches[0].checked);
            }
        } else {
            Settings_InfoRow(CLAY_STRING("Orca"), CLAY_STRING("Install Orca for spoken navigation."),
                             CLAY_STRING("Unavailable"), c);
        }
        if (g_a11y.hasSpeech) {
            Settings_Divider(c->divider);
            if (XdeSystemTheme_HasCommand("espeak-ng")) {
                const Clay_String rates[] = {CLAY_STRING("Slow"), CLAY_STRING("Normal"), CLAY_STRING("Fast")};
                int picked;
                if (Settings_SegmentedRow(CLAY_ID("SampleSpeechRate"), 55, CLAY_STRING("Sample rate"),
                                          CLAY_STRING("Set the speed of the sample phrase."), rates, 3,
                                          g_a11y.speechRate, s, 120, c, mouse, &picked)) {
                    g_a11y.speechRate = picked;
                }
            }
            if (Settings_ButtonRow(CLAY_ID("VoiceSampleRow"), CLAY_ID("VoiceSample"), "Voice sample", "",
                                   "Play sample", BUTTON_VARIANT_OUTLINE, &s->btns[0], c, mouse)) {
                Backend_TestSpeech(g_a11y.speechRate);
            }
        }
    }
}

void Settings_RenderA11yZoomPage(SettingsState* s, const SettingsColors* c, UiMouseState mouse) {
    Backend_LoadA11yExtra(&g_a11y);

    int picked = 0;
    CLAY(CLAY_ID("A11yZoomCard"),
         {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                     .padding = {.left = 16, .right = 16, .top = 2, .bottom = 2},
                     .layoutDirection = CLAY_TOP_TO_BOTTOM},
          .cornerRadius = CLAY_CORNER_RADIUS(10),
          .backgroundColor = c->cardBg,
          .border = {.width = {.left = 1, .right = 1, .top = 1, .bottom = 1}, .color = c->border}}) {
        const Clay_String zoomLabels[4] = {CLAY_STRING("100%"), CLAY_STRING("125%"), CLAY_STRING("150%"),
                                          CLAY_STRING("175%")};
        const int zoomVals[4] = {100, 125, 150, 175};
        int zIdx = (g_a11y.zoomPct <= 110) ? 0 : ((g_a11y.zoomPct <= 135) ? 1 : ((g_a11y.zoomPct <= 160) ? 2 : 3));
        if (Settings_SegmentedRow(CLAY_ID("RowZoomFactor"), 56, CLAY_STRING("Text scaling"),
                                  CLAY_STRING("Enlarge text in Settings and supported desktop applications"), zoomLabels, 4,
                                  zIdx, s, 123, c, mouse, &picked)) {
            if (Backend_ApplyZoomScale(&g_a11y, zoomVals[picked])) {
                Settings_SetLocalTextScale(g_a11y.zoomPct / 100.0f);
            } else {
                Settings_SetError(s, "Could not save your text scale.");
            }
        }

        Settings_Divider(c->divider);

        s->switches[0].checked = (s->cursorSize >= 40);
        if (Settings_SwitchRow(CLAY_ID("RowLargeCursor"), CLAY_ID("SwLargeCursor"), "Large pointer cursor",
                               "Increase pointer size to 48 px for visibility", &s->switches[0], c, mouse)) {
            s->cursorSize = s->switches[0].checked ? 48 : 24;
            char iEnc[128], cEnc[128], fEnc[128];
            XdeIpc_EncodeStr(s->iconTheme, iEnc, sizeof(iEnc));
            XdeIpc_EncodeStr(s->cursorTheme, cEnc, sizeof(cEnc));
            XdeIpc_EncodeStr(s->fontName, fEnc, sizeof(fEnc));
            Settings_SendStateCmd(
                s, Settings_Fmt("SET_APPEARANCE icon=%s cursor=%s csize=%d font=%s fsize=%d\n", iEnc, cEnc,
                                s->cursorSize, fEnc, s->fontSize),
                false);
            Backend_ApplyAppearance(s, NULL);
        }

        Settings_Divider(c->divider);

        if (Settings_ButtonRow(CLAY_ID("RowLaunchMag"), CLAY_ID("BtnLaunchMag"), "Screen magnifier",
                               "Launch X11 magnifier tool (xmag / kmag)", "Open Magnifier", BUTTON_VARIANT_OUTLINE,
                               &s->btns[0], c, mouse)) {
            if (!Backend_LaunchMagnifier()) {
                Settings_SetError(s, "Install xmag or KMagnifier to use screen magnification.");
            }
        }
    }
}

void Settings_RenderA11yContrastPage(SettingsState* s, const SettingsColors* c, UiMouseState mouse) {
    CLAY(CLAY_ID("A11yContrastCard"),
         {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                     .padding = {.left = 16, .right = 16, .top = 2, .bottom = 2},
                     .layoutDirection = CLAY_TOP_TO_BOTTOM},
          .cornerRadius = CLAY_CORNER_RADIUS(10),
          .backgroundColor = c->cardBg,
          .border = {.width = {.left = 1, .right = 1, .top = 1, .bottom = 1}, .color = c->border}}) {
        if (Settings_SwitchRow(CLAY_ID("RowHighContrast"), CLAY_ID("SwHighContrast"), "High contrast",
                               "Stronger borders, pure contrast text and surfaces across XDE", &s->highContrastSwitch,
                               c, mouse)) {
            Settings_SendStateCmd(s, Settings_Fmt("SET_A11Y contrast=%d trans=%d\n",
                                                  s->highContrastSwitch.checked ? 1 : 0,
                                                  s->reduceTransparencySwitch.checked ? 1 : 0),
                                  false);
        }

        Settings_Divider(c->divider);

        if (Settings_SwitchRow(CLAY_ID("RowReduceTrans"), CLAY_ID("SwReduceTrans"), "Reduce transparency",
                               "Disable compositor blur and window opacity overrides", &s->reduceTransparencySwitch,
                               c, mouse)) {
            Settings_SendStateCmd(s, Settings_Fmt("SET_A11Y contrast=%d trans=%d\n",
                                                  s->highContrastSwitch.checked ? 1 : 0,
                                                  s->reduceTransparencySwitch.checked ? 1 : 0),
                                  false);

        }
    }
}

void Settings_RenderA11yStickyPage(SettingsState* s, const SettingsColors* c, UiMouseState mouse) {
    if (!g_a11yInput.loaded) {
        Backend_RefreshInput(&g_a11yInput);
    }

    if (!g_a11yInput.hasAccessX) {
        Settings_Note("Typing assistance unavailable", "The display server did not provide keyboard accessibility controls.", c);
        Settings_PageLink(ITEM_DEV_KEYBOARD, mouse, c);
        return;
    }
    CLAY(CLAY_ID("A11yStickyCard"),
         {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                     .padding = {.left = 16, .right = 16, .top = 2, .bottom = 2},
                     .layoutDirection = CLAY_TOP_TO_BOTTOM},
          .cornerRadius = CLAY_CORNER_RADIUS(10),
          .backgroundColor = c->cardBg,
          .border = {.width = {.left = 1, .right = 1, .top = 1, .bottom = 1}, .color = c->border}}) {
        s->switches[0].checked = g_a11yInput.stickyKeys;
        if (Settings_SwitchRow(CLAY_ID("RowStickyKeys"), CLAY_ID("SwStickyKeys"), "Sticky keys",
                               "Latch Shift, Ctrl and Alt keys sequentially via XKB AccessX", &s->switches[0], c,
                               mouse)) {
            g_a11yInput.stickyKeys = s->switches[0].checked;
            if (!Backend_ApplyAccessX(&g_a11yInput)) {
                Backend_RefreshInput(&g_a11yInput);
                Settings_SetError(s, "The display server did not accept the keyboard change.");
            }
        }

        Settings_Divider(c->divider);

        s->switches[1].checked = g_a11yInput.slowKeys;
        if (Settings_SwitchRow(CLAY_ID("RowSlowKeys"), CLAY_ID("SwSlowKeys"), "Slow keys",
                               "Require brief hold before key press registers", &s->switches[1], c, mouse)) {
            g_a11yInput.slowKeys = s->switches[1].checked;
            if (!Backend_ApplyAccessX(&g_a11yInput)) {
                Backend_RefreshInput(&g_a11yInput);
                Settings_SetError(s, "The display server did not accept the keyboard change.");
            }
        }

        Settings_Divider(c->divider);

        s->switches[2].checked = g_a11yInput.bounceKeys;
        if (Settings_SwitchRow(CLAY_ID("RowBounceKeys"), CLAY_ID("SwBounceKeys"), "Bounce keys",
                               "Ignore rapid accidental repeat presses of the same key", &s->switches[2], c, mouse)) {
            g_a11yInput.bounceKeys = s->switches[2].checked;
            if (!Backend_ApplyAccessX(&g_a11yInput)) {
                Backend_RefreshInput(&g_a11yInput);
                Settings_SetError(s, "The display server did not accept the keyboard change.");
            }
        }

        Settings_Divider(c->divider);

        s->switches[3].checked = g_a11yInput.accessXBell;
        if (Settings_SwitchRow(CLAY_ID("RowAxBell"), CLAY_ID("SwAxBell"), "AccessX modifier bell",
                               "Audible feedback when sticky or slow keys trigger", &s->switches[3], c, mouse)) {
            g_a11yInput.accessXBell = s->switches[3].checked;
            if (!Backend_ApplyAccessX(&g_a11yInput)) {
                Backend_RefreshInput(&g_a11yInput);
                Settings_SetError(s, "The display server did not accept the keyboard change.");
            }
        }
    }
}

/* ── System: About ───────────────────────────────────────────────────────── */

bool Settings_RenderSystemAbout(SettingsState* s, const SettingsColors* c, const SystemStatusSnapshot* status,
                                UiMouseState mouse) {
    Backend_GetSysInfo(&g_aboutInfo, false);
    bool quitRequested = false;

    CLAY(CLAY_ID("SystemAboutInfoCard"),
         {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                     .padding = {.left = 16, .right = 16, .top = 2, .bottom = 2},
                     .layoutDirection = CLAY_TOP_TO_BOTTOM},
          .cornerRadius = CLAY_CORNER_RADIUS(10),
          .backgroundColor = c->cardBg,
          .border = {.width = {.left = 1, .right = 1, .top = 1, .bottom = 1}, .color = c->border}}) {
        Settings_InfoRow(CLAY_STRING("Desktop"), CLAY_STRING("UI & compositor shell"),
                         CLAY_STRING("XDE (SDL3 + Clay + Vane)"), c);
        Settings_Divider(c->divider);
        Settings_InfoRow(CLAY_STRING("Operating System"), CLAY_STRING("Distribution and kernel release"),
                         Settings_DynamicString(
                             Settings_Fmt("%s (%s %s)", g_aboutInfo.osName, g_aboutInfo.kernel, g_aboutInfo.arch)),
                         c);
        Settings_Divider(c->divider);
        Settings_InfoRow(CLAY_STRING("Device"), CLAY_STRING("Hardware model and uptime"),
                         Settings_DynamicString(
                             Settings_Fmt("%s · up %s", g_aboutInfo.productModel, g_aboutInfo.uptimeStr)),
                         c);
        Settings_Divider(c->divider);
        Settings_InfoRow(CLAY_STRING("Processor"),
                         Settings_DynamicString(Settings_Fmt("%d logical cores", g_aboutInfo.cpuCores)),
                         Settings_DynamicString(g_aboutInfo.cpuModel), c);
        Settings_Divider(c->divider);
        Settings_InfoRow(CLAY_STRING("Memory"), CLAY_STRING("Physical RAM available / total"),
                         Settings_DynamicString(
                             Settings_Fmt("%.1f / %.1f GiB", g_aboutInfo.memAvailGb, g_aboutInfo.memTotalGb)),
                         c);
        Settings_Divider(c->divider);
        Settings_InfoRow(CLAY_STRING("Graphics"), CLAY_STRING("Display controller"),
                         Settings_DynamicString(g_aboutInfo.gpuName), c);
        Settings_Divider(c->divider);
        Settings_InfoRow(CLAY_STRING("Keyboard layout"), CLAY_STRING("Active XKB input group"),
                         Settings_DynamicString(status->layoutCode), c);
    }

    CLAY(CLAY_ID("SystemAboutCtrlCard"),
         {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                     .padding = {.left = 16, .right = 16, .top = 2, .bottom = 2},
                     .layoutDirection = CLAY_TOP_TO_BOTTOM},
          .cornerRadius = CLAY_CORNER_RADIUS(10),
          .backgroundColor = c->cardBg,
          .border = {.width = {.left = 1, .right = 1, .top = 1, .bottom = 1}, .color = c->border}}) {
        if (Settings_ButtonRow(CLAY_ID("RowRestartCompositor"), CLAY_ID("BtnRestartComp"), "Compositor",
                               "Reload xde-compositor", "Restart", BUTTON_VARIANT_OUTLINE, &s->btns[0], c, mouse)) {
            Settings_SendRawIpc("RESTART_COMPOSITOR\n");
        }

        Settings_Divider(c->divider);

        if (Settings_ButtonRow(CLAY_ID("RowRestartWm"), CLAY_ID("BtnRestartWm"), "Window manager",
                               "Hot-restart xde-wm", "Restart", BUTTON_VARIANT_OUTLINE, &s->btns[1], c, mouse)) {
            Settings_SendRawIpc("RESTART_WM\n");
        }

        Settings_Divider(c->divider);

        if (Settings_ButtonRow(CLAY_ID("RowQuitDe"), CLAY_ID("BtnQuitDe"), "Desktop session",
                               s->confirmQuitDe ? "Click again to confirm ending XDE session" : "Exit XDE desktop",
                               s->confirmQuitDe ? "Confirm Exit" : "Log Out", BUTTON_VARIANT_OUTLINE, &s->btns[2], c,
                               mouse)) {
            if (s->confirmQuitDe) {
                Settings_SendRawIpc("QUIT_DE\n");
                quitRequested = true;
            } else {
                s->confirmQuitDe = true;
            }
        }

        Settings_Divider(c->divider);

        if (Settings_ButtonRow(CLAY_ID("RowQuitSession"), CLAY_ID("BtnQuitApp"), "Settings", "Close settings window",
                               "Quit", BUTTON_VARIANT_DARK, &s->btns[3], c, mouse)) {
            quitRequested = true;
        }
    }

    return quitRequested;
}

/* ── System: Updates ─────────────────────────────────────────────────────── */

void Settings_RenderSystemUpdatesPage(SettingsState* s, const SettingsColors* c, UiMouseState mouse) {
    Backend_LoadUpdateStatus(&g_updates);
    if (!g_updates.pkgManager[0]) {
        Settings_Note("Package manager unavailable", "Use your distribution's software manager to check for updates.", c);
        return;
    }
    CLAY(CLAY_ID("UpdatesCard"),
         {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM,
                     .padding = {.left = 16, .right = 16, .top = 4, .bottom = 4}},
          .cornerRadius = CLAY_CORNER_RADIUS(12), .backgroundColor = c->cardBg,
          .border = {.width = {1, 1, 1, 1, 0}, .color = c->border}}) {
        const char* detail = g_updates.failed ? "The package manager did not complete the check."
            : !g_updates.checked ? Settings_Fmt("Package manager: %s", g_updates.pkgManager)
            : g_updates.pendingCount == 0 ? "No updates found in the available package metadata."
            : Settings_Fmt("%d packages can be updated.", g_updates.pendingCount);
        if (g_updates.checking) {
            Settings_InfoRow(CLAY_STRING("Checking for updates"), CLAY_STRING("Waiting for the package manager."),
                             CLAY_STRING("In progress"), c);
        } else if (Settings_ButtonRow(CLAY_ID("UpdatesCheckRow"), CLAY_ID("UpdatesCheck"), "Package updates",
                                      detail, g_updates.failed ? "Retry" : "Check now",
                                      BUTTON_VARIANT_DARK, &s->btns[0], c, mouse)) {
            Backend_CheckUpdatesAsync(&g_updates);
        }
    }

    if (g_updates.checked && !g_updates.checking && !g_updates.failed && g_updates.pendingCount > 0 && g_updates.previewLines[0]) {
        Settings_SectionHeader("Pending packages preview", c);
        CLAY(CLAY_ID("UpdPreviewCard"),
             {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                         .padding = {.left = 16, .right = 16, .top = 12, .bottom = 12}},
              .cornerRadius = CLAY_CORNER_RADIUS(10),
              .backgroundColor = c->cardBg,
              .border = {.width = {.left = 1, .right = 1, .top = 1, .bottom = 1}, .color = c->border}}) {
            CLAY_TEXT(Settings_DynamicString(g_updates.previewLines),
                      CLAY_TEXT_CONFIG({.fontId = FONT_ID_GOOGLE_SANS, .fontSize = 12, .textColor = c->muted}));
        }
    }
}

/* ── System: Date & Time ─────────────────────────────────────────────────── */

static bool StrContainsTz(const char* hay, const char* needle) {
    if (!needle || !needle[0]) {
        return true;
    }
    size_t nlen = strlen(needle);
    for (const char* p = hay; *p; p++) {
        if (strncasecmp(p, needle, nlen) == 0) {
            return true;
        }
    }
    return false;
}

void Settings_RenderSystemDateTimePage(SettingsState* s, const SettingsColors* c, UiMouseState mouse) {
    if (!g_dt.loaded) {
        Backend_RefreshDateTime(&g_dt);
    }

    time_t now = time(NULL);
    struct tm* lt = localtime(&now);
    const char* clockStr = "--:--:--";
    if (lt) {
        if (s->clock24h) {
            clockStr = Settings_Fmt("%04d-%02d-%02d  %02d:%02d:%02d", lt->tm_year + 1900, lt->tm_mon + 1, lt->tm_mday,
                                    lt->tm_hour, lt->tm_min, lt->tm_sec);
        } else {
            int h12 = lt->tm_hour % 12;
            if (h12 == 0) {
                h12 = 12;
            }
            clockStr = Settings_Fmt("%04d-%02d-%02d  %d:%02d:%02d %s", lt->tm_year + 1900, lt->tm_mon + 1, lt->tm_mday,
                                    h12, lt->tm_min, lt->tm_sec, lt->tm_hour >= 12 ? "PM" : "AM");
        }
    }

    int picked = 0;
    CLAY(CLAY_ID("DateTimeCard"),
         {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                     .padding = {.left = 16, .right = 16, .top = 2, .bottom = 2},
                     .layoutDirection = CLAY_TOP_TO_BOTTOM},
          .cornerRadius = CLAY_CORNER_RADIUS(10),
          .backgroundColor = c->cardBg,
          .border = {.width = {.left = 1, .right = 1, .top = 1, .bottom = 1}, .color = c->border}}) {
        Settings_InfoRow(CLAY_STRING("Current date & time"), Settings_DynamicString(g_dt.timezone),
                         Settings_DynamicString(clockStr), c);

        Settings_Divider(c->divider);

        if (g_dt.hasTimedatectl) {
            s->switches[0].checked = g_dt.ntpEnabled;
            if (Settings_SwitchRow(CLAY_ID("RowNtp"), CLAY_ID("SwNtp"), "Set time automatically",
                                   "Use the system network time service", &s->switches[0], c, mouse) &&
                !Backend_SetNtp(&g_dt, s->switches[0].checked)) {
                Settings_SetError(s, "The system did not allow the time service to be changed.");
            }
        } else {
            Settings_InfoRow(CLAY_STRING("Automatic time"), CLAY_STRING("Time service unavailable in this session."),
                             CLAY_STRING("System-managed"), c);
        }

        Settings_Divider(c->divider);

        const Clay_String fmtLabels[2] = {CLAY_STRING("24-hour"), CLAY_STRING("12-hour")};
        if (Settings_SegmentedRow(CLAY_ID("RowClockFmt"), 59, CLAY_STRING("Clock format"),
                                  CLAY_STRING("Displayed on panelbar and system clock"), fmtLabels, 2,
                                  s->clock24h ? 0 : 1, s, 132, c, mouse, &picked)) {
            s->clock24h = (picked == 0);
            Settings_SendStateCmd(s, Settings_Fmt("SET_CLOCK_24H h24=%d\n", s->clock24h ? 1 : 0), false);
        }
    }

    if (g_dt.tzCount > 0) {
        Settings_SectionHeader("Time zone", c);
        CLAY(CLAY_ID("TzSearchCard"),
             {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                         .padding = {.left = 14, .right = 14, .top = 10, .bottom = 10},
                         .layoutDirection = CLAY_TOP_TO_BOTTOM,
                         .childGap = 6},
              .cornerRadius = CLAY_CORNER_RADIUS(10),
              .backgroundColor = c->cardBg,
              .border = {.width = {.left = 1, .right = 1, .top = 1, .bottom = 1}, .color = c->border}}) {
            Settings_TextInputBox(CLAY_ID("InTzSearch"), &s->tzSearchInput, "Filter timezones (e.g. Europe, Asia)...",
                                  false, 0.0f, s, c, mouse);
            int shown = 0, matched = 0;
            for (int i = 0; i < g_dt.tzCount; i++) {
                if (!StrContainsTz(g_dt.timezones[i], s->tzSearchInput.buf)) {
                    continue;
                }
                matched++;
                if (shown >= 24) {
                    continue;
                }
                bool active = (strcmp(g_dt.timezone, g_dt.timezones[i]) == 0);
                if (Settings_ChoiceRow(CLAY_IDI("TzOpt", i), shown, g_dt.timezones[i], "",
                                       active ? "Active" : "", active, s, c, mouse)) {
                    if (Backend_SetTimezone(&g_dt, g_dt.timezones[i])) {
                        Settings_SetToast(s, Settings_Fmt("Timezone set to %s", g_dt.timezones[i]));
                    } else {
                        Settings_SetError(s, "The system did not allow the time zone to be changed.");
                    }
                }
                shown++;
            }
            if (!matched) {
                Settings_Note("No matching time zones", "Try a continent or city name.", c);
            } else if (matched > shown) {
                Settings_RowText(Settings_DynamicString(Settings_Fmt("Showing %d of %d time zones", shown, matched)),
                                 CLAY_STRING("Enter a city or region to narrow the results."), c);
            }
        }
    }
}

/* ── System: Language & Region ───────────────────────────────────────────── */

void Settings_RenderSystemLangRegionPage(SettingsState* s, const SettingsColors* c, const SystemStatusSnapshot* status,
                                         UiMouseState mouse) {
    if (!g_lang.loaded) {
        Backend_LoadLangRegion(&g_lang);
    }

    static char pendingLocale[64];
    CLAY(CLAY_ID("LanguageStatus"),
         {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM,
                     .padding = {.left = 16, .right = 16, .top = 4, .bottom = 4}},
          .cornerRadius = CLAY_CORNER_RADIUS(12), .backgroundColor = c->cardBg,
          .border = {.width = {1, 1, 1, 1, 0}, .color = c->border}}) {
        Settings_InfoRow(CLAY_STRING("Current session"), CLAY_STRING("Language and format defaults inherited at sign-in"),
                         Settings_DynamicString(g_lang.currentLang), c);
        Settings_Divider(c->divider);
        Settings_InfoRow(CLAY_STRING("System locale"), CLAY_STRING("New sessions use the system default unless overridden."),
                         Settings_DynamicString(g_lang.systemLang[0] ? g_lang.systemLang : "System-managed"), c);
    }
    Settings_PageLink(ITEM_DEV_KEYBOARD, mouse, c);
    (void)status;
    if (!g_lang.canSetLocale || !g_lang.localeCount) {
        Settings_Note("Locale changes unavailable", "The system locale service or installed UTF-8 locales are unavailable.", c);
        return;
    }
    Settings_SectionHeader("Installed locales", c);
    if (pendingLocale[0]) {
        CLAY(CLAY_ID("LocaleConfirmation"),
             {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM,
                         .padding = {.left = 16, .right = 16, .top = 12, .bottom = 12}, .childGap = 9},
              .cornerRadius = CLAY_CORNER_RADIUS(12), .backgroundColor = c->cardBg,
              .border = {.width = {1, 1, 1, 1, 0}, .color = c->border}}) {
            Settings_RowText(Settings_DynamicString(Settings_Fmt("Use %s for new sessions?", pendingLocale)),
                             CLAY_STRING("Changing the system default may require administrator authorization."), c);
            CLAY_AUTO_ID({.layout = {.childGap = 8}}) {
                if (Settings_ActionButton(CLAY_ID("LocaleApply"), CLAY_STRING("Set system locale"), BUTTON_VARIANT_DARK,
                                          &s->btns[0], mouse)) {
                    if (Backend_SetSystemLocale(&g_lang, pendingLocale)) {
                        Settings_SetToast(s, "System locale changed. Sign in again to use it.");
                        pendingLocale[0] = '\0';
                    } else {
                        Settings_SetError(s, "The system did not accept the locale change.");
                    }
                }
                if (Settings_ActionButton(CLAY_ID("LocaleCancel"), CLAY_STRING("Cancel"), BUTTON_VARIANT_OUTLINE,
                                          &s->btns[1], mouse)) {
                    pendingLocale[0] = '\0';
                }
            }
        }
    }
    CLAY(CLAY_ID("LocaleOptions"),
         {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM,
                     .padding = {.left = 6, .right = 6, .top = 6, .bottom = 6}},
          .cornerRadius = CLAY_CORNER_RADIUS(12), .backgroundColor = c->cardBg,
          .border = {.width = {1, 1, 1, 1, 0}, .color = c->border}}) {
        for (int i = 0; i < g_lang.localeCount; i++) {
            const char* locale = g_lang.locales[i];
            bool current = !strcasecmp(g_lang.systemLang, locale);
            if (Settings_ChoiceRow(CLAY_IDI("LocaleOption", i), i, locale, "", current ? "Current" : "",
                                   current, s, c, mouse) && !current) {
                SDL_strlcpy(pendingLocale, locale, sizeof(pendingLocale));
                Settings_ScrollToTop();
            }
        }
    }
}

/* ── System: Users & Groups ──────────────────────────────────────────────── */

void Settings_RenderSystemUsersPage(SettingsState* s, const SettingsColors* c, UiMouseState mouse) {
    if (!g_users.loaded) {
        Backend_RefreshUsers(&g_users);
    }

    CLAY(CLAY_ID("UsersCard"),
         {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                     .padding = {.left = 16, .right = 16, .top = 2, .bottom = 2},
                     .layoutDirection = CLAY_TOP_TO_BOTTOM},
          .cornerRadius = CLAY_CORNER_RADIUS(10),
          .backgroundColor = c->cardBg,
          .border = {.width = {.left = 1, .right = 1, .top = 1, .bottom = 1}, .color = c->border}}) {
        for (int i = 0; i < g_users.count; i++) {
            if (i > 0) {
                Settings_Divider(c->divider);
            }
            const SettingsUserEntry* u = &g_users.users[i];
            const char* sub = Settings_Fmt("UID %d · %s · Groups: %s", u->uid, u->shell, u->groups);
            Settings_InfoRow(Settings_DynamicString(Settings_Fmt("%s (%s)", u->username, u->fullName)),
                             Settings_DynamicString(sub),
                             Settings_DynamicString(u->isAdmin ? "Administrator" : "Standard"), c);
        }
        Settings_Divider(c->divider);
        if (Settings_ButtonRow(CLAY_ID("RowUsersRefresh"), CLAY_ID("BtnUsersRefresh"), "Refresh accounts",
                               "Reload account and group information", "Refresh", BUTTON_VARIANT_OUTLINE,
                               &s->btns[0], c, mouse)) {
            Backend_RefreshUsers(&g_users);
        }
    }
}

/* ── System: Boot ────────────────────────────────────────────────────────── */

void Settings_RenderSystemBootPage(SettingsState* s, const SettingsColors* c, UiMouseState mouse) {
    if (!g_boot.loaded) {
        Backend_RefreshBoot(&g_boot);
    }

    CLAY(CLAY_ID("BootInfoCard"),
         {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                     .padding = {.left = 16, .right = 16, .top = 2, .bottom = 2},
                     .layoutDirection = CLAY_TOP_TO_BOTTOM},
          .cornerRadius = CLAY_CORNER_RADIUS(10),
          .backgroundColor = c->cardBg,
          .border = {.width = {.left = 1, .right = 1, .top = 1, .bottom = 1}, .color = c->border}}) {
        Settings_InfoRow(CLAY_STRING("Firmware interface"), CLAY_STRING("System boot platform"),
                         Settings_DynamicString(g_boot.firmwareMode), c);
        Settings_Divider(c->divider);
        Settings_InfoRow(CLAY_STRING("Last boot duration"), CLAY_STRING("Reported by systemd-analyze"),
                         Settings_DynamicString(g_boot.bootDuration), c);
        Settings_Divider(c->divider);
        Settings_InfoRow(CLAY_STRING("Boot menu timeout"), CLAY_STRING("Configured bootloader wait time"),
                         Settings_DynamicString(Settings_Fmt("%d seconds", g_boot.bootTimeoutSec)), c);
        Settings_Divider(c->divider);
        Settings_InfoRow(CLAY_STRING("Kernel parameters"),
                         Settings_DynamicString(g_boot.kernelCmdline[0] ? g_boot.kernelCmdline : "Unavailable"),
                         CLAY_STRING("/proc/cmdline"), c);
    }

    if (g_boot.entryCount > 0) {
        Settings_SectionHeader("Boot entries", c);
        CLAY(CLAY_ID("BootEntriesCard"),
             {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                         .padding = {.left = 16, .right = 16, .top = 2, .bottom = 2},
                         .layoutDirection = CLAY_TOP_TO_BOTTOM},
              .cornerRadius = CLAY_CORNER_RADIUS(10),
              .backgroundColor = c->cardBg,
              .border = {.width = {.left = 1, .right = 1, .top = 1, .bottom = 1}, .color = c->border}}) {
            for (int i = 0; i < g_boot.entryCount; i++) {
                if (i > 0) {
                    Settings_Divider(c->divider);
                }
                Settings_InfoRow(Settings_DynamicString(g_boot.bootEntries[i]),
                                 CLAY_STRING("Discovered boot loader entry"), CLAY_STRING("Configured"), c);
            }
        }
    }

    Settings_SectionHeader("Restart options", c);
    CLAY(CLAY_ID("BootActionsCard"),
         {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                     .padding = {.left = 16, .right = 16, .top = 2, .bottom = 2},
                     .layoutDirection = CLAY_TOP_TO_BOTTOM},
          .cornerRadius = CLAY_CORNER_RADIUS(10),
          .backgroundColor = c->cardBg,
          .border = {.width = {.left = 1, .right = 1, .top = 1, .bottom = 1}, .color = c->border}}) {
        if (Settings_ButtonRow(CLAY_ID("RowReboot"), CLAY_ID("BtnReboot"), "Restart computer",
                               s->confirmReboot ? "Click again to confirm system reboot" : "Reboot system immediately",
                               s->confirmReboot ? "Confirm Reboot" : "Restart", BUTTON_VARIANT_OUTLINE, &s->btns[0], c,
                               mouse)) {
            if (s->confirmReboot) {
                s->confirmReboot = false;
                if (!Backend_RebootSystem(false)) {
                    Settings_SetError(s, "The system could not restart.");
                }
            } else {
                s->confirmReboot = true;
            }
        }

        if (s->confirmReboot || s->confirmRebootUefi) {
            if (Settings_ActionButton(CLAY_ID("CancelReboot"), CLAY_STRING("Cancel restart"), BUTTON_VARIANT_OUTLINE,
                                      &s->btns[2], mouse)) {
                s->confirmReboot = false;
                s->confirmRebootUefi = false;
            }
        }
        if (g_boot.isUefi) {
            Settings_Divider(c->divider);
            if (Settings_ButtonRow(CLAY_ID("RowRebootUefi"), CLAY_ID("BtnRebootUefi"), "Reboot to UEFI Firmware",
                                   s->confirmRebootUefi ? "Click again to enter BIOS/UEFI setup"
                                                        : "Restart directly into UEFI setup utility",
                                   s->confirmRebootUefi ? "Confirm UEFI" : "UEFI Setup", BUTTON_VARIANT_OUTLINE,
                                   &s->btns[1], c, mouse)) {
                if (s->confirmRebootUefi) {
                    s->confirmRebootUefi = false;
                    if (!Backend_RebootSystem(true)) {
                        Settings_SetError(s, "Restarting into firmware setup is unavailable.");
                    }
                } else {
                    s->confirmRebootUefi = true;
                }
            }
        }
    }
}
