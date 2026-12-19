#define _POSIX_C_SOURCE 200809L
#include "backend_util.h"
#include "settings_backend.h"
#include "settings_common.h"

#include <stdio.h>
#include <string.h>

static SettingsDisplayState g_disp = {0};
static SettingsAudioExtra g_audio = {0};
static SettingsInputState g_input = {0};
static SettingsPrintersState g_printers = {0};
static SettingsBtState g_bt = {0};
static bool g_btLoaded = false;
static SettingsDevicePrivState g_camMic = {0};

/* ── Devices: Displays ───────────────────────────────────────────────────── */

static struct {
    Uint64 deadline;
    SettingsDisplayOutput previous;
    ButtonState keep;
    ButtonState revert;
} g_displayTrial;

bool Settings_DisplayTrialActive(void) {
    return g_displayTrial.deadline != 0;
}

void Settings_RevertDisplayTrial(SettingsState* s) {
    if (!Settings_DisplayTrialActive()) {
        return;
    }
    g_displayTrial.deadline = 0;
    Backend_RefreshDisplays(&g_disp);
    const SettingsDisplayOutput* previous = &g_displayTrial.previous;
    for (int i = 0; i < g_disp.outputCount; i++) {
        const SettingsDisplayOutput* output = &g_disp.outputs[i];
        if (strcmp(output->name, previous->name)) {
            continue;
        }
        int mode = -1;
        if (previous->activeModeIdx >= 0) {
            for (int j = 0; j < output->modeCount; j++) {
                if (!strcmp(output->modes[j], previous->modes[previous->activeModeIdx])) {
                    mode = j;
                    break;
                }
            }
        }
        bool restored = false;
        if (previous->currentW <= 0) {
            char response[128];
            const char* const off[] = {"xrandr", "--output", output->name, "--off", NULL};
            restored = BackendUtil_RunCapture(off, response, sizeof(response), NULL);
            if (restored) {
                Backend_RefreshDisplays(&g_disp);
            }
        } else if (mode >= 0) {
            restored = Backend_ApplyDisplayMode(&g_disp, i, mode, previous->rotation, previous->primary);
        }
        if (restored) {
            Settings_SetToast(s, "Previous display configuration restored.");
            return;
        }
        break;
    }
    Settings_SetError(s, "The previous display configuration could not be restored.");
}

static void Settings_TryDisplayMode(SettingsState* s, int mode, int rotation) {
    g_displayTrial.previous = g_disp.outputs[g_disp.selectedIdx];
    if (g_displayTrial.previous.currentW > 0 && g_displayTrial.previous.activeModeIdx < 0) {
        Settings_SetError(s, "The current display mode could not be read for automatic rollback.");
        return;
    }
    if (Backend_ApplyDisplayMode(&g_disp, g_disp.selectedIdx, mode, rotation, g_displayTrial.previous.primary)) {
        g_displayTrial.deadline = SDL_GetTicks() + 15000;
        Settings_FocusId(CLAY_ID("DisplayKeep"));
        s->statusToastUntilMs = 0;
    } else {
        Settings_SetError(s, "This monitor could not use the requested mode.");
    }
}

void Settings_RenderDisplayTrial(SettingsState* s, const SettingsColors* c, UiMouseState mouse) {
    Uint64 now = SDL_GetTicks();
    if (now >= g_displayTrial.deadline) {
        Settings_RevertDisplayTrial(s);
        return;
    }
    CLAY(CLAY_ID("DisplayTrial"),
         {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .padding = {.left = 16, .right = 14, .top = 9, .bottom = 9},
                     .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}, .childGap = 9},
          .backgroundColor = c->cardBg, .border = {.width = {.top = 2}, .color = c->accent}}) {
        unsigned seconds = (unsigned)((g_displayTrial.deadline - now + 999) / 1000);
        Settings_RowText(CLAY_STRING("Keep this display mode?"),
                         Settings_DynamicString(Settings_Fmt("Reverting in %u seconds", seconds)), c);
        if (Settings_ActionButton(CLAY_ID("DisplayRevert"), CLAY_STRING("Revert"), BUTTON_VARIANT_OUTLINE,
                                  &g_displayTrial.revert, mouse)) {
            Settings_RevertDisplayTrial(s);
        }
        if (Settings_ActionButton(CLAY_ID("DisplayKeep"), CLAY_STRING("Keep"), BUTTON_VARIANT_DARK,
                                  &g_displayTrial.keep, mouse)) {
            g_displayTrial.deadline = 0;
            Settings_SetToast(s, "Display mode kept for this session.");
        }
    }
}

void Settings_RenderDisplaysPage(SettingsState* s, const SettingsColors* c, UiMouseState mouse) {
    if (Settings_DisplayTrialActive()) {
        Settings_Note("Display preview", "Keep or revert the new mode at the bottom of the window.", c);
        return;
    }
    if (!g_disp.loaded) {
        Backend_RefreshDisplays(&g_disp);
        if (g_disp.outputCount > 0) {
            s->sliders[0].value = g_disp.hasSysBacklight
                ? SDL_clamp((g_disp.sysBrightnessPct - 25.0f) / 75.0f, 0.0f, 1.0f) : 1.0f;
            s->sliders[1].value = (float)(g_disp.nightLightTempK - 3000) / 3500.0f;
        }
    }

    CLAY(CLAY_ID("DispHeaderCard"),
         {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                     .padding = {.left = 16, .right = 16, .top = 2, .bottom = 2},
                     .layoutDirection = CLAY_TOP_TO_BOTTOM},
          .cornerRadius = CLAY_CORNER_RADIUS(10),
          .backgroundColor = c->cardBg,
          .border = {.width = {.left = 1, .right = 1, .top = 1, .bottom = 1}, .color = c->border}}) {
        if (g_disp.outputCount == 0) {
            Settings_InfoRow(CLAY_STRING("Displays"), CLAY_STRING("No connected xrandr outputs detected"),
                             CLAY_STRING("Unavailable"), c);
        } else {
            for (int i = 0; i < g_disp.outputCount; i++) {
                const SettingsDisplayOutput* o = &g_disp.outputs[i];
                bool sel = (g_disp.selectedIdx == i);
                const char* sub = o->currentW <= 0 ? "Connected, inactive"
                                  : o->currentHz > 0.0f
                                      ? Settings_Fmt("%d × %d · %.0f Hz%s", o->currentW, o->currentH, o->currentHz,
                                                     o->primary ? " · Primary" : "")
                                      : Settings_Fmt("%d × %d%s", o->currentW, o->currentH,
                                                     o->primary ? " · Primary" : "");
                if (Settings_ChoiceRow(CLAY_IDI("DispOut", i), i, o->name, sub, sel ? "Selected" : "", sel, s, c,
                                       mouse)) {
                    g_disp.selectedIdx = i;
                }
            }
        }
        Settings_Divider(c->divider);
        if (Settings_ButtonRow(CLAY_ID("DispRefreshRow"), CLAY_ID("BtnDispRefresh"), "Detect displays",
                               "Re-query connected monitors via xrandr", "Refresh", BUTTON_VARIANT_OUTLINE,
                               &s->btns[0], c, mouse)) {
            Backend_RefreshDisplays(&g_disp);
            Settings_SetToast(s, "Display outputs refreshed");
        }
    }

    if (g_disp.outputCount > 0) {
        SettingsDisplayOutput* out = &g_disp.outputs[g_disp.selectedIdx];
        int picked = 0;

        CLAY(CLAY_ID("DispControlsCard"),
             {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                         .padding = {.left = 16, .right = 16, .top = 2, .bottom = 2},
                         .layoutDirection = CLAY_TOP_TO_BOTTOM},
              .cornerRadius = CLAY_CORNER_RADIUS(10),
              .backgroundColor = c->cardBg,
              .border = {.width = {.left = 1, .right = 1, .top = 1, .bottom = 1}, .color = c->border}}) {
            const Clay_String rotLabels[4] = {CLAY_STRING("Normal"), CLAY_STRING("Left"), CLAY_STRING("Inverted"),
                                              CLAY_STRING("Right")};
            if (Settings_SegmentedRow(CLAY_ID("RowDispRot"), 30, CLAY_STRING("Orientation"),
                                      CLAY_STRING("Rotate display output"), rotLabels, 4, out->rotation, s, 64, c,
                                      mouse, &picked)) {
                Settings_TryDisplayMode(s, out->activeModeIdx, picked);
            }

            Settings_Divider(c->divider);

            if (!out->primary) {
                if (Settings_ButtonRow(CLAY_ID("RowDispPrimary"), CLAY_ID("BtnDispPrimary"), "Primary display",
                                       "Set selected monitor as primary output", "Set Primary", BUTTON_VARIANT_OUTLINE,
                                       &s->btns[1], c, mouse)) {
                    if (Backend_ApplyDisplayMode(&g_disp, g_disp.selectedIdx, out->activeModeIdx, out->rotation, true)) {
                        Settings_SetToast(s, "Primary display updated.");
                    } else {
                        Settings_SetError(s, "Could not set the primary display.");
                    }
                }
                Settings_Divider(c->divider);
            }

            int brPct = (int)SDL_roundf(25.0f + s->sliders[0].value * 75.0f);
            if (Settings_SliderRow(CLAY_ID("RowDispBright"), CLAY_ID("SliderDispBright"), "Brightness",
                                   g_disp.hasSysBacklight ? "Hardware backlight & gamma brightness"
                                                          : "Software display brightness via xrandr",
                                   Settings_Fmt("%d%%", brPct), 148.0f, &s->sliders[0], c, mouse)) {
                float norm = 0.25f + s->sliders[0].value * 0.75f;
                Backend_ApplyDisplayBrightness(&g_disp, norm);
            }

            Settings_Divider(c->divider);

            s->switches[0].checked = g_disp.nightLightEnabled;
            if (Settings_SwitchRow(CLAY_ID("RowNightLight"), CLAY_ID("SwitchNightLight"), "Night light",
                                   "Shift display toward warmer color temperature", &s->switches[0], c, mouse)) {
                Backend_ApplyNightLight(&g_disp, s->switches[0].checked, g_disp.nightLightTempK);
            }

            if (g_disp.nightLightEnabled) {
                Settings_Divider(c->divider);
                int tempK = 3000 + (int)SDL_roundf(s->sliders[1].value * 3500.0f);
                if (Settings_SliderRow(CLAY_ID("RowNightTemp"), CLAY_ID("SliderNightTemp"), "Color temperature",
                                       "Warm (3000K) to neutral (6500K)", Settings_Fmt("%d K", tempK), 148.0f,
                                       &s->sliders[1], c, mouse)) {
                    Backend_ApplyNightLight(&g_disp, true, tempK);
                }
            }
        }

        Settings_SectionHeader("Available resolutions", c);
        CLAY(CLAY_ID("DispModesCard"),
             {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                         .padding = {.left = 10, .right = 10, .top = 6, .bottom = 6},
                         .layoutDirection = CLAY_TOP_TO_BOTTOM,
                         .childGap = 2},
              .cornerRadius = CLAY_CORNER_RADIUS(10),
              .backgroundColor = c->cardBg,
              .border = {.width = {.left = 1, .right = 1, .top = 1, .bottom = 1}, .color = c->border}}) {
            int limit = out->modeCount;
            for (int m = 0; m < limit; m++) {
                bool active = (out->activeModeIdx == m);
                if (Settings_ChoiceRow(CLAY_IDI("DispModeOpt", m), 16 + m, out->modes[m], out->name,
                                       active ? "Active" : "", active, s, c, mouse) && !active) {
                    Settings_TryDisplayMode(s, m, out->rotation);
                }
            }
        }
    }
}

/* ── Devices: Sound ──────────────────────────────────────────────────────── */

void Settings_RenderSoundPage(SettingsState* s, const SettingsColors* c, const SystemStatusSnapshot* status,
                              UiMouseState mouse) {
    if (!g_audio.loaded) {
        Backend_RefreshAudioExtra(&g_audio);
        s->micVolumeSlider.value = (float)g_audio.micVolumePct / 100.0f;
        s->micMuteSwitch.checked = g_audio.micMuted;
    }

    if (!s->volumeSlider.dragging) {
        s->volumeSlider.value = (float)status->volumePercent / 100.0f;
    }
    s->muteSwitch.checked = status->volumeMuted;
    int displayPct = (int)SDL_roundf(s->volumeSlider.value * 100.0f);

    CLAY(CLAY_ID("SoundCard"),
         {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                     .padding = {.left = 16, .right = 16, .top = 2, .bottom = 2},
                     .layoutDirection = CLAY_TOP_TO_BOTTOM},
          .cornerRadius = CLAY_CORNER_RADIUS(10),
          .backgroundColor = c->cardBg,
          .border = {.width = {.left = 1, .right = 1, .top = 1, .bottom = 1}, .color = c->border}}) {
        if (g_audio.hasOutput) {
            if (Settings_SliderRow(CLAY_ID("RowOutputVolume"), CLAY_ID("SliderVolume"), "Output volume",
                                   "Default audio sink level", Settings_Fmt("%d%%", displayPct), 148.0f, &s->volumeSlider,
                                   c, mouse)) {
                int newPct = (int)SDL_roundf(s->volumeSlider.value * 100.0f);
                SystemStatus_SetVolume(newPct);
                Settings_SendRawIpc(
                    Settings_Fmt("NOTIFY_AUDIO pct=%d muted=%d\n", newPct, s->muteSwitch.checked ? 1 : 0));
            }

            Settings_Divider(c->divider);

            if (Settings_SwitchRow(CLAY_ID("RowMuteAudio"), CLAY_ID("SwitchMute"), "Mute output", "Silence output sound",
                                   &s->muteSwitch, c, mouse)) {
                SystemStatus_SetMuted(s->muteSwitch.checked);
                int pct = (int)SDL_roundf(s->volumeSlider.value * 100.0f);
                Settings_SendRawIpc(
                    Settings_Fmt("NOTIFY_AUDIO pct=%d muted=%d\n", pct, s->muteSwitch.checked ? 1 : 0));
            }

        } else {
            Settings_InfoRow(CLAY_STRING("Output"), CLAY_STRING("Connect speakers or headphones to adjust sound."),
                             CLAY_STRING("Unavailable"), c);
        }

        Settings_Divider(c->divider);

        if (g_audio.hasMic) {
            s->micMuteSwitch.checked = g_audio.micMuted;
            int micPct = (int)SDL_roundf(s->micVolumeSlider.value * 100.0f);
            if (Settings_SliderRow(CLAY_ID("RowMicVolume"), CLAY_ID("SliderMicVol"), "Input volume",
                                   "Default microphone capture level", Settings_Fmt("%d%%", micPct), 148.0f,
                                   &s->micVolumeSlider, c, mouse)) {
                if (Backend_SetMicVolume(micPct)) {
                    g_audio.micVolumePct = micPct;
                } else {
                    s->micVolumeSlider.value = g_audio.micVolumePct / 100.0f;
                    Settings_SetError(s, "Could not change microphone volume.");
                }
            }

            Settings_Divider(c->divider);

            if (Settings_SwitchRow(CLAY_ID("RowMicMute"), CLAY_ID("SwitchMicMute"), "Mute microphone",
                                   "Silence default audio input source", &s->micMuteSwitch, c, mouse)) {
                if (Backend_SetMicMute(s->micMuteSwitch.checked)) {
                    g_audio.micMuted = s->micMuteSwitch.checked;
                } else {
                    s->micMuteSwitch.checked = g_audio.micMuted;
                    Settings_SetError(s, "Could not mute or unmute the microphone.");
                }
            }

        } else {
            Settings_InfoRow(CLAY_STRING("Input"), CLAY_STRING("Connect a microphone to manage recording levels."),
                             CLAY_STRING("Unavailable"), c);
        }

        Settings_Divider(c->divider);

        if (g_audio.hasOutput && Settings_ButtonRow(CLAY_ID("RowTestSound"), CLAY_ID("BtnTestSound"), "Test speakers",
                               "Play desktop test chime", "Test Sound", BUTTON_VARIANT_OUTLINE, &s->btns[0], c,
                               mouse)) {
            Backend_PlayTestSound();
        }
        if (Settings_ButtonRow(CLAY_ID("AudioRefreshRow"), CLAY_ID("AudioRefresh"), "Audio devices", "",
                               "Refresh", BUTTON_VARIANT_OUTLINE, &s->btns[1], c, mouse)) {
            Backend_RefreshAudioExtra(&g_audio);
            s->micVolumeSlider.value = g_audio.micVolumePct / 100.0f;
        }
    }

    if (g_audio.sinkCount > 0) {
        Settings_SectionHeader("Output devices", c);
        CLAY(CLAY_ID("SinksCard"),
             {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                         .padding = {.left = 10, .right = 10, .top = 6, .bottom = 6},
                         .layoutDirection = CLAY_TOP_TO_BOTTOM,
                         .childGap = 2},
              .cornerRadius = CLAY_CORNER_RADIUS(10),
              .backgroundColor = c->cardBg,
              .border = {.width = {.left = 1, .right = 1, .top = 1, .bottom = 1}, .color = c->border}}) {
            for (int i = 0; i < g_audio.sinkCount; i++) {
                if (Settings_ChoiceRow(CLAY_IDI("AudioSinkOpt", i), 32 + i, g_audio.sinks[i].label,
                                       g_audio.sinks[i].id, g_audio.sinks[i].isDefault ? "Default" : "",
                                       g_audio.sinks[i].isDefault, s, c, mouse)) {
                    if (Backend_SetDefaultSink(g_audio.sinks[i].id)) {
                        Backend_RefreshAudioExtra(&g_audio);
                        s->micVolumeSlider.value = g_audio.micVolumePct / 100.0f;
                        Settings_SetToast(s, "Default audio output changed.");
                    } else {
                        Settings_SetError(s, "The audio server could not switch to this output.");
                    }
                }
            }
        }
    }
}

/* ── Devices: Keyboard ───────────────────────────────────────────────────── */

void Settings_RenderKeyboardPage(SettingsState* s, const SettingsColors* c, const SystemStatusSnapshot* status,
                                 UiMouseState mouse) {
    if (!g_input.loaded) {
        Backend_RefreshInput(&g_input);
    }

    Settings_SectionHeader("Active input layout", c);
    CLAY(CLAY_ID("KeyboardLayoutsCard"),
         {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                     .padding = {.left = 10, .right = 10, .top = 6, .bottom = 6},
                     .layoutDirection = CLAY_TOP_TO_BOTTOM,
                     .childGap = 2},
          .cornerRadius = CLAY_CORNER_RADIUS(10),
          .backgroundColor = c->cardBg,
          .border = {.width = {.left = 1, .right = 1, .top = 1, .bottom = 1}, .color = c->border}}) {
        for (int i = 0; i < status->layoutCount; i++) {
            bool active = (i == status->activeLayoutIndex);
            if (Settings_ChoiceRow(CLAY_IDI("KbLayoutOpt", i), 40 + i, status->layouts[i].name,
                                   Settings_Fmt("XKB Group %u (%s)", status->layouts[i].group, status->layouts[i].code),
                                   active ? "Active" : "", active, s, c, mouse)) {
                SystemStatus_SetLayoutGroup(i);
            }
        }
    }

    int picked = 0;
    CLAY(CLAY_ID("KeyboardXkbCard"),
         {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                     .padding = {.left = 16, .right = 16, .top = 2, .bottom = 2},
                     .layoutDirection = CLAY_TOP_TO_BOTTOM},
          .cornerRadius = CLAY_CORNER_RADIUS(10),
          .backgroundColor = c->cardBg,
          .border = {.width = {.left = 1, .right = 1, .top = 1, .bottom = 1}, .color = c->border}}) {
        if (g_input.canSetLayout) {
            const Clay_String labels[] = {CLAY_STRING("US + Russian"), CLAY_STRING("US + German"),
                                          CLAY_STRING("US + French"), CLAY_STRING("US only")};
            const char* const layouts[] = {"us,ru", "us,de", "us,fr", "us"};
            int selected = -1;
            for (int i = 0; i < (int)SDL_arraysize(layouts); i++) {
                if (!strcmp(g_input.activeLayouts, layouts[i])) {
                    selected = i;
                    break;
                }
            }
            if (Settings_SegmentedRow(CLAY_ID("KeyboardPresets"), 31, CLAY_STRING("Layout presets"),
                                      Settings_DynamicString(Settings_Fmt("Configured layouts: %s", g_input.activeLayouts)),
                                      labels, SDL_arraysize(labels), selected, s, 68, c, mouse, &picked) &&
                !Backend_ApplyKeyboardLayouts(&g_input, layouts[picked], -1)) {
                Settings_SetError(s, "Could not apply the keyboard layouts.");
            }
            if (strchr(g_input.activeLayouts, ',')) {
                Settings_Divider(c->divider);
                const Clay_String shortcuts[] = {CLAY_STRING("Alt+Shift"), CLAY_STRING("Super+Space"),
                                                 CLAY_STRING("Ctrl+Shift"), CLAY_STRING("Caps Lock")};
                if (Settings_SegmentedRow(CLAY_ID("KeyboardSwitchShortcut"), 32, CLAY_STRING("Switch layouts"),
                                          CLAY_STRING("Change the shortcut for cycling through configured layouts."),
                                          shortcuts, SDL_arraysize(shortcuts), g_input.switchOption, s, 72, c, mouse, &picked) &&
                    !Backend_ApplyKeyboardLayouts(&g_input, g_input.activeLayouts, picked)) {
                    Settings_SetError(s, "Could not change the layout shortcut.");
                }
            }
        } else {
            Settings_InfoRow(CLAY_STRING("Keyboard layouts"), CLAY_STRING("X11 layout settings are unavailable."),
                             CLAY_STRING("System-managed"), c);
        }
        Settings_Divider(c->divider);
        if (!g_input.canSetRepeat) {
            Settings_InfoRow(CLAY_STRING("Key repeat"), CLAY_STRING("The display server did not report key repeat settings."),
                             CLAY_STRING("Unavailable"), c);
        } else {
            const Clay_String delLabels[4] = {CLAY_STRING("200 ms"), CLAY_STRING("350 ms"), CLAY_STRING("500 ms"),
                                              CLAY_STRING("660 ms")};
            const int delVals[4] = {200, 350, 500, 660};
            int delIdx = (g_input.repeatDelayMs <= 250) ? 0
                         : ((g_input.repeatDelayMs <= 420) ? 1 : ((g_input.repeatDelayMs <= 580) ? 2 : 3));
            if (Settings_SegmentedRow(CLAY_ID("RowKbDelay"), 33, CLAY_STRING("Repeat delay"),
                                      CLAY_STRING("Delay before a held key begins repeating"), delLabels, 4, delIdx, s, 76,
                                      c, mouse, &picked)) {
                if (Backend_ApplyKeyboardRepeat(delVals[picked], g_input.repeatRate)) {
                    g_input.repeatDelayMs = delVals[picked];
                } else {
                    Settings_SetError(s, "Could not change key repeat delay.");
                }
            }

            Settings_Divider(c->divider);

            const Clay_String rateLabels[4] = {CLAY_STRING("20 cps"), CLAY_STRING("30 cps"), CLAY_STRING("45 cps"),
                                               CLAY_STRING("60 cps")};
            const int rateVals[4] = {20, 30, 45, 60};
            int rateIdx = (g_input.repeatRate <= 24) ? 0
                          : ((g_input.repeatRate <= 36) ? 1 : ((g_input.repeatRate <= 52) ? 2 : 3));
            if (Settings_SegmentedRow(CLAY_ID("RowKbRate"), 34, CLAY_STRING("Repeat rate"),
                                      CLAY_STRING("Characters per second while held"), rateLabels, 4, rateIdx, s, 80, c,
                                      mouse, &picked)) {
                if (Backend_ApplyKeyboardRepeat(g_input.repeatDelayMs, rateVals[picked])) {
                    g_input.repeatRate = rateVals[picked];
                } else {
                    Settings_SetError(s, "Could not change key repeat rate.");
                }
            }
        }
    }
}

/* ── Devices: Mouse & Touchpad ───────────────────────────────────────────── */

void Settings_RenderMousePage(SettingsState* s, const SettingsColors* c, UiMouseState mouse) {
    if (!g_input.loaded) {
        Backend_RefreshInput(&g_input);
    }

    if (g_input.pointerCount > 0) {
        Settings_SectionHeader("Pointer devices", c);
        CLAY(CLAY_ID("MouseDevListCard"),
             {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                         .padding = {.left = 10, .right = 10, .top = 6, .bottom = 6},
                         .layoutDirection = CLAY_TOP_TO_BOTTOM,
                         .childGap = 2},
              .cornerRadius = CLAY_CORNER_RADIUS(10),
              .backgroundColor = c->cardBg,
              .border = {.width = {.left = 1, .right = 1, .top = 1, .bottom = 1}, .color = c->border}}) {
            for (int i = 0; i < g_input.pointerCount; i++) {
                bool sel = (g_input.selectedPointer == i);
                if (Settings_ChoiceRow(CLAY_IDI("PtrDev", i), 50 + i, g_input.pointers[i].name,
                                       g_input.pointers[i].isTouchpad ? "Touchpad" : "Pointer",
                                       sel ? "Selected" : "", sel, s, c, mouse)) {
                    g_input.selectedPointer = i;
                }
            }
        }

        SettingsPointerDevice* dev = &g_input.pointers[g_input.selectedPointer];
        CLAY(CLAY_ID("MousePropsCard"),
             {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                         .padding = {.left = 16, .right = 16, .top = 2, .bottom = 2},
                         .layoutDirection = CLAY_TOP_TO_BOTTOM},
              .cornerRadius = CLAY_CORNER_RADIUS(10),
              .backgroundColor = c->cardBg,
              .border = {.width = {.left = 1, .right = 1, .top = 1, .bottom = 1}, .color = c->border}}) {
            bool anyRow = false;
            if (dev->hasAccelSpeed) {
                anyRow = true;
                if (!s->sliders[2].dragging) {
                    s->sliders[2].value = (dev->accelSpeed + 1.0f) * 0.5f;
                }
                const char* spdLbl = Settings_Fmt("%+.2f", dev->accelSpeed);
                if (Settings_SliderRow(CLAY_ID("RowPtrSpeed"), CLAY_ID("SliderPtrSpeed"), "Pointer speed",
                                       "Adjust how far the pointer travels", spdLbl, 148.0f,
                                       &s->sliders[2], c, mouse)) {
                    dev->accelSpeed = s->sliders[2].value * 2.0f - 1.0f;
                    Backend_ApplyPointerProps(dev);
                }
            }

            if (dev->hasAccelProfile) {
                if (anyRow) {
                    Settings_Divider(c->divider);
                }
                anyRow = true;
                const Clay_String profLabels[2] = {CLAY_STRING("Adaptive"), CLAY_STRING("Flat")};
                int picked = 0;
                if (Settings_SegmentedRow(CLAY_ID("RowPtrProf"), 35, CLAY_STRING("Acceleration profile"),
                                          CLAY_STRING("Use pointer acceleration or a constant speed"), profLabels, 2,
                                          dev->flatProfile ? 1 : 0, s, 84, c, mouse, &picked)) {
                    dev->flatProfile = (picked == 1);
                    Backend_ApplyPointerProps(dev);
                }
            }

            if (dev->hasNaturalScroll) {
                if (anyRow) {
                    Settings_Divider(c->divider);
                }
                anyRow = true;
                s->switches[1].checked = dev->naturalScroll;
                if (Settings_SwitchRow(CLAY_ID("RowNatScroll"), CLAY_ID("SwitchNatScroll"), "Natural scrolling",
                                       "Scroll content with finger movement direction", &s->switches[1], c, mouse)) {
                    dev->naturalScroll = s->switches[1].checked;
                    Backend_ApplyPointerProps(dev);
                }
            }

            if (dev->hasTapping) {
                if (anyRow) {
                    Settings_Divider(c->divider);
                }
                anyRow = true;
                s->switches[2].checked = dev->tapping;
                if (Settings_SwitchRow(CLAY_ID("RowTapClick"), CLAY_ID("SwitchTapClick"), "Tap to click",
                                       "Tap touchpad surface for primary click", &s->switches[2], c, mouse)) {
                    dev->tapping = s->switches[2].checked;
                    Backend_ApplyPointerProps(dev);
                }
            }

            if (dev->hasLeftHanded) {
                if (anyRow) {
                    Settings_Divider(c->divider);
                }
                s->switches[3].checked = dev->leftHanded;
                if (Settings_SwitchRow(CLAY_ID("RowLeftHand"), CLAY_ID("SwitchLeftHand"), "Left-handed mode",
                                       "Swap primary and secondary mouse buttons", &s->switches[3], c, mouse)) {
                    dev->leftHanded = s->switches[3].checked;
                    Backend_ApplyPointerProps(dev);
                }
            }
        }
    } else {
        CLAY(CLAY_ID("MouseEmptyCard"),
             {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                         .padding = {.left = 16, .right = 16, .top = 2, .bottom = 2},
                         .layoutDirection = CLAY_TOP_TO_BOTTOM},
              .cornerRadius = CLAY_CORNER_RADIUS(10),
              .backgroundColor = c->cardBg,
              .border = {.width = {.left = 1, .right = 1, .top = 1, .bottom = 1}, .color = c->border}}) {
            Settings_InfoRow(CLAY_STRING("Pointer devices"), CLAY_STRING("No supported mouse or touchpad detected"),
                             CLAY_STRING("None"), c);
            Settings_Divider(c->divider);
            if (Settings_ButtonRow(CLAY_ID("RowPtrRescan"), CLAY_ID("BtnPtrRescan"), "Rescan input",
                                   "Check for connected mice and touchpads", "Refresh", BUTTON_VARIANT_OUTLINE, &s->btns[0], c,
                                   mouse)) {
                Backend_RefreshInput(&g_input);
            }
        }
    }
}

/* ── Devices: Printers & Scanners ────────────────────────────────────────── */

void Settings_RenderPrintersPage(SettingsState* s, const SettingsColors* c, UiMouseState mouse) {
    Backend_PollPrinters(&g_printers);
    if (!g_printers.loaded && !g_printers.busy) {
        Backend_RefreshPrintersAsync(&g_printers);
    }

    CLAY(CLAY_ID("PrintersCtrlCard"),
         {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                     .padding = {.left = 16, .right = 16, .top = 2, .bottom = 2},
                     .layoutDirection = CLAY_TOP_TO_BOTTOM},
          .cornerRadius = CLAY_CORNER_RADIUS(10),
          .backgroundColor = c->cardBg,
          .border = {.width = {.left = 1, .right = 1, .top = 1, .bottom = 1}, .color = c->border}}) {
        if (Settings_ButtonRow(CLAY_ID("RowPrintScan"), CLAY_ID("BtnPrintScan"), "Discover devices",
                               g_printers.busy ? "Scanning CUPS and SANE devices..."
                                               : "Scan local and network printers & scanners",
                               g_printers.busy ? "Scanning..." : "Scan", BUTTON_VARIANT_OUTLINE, &s->btns[0], c,
                               mouse)) {
            Backend_RefreshPrintersAsync(&g_printers);
        }

        Settings_Divider(c->divider);

        if (g_printers.hasLpstat && Settings_ButtonRow(CLAY_ID("RowPrintCups"), CLAY_ID("BtnPrintCups"), "Printer administration",
                               "Manage printer queues in your browser", "Open CUPS", BUTTON_VARIANT_OUTLINE, &s->btns[1],
                               c, mouse)) {
            const char* const args[] = {"xdg-open", "http://localhost:631", NULL};
            BackendUtil_RunDetached(args);
        }
    }

    if (g_printers.busy) {
        Settings_Note("Finding devices", "Waiting for the printing and scanning services.", c);
        return;
    }
    Settings_SectionHeader("Printers", c);
    CLAY(CLAY_ID("PrintersListCard"),
         {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                     .padding = {.left = 16, .right = 16, .top = 4, .bottom = 4},
                     .layoutDirection = CLAY_TOP_TO_BOTTOM},
          .cornerRadius = CLAY_CORNER_RADIUS(10),
          .backgroundColor = c->cardBg,
          .border = {.width = {.left = 1, .right = 1, .top = 1, .bottom = 1}, .color = c->border}}) {
        if (g_printers.printerCount == 0) {
            Settings_InfoRow(CLAY_STRING("Configured printers"),
                             Settings_DynamicString(g_printers.hasLpstat ? "No CUPS printers found" : "CUPS (lpstat) not installed"),
                             CLAY_STRING("None"), c);
        } else {
            for (int i = 0; i < g_printers.printerCount; i++) {
                if (i > 0) {
                    Settings_Divider(c->divider);
                }
                bool isDef = (strcmp(g_printers.printers[i], g_printers.defaultPrinter) == 0);
                if (Settings_ButtonRow(CLAY_IDI("PrinterRow", i), CLAY_IDI("BtnDefPrinter", i), g_printers.printers[i],
                                       isDef ? "Default system printer" : "CUPS printer queue",
                                       isDef ? "Default" : "Set Default",
                                       isDef ? BUTTON_VARIANT_SURFACE : BUTTON_VARIANT_OUTLINE, &s->btns[4 + i], c,
                                       mouse)) {
                    if (Backend_SetDefaultPrinter(g_printers.printers[i])) {
                        SDL_strlcpy(g_printers.defaultPrinter, g_printers.printers[i], sizeof(g_printers.defaultPrinter));
                    } else {
                        Settings_SetError(s, "Could not change the default printer.");
                    }
                }
            }
        }
    }

    Settings_SectionHeader("Scanners", c);
    CLAY(CLAY_ID("ScannersListCard"),
         {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                     .padding = {.left = 16, .right = 16, .top = 2, .bottom = 2},
                     .layoutDirection = CLAY_TOP_TO_BOTTOM},
          .cornerRadius = CLAY_CORNER_RADIUS(10),
          .backgroundColor = c->cardBg,
          .border = {.width = {.left = 1, .right = 1, .top = 1, .bottom = 1}, .color = c->border}}) {
        if (g_printers.scannerCount == 0) {
            Settings_InfoRow(CLAY_STRING("Document scanners"),
                             Settings_DynamicString(g_printers.hasScanimage ? "No SANE scanners detected"
                                                                 : "scanimage not installed"),
                             CLAY_STRING("None"), c);
        } else {
            for (int i = 0; i < g_printers.scannerCount; i++) {
                if (i > 0) {
                    Settings_Divider(c->divider);
                }
                Settings_InfoRow(CLAY_STRING("SANE Scanner"), Settings_DynamicString(g_printers.scanners[i]),
                                 CLAY_STRING("Ready"), c);
            }
        }
    }
}

/* ── Devices: Bluetooth ──────────────────────────────────────────────────── */

void Settings_RenderBluetoothPage(SettingsState* s, const SettingsColors* c, UiMouseState mouse) {
    if (!g_btLoaded) {
        g_btLoaded = true;
        Backend_RefreshBluetooth(&g_bt);
    }

    CLAY(CLAY_ID("BtCard"),
         {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                     .padding = {.left = 16, .right = 16, .top = 2, .bottom = 2},
                     .layoutDirection = CLAY_TOP_TO_BOTTOM},
          .cornerRadius = CLAY_CORNER_RADIUS(10),
          .backgroundColor = c->cardBg,
          .border = {.width = {.left = 1, .right = 1, .top = 1, .bottom = 1}, .color = c->border}}) {
        if (g_bt.hasAdapter) {
            s->switches[0].checked = g_bt.radioOn;
            if (Settings_SwitchRow(CLAY_ID("RowBtRadio"), CLAY_ID("SwitchBtRadio"), "Bluetooth", g_bt.statusMsg,
                                   &s->switches[0], c, mouse)) {
                if (!Backend_SetBluetoothRadio(&g_bt, s->switches[0].checked)) {
                    Settings_SetError(s, "The Bluetooth adapter did not change power state.");
                }
            }
        } else {
            Settings_InfoRow(CLAY_STRING("Bluetooth"), Settings_DynamicString(g_bt.statusMsg),
                             CLAY_STRING("Unavailable"), c);
        }

        Settings_Divider(c->divider);

        if (Settings_ButtonRow(CLAY_ID("RowBtRefresh"), CLAY_ID("BtnBtRefresh"), "Paired devices",
                               "Query rfkill and paired BlueZ devices", "Refresh", BUTTON_VARIANT_OUTLINE, &s->btns[0],
                               c, mouse)) {
            Backend_RefreshBluetooth(&g_bt);
        }
    }

    if (g_bt.hasAdapter && g_bt.radioOn) {
        Settings_SectionHeader("Paired devices", c);
        CLAY(CLAY_ID("BtDevsCard"),
             {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                         .padding = {.left = 16, .right = 16, .top = 2, .bottom = 2},
                         .layoutDirection = CLAY_TOP_TO_BOTTOM},
              .cornerRadius = CLAY_CORNER_RADIUS(10),
              .backgroundColor = c->cardBg,
              .border = {.width = {.left = 1, .right = 1, .top = 1, .bottom = 1}, .color = c->border}}) {
            if (g_bt.deviceCount == 0) {
                Settings_InfoRow(CLAY_STRING("No paired devices"),
                                 Settings_DynamicString(g_bt.hasBluetoothctl ? "Pair devices with bluetoothctl"
                                                                  : "Install bluez-utils (bluetoothctl)"),
                                 CLAY_STRING("Empty"), c);
            } else {
                for (int i = 0; i < g_bt.deviceCount; i++) {
                    if (i > 0) {
                        Settings_Divider(c->divider);
                    }
                    if (Settings_ButtonRow(CLAY_IDI("BtDevRow", i), CLAY_IDI("BtnBtConn", i), g_bt.devices[i].name,
                                           g_bt.devices[i].connected ? "Connected" : "Paired",
                                           g_bt.devices[i].connected ? "Disconnect" : "Connect", BUTTON_VARIANT_OUTLINE,
                                           &s->btns[4 + i], c, mouse)) {
                        if (!Backend_BtConnect(&g_bt, g_bt.devices[i].mac, !g_bt.devices[i].connected)) {
                            Settings_SetError(s, "Could not change the Bluetooth connection.");
                        }
                    }
                }
            }
        }
    }
}

/* ── Devices: Camera & Microphone ────────────────────────────────────────── */

void Settings_RenderCamMicPage(SettingsState* s, const SettingsColors* c, UiMouseState mouse) {
    if (!g_camMic.loaded) {
        Backend_RefreshCameras(&g_camMic);
    }
    if (!g_audio.loaded) {
        Backend_RefreshAudioExtra(&g_audio);
        s->micMuteSwitch.checked = g_audio.micMuted;
    }

    CLAY(CLAY_ID("CamMicInputCard"),
         {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM,
                     .padding = {.left = 16, .right = 16, .top = 4, .bottom = 4}},
          .cornerRadius = CLAY_CORNER_RADIUS(12), .backgroundColor = c->cardBg,
          .border = {.width = {1, 1, 1, 1, 0}, .color = c->border}}) {
        if (g_audio.hasMic) {
            s->micMuteSwitch.checked = g_audio.micMuted;
            if (Settings_SwitchRow(CLAY_ID("CamMicMuteRow"), CLAY_ID("CamMicMute"), "Mute microphone",
                                   "Silence the default audio input", &s->micMuteSwitch, c, mouse)) {
                if (Backend_SetMicMute(s->micMuteSwitch.checked)) {
                    g_audio.micMuted = s->micMuteSwitch.checked;
                } else {
                    Settings_SetError(s, "The default microphone could not be changed.");
                }
            }
        } else {
            Settings_InfoRow(CLAY_STRING("Microphone"), CLAY_STRING("Connect an audio input to manage it here."),
                             CLAY_STRING("Unavailable"), c);
        }
        Settings_Divider(c->divider);
        if (Settings_ButtonRow(CLAY_ID("MediaRefreshRow"), CLAY_ID("MediaRefresh"), "Detect devices",
                               "", "Refresh", BUTTON_VARIANT_OUTLINE, &s->btns[0], c, mouse)) {
            Backend_RefreshCameras(&g_camMic);
            Backend_RefreshAudioExtra(&g_audio);
            s->micVolumeSlider.value = g_audio.micVolumePct / 100.0f;
        }
    }

    Settings_PageLink(ITEM_APPS_PERMISSIONS, mouse, c);
    Settings_SectionHeader("Cameras", c);
    CLAY(CLAY_ID("CamListCard"),
         {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                     .padding = {.left = 16, .right = 16, .top = 2, .bottom = 2},
                     .layoutDirection = CLAY_TOP_TO_BOTTOM},
          .cornerRadius = CLAY_CORNER_RADIUS(10),
          .backgroundColor = c->cardBg,
          .border = {.width = {.left = 1, .right = 1, .top = 1, .bottom = 1}, .color = c->border}}) {
        if (g_camMic.cameraCount == 0) {
            Settings_InfoRow(CLAY_STRING("Cameras"), CLAY_STRING("Connect a camera to see it here"),
                             CLAY_STRING("None"), c);
        } else {
            for (int i = 0; i < g_camMic.cameraCount; i++) {
                if (i > 0) {
                    Settings_Divider(c->divider);
                }
                Settings_InfoRow(CLAY_STRING("Camera device"), Settings_DynamicString(g_camMic.cameras[i]),
                                 CLAY_STRING("Detected"), c);
            }
        }
    }
}
