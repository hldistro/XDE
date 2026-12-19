#define _POSIX_C_SOURCE 200809L
#include "backend_util.h"
#include "settings_backend.h"
#include "settings_common.h"

#include <stdio.h>
#include <string.h>
#include <strings.h>

static SettingsDefaultApps g_defApps = {0};
static SettingsStartupState g_startup = {0};
static SpotlightCatalog g_appCat = {0};
static SettingsAppPermsState g_appPerms = {0};
static int g_selectedAppPermIdx = 0;

static SettingsTelemetryState g_telemetry = {0};
static SettingsFirewallState g_firewall = {0};
static SettingsDisksState g_disks = {0};
static SettingsAuthState g_auth = {0};

/* ── Applications: Default Applications ──────────────────────────────────── */

void Settings_RenderAppsDefaultPage(SettingsState* s, const SettingsColors* c, UiMouseState mouse) {
    if (!g_defApps.loaded) {
        Backend_LoadDefaultApps(&g_defApps);
    }

    CLAY(CLAY_ID("DefAppsSummaryCard"),
         {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                     .padding = {.left = 16, .right = 16, .top = 2, .bottom = 2},
                     .layoutDirection = CLAY_TOP_TO_BOTTOM},
          .cornerRadius = CLAY_CORNER_RADIUS(10),
          .backgroundColor = c->cardBg,
          .border = {.width = {.left = 1, .right = 1, .top = 1, .bottom = 1}, .color = c->border}}) {
        Settings_InfoRow(CLAY_STRING("Web browser"), CLAY_STRING("Opens web links"),
                         Settings_DynamicString(g_defApps.browser), c);
        Settings_Divider(c->divider);
        Settings_InfoRow(CLAY_STRING("File manager"), CLAY_STRING("Opens folders"),
                         Settings_DynamicString(g_defApps.fileManager), c);
        Settings_Divider(c->divider);
        Settings_InfoRow(CLAY_STRING("Terminal"), CLAY_STRING("Used by the XDE terminal shortcut"),
                         Settings_DynamicString(g_defApps.terminal[0] ? g_defApps.terminal : "Automatic"), c);
        Settings_Divider(c->divider);
        Settings_InfoRow(CLAY_STRING("Text editor"), CLAY_STRING("Opens plain text files"),
                         Settings_DynamicString(g_defApps.editor), c);
    }

    if (g_defApps.browserOptCount > 0) {
        Settings_SectionHeader("Select web browser", c);
        CLAY(CLAY_ID("DefBrowserCard"),
             {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                         .padding = {.left = 10, .right = 10, .top = 6, .bottom = 6},
                         .layoutDirection = CLAY_TOP_TO_BOTTOM,
                         .childGap = 2},
              .cornerRadius = CLAY_CORNER_RADIUS(10),
              .backgroundColor = c->cardBg,
              .border = {.width = {.left = 1, .right = 1, .top = 1, .bottom = 1}, .color = c->border}}) {
            for (int i = 0; i < g_defApps.browserOptCount; i++) {
                bool active = (strcmp(g_defApps.browser, g_defApps.browserOpts[i]) == 0);
                if (Settings_ChoiceRow(CLAY_IDI("DefBr", i), i, g_defApps.browserOpts[i], "",
                                       active ? "Default" : "", active, s, c, mouse)) {
                    if (Backend_SetDefaultApp("browser", g_defApps.browserOpts[i])) {
                        Backend_LoadDefaultApps(&g_defApps);
                    } else {
                        Settings_SetError(s, "Could not update the default application.");
                    }
                }
            }
        }
    }

    if (g_defApps.fmOptCount > 0) {
        Settings_SectionHeader("Select file manager", c);
        CLAY(CLAY_ID("DefFmCard"),
             {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                         .padding = {.left = 10, .right = 10, .top = 6, .bottom = 6},
                         .layoutDirection = CLAY_TOP_TO_BOTTOM,
                         .childGap = 2},
              .cornerRadius = CLAY_CORNER_RADIUS(10),
              .backgroundColor = c->cardBg,
              .border = {.width = {.left = 1, .right = 1, .top = 1, .bottom = 1}, .color = c->border}}) {
            for (int i = 0; i < g_defApps.fmOptCount; i++) {
                bool active = (strcmp(g_defApps.fileManager, g_defApps.fmOpts[i]) == 0);
                if (Settings_ChoiceRow(CLAY_IDI("DefFm", i), 20 + i, g_defApps.fmOpts[i], "",
                                       active ? "Default" : "", active, s, c, mouse)) {
                    if (Backend_SetDefaultApp("filemanager", g_defApps.fmOpts[i])) {
                        Backend_LoadDefaultApps(&g_defApps);
                    } else {
                        Settings_SetError(s, "Could not update the default application.");
                    }
                }
            }
        }
    }

    if (!g_defApps.browserOptCount && !g_defApps.fmOptCount && !g_defApps.termOptCount) {
        Settings_Note("No alternative apps found", "Install a compatible browser, file manager or terminal to choose one here.", c);
    }
    if (g_defApps.termOptCount > 0) {
        Settings_SectionHeader("Select terminal", c);
        CLAY(CLAY_ID("DefTermCard"),
             {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                         .padding = {.left = 10, .right = 10, .top = 6, .bottom = 6},
                         .layoutDirection = CLAY_TOP_TO_BOTTOM,
                         .childGap = 2},
              .cornerRadius = CLAY_CORNER_RADIUS(10),
              .backgroundColor = c->cardBg,
              .border = {.width = {.left = 1, .right = 1, .top = 1, .bottom = 1}, .color = c->border}}) {
            for (int i = 0; i < g_defApps.termOptCount; i++) {
                bool active = (strcmp(g_defApps.terminal, g_defApps.termOpts[i]) == 0);
                if (Settings_ChoiceRow(CLAY_IDI("DefTerm", i), 40 + i, g_defApps.termOpts[i], "",
                                       active ? "Default" : "", active, s, c, mouse)) {
                    if (Backend_SetDefaultApp("terminal", g_defApps.termOpts[i])) {
                        Backend_LoadDefaultApps(&g_defApps);
                    } else {
                        Settings_SetError(s, "Could not update the default application.");
                    }
                }
            }
        }
    }
}

/* ── Applications: Startup Applications ──────────────────────────────────── */

void Settings_RenderAppsStartupPage(SettingsState* s, const SettingsColors* c, UiMouseState mouse) {
    if (!g_startup.loaded) {
        Backend_RefreshStartup(&g_startup);
    }

    Settings_Note("Launch at sign-in", "Changes apply in sessions that run XDG startup entries.", c);
    Settings_SectionHeader("Add a startup app", c);
    CLAY(CLAY_ID("StartupAddCard"),
         {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM,
                     .padding = {.left = 16, .right = 16, .top = 12, .bottom = 12}, .childGap = 9},
          .cornerRadius = CLAY_CORNER_RADIUS(12), .backgroundColor = c->cardBg,
          .border = {.width = {1, 1, 1, 1, 0}, .color = c->border}}) {
        Settings_RowText(CLAY_STRING("Name"), CLAY_STRING(""), c);
        Settings_TextInputBox(CLAY_ID("StartupName"), &s->autostartNameInput, "Name shown in the list", false, 0, s, c, mouse);
        Settings_RowText(CLAY_STRING("Command"), CLAY_STRING(""), c);
        Settings_TextInputBox(CLAY_ID("StartupCommand"), &s->autostartCmdInput, "Executable and arguments",
                              false, 0, s, c, mouse);
        if (Settings_ActionButton(CLAY_ID("StartupAdd"), CLAY_STRING("Add startup app"), BUTTON_VARIANT_DARK,
                                  &s->btns[0], mouse)) {
            if (!*s->autostartNameInput.buf || !*s->autostartCmdInput.buf) {
                Settings_SetError(s, "Enter a name and a command.");
            } else if (Backend_AddAutostart(s->autostartNameInput.buf, s->autostartCmdInput.buf)) {
                s->autostartNameInput.buf[0] = '\0';
                s->autostartCmdInput.buf[0] = '\0';
                Backend_RefreshStartup(&g_startup);
                Settings_SetToast(s, "Startup entry added.");
            } else {
                Settings_SetError(s, "Could not add the startup entry.");
            }
        }
    }

    Settings_SectionHeader("Startup entries", c);
    CLAY(CLAY_ID("StartupListCard"),
         {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                     .padding = {.left = 16, .right = 16, .top = 2, .bottom = 2},
                     .layoutDirection = CLAY_TOP_TO_BOTTOM},
          .cornerRadius = CLAY_CORNER_RADIUS(10),
          .backgroundColor = c->cardBg,
          .border = {.width = {.left = 1, .right = 1, .top = 1, .bottom = 1}, .color = c->border}}) {
        if (g_startup.count == 0) {
            Settings_InfoRow(CLAY_STRING("Autostart entries"),
                             CLAY_STRING("No .desktop files in ~/.config/autostart or /etc/xdg/autostart"),
                             CLAY_STRING("None"), c);
        } else {
            for (int i = 0; i < g_startup.count; i++) {
                if (i > 0) {
                    Settings_Divider(c->divider);
                }
                s->switches[i].checked = g_startup.items[i].enabled;
                if (Settings_SwitchRow(CLAY_IDI("AutoRow", i), CLAY_IDI("AutoSw", i), g_startup.items[i].name,
                                       g_startup.items[i].execCmd, &s->switches[i], c, mouse)) {
                    if (!Backend_SetAutostartEnabled(&g_startup.items[i], s->switches[i].checked)) {
                        Settings_SetError(s, "Could not change the startup entry.");
                    }
                }
            }
        }
    }
    Settings_SectionHeader("XDE session services", c);
    CLAY(CLAY_ID("StartupCoreCard"),
         {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                     .padding = {.left = 16, .right = 16, .top = 2, .bottom = 2},
                     .layoutDirection = CLAY_TOP_TO_BOTTOM},
          .cornerRadius = CLAY_CORNER_RADIUS(10),
          .backgroundColor = c->cardBg,
          .border = {.width = {.left = 1, .right = 1, .top = 1, .bottom = 1}, .color = c->border}}) {
        Settings_InfoRow(CLAY_STRING("Compositor"), CLAY_STRING("Window effects"),
                         Settings_DynamicString(g_startup.compRunning ? "Running" : "Not running"), c);
        Settings_Divider(c->divider);
        Settings_InfoRow(CLAY_STRING("Window manager"), CLAY_STRING("Window layout and shortcuts"),
                         Settings_DynamicString(g_startup.wmRunning ? "Running" : "Not running"), c);
        Settings_Divider(c->divider);
        Settings_InfoRow(CLAY_STRING("Desktop"), CLAY_STRING("Wallpaper, icons and widgets"),
                         Settings_DynamicString(g_startup.desktopRunning ? "Running" : "Not running"), c);
        Settings_Divider(c->divider);
        Settings_InfoRow(CLAY_STRING("Panel"), CLAY_STRING("Task buttons and system tray"),
                         Settings_DynamicString(g_startup.panelRunning ? "Running" : "Not running"), c);
        Settings_Divider(c->divider);
        Settings_InfoRow(CLAY_STRING("Notifications"), CLAY_STRING("Desktop banners"),
                         Settings_DynamicString(g_startup.notifydRunning ? "Running" : "Not running"), c);
    }
}

/* ── Applications: Installed Applications ────────────────────────────────── */

static bool StrContainsCI(const char* hay, const char* needle) {
    if (!needle || !needle[0]) {
        return true;
    }
    if (!hay || !hay[0]) {
        return false;
    }
    size_t nlen = strlen(needle);
    for (const char* p = hay; *p; p++) {
        if (strncasecmp(p, needle, nlen) == 0) {
            return true;
        }
    }
    return false;
}

void Settings_RenderAppsInstalledPage(SettingsState* s, const SettingsColors* c, UiMouseState mouse) {
    static int page;
    static char previousQuery[SETTINGS_TEXT_INPUT_MAX];
    const int pageSize = 20;
    Backend_EnsureAppCatalog(&g_appCat);

    const char* query = s->appsSearchInput.buf;
    if (strcmp(query, previousQuery)) {
        page = 0;
        SDL_strlcpy(previousQuery, query, sizeof(previousQuery));
    }
    int matches[SPOTLIGHT_MAX_APPS];
    int count = 0;
    for (int i = 0; i < g_appCat.count; i++) {
        const SpotlightApp* app = &g_appCat.apps[i];
        if (StrContainsCI(app->name, query) || StrContainsCI(app->comment, query)) {
            matches[count++] = i;
        }
    }
    int pages = SDL_max(1, (count + pageSize - 1) / pageSize);
    page = SDL_min(page, pages - 1);

    CLAY(CLAY_ID("InstalledSearch"),
         {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM,
                     .padding = {.left = 12, .right = 12, .top = 10, .bottom = 10}, .childGap = 8},
          .cornerRadius = CLAY_CORNER_RADIUS(12), .backgroundColor = c->cardBg,
          .border = {.width = {1, 1, 1, 1, 0}, .color = c->border}}) {
        Settings_TextInputBox(CLAY_ID("InstalledSearchInput"), &s->appsSearchInput, "Filter installed apps", false, 0,
                              s, c, mouse);
        CLAY_AUTO_ID({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .childGap = 7,
                                 .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
            Settings_RowText(Settings_DynamicString(Settings_Fmt("%d %s", count, count == 1 ? "app" : "apps")),
                             pages > 1 ? Settings_DynamicString(Settings_Fmt("Page %d of %d", page + 1, pages))
                                       : CLAY_STRING(""), c);
            if (page > 0 && Settings_ActionButton(CLAY_ID("InstalledPrevious"), CLAY_STRING("Previous"),
                                                  BUTTON_VARIANT_OUTLINE, &s->btns[0], mouse)) {
                page--;
            }
            if (page + 1 < pages && Settings_ActionButton(CLAY_ID("InstalledNext"), CLAY_STRING("Next"),
                                                          BUTTON_VARIANT_OUTLINE, &s->btns[1], mouse)) {
                page++;
            }
        }
    }
    if (!count) {
        Settings_Note("No matching apps", g_appCat.count ? "Try a different name." : "There are no apps in the desktop catalog.", c);
        return;
    }
    CLAY(CLAY_ID("InstalledApps"),
         {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM,
                     .padding = {.left = 16, .right = 16, .top = 4, .bottom = 4}},
          .cornerRadius = CLAY_CORNER_RADIUS(12), .backgroundColor = c->cardBg,
          .border = {.width = {1, 1, 1, 1, 0}, .color = c->border}}) {
        int first = page * pageSize;
        for (int i = first; i < count && i < first + pageSize; i++) {
            if (i > first) {
                Settings_Divider(c->divider);
            }
            int index = matches[i];
            const SpotlightApp* app = &g_appCat.apps[index];
            if (Settings_ButtonRow(CLAY_IDI("InstalledApp", index), CLAY_IDI("OpenInstalledApp", index),
                                   app->name, app->comment, "Open", BUTTON_VARIANT_OUTLINE,
                                   &s->btns[2 + i - first], c, mouse)) {
                Backend_LaunchAppCmd(app->execCmd, app->terminal);
            }
        }
    }
}

/* ── Applications: App Permissions ───────────────────────────────────────── */

void Settings_RenderAppsPermissionsPage(SettingsState* s, const SettingsColors* c, UiMouseState mouse) {
    static int cameraPermission = -1;
    if (!g_appPerms.loaded) {
        Backend_LoadAppPermissions(&g_appPerms);
        if (g_appPerms.count) {
            cameraPermission = Backend_GetPortalCameraPermission(g_appPerms.items[0].appId);
        }
    }

    if (!g_appPerms.count) {
        Settings_Note(g_appPerms.available ? "No Flatpak apps installed" : "Flatpak apps unavailable",
                      "Native apps manage their permissions through the app or the system that launches it.", c);
        Settings_PageLink(ITEM_PRIV_PERMISSIONS, mouse, c);
        return;
    }

    const SettingsAppPermEntry* selected = &g_appPerms.items[g_selectedAppPermIdx];
    Settings_SectionHeader("Camera access through the desktop portal", c);
    CLAY(CLAY_ID("PortalPermissions"),
         {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM,
                     .padding = {.left = 16, .right = 16, .top = 4, .bottom = 4}},
          .cornerRadius = CLAY_CORNER_RADIUS(12), .backgroundColor = c->cardBg,
          .border = {.width = {1, 1, 1, 1, 0}, .color = c->border}}) {
        Settings_InfoRow(Settings_DynamicString(selected->name), Settings_DynamicString(selected->appId),
                         CLAY_STRING("Flatpak"), c);
        Settings_Divider(c->divider);
        if (cameraPermission < 0) {
            if (Settings_ButtonRow(CLAY_ID("PortalRetryRow"), CLAY_ID("PortalRetry"), "Permission store unavailable",
                                   "The desktop portal must be running in this session.", "Retry", BUTTON_VARIANT_OUTLINE,
                                   &s->btns[0], c, mouse)) {
                cameraPermission = Backend_GetPortalCameraPermission(selected->appId);
            }
        } else {
            const Clay_String permissions[] = {CLAY_STRING("Ask"), CLAY_STRING("Allow"), CLAY_STRING("Block")};
            int picked;
            if (Settings_SegmentedRow(CLAY_ID("PortalCamera"), 44, CLAY_STRING("Camera"),
                                      CLAY_STRING("Applies to requests from this app through the desktop portal."),
                                      permissions, 3, cameraPermission, s, 144, c, mouse, &picked)) {
                if (Backend_SetPortalCameraPermission(selected->appId, picked)) {
                    cameraPermission = picked;
                } else {
                    Settings_SetError(s, "Could not update the desktop portal permission.");
                }
            }
        }
    }

    Settings_SectionHeader("Flatpak apps", c);
    CLAY(CLAY_ID("PortalAppList"),
         {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM,
                     .padding = {.left = 6, .right = 6, .top = 6, .bottom = 6}},
          .cornerRadius = CLAY_CORNER_RADIUS(12), .backgroundColor = c->cardBg,
          .border = {.width = {1, 1, 1, 1, 0}, .color = c->border}}) {
        for (int i = 0; i < g_appPerms.count; i++) {
            const SettingsAppPermEntry* app = &g_appPerms.items[i];
            bool active = i == g_selectedAppPermIdx;
            if (Settings_ChoiceRow(CLAY_IDI("PortalApp", i), i, app->name, app->appId, active ? "Selected" : "",
                                   active, s, c, mouse) && !active) {
                g_selectedAppPermIdx = i;
                cameraPermission = Backend_GetPortalCameraPermission(app->appId);
                Settings_SetToast(s, Settings_Fmt("Selected %s. Camera access is shown above.", app->name));
            }
        }
    }
}

void Settings_RenderPrivPermissionsPage(SettingsState* s, const SettingsColors* c, UiMouseState mouse) {
    static bool loaded, haveLocation, location;
    if (!loaded) {
        loaded = true;
        haveLocation = Backend_GetLocationEnabled(&location);
    }

    CLAY(CLAY_ID("PrivacyDeviceControls"),
         {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM,
                     .padding = {.left = 16, .right = 16, .top = 4, .bottom = 4}},
          .cornerRadius = CLAY_CORNER_RADIUS(12), .backgroundColor = c->cardBg,
          .border = {.width = {1, 1, 1, 1, 0}, .color = c->border}}) {
        if (haveLocation) {
            s->switches[0].checked = location;
            if (Settings_SwitchRow(CLAY_ID("PrivacyLocation"), CLAY_ID("PrivacyLocationToggle"), "Location services",
                                   "Share approximate location with apps using the system location service",
                                   &s->switches[0], c, mouse)) {
                if (Backend_SetLocationEnabled(s->switches[0].checked)) {
                    location = s->switches[0].checked;
                } else {
                    Settings_SetError(s, "Could not update the location service.");
                }
            }
        } else {
            Settings_InfoRow(CLAY_STRING("Location services"), CLAY_STRING("The desktop location setting is unavailable."),
                             CLAY_STRING("Unavailable"), c);
        }
        Settings_Divider(c->divider);
        Settings_InfoRow(CLAY_STRING("Screen sharing"), CLAY_STRING("Apps may capture windows or the screen directly in X11."),
                         CLAY_STRING("Session-managed"), c);
    }
    Settings_PageLink(ITEM_APPS_PERMISSIONS, mouse, c);
    Settings_PageLink(ITEM_DEV_CAM_MIC, mouse, c);
}

void Settings_RenderPrivTelemetryPage(SettingsState* s, const SettingsColors* c, UiMouseState mouse) {
    if (!g_telemetry.loaded) {
        Backend_LoadTelemetry(&g_telemetry);
    }
    CLAY(CLAY_ID("HistoryData"),
         {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM,
                     .padding = {.left = 16, .right = 16, .top = 4, .bottom = 4}},
          .cornerRadius = CLAY_CORNER_RADIUS(12), .backgroundColor = c->cardBg,
          .border = {.width = {1, 1, 1, 1, 0}, .color = c->border}}) {
        if (g_telemetry.canSetRecentFiles) {
            s->switches[0].checked = g_telemetry.recentFiles;
            if (Settings_SwitchRow(CLAY_ID("HistoryRememberRow"), CLAY_ID("HistoryRemember"), "Remember recent files",
                                   "Applies to apps that use the shared desktop history.", &s->switches[0], c, mouse) &&
                !Backend_SetRecentFiles(&g_telemetry, s->switches[0].checked)) {
                Settings_SetError(s, "Could not change the desktop history setting.");
            }
        }
        if (g_telemetry.recentFiles && g_telemetry.retentionDays >= -1) {
            const Clay_String choices[] = {CLAY_STRING("7 days"), CLAY_STRING("30 days"), CLAY_STRING("Forever")};
            const int days[] = {7, 30, -1};
            int selected = g_telemetry.retentionDays == 7 ? 0 : g_telemetry.retentionDays == 30 ? 1 :
                           g_telemetry.retentionDays == -1 ? 2 : -1;
            int picked;
            Settings_Divider(c->divider);
            if (Settings_SegmentedRow(CLAY_ID("HistoryAge"), 45, CLAY_STRING("Keep history for"), CLAY_STRING(""),
                                      choices, 3, selected, s, 96, c, mouse, &picked) &&
                !Backend_SetHistoryRetention(&g_telemetry, days[picked])) {
                Settings_SetError(s, "Could not change the history retention period.");
            }
        }

        Settings_Divider(c->divider);
        if (Settings_ButtonRow(CLAY_ID("HistoryClearRow"), CLAY_ID("HistoryClear"), "Recent file history",
                               s->confirmResetAll ? "This clears recent-file links. Your documents stay on disk."
                                                  : Settings_Fmt("%.1f KB of shared desktop history", g_telemetry.recentFileKb),
                               s->confirmResetAll ? "Confirm clear" : "Clear history", BUTTON_VARIANT_OUTLINE,
                               &s->btns[0], c, mouse)) {
            if (s->confirmResetAll) {
                s->confirmResetAll = false;
                if (Backend_ClearRecentFiles(&g_telemetry)) {
                    Settings_SetToast(s, "Recent file history cleared.");
                } else {
                    Settings_SetError(s, "Could not clear the recent file history.");
                }
            } else {
                s->confirmResetAll = true;
            }
        }
        if (s->confirmResetAll &&
            Settings_ActionButton(CLAY_ID("HistoryCancel"), CLAY_STRING("Cancel"), BUTTON_VARIANT_OUTLINE,
                                  &s->btns[2], mouse)) {
            s->confirmResetAll = false;
        }
        Settings_Divider(c->divider);
        if (Settings_ButtonRow(CLAY_ID("ThumbnailCacheRow"), CLAY_ID("ThumbnailCacheClear"), "Thumbnail cache",
                               Settings_Fmt("%d thumbnails · %.1f MB on disk", g_telemetry.thumbCount, g_telemetry.thumbCacheMb),
                               "Clear cache", BUTTON_VARIANT_OUTLINE, &s->btns[1], c, mouse)) {
            if (Backend_ClearThumbnails(&g_telemetry)) {
                Settings_SetToast(s, "Thumbnail cache cleared.");
            } else {
                Settings_SetError(s, "Some cached thumbnails could not be removed.");
            }
        }
    }
}

/* ── Privacy: Firewall ───────────────────────────────────────────────────── */

void Settings_RenderPrivFirewallPage(SettingsState* s, const SettingsColors* c, UiMouseState mouse) {
    if (!g_firewall.loaded) {
        Backend_RefreshFirewall(&g_firewall);
    }

    CLAY(CLAY_ID("FirewallCard"),
         {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                     .padding = {.left = 16, .right = 16, .top = 2, .bottom = 2},
                     .layoutDirection = CLAY_TOP_TO_BOTTOM},
          .cornerRadius = CLAY_CORNER_RADIUS(10),
          .backgroundColor = c->cardBg,
          .border = {.width = {.left = 1, .right = 1, .top = 1, .bottom = 1}, .color = c->border}}) {
        Settings_InfoRow(CLAY_STRING("Firewall backend"), CLAY_STRING("Detected system packet filter"),
                         Settings_DynamicString(g_firewall.backend), c);
        Settings_Divider(c->divider);
        Settings_InfoRow(CLAY_STRING("Service status"), CLAY_STRING("Firewall rules are managed by the operating system."),
                         Settings_DynamicString(g_firewall.active ? "Running" : "Not detected"), c);
        Settings_Divider(c->divider);
        Settings_InfoRow(CLAY_STRING("Listening sockets"),
                         Settings_DynamicString(g_firewall.openPortsSummary[0] ? g_firewall.openPortsSummary
                                                                             : "Local TCP and UDP listeners"),
                         Settings_DynamicString(g_firewall.socketsAvailable ? Settings_Fmt("%d sockets", g_firewall.openPortsCount)
                                                                         : "Unavailable"), c);
        Settings_Divider(c->divider);
        if (Settings_ButtonRow(CLAY_ID("RowFwRefresh"), CLAY_ID("BtnFwRefresh"), "Refresh status",
                               "Re-check firewall service and open TCP/UDP sockets", "Refresh", BUTTON_VARIANT_OUTLINE,
                               &s->btns[0], c, mouse)) {
            Backend_RefreshFirewall(&g_firewall);
        }
    }
}

/* ── Privacy: Encryption & Disks ─────────────────────────────────────────── */

void Settings_RenderPrivEncryptionPage(SettingsState* s, const SettingsColors* c, UiMouseState mouse) {
    if (!g_disks.loaded) {
        Backend_RefreshDisks(&g_disks);
    }

    CLAY(CLAY_ID("DisksCard"),
         {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                     .padding = {.left = 16, .right = 16, .top = 2, .bottom = 2},
                     .layoutDirection = CLAY_TOP_TO_BOTTOM},
          .cornerRadius = CLAY_CORNER_RADIUS(10),
          .backgroundColor = c->cardBg,
          .border = {.width = {.left = 1, .right = 1, .top = 1, .bottom = 1}, .color = c->border}}) {
        if (g_disks.count == 0) {
            Settings_InfoRow(CLAY_STRING("Mounted filesystems"), CLAY_STRING("No block mounts found"),
                             CLAY_STRING("None"), c);
        } else {
            for (int i = 0; i < g_disks.count; i++) {
                if (i > 0) {
                    Settings_Divider(c->divider);
                }
                const SettingsDiskInfo* d = &g_disks.disks[i];
                Settings_InfoRow(Settings_DynamicString(d->mountpoint),
                                 Settings_DynamicString(Settings_Fmt("%s (%s) · %s", d->device, d->fstype,
                                                                     d->encrypted ? "Encrypted mapping" : "Encryption unknown")),
                                 Settings_DynamicString(Settings_Fmt("%.1f of %.1f GiB used", d->usedGb, d->totalGb)), c);
            }
        }
        Settings_Divider(c->divider);
        if (Settings_ButtonRow(CLAY_ID("RowDisksRefresh"), CLAY_ID("BtnDisksRefresh"), "Rescan storage",
                               "Refresh mounted volumes and LUKS encryption status", "Refresh",
                               BUTTON_VARIANT_OUTLINE, &s->btns[0], c, mouse)) {
            Backend_RefreshDisks(&g_disks);
        }
    }
}

/* ── Privacy: Authentication ─────────────────────────────────────────────── */

void Settings_RenderPrivAuthPage(SettingsState* s, const SettingsColors* c, UiMouseState mouse) {
    if (!g_auth.loaded) {
        Backend_RefreshAuth(&g_auth);
    }

    CLAY(CLAY_ID("AuthCard"),
         {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                     .padding = {.left = 16, .right = 16, .top = 2, .bottom = 2},
                     .layoutDirection = CLAY_TOP_TO_BOTTOM},
          .cornerRadius = CLAY_CORNER_RADIUS(10),
          .backgroundColor = c->cardBg,
          .border = {.width = {.left = 1, .right = 1, .top = 1, .bottom = 1}, .color = c->border}}) {
        Settings_InfoRow(CLAY_STRING("Account"),
                         Settings_DynamicString(g_auth.isAdmin ? "Administrator (sudo/wheel)" : "Standard user"),
                         Settings_DynamicString(g_auth.username), c);
        Settings_Divider(c->divider);
        Settings_InfoRow(CLAY_STRING("Password"), CLAY_STRING("Linux PAM login credential"),
                         Settings_DynamicString(g_auth.passwordStatus), c);
        Settings_Divider(c->divider);
        Settings_InfoRow(CLAY_STRING("Fingerprint"), CLAY_STRING("fprintd biometric authentication"),
                         Settings_DynamicString(g_auth.hasFingerprint ? "Enrolled" : "Not enrolled"), c);
        Settings_Divider(c->divider);

        if (g_auth.lockTool[0]) {
            if (Settings_ButtonRow(CLAY_ID("RowLockNow"), CLAY_ID("BtnLockNow"), "Lock this session",
                                   "Ask for authentication to return to the desktop", "Lock screen",
                                   BUTTON_VARIANT_DARK, &s->btns[0], c, mouse) && !Backend_LockScreenNow()) {
                Settings_SetError(s, "The screen locker could not start.");
            }
        } else {
            Settings_InfoRow(CLAY_STRING("Screen lock"), CLAY_STRING("Install a supported screen locker."),
                             CLAY_STRING("Unavailable"), c);
        }
    }
}
