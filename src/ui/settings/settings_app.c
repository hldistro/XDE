#define _POSIX_C_SOURCE 200809L
#define CLAY_IMPLEMENTATION
#include "../asset_path.h"
#include "clay.h"
#include "../fonts.h"
#include "../panelbar/net_backend.h"
#include "settings_backend.h"
#include "settings_common.h"
#include "../svg_icon.h"
#include "../system_status.h"

#include "../../common/xde_ipc.h"
#include "../../common/xde_system_theme.h"
#include "settings_app.h"
#include <SDL3/SDL.h>
#include <SDL3_ttf/SDL_ttf.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "clay_renderer_SDL3.c"

#define SETTINGS_SIDEBAR_ICON_SIZE 20
#define SETTINGS_CONTENT_ICON_SIZE 24

static const char* g_categoryNames[CAT_COUNT] = {
    "Appearance", "Desktop", "Devices", "Network", "Applications", "Privacy & Security",
    "Power", "Accessibility", "System"};

static const char* g_categoryIconPaths[CAT_COUNT] = {
    "assets/svg/settings/categories/appearance.svg",   "assets/svg/settings/categories/desktop.svg",
    "assets/svg/settings/categories/devices.svg",      "assets/svg/settings/categories/network.svg",
    "assets/svg/settings/categories/applications.svg", "assets/svg/settings/categories/privacy.svg",
    "assets/svg/settings/categories/power.svg",        "assets/svg/settings/categories/accessibility.svg",
    "assets/svg/settings/categories/system.svg"};

static const SettingsItemMeta g_items[SETTINGS_ITEM_COUNT] = {
    [ITEM_HOME] = {CAT_NONE, "Overview", "Adjust common settings or browse by category.",
                   "assets/svg/settings/categories/desktop.svg"},

    [ITEM_APP_THEME] = {CAT_APPEARANCE, "Theme", "Choose light or dark surfaces and an accent color.",
                        "assets/svg/settings/appearance/theme.svg"},
    [ITEM_APP_WALLPAPER] = {CAT_APPEARANCE, "Wallpaper", "Preview and apply a desktop background.",
                            "assets/svg/settings/appearance/wallpaper.svg"},
    [ITEM_APP_ICONS] = {CAT_APPEARANCE, "Icon Theme", "Choose the icons used by XDE and supported apps.",
                        "assets/svg/settings/appearance/icons.svg"},
    [ITEM_APP_CURSOR] = {CAT_APPEARANCE, "Pointer", "Change the cursor theme and pointer size.",
                         "assets/svg/settings/appearance/cursor.svg"},
    [ITEM_APP_FONTS] = {CAT_APPEARANCE, "Fonts", "Adjust text size, font family and rendering in supported apps.",
                        "assets/svg/settings/appearance/fonts.svg"},
    [ITEM_APP_WINDOW_STYLE] = {CAT_APPEARANCE, "Window Decorations", "Choose where window buttons appear and how windows look.",
                               "assets/svg/settings/appearance/window-style.svg"},

    [ITEM_DESK_PANEL] = {CAT_DESKTOP, "Panel", "Choose where the panel appears and what it shows.",
                         "assets/svg/settings/desktop/panel-dock.svg"},
    [ITEM_DESK_DESKTOP] = {CAT_DESKTOP, "Desktop Icons", "Control the files, folders and icons on the desktop.",
                           "assets/svg/settings/desktop/desktop.svg"},
    [ITEM_DESK_WINDOWS] = {CAT_DESKTOP, "Windows & Multitasking", "Adjust snapping, animations and how windows are drawn.",
                           "assets/svg/settings/desktop/windows-multitasking.svg"},
    [ITEM_DESK_NOTIFICATIONS] = {CAT_DESKTOP, "Notifications", "Manage banners, their duration and Do Not Disturb.",
                                 "assets/svg/settings/desktop/notifications.svg"},
    [ITEM_DESK_SHORTCUTS] = {CAT_DESKTOP, "Keyboard Shortcuts", "View or change the shortcuts used by the window manager.",
                             "assets/svg/settings/desktop/keyboard-shortcuts.svg"},

    [ITEM_DEV_DISPLAYS] = {CAT_DEVICES, "Displays", "Set resolution, orientation and brightness for connected monitors.",
                           "assets/svg/settings/devices/displays.svg"},
    [ITEM_DEV_SOUND] = {CAT_DEVICES, "Sound", "Choose where sound plays and adjust microphone levels.",
                        "assets/svg/settings/devices/sound.svg"},
    [ITEM_DEV_KEYBOARD] = {CAT_DEVICES, "Keyboard", "Set layouts, layout switching and key repeat.",
                           "assets/svg/settings/devices/keyboard.svg"},
    [ITEM_DEV_MOUSE] = {CAT_DEVICES, "Mouse & Touchpad", "Change pointer speed, scrolling and touchpad gestures.",
                        "assets/svg/settings/devices/mouse-touchpad.svg"},
    [ITEM_DEV_PRINTERS] = {CAT_DEVICES, "Printers & Scanners", "View connected devices and choose the default printer.",
                           "assets/svg/settings/devices/printers-scanners.svg"},
    [ITEM_DEV_BLUETOOTH] = {CAT_DEVICES, "Bluetooth", "Check the adapter and connect to paired devices.",
                            "assets/svg/settings/devices/bluetooth.svg"},
    [ITEM_DEV_CAM_MIC] = {CAT_DEVICES, "Camera & Microphone", "View cameras and manage your default microphone.",
                          "assets/svg/settings/devices/camera-microphone.svg"},

    [ITEM_NET_WIFI] = {CAT_NETWORK, "Wi-Fi", "Find wireless networks and manage your connection.",
                       "assets/svg/settings/network/wifi.svg"},
    [ITEM_NET_WIRED] = {CAT_NETWORK, "Ethernet", "View and manage your wired connection.",
                        "assets/svg/settings/network/wired-network.svg"},
    [ITEM_NET_VPN] = {CAT_NETWORK, "VPN", "Connect to VPN profiles configured in NetworkManager.",
                      "assets/svg/settings/network/vpn.svg"},
    [ITEM_NET_PROXY] = {CAT_NETWORK, "Proxy", "Set a manual proxy or an automatic configuration URL.",
                        "assets/svg/settings/network/proxy.svg"},
    [ITEM_NET_SHARING] = {CAT_NETWORK, "Sharing", "View remote services and share your Public folder on the local network.",
                          "assets/svg/settings/network/sharing.svg"},

    [ITEM_APPS_DEFAULT] = {CAT_APPLICATIONS, "Default Apps", "Choose which apps open links, folders and terminals.",
                           "assets/svg/settings/applications/default-applications.svg"},
    [ITEM_APPS_STARTUP] = {CAT_APPLICATIONS, "Startup Apps", "Manage the apps and services that launch when you sign in.",
                           "assets/svg/settings/applications/startup-applications.svg"},
    [ITEM_APPS_INSTALLED] = {CAT_APPLICATIONS, "Installed Apps", "Find and open apps installed on this device.",
                             "assets/svg/settings/applications/installed-applications.svg"},
    [ITEM_APPS_PERMISSIONS] = {CAT_APPLICATIONS, "App Permissions", "Find the privacy controls available for your apps.",
                               "assets/svg/settings/applications/app-permissions.svg"},

    [ITEM_PRIV_PERMISSIONS] = {CAT_PRIVACY, "Device Privacy", "Review controls for location, camera, microphone and screen sharing.",
                               "assets/svg/settings/privacy/permissions.svg"},
    [ITEM_PRIV_TELEMETRY] = {CAT_PRIVACY, "History & Local Data", "Manage recent files and clear cached thumbnails.",
                             "assets/svg/settings/privacy/history-telemetry.svg"},
    [ITEM_PRIV_FIREWALL] = {CAT_PRIVACY, "Firewall", "Inspect the system firewall and listening services.",
                            "assets/svg/settings/privacy/firewall.svg"},
    [ITEM_PRIV_ENCRYPTION] = {CAT_PRIVACY, "Storage & Encryption", "Review mounted volumes and reported encryption status.",
                              "assets/svg/settings/privacy/encryption-disks.svg"},
    [ITEM_PRIV_AUTH] = {CAT_PRIVACY, "Screen Lock & Sign-in", "Review your sign-in methods or lock this session.",
                        "assets/svg/settings/privacy/authentication.svg"},

    [ITEM_PWR_MODES] = {CAT_POWER, "Power Mode", "Check battery state and choose a performance profile.",
                        "assets/svg/settings/power/power-modes.svg"},
    [ITEM_PWR_SLEEP] = {CAT_POWER, "Screen & Sleep", "Set the display timeout or suspend the computer.",
                        "assets/svg/settings/power/screen-sleep.svg"},
    [ITEM_PWR_LID] = {CAT_POWER, "Laptop Lid", "Check the lid sensor and how the system manages lid events.",
                      "assets/svg/settings/power/lid-behavior.svg"},

    [ITEM_A11Y_READER] = {CAT_ACCESSIBILITY, "Screen Reader", "Start Orca and listen to a sample of spoken text.",
                          "assets/svg/settings/accessibility/screen-reader.svg"},
    [ITEM_A11Y_ZOOM] = {CAT_ACCESSIBILITY, "Text Size & Magnifier", "Make text and the pointer larger or magnify part of the screen.",
                        "assets/svg/settings/accessibility/zoom.svg"},
    [ITEM_A11Y_CONTRAST] = {CAT_ACCESSIBILITY, "High Contrast", "Increase contrast and reduce transparent surfaces in XDE.",
                            "assets/svg/settings/accessibility/high-contrast.svg"},
    [ITEM_A11Y_STICKY] = {CAT_ACCESSIBILITY, "Typing Assistance", "Adjust Sticky Keys, Slow Keys and Bounce Keys.",
                          "assets/svg/settings/accessibility/sticky-keys.svg"},

    [ITEM_SYS_ABOUT] = {CAT_SYSTEM, "About This System", "Review hardware and OS information and manage the XDE session.",
                        "assets/svg/settings/system/about.svg"},
    [ITEM_SYS_UPDATES] = {CAT_SYSTEM, "Software Updates", "Check for packages your distribution has made available.",
                          "assets/svg/settings/system/updates.svg"},
    [ITEM_SYS_DATETIME] = {CAT_SYSTEM, "Date & Time", "Set the time zone, clock format and time synchronization.",
                           "assets/svg/settings/system/date-time.svg"},
    [ITEM_SYS_LANG_REGION] = {CAT_SYSTEM, "Language & Region", "Review the active locale and choose regional preferences.",
                              "assets/svg/settings/system/language-region.svg"},
    [ITEM_SYS_USERS] = {CAT_SYSTEM, "Users & Groups", "Inspect local accounts and group memberships.",
                        "assets/svg/settings/system/users-groups.svg"},
    [ITEM_SYS_BOOT] = {CAT_SYSTEM, "Boot & Firmware", "Inspect firmware and boot entries, or restart into firmware setup.",
                       "assets/svg/settings/system/boot.svg"}};

static SDL_Window* window = NULL;
static void* clayMemoryBuffer = NULL;
static uint64_t lastTicksNS = 0;
static Clay_SDL3RendererData rendererData = {0};
static XdeIpcClient g_ipc = {.fd = -1};
static SDL_Texture* g_sidebarIcons[CAT_COUNT + 1];
static SDL_Texture* g_catIcons[CAT_COUNT] = {0};
static SDL_Texture* g_itemIcons[SETTINGS_ITEM_COUNT] = {0};
static uint64_t g_animUntilNS = 0;
#define SETTINGS_PAGE_FADE_MS 160
static float g_sidebarIndicatorY = -1.0f;
static float g_categoryHover[CAT_COUNT + 1];
static float g_pageLinkHover[SETTINGS_ITEM_COUNT];
static float g_fontScale = 1.0f;
static float g_localTextScale = 1.0f;

static SettingsState g_settings = {.activeItem = ITEM_HOME,
                                   .darkThemeSwitch = {.checked = false},
                                   .accentColor = XDE_ACCENT_TEAL,
                                   .panelbarSwitch = {.checked = true},
                                   .panelbarFullWidthSwitch = {.checked = false},
                                   .panelbarShowDateSwitch = {.checked = true},
                                   .notifTimeoutMs = 5000,
                                   .desktopIconsSwitch = {.checked = true},
                                   .desktopSingleClick = 0,
                                   .desktopIconSize = 1,
                                   .panelbarPosition = XDE_PANELBAR_POS_BOTTOM,
                                   .panelbarMaxMode = XDE_PANELBAR_MAX_STAY,
                                   .panelbarHeight = 40,
                                   .panelbarTitleMode = XDE_PANELBAR_TITLES_ACTIVE,
                                   .windowSnapSwitch = {.checked = true},
                                   .clock24h = true,
                                   .cursorSize = 24,
                                   .fontSize = 13,
                                   .capturingShortcutIdx = -1,
                                   .volumeSlider = {.value = 0.5f}};

void Settings_ExtendAnimMs(uint64_t ms) {
    uint64_t deadline = SDL_GetTicksNS() + ms * 1000000ULL;
    if (deadline > g_animUntilNS) {
        g_animUntilNS = deadline;
    }
}

void Settings_SetToast(SettingsState* s, const char* msg) {
    if (!s || !msg) {
        return;
    }
    snprintf(s->statusToast, sizeof(s->statusToast), "%s", msg);
    s->statusToastUntilMs = SDL_GetTicks() + 4500ULL;
    s->statusIsError = false;
    Settings_ExtendAnimMs(350);
}

void Settings_SetError(SettingsState* s, const char* message) {
    Settings_SetToast(s, message);
    s->statusIsError = true;
    s->statusToastUntilMs = SDL_GetTicks() + 12000ULL;
}

void Settings_SetLocalTextScale(float scale) {
    g_localTextScale = scale;
    Settings_ExtendAnimMs(150);
}

SDL_Texture* Settings_LoadImage(const char* path) {
    return IMG_LoadTexture(rendererData.renderer, path);
}

float Settings_TextWidth(const char* text, size_t length, int fontSize) {
    TTF_Font* font = rendererData.fonts[FONT_ID_GOOGLE_SANS];
    int width = 0;
    if (length && font) {
        TTF_SetFontSize(font, SDL_roundf(fontSize * g_fontScale));
        TTF_GetStringSize(font, text, length, &width, NULL);
    }
    return (float)width;
}

static XdeSettingsState Settings_ToIpcState(const SettingsState* s) {
    XdeSettingsState st;
    XdeIpc_DefaultState(&st);
    if (!s) {
        return st;
    }
    st.darkTheme = s->darkThemeSwitch.checked;
    st.accentColor = s->accentColor;
    st.panelbarVisible = s->panelbarSwitch.checked;
    st.panelbarFullWidth = s->panelbarFullWidthSwitch.checked;
    st.panelbarPosition = s->panelbarPosition;
    st.panelbarMaxMode = s->panelbarMaxMode;
    st.panelbarHeight = s->panelbarHeight;
    st.panelbarTitleMode = s->panelbarTitleMode;
    st.panelbarShowDate = s->panelbarShowDateSwitch.checked;
    st.notificationsDnd = s->notificationsDndSwitch.checked;
    st.notifTimeoutMs = s->notifTimeoutMs;
    st.desktopIcons = s->desktopIconsSwitch.checked;
    st.desktopSingleClick = (s->desktopSingleClick != 0);
    st.desktopIconSize = s->desktopIconSize;
    st.desktopShowHidden = s->desktopShowHiddenSwitch.checked;
    st.wallpaperMode = s->wallpaperMode;
    st.wallpaperFit = s->wallpaperFit;
    snprintf(st.wallpaperPath, sizeof(st.wallpaperPath), "%s", s->wallpaperPath);
    st.windowButtonPos = s->windowButtonPos;
    st.windowSnap = s->windowSnapSwitch.checked;
    st.highContrast = s->highContrastSwitch.checked;
    st.transparentPanel = s->transparentPanelSwitch.checked;
    st.reduceTransparency = s->reduceTransparencySwitch.checked;
    st.clock24h = s->clock24h;
    snprintf(st.iconTheme, sizeof(st.iconTheme), "%s", s->iconTheme);
    snprintf(st.cursorTheme, sizeof(st.cursorTheme), "%s", s->cursorTheme);
    st.cursorSize = s->cursorSize;
    snprintf(st.fontName, sizeof(st.fontName), "%s", s->fontName);
    st.fontSize = s->fontSize;
    XdeIpc_SanitizeState(&st);
    return st;
}

static void Settings_ApplyIpcState(SettingsState* s, const XdeSettingsState* state) {
    if (!s || !state) {
        return;
    }
    s->darkThemeSwitch.checked = state->darkTheme;
    s->accentColor = state->accentColor;
    s->panelbarSwitch.checked = state->panelbarVisible;
    s->panelbarFullWidthSwitch.checked = state->panelbarFullWidth;
    s->panelbarShowDateSwitch.checked = state->panelbarShowDate;
    s->notificationsDndSwitch.checked = state->notificationsDnd;
    s->notifTimeoutMs = state->notifTimeoutMs;
    s->desktopIconsSwitch.checked = state->desktopIcons;
    s->desktopSingleClick = state->desktopSingleClick ? 1 : 0;
    s->desktopIconSize = state->desktopIconSize;
    s->desktopShowHiddenSwitch.checked = state->desktopShowHidden;
    s->panelbarPosition = state->panelbarPosition;
    s->panelbarMaxMode = state->panelbarMaxMode;
    s->panelbarHeight = state->panelbarHeight;
    s->panelbarTitleMode = state->panelbarTitleMode;
    s->wallpaperMode = state->wallpaperMode;
    s->wallpaperFit = state->wallpaperFit;
    snprintf(s->wallpaperPath, sizeof(s->wallpaperPath), "%s", state->wallpaperPath);
    s->windowButtonPos = state->windowButtonPos;
    s->windowSnapSwitch.checked = state->windowSnap;
    s->highContrastSwitch.checked = state->highContrast;
    s->transparentPanelSwitch.checked = state->transparentPanel;
    s->reduceTransparencySwitch.checked = state->reduceTransparency;
    s->clock24h = state->clock24h;
    snprintf(s->iconTheme, sizeof(s->iconTheme), "%s", state->iconTheme);
    snprintf(s->cursorTheme, sizeof(s->cursorTheme), "%s", state->cursorTheme);
    s->cursorSize = state->cursorSize;
    snprintf(s->fontName, sizeof(s->fontName), "%s", state->fontName);
    s->fontSize = state->fontSize;
}

bool Settings_SendStateCmd(SettingsState* s, const char* cmd, bool applySystemTheme) {
    if (XdeIpcClient_EnsureConnected(&g_ipc)) {
        if (XdeIpcClient_SendLine(&g_ipc, cmd)) {
            return true;
        }
        XdeSettingsState saved;
        XdeIpc_LoadState(&saved);
        Settings_ApplyIpcState(s, &saved);
        Settings_SetError(s, "Could not send settings to the window manager.");
        return false;
    }
    XdeSettingsState st = Settings_ToIpcState(s);
    if (!XdeIpc_SaveState(&st)) {
        XdeIpc_LoadState(&st);
        Settings_ApplyIpcState(s, &st);
        Settings_SetError(s, "Could not save your settings. Check the configuration directory.");
        return false;
    }
    if (applySystemTheme) {
        XdeSystemTheme_ApplyAsync(st.darkTheme);
    }
    return true;
}

bool Settings_SendRawIpc(const char* cmd) {
    return cmd && cmd[0] && XdeIpcClient_SendLine(&g_ipc, cmd);
}

static void Settings_OnIpcState(const XdeSettingsState* state, void* userdata) {
    (void)userdata;
    if (!state) {
        return;
    }
    XdeSettingsState cur = Settings_ToIpcState(&g_settings);
    if (memcmp(&cur, state, sizeof(XdeSettingsState)) != 0) {
        Settings_ApplyIpcState(&g_settings, state);
        Settings_ExtendAnimMs(450);
    }
}

static void Settings_OnIpcLine(const char* line, void* userdata) {
    (void)userdata;
    if (strcmp(line, "SETTINGS_SAVE_ERROR") == 0) {
        Settings_SetError(&g_settings, "Could not save your settings. Check the configuration directory.");
    }
}

static void Settings_OnIpcAudio(int pct, bool muted, void* userdata) {
    (void)userdata;
    SystemStatus_ForceAudioSync(pct, muted);
    Settings_ExtendAnimMs(200);
}

static inline Clay_Dimensions SDL_MeasureText(Clay_StringSlice text, Clay_TextElementConfig* config, void* userData) {
    TTF_Font** fonts = userData;
    TTF_Font* font = fonts[config->fontId];
    int width = 0, height = 0;

    if (!font) {
        return (Clay_Dimensions){0, 0};
    }

    TTF_SetFontSize(font, SDL_roundf(config->fontSize * g_fontScale));
    TTF_GetStringSize(font, text.chars, text.length, &width, &height);
    return (Clay_Dimensions){(float)width, (float)height};
}

static void HandleClayErrors(Clay_ErrorData errorData) {
    printf("Clay error: %s\n", errorData.errorText.chars);
}

static SettingsCategory g_category = CAT_NONE;
static bool g_navigationPressed[CAT_COUNT + 1];
static ButtonState g_backButton, g_clearSearchButton, g_dismissStatusButton;
static bool g_scrollDragging;
static float g_scrollGrab;
static const char* const g_categoryDescriptions[CAT_COUNT] = {
    "Themes, backgrounds, fonts and window decorations",
    "Panel, desktop icons, windows and notifications",
    "Displays, audio, input devices and peripherals",
    "Wi-Fi, Ethernet, VPN, proxy and local sharing",
    "Default apps, startup items, installed apps and permissions",
    "Device access, history, firewall, disks and screen lock",
    "Performance profiles, display timeout and lid behavior",
    "Screen reader, text size, contrast and keyboard assistance",
    "System information, updates, time, language and accounts",
};

static const char* const g_searchTerms[SETTINGS_ITEM_COUNT] = {
    [ITEM_APP_THEME] = "dark light color colour accent transparent transparency panel blur",
    [ITEM_APP_WALLPAPER] = "background image picture desktop",
    [ITEM_APP_ICONS] = "theme icons file manager",
    [ITEM_APP_CURSOR] = "pointer mouse size",
    [ITEM_APP_FONTS] = "typeface typography text scaling size readability",
    [ITEM_APP_WINDOW_STYLE] = "titlebar controls window decorations opacity",
    [ITEM_DESK_PANEL] = "taskbar dock bar clock date",
    [ITEM_DESK_DESKTOP] = "files folders icon size desktop",
    [ITEM_DESK_WINDOWS] = "snap animation vsync compositor",
    [ITEM_DESK_NOTIFICATIONS] = "do not disturb dnd banners alerts",
    [ITEM_DESK_SHORTCUTS] = "hotkeys key bindings shortcuts",
    [ITEM_DEV_DISPLAYS] = "monitor screen refresh rate orientation night light",
    [ITEM_DEV_SOUND] = "audio speakers headphones input output microphone",
    [ITEM_DEV_KEYBOARD] = "keyboard layout language repeat",
    [ITEM_DEV_MOUSE] = "trackpad touchpad scroll tap speed",
    [ITEM_DEV_PRINTERS] = "printing scanner cups",
    [ITEM_DEV_CAM_MIC] = "webcam recording sound microphone privacy",
    [ITEM_NET_WIFI] = "wifi wireless internet network ssid",
    [ITEM_NET_WIRED] = "ethernet internet connection cable lan",
    [ITEM_NET_VPN] = "wireguard virtual private network",
    [ITEM_NET_PROXY] = "http https socks pac network",
    [ITEM_NET_SHARING] = "file server ssh network share",
    [ITEM_APPS_DEFAULT] = "browser file manager terminal handlers",
    [ITEM_APPS_STARTUP] = "autostart login launch services",
    [ITEM_APPS_INSTALLED] = "software programs launch open",
    [ITEM_APPS_PERMISSIONS] = "sandbox flatpak camera microphone files",
    [ITEM_PRIV_PERMISSIONS] = "location geolocation camera microphone screenshare recording",
    [ITEM_PRIV_TELEMETRY] = "history cache thumbnails recent diagnostics",
    [ITEM_PRIV_FIREWALL] = "packet filter inbound network sockets",
    [ITEM_PRIV_ENCRYPTION] = "disks drives storage luks encrypted",
    [ITEM_PRIV_AUTH] = "lock password biometrics authentication",
    [ITEM_PWR_MODES] = "battery energy performance power saver",
    [ITEM_PWR_SLEEP] = "idle lock suspend timeout screen off",
    [ITEM_PWR_LID] = "laptop close suspend battery lid",
    [ITEM_A11Y_READER] = "tts speech orca screen reader",
    [ITEM_A11Y_ZOOM] = "text scale ui font larger magnifier pointer",
    [ITEM_A11Y_CONTRAST] = "contrast visibility transparency blur",
    [ITEM_A11Y_STICKY] = "accessx sticky slow bounce keys accessibility",
    [ITEM_SYS_ABOUT] = "version cpu gpu ram desktop session",
    [ITEM_SYS_UPDATES] = "packages upgrade software",
    [ITEM_SYS_DATETIME] = "clock timezone time zone ntp",
    [ITEM_SYS_LANG_REGION] = "locale region language units calendar",
    [ITEM_SYS_USERS] = "accounts groups permissions user",
    [ITEM_SYS_BOOT] = "uefi bios firmware reboot restart",
};

void Settings_ScrollToTop(void) {
    Clay_ScrollContainerData scroll = Clay_GetScrollContainerData(CLAY_ID("SettingsContent"));
    if (scroll.found && scroll.scrollPosition) {
        scroll.scrollPosition->y = 0.0f;
    }
}

static void Settings_ClearSearch(void) {
    g_settings.searchInput.buf[0] = '\0';
    g_settings.searchInput.cursor = 0;
    g_settings.searchInput.anchor = 0;
    g_settings.searchInput.viewStart = 0;
    g_settings.searchInput.focused = false;
}

static void Settings_Navigate(int item, SettingsCategory category) {
    g_settings.statusToastUntilMs = 0;
    Settings_RevertDisplayTrial(&g_settings);
    g_settings.activeItem = item;
    g_category = category;
    g_settings.capturingShortcutIdx = -1;
    g_settings.confirmQuitDe = false;
    g_settings.confirmReboot = false;
    g_settings.confirmRebootUefi = false;
    g_settings.confirmResetAll = false;
    g_settings.wifiTargetSsid[0] = '\0';
    g_settings.wifiPassInput.buf[0] = '\0';
    Settings_ClearSearch();
    Settings_UnfocusAllInputs(&g_settings);
    Settings_FocusId((Clay_ElementId){0});
    Settings_ScrollToTop();
    Settings_ExtendAnimMs(150);
}

void Settings_OpenPage(SettingsItemId item) {
    Settings_Navigate(item, g_items[item].category);
}

static void Settings_GoBack(void) {
    if (g_settings.searchInput.buf[0]) {
        Settings_ClearSearch();
        Settings_ScrollToTop();
    } else if (g_settings.activeItem > ITEM_HOME) {
        Settings_Navigate(-1, g_items[g_settings.activeItem].category);
    } else {
        Settings_OpenPage(ITEM_HOME);
    }
}

static bool Settings_IconLink(Clay_ElementId id, SDL_Texture* icon, int iconSize, const char* title,
                              const char* description, bool selected, bool* pressed, float* hoverProgress,
                              const SettingsColors* c,
                              UiMouseState mouse) {
    bool hovered = Clay_PointerOver(id);
    UiMouseState control = Settings_ControlMouse(id, mouse);
    bool clicked = Ui_UpdateClickState(hovered, pressed, mouse) || control.activate;
    *hoverProgress = Ui_Damp(*hoverProgress, hovered ? 1.0f : 0.0f, 18.0f, mouse.deltaTime);
    if (*hoverProgress > 0.0f && *hoverProgress < 1.0f) {
        Settings_ExtendAnimMs(100);
    }
    Clay_Color background = selected ? c->navActive : Ui_LerpColor((Clay_Color){0}, c->navHover, *hoverProgress);
    Clay_BorderWidth border = Settings_FocusBorder(id);
    CLAY(id, {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0), .height = CLAY_SIZING_FIT(description ? 54 : 36)},
                         .padding = {.left = 11, .right = description ? 10 : 8, .top = 6, .bottom = 6},
                         .childGap = description ? 11 : 8, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}},
              .cornerRadius = CLAY_CORNER_RADIUS(8), .backgroundColor = background,
              .border = {.width = border, .color = c->accent}}) {
        if (icon) {
            CLAY_AUTO_ID({.layout = {.sizing = {.width = CLAY_SIZING_FIXED(iconSize + 6),
                                                .height = CLAY_SIZING_FIXED(iconSize + 6)},
                                      .childAlignment = {.x = CLAY_ALIGN_X_CENTER, .y = CLAY_ALIGN_Y_CENTER}},
                          .cornerRadius = CLAY_CORNER_RADIUS(6),
                          .backgroundColor = description ? Ui_LerpColor(c->navActive, UI_DARK(SURFACE), mouse.theme) : (Clay_Color){0}}) {
                CLAY_AUTO_ID({.layout = {.sizing = {.width = CLAY_SIZING_FIXED(iconSize),
                                                    .height = CLAY_SIZING_FIXED(iconSize)}},
                              .image = {.imageData = icon}}) {}
            }
        }
        if (description) {
            Settings_RowText(Settings_DynamicString(title), Settings_DynamicString(description), c);
            CLAY_TEXT(CLAY_STRING("›"), CLAY_TEXT_CONFIG({.fontId = FONT_ID_GOOGLE_SANS, .fontSize = 21,
                                                          .textColor = c->muted}));
        } else {
            CLAY_TEXT(Settings_DynamicString(title),
                      CLAY_TEXT_CONFIG({.fontId = FONT_ID_GOOGLE_SANS, .fontSize = 14,
                                        .textColor = selected ? c->navTextActive : c->text}));
        }
    }
    return clicked;
}

static void Settings_CategoryLink(SettingsCategory category, bool detailed, const SettingsColors* c,
                                  UiMouseState mouse) {
    const char* title = category == CAT_NONE ? "Overview" : g_categoryNames[category];
    const char* description = detailed && category != CAT_NONE ? g_categoryDescriptions[category] : NULL;
    int index = category + 1;
    SDL_Texture* icon = detailed && category != CAT_NONE ? g_catIcons[category] : g_sidebarIcons[index];
    Clay_ElementId linkId = detailed ? CLAY_IDI("CategoryLink", index) : CLAY_IDI("SidebarCategory", index);
    if (Settings_IconLink(linkId,
                          icon, detailed ? SETTINGS_CONTENT_ICON_SIZE : SETTINGS_SIDEBAR_ICON_SIZE,
                          title, description, !detailed && g_category == category,
                          &g_navigationPressed[index], &g_categoryHover[index], c, mouse)) {
        Settings_Navigate(category == CAT_NONE ? ITEM_HOME : -1, category);
    }
}

bool Settings_PageLink(SettingsItemId item, UiMouseState mouse, const SettingsColors* c) {
    static bool pressed[SETTINGS_ITEM_COUNT];
    const SettingsItemMeta* meta = &g_items[item];
    Clay_ElementId linkId = CLAY_IDI("SettingsPageLink", item);
    bool opened = Settings_IconLink(linkId, g_itemIcons[item], SETTINGS_CONTENT_ICON_SIZE,
                                   meta->label, meta->subtitle, false, &pressed[item], &g_pageLinkHover[item], c, mouse);
    if (opened) {
        Settings_OpenPage(item);
    }
    return opened;
}

static void Settings_RenderSidebar(const SettingsColors* c, UiMouseState mouse) {
    CLAY(CLAY_ID("SettingsSidebar"),
         {.layout = {.sizing = {.width = CLAY_SIZING_FIXED(194), .height = CLAY_SIZING_GROW(0)},
                     .padding = {.left = 12, .right = 12, .top = 12, .bottom = 12},
                     .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = 4},
          .backgroundColor = c->sidebarBg, .border = {.width = {.right = 1}, .color = c->border}}) {
        Settings_CategoryLink(CAT_NONE, false, c, mouse);
        Settings_Divider(c->border);
        for (int i = 0; i < CAT_COUNT; i++) {
            Settings_CategoryLink((SettingsCategory)i, false, c, mouse);
        }
    }
}

static bool Settings_ContainsWord(const char* text, const char* word, size_t length) {
    if (!text) {
        return false;
    }
    for (size_t remaining = strlen(text); remaining >= length; remaining--, text++) {
        if (!SDL_strncasecmp(text, word, length)) {
            return true;
        }
    }
    return false;
}

static bool Settings_SearchMatches(int item, const char* query) {
    const SettingsItemMeta* meta = &g_items[item];
    while (*query) {
        query += strspn(query, " \t");
        size_t length = strcspn(query, " \t");
        if (!length) {
            break;
        }
        if (!Settings_ContainsWord(meta->label, query, length) &&
            !Settings_ContainsWord(meta->subtitle, query, length) &&
            !Settings_ContainsWord(g_categoryNames[meta->category], query, length) &&
            !Settings_ContainsWord(g_searchTerms[item], query, length)) {
            return false;
        }
        query += length;
    }
    return true;
}

static bool Settings_HasSearch(void) {
    const char* query = g_settings.searchInput.buf;
    return query[strspn(query, " \t")] != '\0';
}

static void Settings_RenderDirectory(const SettingsColors* c, UiMouseState mouse, bool searching, bool narrow) {
    bool empty = true;
    if (searching || g_category != CAT_NONE) {
        CLAY(CLAY_ID("SettingsDirectory"),
             {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM,
                         .padding = {.left = 6, .right = 6, .top = 6, .bottom = 6}, .childGap = 2},
              .cornerRadius = CLAY_CORNER_RADIUS(12), .backgroundColor = c->cardBg,
              .border = {.width = {.left = 1, .right = 1, .top = 1, .bottom = 1}, .color = c->border}}) {
            for (int i = 1; i < SETTINGS_ITEM_COUNT; i++) {
                if (searching ? Settings_SearchMatches(i, g_settings.searchInput.buf) : g_items[i].category == g_category) {
                    empty = false;
                    if (Settings_PageLink((SettingsItemId)i, mouse, c)) {
                        break;
                    }
                }
            }
            if (empty) {
                Settings_Note("No matching settings", "Try a shorter query or search by a device or feature.", c);
            }
        }
    } else if (narrow) {
        Settings_SectionHeader("Categories", c);
        CLAY(CLAY_ID("SettingsCategories"),
             {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM,
                         .padding = {.left = 6, .right = 6, .top = 6, .bottom = 6}, .childGap = 2},
              .cornerRadius = CLAY_CORNER_RADIUS(12), .backgroundColor = c->cardBg,
              .border = {.width = {.left = 1, .right = 1, .top = 1, .bottom = 1}, .color = c->border}}) {
            for (int i = 0; i < CAT_COUNT; i++) {
                Settings_CategoryLink((SettingsCategory)i, true, c, mouse);
            }
        }
    }
}

static void Settings_RenderScrollBar(const SettingsColors* c, UiMouseState mouse) {
    Clay_ScrollContainerData scroll = Clay_GetScrollContainerData(CLAY_ID("SettingsContent"));
    Clay_ElementId trackId = CLAY_ID("SettingsScrollTrack");
    Clay_ElementData track = Clay_GetElementData(trackId);
    float excess = scroll.contentDimensions.height - scroll.scrollContainerDimensions.height;
    float height = track.boundingBox.height;
    float thumb = excess > 0.0f && height > 0.0f
                      ? SDL_clamp(height * scroll.scrollContainerDimensions.height / scroll.contentDimensions.height,
                                  SDL_min(30.0f, height), height)
                      : height;
    float travel = height - thumb;
    float offset = 0.0f;
    if (scroll.scrollPosition && excess > 0.0f && travel > 0.0f) {
        offset = SDL_clamp(-scroll.scrollPosition->y / excess, 0.0f, 1.0f) * travel;
        if (mouse.pressed && Clay_PointerOver(trackId)) {
            float y = mouse.y - track.boundingBox.y;
            g_scrollGrab = y >= offset && y <= offset + thumb ? y - offset : thumb * 0.5f;
            g_scrollDragging = true;
        }
        if (g_scrollDragging && (mouse.down || mouse.released) && mouse.y >= 0.0f) {
            offset = SDL_clamp(mouse.y - track.boundingBox.y - g_scrollGrab, 0.0f, travel);
            scroll.scrollPosition->y = -excess * offset / travel;
        }
    }
    if (mouse.released || !mouse.down) {
        g_scrollDragging = false;
    }
    CLAY(trackId, {.layout = {.sizing = {.width = CLAY_SIZING_FIXED(14), .height = CLAY_SIZING_GROW(0)},
                            .layoutDirection = CLAY_TOP_TO_BOTTOM, .childAlignment = {.x = CLAY_ALIGN_X_CENTER}}}) {
        if (excess > 0.0f && thumb > 0.0f) {
            CLAY_AUTO_ID({.layout = {.sizing = {.height = CLAY_SIZING_FIXED(offset)}}}) {}
            CLAY_AUTO_ID({.layout = {.sizing = {.width = CLAY_SIZING_FIXED(6), .height = CLAY_SIZING_FIXED(thumb)}},
                          .cornerRadius = CLAY_CORNER_RADIUS(3),
                          .backgroundColor = Clay_PointerOver(trackId) || g_scrollDragging ? c->muted : c->border}) {}
        }
    }
}

static void Settings_RenderToolbar(const SettingsColors* c, UiMouseState mouse, bool narrow) {
    CLAY(CLAY_ID("SettingsToolbar"),
         {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .padding = {.left = 20, .right = 20, .top = 12, .bottom = 12},
                     .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}, .childGap = 10},
          .backgroundColor = c->cardBg, .border = {.width = {.bottom = 1}, .color = c->border}}) {
        if (g_category != CAT_NONE && !Settings_HasSearch()) {
            const char* back = narrow ? "Back" : g_settings.activeItem > ITEM_HOME ? g_categoryNames[g_category] : "Overview";
            if (Settings_ActionButton(CLAY_ID("SettingsBack"), Settings_DynamicString(Settings_Fmt("‹  %s", back)),
                                      BUTTON_VARIANT_OUTLINE, &g_backButton, mouse)) {
                Settings_GoBack();
            }
        }
        Settings_TextInputBox(CLAY_ID("SettingsSearch"), &g_settings.searchInput, "Search settings", false, 0,
                              &g_settings, c, mouse);
        if (g_settings.searchInput.buf[0]) {
            if (Settings_ActionButton(CLAY_ID("SettingsClearSearch"), CLAY_STRING("Clear"), BUTTON_VARIANT_OUTLINE,
                                      &g_clearSearchButton, mouse)) {
                Settings_ClearSearch();
                Settings_ScrollToTop();
            }
        } else if (!narrow) {
            CLAY_TEXT(CLAY_STRING("Ctrl+F"),
                      CLAY_TEXT_CONFIG({.fontId = FONT_ID_GOOGLE_SANS, .fontSize = 12, .textColor = c->muted}));
        }
    }
}

static void Settings_RenderStatus(const SettingsColors* c, UiMouseState mouse) {
    if (SDL_GetTicks() >= g_settings.statusToastUntilMs) {
        return;
    }
    Clay_Color ink = g_settings.statusIsError ? c->danger : c->accent;
    CLAY(CLAY_ID("SettingsStatus"),
         {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .padding = {.left = 18, .right = 14, .top = 7, .bottom = 7},
                     .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}, .childGap = 12},
          .backgroundColor = c->cardBg, .border = {.width = {.top = 2}, .color = ink}}) {
        CLAY_AUTO_ID({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}}}) {
            CLAY_TEXT(Settings_DynamicString(g_settings.statusToast),
                      CLAY_TEXT_CONFIG({.fontId = FONT_ID_GOOGLE_SANS, .fontSize = 14, .textColor = ink}));
        }
        if (Settings_ActionButton(CLAY_ID("SettingsDismiss"), CLAY_STRING("Dismiss"), BUTTON_VARIANT_OUTLINE,
                                  &g_dismissStatusButton, mouse)) {
            g_settings.statusToastUntilMs = 0;
        }
    }
}

static void Settings_ClearIconTextures(SDL_Texture** textures, size_t count) {
    for (size_t i = 0; i < count; i++) {
        if (textures[i]) {
            SDL_DestroyTexture(textures[i]);
            textures[i] = NULL;
        }
    }
}

static void Settings_UpdateIconScale(void) {
    static float previousDensity;
    float density = SDL_GetWindowPixelDensity(window);
    if (density <= 0.0f) {
        density = 1.0f;
    }
    SDL_Renderer* renderer = rendererData.renderer;
    if (density == previousDensity || !SDL_SetRenderScale(renderer, density, density)) {
        return;
    }
    previousDensity = density;

    Settings_ClearIconTextures(g_sidebarIcons, SDL_arraysize(g_sidebarIcons));
    Settings_ClearIconTextures(g_catIcons, SDL_arraysize(g_catIcons));
    Settings_ClearIconTextures(g_itemIcons, SDL_arraysize(g_itemIcons));

    g_sidebarIcons[0] = Ui_LoadWhiteSvgTexture(renderer, g_items[ITEM_HOME].iconPath,
                                              SETTINGS_SIDEBAR_ICON_SIZE, SETTINGS_SIDEBAR_ICON_SIZE);
    for (int i = 0; i < CAT_COUNT; i++) {
        g_sidebarIcons[i + 1] = Ui_LoadWhiteSvgTexture(renderer, g_categoryIconPaths[i],
                                                      SETTINGS_SIDEBAR_ICON_SIZE, SETTINGS_SIDEBAR_ICON_SIZE);
        g_catIcons[i] = Ui_LoadWhiteSvgTexture(renderer, g_categoryIconPaths[i],
                                              SETTINGS_CONTENT_ICON_SIZE, SETTINGS_CONTENT_ICON_SIZE);
    }
    for (int i = ITEM_HOME + 1; i < SETTINGS_ITEM_COUNT; i++) {
        g_itemIcons[i] = Ui_LoadWhiteSvgTexture(renderer, g_items[i].iconPath,
                                              SETTINGS_CONTENT_ICON_SIZE, SETTINGS_CONTENT_ICON_SIZE);
    }
}

/*
 * Initialize the settings UI: SDL, fonts, Clay UI engine, IPC client,
 * network backend, and load category/item icons.
 */
void App_Init(void) {
    SDL_SetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, "1");
    SDL_Init(SDL_INIT_VIDEO);
    TTF_Init();

    SDL_CreateWindowAndRenderer("Settings", WIDTH, HEIGHT,
                                SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY, &window,
                                &rendererData.renderer);
    if (rendererData.renderer) {
        SDL_SetRenderVSync(rendererData.renderer, 1);
    }
    SDL_SetWindowMinimumSize(window, 490, 460);
    SystemStatus_Init();
    NetBackend_Init();
    rendererData.textEngine = TTF_CreateRendererTextEngine(rendererData.renderer);

    char fontPath[768];
    Ui_ResolveAssetPath("assets/fonts/GoogleSans-Regular.ttf", fontPath, sizeof(fontPath));
    rendererData.fonts = SDL_calloc(FONT_COUNT, sizeof(TTF_Font*));
    rendererData.fonts[FONT_ID_GOOGLE_SANS] = TTF_OpenFont(fontPath, 16.0f);
    if (!rendererData.fonts[FONT_ID_GOOGLE_SANS]) {
        SDL_LogError(SDL_LOG_CATEGORY_ERROR, "Failed to load Google Sans: %s", SDL_GetError());
    } else {
        TTF_SetFontHinting(rendererData.fonts[FONT_ID_GOOGLE_SANS], TTF_HINTING_LIGHT);
    }

    uint64_t totalMemorySize = Clay_MinMemorySize();
    clayMemoryBuffer = malloc(totalMemorySize);
    Clay_Arena clayMemory = Clay_CreateArenaWithCapacityAndMemory(totalMemorySize, clayMemoryBuffer);
    Clay_Initialize(clayMemory, (Clay_Dimensions){WIDTH, HEIGHT}, (Clay_ErrorHandler){HandleClayErrors});

    Clay_SetMeasureTextFunction(SDL_MeasureText, rendererData.fonts);

    XdeSettingsState initState;
    XdeIpc_LoadState(&initState);
    Settings_ApplyIpcState(&g_settings, &initState);
    g_settings.themeProgress = initState.darkTheme ? 1.0f : 0.0f;
    g_localTextScale = Backend_GetSavedZoom() / 100.0f;

    XdeIpcClient_Init(&g_ipc);
    XdeIpcClient_EnsureConnected(&g_ipc);
    SDL_StartTextInput(window);

    Settings_UpdateIconScale();

    Settings_ExtendAnimMs(150);
    lastTicksNS = SDL_GetTicksNS();
}

static bool Settings_RenderPage(int activeIdx, SettingsState* s, const SettingsColors* c,
                                const SystemStatusSnapshot* status, UiMouseState mouse) {
    switch (activeIdx) {
    case ITEM_HOME:
        Settings_RenderHomePage(s, c, status, mouse);
        break;
    case ITEM_APP_THEME:
        Settings_RenderAppearanceTheme(s, c, mouse);
        break;
    case ITEM_APP_WALLPAPER:
        Settings_RenderAppearanceWallpaper(s, c, mouse);
        break;
    case ITEM_APP_ICONS:
        Settings_RenderAppearanceIcons(s, c, mouse);
        break;
    case ITEM_APP_CURSOR:
        Settings_RenderAppearanceCursor(s, c, mouse);
        break;
    case ITEM_APP_FONTS:
        Settings_RenderAppearanceFonts(s, c, mouse);
        break;
    case ITEM_APP_WINDOW_STYLE:
        Settings_RenderAppearanceWindowStyle(s, c, mouse);
        break;

    case ITEM_DESK_PANEL:
        Settings_RenderDesktopPanel(s, c, mouse);
        break;
    case ITEM_DESK_DESKTOP:
        Settings_RenderDesktopIconsPage(s, c, mouse);
        break;
    case ITEM_DESK_WINDOWS:
        Settings_RenderDesktopWindowsPage(s, c, mouse);
        break;
    case ITEM_DESK_NOTIFICATIONS:
        Settings_RenderNotificationsPage(s, c, mouse);
        break;
    case ITEM_DESK_SHORTCUTS:
        Settings_RenderDesktopShortcutsPage(s, c, mouse);
        break;

    case ITEM_DEV_DISPLAYS:
        Settings_RenderDisplaysPage(s, c, mouse);
        break;
    case ITEM_DEV_SOUND:
        Settings_RenderSoundPage(s, c, status, mouse);
        break;
    case ITEM_DEV_KEYBOARD:
        Settings_RenderKeyboardPage(s, c, status, mouse);
        break;
    case ITEM_DEV_MOUSE:
        Settings_RenderMousePage(s, c, mouse);
        break;
    case ITEM_DEV_PRINTERS:
        Settings_RenderPrintersPage(s, c, mouse);
        break;
    case ITEM_DEV_BLUETOOTH:
        Settings_RenderBluetoothPage(s, c, mouse);
        break;
    case ITEM_DEV_CAM_MIC:
        Settings_RenderCamMicPage(s, c, mouse);
        break;

    case ITEM_NET_WIFI:
        Settings_RenderWifiPage(s, c, status, mouse);
        break;
    case ITEM_NET_WIRED:
        Settings_RenderWiredPage(s, c, status, mouse);
        break;
    case ITEM_NET_VPN:
        Settings_RenderVpnPage(s, c, mouse);
        break;
    case ITEM_NET_PROXY:
        Settings_RenderProxyPage(s, c, mouse);
        break;
    case ITEM_NET_SHARING:
        Settings_RenderSharingPage(s, c, mouse);
        break;

    case ITEM_APPS_DEFAULT:
        Settings_RenderAppsDefaultPage(s, c, mouse);
        break;
    case ITEM_APPS_STARTUP:
        Settings_RenderAppsStartupPage(s, c, mouse);
        break;
    case ITEM_APPS_INSTALLED:
        Settings_RenderAppsInstalledPage(s, c, mouse);
        break;
    case ITEM_APPS_PERMISSIONS:
        Settings_RenderAppsPermissionsPage(s, c, mouse);
        break;

    case ITEM_PRIV_PERMISSIONS:
        Settings_RenderPrivPermissionsPage(s, c, mouse);
        break;
    case ITEM_PRIV_TELEMETRY:
        Settings_RenderPrivTelemetryPage(s, c, mouse);
        break;
    case ITEM_PRIV_FIREWALL:
        Settings_RenderPrivFirewallPage(s, c, mouse);
        break;
    case ITEM_PRIV_ENCRYPTION:
        Settings_RenderPrivEncryptionPage(s, c, mouse);
        break;
    case ITEM_PRIV_AUTH:
        Settings_RenderPrivAuthPage(s, c, mouse);
        break;

    case ITEM_PWR_MODES:
        Settings_RenderPowerModesPage(s, c, mouse);
        break;
    case ITEM_PWR_SLEEP:
        Settings_RenderPowerSleepPage(s, c, mouse);
        break;
    case ITEM_PWR_LID:
        Settings_RenderPowerLidPage(s, c, mouse);
        break;

    case ITEM_A11Y_READER:
        Settings_RenderA11yReaderPage(s, c, mouse);
        break;
    case ITEM_A11Y_ZOOM:
        Settings_RenderA11yZoomPage(s, c, mouse);
        break;
    case ITEM_A11Y_CONTRAST:
        Settings_RenderA11yContrastPage(s, c, mouse);
        break;
    case ITEM_A11Y_STICKY:
        Settings_RenderA11yStickyPage(s, c, mouse);
        break;

    case ITEM_SYS_ABOUT:
        if (Settings_RenderSystemAbout(s, c, status, mouse)) {
            return true;
        }
        break;
    case ITEM_SYS_UPDATES:
        Settings_RenderSystemUpdatesPage(s, c, mouse);
        break;
    case ITEM_SYS_DATETIME:
        Settings_RenderSystemDateTimePage(s, c, mouse);
        break;
    case ITEM_SYS_LANG_REGION:
        Settings_RenderSystemLangRegionPage(s, c, status, mouse);
        break;
    case ITEM_SYS_USERS:
        Settings_RenderSystemUsersPage(s, c, mouse);
        break;
    case ITEM_SYS_BOOT:
        Settings_RenderSystemBootPage(s, c, mouse);
        break;
    default:
        break;
    }
    return false;
}

/*
 * Render one frame of the settings UI: poll IPC/events, update animations,
 * lay out the Clay UI tree, render via SDL3, and present.
 * Returns false when the application should quit.
 */
bool App_Update(void) {
    Settings_BeginStringFrame();
    static bool mouseInsideWindow = true;
    static int smokePage = -1;
    static bool smokeInitialized;
    enum { SEARCH_RESULTS = -2, CATEGORY_DIRECTORY = -1 };
    static int lastPage = SEARCH_RESULTS;
    static SettingsCategory lastCategory = CAT_NONE;
    static uint64_t fadeStartNS;
    bool viewChanged = false;
    if (!smokeInitialized) {
        smokeInitialized = true;
        const char* smoke = getenv("XDE_SETTINGS_SMOKE_ALL");
        if (smoke && strcmp(smoke, "1") == 0) {
            smokePage = 0;
        }
    }

    XdeIpcClient_PollEx(&g_ipc, Settings_OnIpcState, Settings_OnIpcAudio, Settings_OnIpcLine, NULL);

    SDL_WindowID windowId = SDL_GetWindowID(window);
    SDL_Event event;
    Clay_Vector2 scrollDelta = {0};
    SDL_Keycode controlKey = 0;
    bool animate = SDL_GetTicksNS() < g_animUntilNS || smokePage >= 0;
    bool hasEvent = animate ? SDL_PollEvent(&event) : SDL_WaitEventTimeout(&event, 100);
    uint64_t nowNS = SDL_GetTicksNS();
    float deltaTime = (float)(nowNS - lastTicksNS) / 1e9f;
    lastTicksNS = nowNS;
    UiMouseState mouse = {.deltaTime = deltaTime};

    if (hasEvent) {
        do {
            if (event.type == SDL_EVENT_QUIT ||
                (event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED && event.window.windowID == windowId)) {
                return false;
            }
            if (event.type == SDL_EVENT_WINDOW_MOUSE_ENTER || event.type == SDL_EVENT_MOUSE_MOTION) {
                mouseInsideWindow = true;
            } else if (event.type == SDL_EVENT_WINDOW_MOUSE_LEAVE) {
                mouseInsideWindow = false;
            } else if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN && event.button.button == SDL_BUTTON_LEFT) {
                mouse.pressed = true;
                Settings_FocusId((Clay_ElementId){0});
            } else if (event.type == SDL_EVENT_MOUSE_BUTTON_UP && event.button.button == SDL_BUTTON_LEFT) {
                mouse.released = true;
            } else if (event.type == SDL_EVENT_MOUSE_WHEEL) {
                scrollDelta.y += event.wheel.y * 3.0f;
            } else if (event.type == SDL_EVENT_TEXT_INPUT || event.type == SDL_EVENT_KEY_DOWN) {
                if (g_settings.capturingShortcutIdx >= 0) {
                    Settings_HandleShortcutKeyEvent(&g_settings, &event);
                    continue;
                }
                SDL_Keycode key = event.type == SDL_EVENT_KEY_DOWN ? event.key.key : 0;
                SettingsTextInput* input = Settings_GetActiveTextInput(&g_settings);
                char oldSearch[SETTINGS_TEXT_INPUT_MAX];
                if (input == &g_settings.searchInput) {
                    SDL_strlcpy(oldSearch, input->buf, sizeof(oldSearch));
                }

                if (key == SDLK_ESCAPE && Settings_DisplayTrialActive()) {
                    Settings_RevertDisplayTrial(&g_settings);
                } else if (key == SDLK_F && (event.key.mod & SDL_KMOD_CTRL)) {
                    Settings_UnfocusAllInputs(&g_settings);
                    g_settings.searchInput.focused = true;
                    g_settings.searchInput.anchor = 0;
                    g_settings.searchInput.cursor = strlen(g_settings.searchInput.buf);
                    Settings_FocusId(CLAY_ID("SettingsSearch"));
                } else if (key == SDLK_TAB) {
                    Settings_FocusNext(&g_settings, (event.key.mod & SDL_KMOD_SHIFT) != 0);
                } else if (key == SDLK_ESCAPE && Settings_HasSearch()) {
                    Settings_ClearSearch();
                    Settings_ScrollToTop();
                } else if ((key == SDLK_RETURN || key == SDLK_KP_ENTER) && input == &g_settings.searchInput &&
                           Settings_HasSearch() && !event.key.repeat) {
                    for (int i = 1; i < SETTINGS_ITEM_COUNT; i++) {
                        if (Settings_SearchMatches(i, input->buf)) {
                            Settings_OpenPage((SettingsItemId)i);
                            break;
                        }
                    }
                } else if (input) {
                    Settings_HandleTextEvent(&g_settings, &event);
                } else if (!input && (key == SDLK_PAGEUP || key == SDLK_PAGEDOWN)) {
                    Clay_ScrollContainerData pane = Clay_GetScrollContainerData(CLAY_ID("SettingsContent"));
                    if (pane.found && pane.scrollPosition) {
                        float increment = pane.scrollContainerDimensions.height * 0.85f;
                        float minimum = SDL_min(0.0f, pane.scrollContainerDimensions.height - pane.contentDimensions.height);
                        pane.scrollPosition->y = SDL_clamp(pane.scrollPosition->y +
                            (key == SDLK_PAGEUP ? increment : -increment), minimum, 0.0f);
                    }
                } else if (key == SDLK_ESCAPE && (g_category != CAT_NONE || g_settings.activeItem > ITEM_HOME)) {
                    Settings_GoBack();
                } else if (key && (!event.key.repeat || key == SDLK_LEFT || key == SDLK_RIGHT)) {
                    controlKey = key;
                }
                if (input == &g_settings.searchInput && strcmp(oldSearch, input->buf)) {
                    Settings_ScrollToTop();
                }
            }
        } while (SDL_PollEvent(&event));
        Settings_ExtendAnimMs(280);
    }

    XdeIpcClient_PollEx(&g_ipc, Settings_OnIpcState, Settings_OnIpcAudio, Settings_OnIpcLine, NULL);
    SystemStatus_Poll();
    SystemStatusSnapshot panelStatus = {0};
    SystemStatus_GetSnapshot(&panelStatus);

    if (smokePage >= 0) {
        g_settings.activeItem = smokePage;
        g_category = g_items[smokePage].category;
    }

    float mouseX, mouseY;
    SDL_MouseButtonFlags buttons = SDL_GetMouseState(&mouseX, &mouseY);
    bool hasMouse = mouseInsideWindow && SDL_GetMouseFocus() == window;
    mouse.down = hasMouse && (buttons & SDL_BUTTON_LMASK) != 0;
    mouse.x = hasMouse ? mouseX : -1;
    mouse.y = hasMouse ? mouseY : -1;
    Clay_SetPointerState((Clay_Vector2){mouse.x, mouse.y}, mouse.down || mouse.pressed);
    Clay_UpdateScrollContainers(false, scrollDelta, Ui_ClampDt(deltaTime));

    int windowWidth, windowHeight;
    SDL_GetWindowSize(window, &windowWidth, &windowHeight);
    Settings_UpdateIconScale();
    float scale = SDL_clamp((float)g_settings.fontSize / 13.0f, 0.85f, 1.3f) * g_localTextScale;
    bool narrow = windowWidth < 740 || scale > 1.34f;
    float mainWidth = (float)windowWidth - (narrow ? 0.0f : 194.0f);
    float contentWidth = mainWidth - 54.0f;
    if (scale != g_fontScale) {
        g_fontScale = scale;
        Clay_ResetMeasureTextCache();
    }
    Clay_SetLayoutDimensions((Clay_Dimensions){(float)windowWidth, (float)windowHeight});
    Settings_BeginControls(SDL_min(contentWidth / SDL_max(1.0f, g_fontScale), 900.0f), controlKey);

    float targetTheme = g_settings.darkThemeSwitch.checked ? 1.0f : 0.0f;
    g_settings.themeProgress = Ui_Damp(g_settings.themeProgress, targetTheme, 14.0f, deltaTime);
    mouse.theme = g_settings.themeProgress;
    SettingsColors colors = Settings_ComputeColors(&g_settings, mouse.theme);
    for (size_t i = 0; i < SDL_arraysize(g_sidebarIcons); i++) {
        if (g_sidebarIcons[i]) {
            SDL_SetTextureColorMod(g_sidebarIcons[i], (Uint8)colors.accent.r, (Uint8)colors.accent.g, (Uint8)colors.accent.b);
        }
    }
    for (int i = 0; i < CAT_COUNT; i++) {
        if (g_catIcons[i]) {
            SDL_SetTextureColorMod(g_catIcons[i], (Uint8)colors.accent.r, (Uint8)colors.accent.g, (Uint8)colors.accent.b);
        }
    }
    for (int i = 0; i < SETTINGS_ITEM_COUNT; i++) {
        if (g_itemIcons[i]) {
            SDL_SetTextureColorMod(g_itemIcons[i], (Uint8)colors.accent.r, (Uint8)colors.accent.g, (Uint8)colors.accent.b);
        }
    }

    Clay_BeginLayout();
    bool shouldQuit = false;
    CLAY(CLAY_ID("WindowBackground"),
         {.layout = {.sizing = {CLAY_SIZING_FIXED((float)windowWidth), CLAY_SIZING_FIXED((float)windowHeight)},
                     .layoutDirection = CLAY_TOP_TO_BOTTOM}, .backgroundColor = colors.windowBg}) {
        CLAY(CLAY_ID("SettingsBody"), {.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}}}) {
            if (!narrow) {
                Settings_RenderSidebar(&colors, mouse);
            }
            CLAY(CLAY_ID("SettingsMain"),
                 {.layout = {.sizing = {CLAY_SIZING_FIXED(mainWidth), CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM},
                  .clip = {.horizontal = true}}) {
                Settings_RenderToolbar(&colors, mouse, narrow);
                CLAY(CLAY_ID("SettingsViewport"), {.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}}}) {
                    Clay_ElementId scrollId = CLAY_ID("SettingsContent");
                    Settings_UseScrollContainer(scrollId);
                    CLAY(scrollId, {.layout = {.sizing = {CLAY_SIZING_FIXED(mainWidth - 14.0f), CLAY_SIZING_GROW(0)},
                                              .padding = {.left = 20, .right = 20, .top = 20, .bottom = 24},
                                              .layoutDirection = CLAY_TOP_TO_BOTTOM,
                                              .childAlignment = {.x = CLAY_ALIGN_X_CENTER}},
                                    .clip = {.horizontal = true, .vertical = true, .childOffset = Clay_GetScrollOffset()}}) {
                        CLAY(CLAY_ID("SettingsPage"),
                             {.layout = {.sizing = {.width = CLAY_SIZING_FIXED(SDL_min(contentWidth, 900.0f))},
                                         .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = 16}}) {
                            bool searching = Settings_HasSearch();
                            int activeIdx = g_settings.activeItem;
                            int page = searching ? SEARCH_RESULTS : activeIdx;
                            viewChanged = page != lastPage || (page == CATEGORY_DIRECTORY && g_category != lastCategory);
                            g_settings.pageEntered = !searching && viewChanged;
                            lastPage = page;
                            lastCategory = g_category;
                            const char* heading = searching ? "Search results"
                                : (activeIdx < 0 ? g_categoryNames[g_category] : g_items[activeIdx].label);
                            const char* description = searching ? NULL
                                : (activeIdx < 0 ? g_categoryDescriptions[g_category] : g_items[activeIdx].subtitle);
                            CLAY(CLAY_ID("SettingsHeader"),
                                 {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                                             .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = 4}}) {
                                CLAY_TEXT(Settings_DynamicString(heading),
                                          CLAY_TEXT_CONFIG({.fontId = FONT_ID_GOOGLE_SANS, .fontSize = 27,
                                                            .textColor = colors.text}));
                                if (description && *description) {
                                    CLAY_TEXT(Settings_DynamicString(description),
                                              CLAY_TEXT_CONFIG({.fontId = FONT_ID_GOOGLE_SANS, .fontSize = 14,
                                                                .textColor = colors.muted}));
                                }
                            }
                            if (searching || activeIdx < 0) {
                                Settings_RenderDirectory(&colors, mouse, searching, narrow);
                            } else {
                                shouldQuit |= Settings_RenderPage(activeIdx, &g_settings, &colors, &panelStatus, mouse);
                                if (activeIdx == ITEM_HOME && narrow) {
                                    Settings_RenderDirectory(&colors, mouse, false, narrow);
                                }
                            }
                        }
                    }
                    Settings_UseScrollContainer((Clay_ElementId){0});
                    Settings_RenderScrollBar(&colors, mouse);
                }
                if (Settings_DisplayTrialActive()) {
                    Settings_RenderDisplayTrial(&g_settings, &colors, mouse);
                } else {
                    Settings_RenderStatus(&colors, mouse);
                }
            }
        }
    }

    Clay_RenderCommandArray renderCommands = Clay_EndLayout(deltaTime);
    for (int32_t i = 0; i < renderCommands.length; i++) {
        Clay_RenderCommand* command = Clay_RenderCommandArray_Get(&renderCommands, i);
        if (command->commandType == CLAY_RENDER_COMMAND_TYPE_TEXT) {
            command->renderData.text.fontSize = (uint16_t)SDL_roundf(command->renderData.text.fontSize * g_fontScale);
        }
    }
    SDL_Clay_RenderClayCommands(&rendererData, &renderCommands);
    // Start the reveal when the new page has actually finished rendering.
    uint64_t renderedNS = SDL_GetTicksNS();
    if (viewChanged) {
        fadeStartNS = renderedNS;
        Settings_ExtendAnimMs(SETTINGS_PAGE_FADE_MS);
    }
    float fadeProgress = (float)(renderedNS - fadeStartNS) / (SETTINGS_PAGE_FADE_MS * 1000000.0f);
    if (fadeProgress < 1.0f) {
        Clay_BoundingBox box = Clay_GetElementData(CLAY_ID("SettingsContent")).boundingBox;
        SDL_FRect area = {box.x, box.y, box.width, box.height};
        Uint8 alpha = (Uint8)(48.0f * (1.0f - Ui_Smoothstep(fadeProgress)));
        SDL_SetRenderDrawBlendMode(rendererData.renderer, SDL_BLENDMODE_BLEND);
        SDL_SetRenderDrawColor(rendererData.renderer, colors.windowBg.r, colors.windowBg.g, colors.windowBg.b, alpha);
        SDL_RenderFillRect(rendererData.renderer, &area);
    }
    if (!narrow) {
        Clay_ElementData selected = Clay_GetElementData(CLAY_IDI("SidebarCategory", g_category + 1));
        if (selected.found) {
            float targetY = selected.boundingBox.y + (selected.boundingBox.height - 22.0f) * 0.5f;
            g_sidebarIndicatorY = g_sidebarIndicatorY < 0.0f ? targetY
                                 : Ui_Damp(g_sidebarIndicatorY, targetY, 15.0f, deltaTime);
            if (SDL_fabsf(g_sidebarIndicatorY - targetY) > 0.5f) {
                Settings_ExtendAnimMs(100);
            }
            SDL_SetRenderDrawBlendMode(rendererData.renderer, SDL_BLENDMODE_BLEND);
            SDL_SetRenderDrawColor(rendererData.renderer, (Uint8)colors.accent.r, (Uint8)colors.accent.g,
                                   (Uint8)colors.accent.b, 255);
            SDL_FRect marker = {selected.boundingBox.x, g_sidebarIndicatorY, 3.0f, 22.0f};
            SDL_RenderFillRect(rendererData.renderer, &marker);
        }
    }
    SDL_RenderPresent(rendererData.renderer);
    uint64_t frameIntervalNS = Ui_GetFrameIntervalNS();
    uint64_t frameElapsedNS = SDL_GetTicksNS() - nowNS;
    if (frameElapsedNS < frameIntervalNS / 2ULL) {
        SDL_DelayNS(frameIntervalNS - frameElapsedNS);
    }
    if (smokePage >= 0 && ++smokePage >= SETTINGS_ITEM_COUNT) {
        return false;
    }
    return !shouldQuit;
}

/*
 * Release all UI resources: backends, IPC client, textures, fonts, Clay memory,
 * system status, and SDL window/renderer.
 */
void App_Cleanup(void) {
    Settings_RevertDisplayTrial(&g_settings);
    Settings_ReleaseAppearanceImages();
    Backend_Cleanup();
    NetBackend_Cleanup();
    XdeIpcClient_Destroy(&g_ipc);
    Settings_ClearIconTextures(g_sidebarIcons, SDL_arraysize(g_sidebarIcons));
    Settings_ClearIconTextures(g_catIcons, SDL_arraysize(g_catIcons));
    Settings_ClearIconTextures(g_itemIcons, SDL_arraysize(g_itemIcons));
    if (rendererData.fonts) {
        for (int i = 0; i < FONT_COUNT; i++) {
            if (rendererData.fonts[i]) {
                TTF_CloseFont(rendererData.fonts[i]);
            }
        }
        SDL_free(rendererData.fonts);
        rendererData.fonts = NULL;
    }

    SystemStatus_Cleanup();
    free(clayMemoryBuffer);
    TTF_DestroyRendererTextEngine(rendererData.textEngine);
    SDL_DestroyRenderer(rendererData.renderer);
    SDL_DestroyWindow(window);
    TTF_Quit();
    SDL_Quit();
}
