#ifndef UI_SETTINGS_COMMON_H
#define UI_SETTINGS_COMMON_H

#include "../../common/xde_ipc.h"
#include "../fonts.h"
#include "../system_status.h"
#include "../widgets/button/button.h"
#include "../widgets/slider/slider.h"
#include "../widgets/switch/switch.h"
#include "clay.h"

#include <SDL3/SDL.h>
#include <stdbool.h>
#include <stddef.h>

typedef enum {
    CAT_NONE = -1,
    CAT_APPEARANCE = 0,
    CAT_DESKTOP,
    CAT_DEVICES,
    CAT_NETWORK,
    CAT_APPLICATIONS,
    CAT_PRIVACY,
    CAT_POWER,
    CAT_ACCESSIBILITY,
    CAT_SYSTEM,
    CAT_COUNT
} SettingsCategory;

typedef enum {
    ITEM_HOME = 0,

    ITEM_APP_THEME,
    ITEM_APP_WALLPAPER,
    ITEM_APP_ICONS,
    ITEM_APP_CURSOR,
    ITEM_APP_FONTS,
    ITEM_APP_WINDOW_STYLE,

    ITEM_DESK_PANEL,
    ITEM_DESK_DESKTOP,
    ITEM_DESK_WINDOWS,
    ITEM_DESK_NOTIFICATIONS,
    ITEM_DESK_SHORTCUTS,

    ITEM_DEV_DISPLAYS,
    ITEM_DEV_SOUND,
    ITEM_DEV_KEYBOARD,
    ITEM_DEV_MOUSE,
    ITEM_DEV_PRINTERS,
    ITEM_DEV_BLUETOOTH,
    ITEM_DEV_CAM_MIC,

    ITEM_NET_WIFI,
    ITEM_NET_WIRED,
    ITEM_NET_VPN,
    ITEM_NET_PROXY,
    ITEM_NET_SHARING,

    ITEM_APPS_DEFAULT,
    ITEM_APPS_STARTUP,
    ITEM_APPS_INSTALLED,
    ITEM_APPS_PERMISSIONS,

    ITEM_PRIV_PERMISSIONS,
    ITEM_PRIV_TELEMETRY,
    ITEM_PRIV_FIREWALL,
    ITEM_PRIV_ENCRYPTION,
    ITEM_PRIV_AUTH,

    ITEM_PWR_MODES,
    ITEM_PWR_SLEEP,
    ITEM_PWR_LID,

    ITEM_A11Y_READER,
    ITEM_A11Y_ZOOM,
    ITEM_A11Y_CONTRAST,
    ITEM_A11Y_STICKY,

    ITEM_SYS_ABOUT,
    ITEM_SYS_UPDATES,
    ITEM_SYS_DATETIME,
    ITEM_SYS_LANG_REGION,
    ITEM_SYS_USERS,
    ITEM_SYS_BOOT,

    SETTINGS_ITEM_COUNT
} SettingsItemId;

typedef struct {
    SettingsCategory category;
    const char* label;
    const char* subtitle;
    const char* iconPath;
} SettingsItemMeta;

typedef struct {
    Clay_Color windowBg;
    Clay_Color sidebarBg;
    Clay_Color cardBg;
    Clay_Color border;
    Clay_Color divider;
    Clay_Color text;
    Clay_Color muted;
    Clay_Color navHover;
    Clay_Color navActive;
    Clay_Color navTextActive;
    Clay_Color accent;
    Clay_Color danger;
} SettingsColors;

#define SETTINGS_SEG_SLOTS 192
#define SETTINGS_TEXT_INPUT_MAX 256

typedef struct {
    char buf[SETTINGS_TEXT_INPUT_MAX];
    bool focused;
    bool active;
    size_t cursor;
    size_t anchor;
    size_t viewStart;
} SettingsTextInput;

typedef struct {
    int activeItem;
    bool pageEntered;

    /* Shared XDE synced controls */
    SwitchState darkThemeSwitch;
    int accentColor;
    SwitchState panelbarSwitch;
    SwitchState panelbarFullWidthSwitch;
    SwitchState panelbarShowDateSwitch;
    SwitchState notificationsDndSwitch;
    int notifTimeoutMs;
    SwitchState desktopIconsSwitch;
    SwitchState desktopShowHiddenSwitch;
    int desktopSingleClick;
    int desktopIconSize;
    int panelbarPosition;
    int panelbarMaxMode;
    int panelbarHeight;
    int panelbarTitleMode;
    int wallpaperMode;
    int wallpaperFit;
    char wallpaperPath[256];
    int windowButtonPos;
    SwitchState windowSnapSwitch;
    SwitchState highContrastSwitch;
    SwitchState reduceTransparencySwitch;
    SwitchState transparentPanelSwitch;
    bool clock24h;
    char iconTheme[64];
    char cursorTheme[64];
    int cursorSize;
    char fontName[64];
    int fontSize;

    /* Compositor config controls */
    SwitchState compBlurSwitch;
    SwitchState compAnimSwitch;
    SwitchState compVsyncSwitch;
    int compCornerRadius;
    int compBorderWidth;
    int compTargetFps;
    int compAnimSpeed;
    SliderState compOpacitySlider;

    /* Segmented controls */
    bool segPressed[SETTINGS_SEG_SLOTS];

    /* Generic interactive pools for lists & action buttons */
    bool rowPressed[256];
    float rowHover[256];
    ButtonState btns[64];
    SwitchState switches[64];
    SliderState sliders[16];

    /* Audio */
    SliderState volumeSlider;
    SwitchState muteSwitch;
    SliderState micVolumeSlider;
    SwitchState micMuteSwitch;

    /* Text inputs */
    SettingsTextInput wpPathInput;
    SettingsTextInput searchInput;
    SettingsTextInput wifiPassInput;
    SettingsTextInput proxyHttpInput;
    SettingsTextInput proxyHttpsInput;
    SettingsTextInput proxySocksInput;
    SettingsTextInput proxyIgnoreInput;
    SettingsTextInput proxyPacInput;
    SettingsTextInput appsSearchInput;
    SettingsTextInput tzSearchInput;
    SettingsTextInput autostartNameInput;
    SettingsTextInput autostartCmdInput;

    /* Keybind capture */
    int capturingShortcutIdx;

    /* Wi-Fi password target */
    char wifiTargetSsid[96];

    /* Confirmations */
    bool confirmResetAll;
    bool confirmQuitDe;
    bool confirmReboot;
    bool confirmRebootUefi;

    /* Active theme animation progress */
    float themeProgress;
    char statusToast[160];
    Uint64 statusToastUntilMs;
    bool statusIsError;
} SettingsState;

/* Global state / IPC helpers implemented in settings_app.c */
bool Settings_SendStateCmd(SettingsState* s, const char* cmd, bool applySystemTheme);
bool Settings_SendRawIpc(const char* cmd);
void Settings_ExtendAnimMs(uint64_t ms);
void Settings_SetToast(SettingsState* s, const char* msg);
void Settings_SetError(SettingsState* s, const char* msg);
void Settings_SetLocalTextScale(float scale);
void Settings_OpenPage(SettingsItemId item);
void Settings_ScrollToTop(void);
bool Settings_PageLink(SettingsItemId item, UiMouseState mouse, const SettingsColors* c);
SettingsTextInput* Settings_GetActiveTextInput(SettingsState* s);
void Settings_UnfocusAllInputs(SettingsState* s);

/* Widget helpers implemented in settings_widgets.c */
void Settings_BeginStringFrame(void);
Clay_String Settings_DynamicString(const char* str);
const char* Settings_Fmt(const char* fmt, ...);
SettingsColors Settings_ComputeColors(const SettingsState* s, float theme);
void Settings_BeginControls(float availableWidth, SDL_Keycode key);
void Settings_FocusNext(SettingsState* s, bool backwards);
void Settings_FocusId(Clay_ElementId id);
void Settings_UseScrollContainer(Clay_ElementId id);
bool Settings_HasFocus(Clay_ElementId id);
bool Settings_CompactRows(void);
UiMouseState Settings_ControlMouse(Clay_ElementId id, UiMouseState mouse);
Clay_BorderWidth Settings_FocusBorder(Clay_ElementId id);
bool Settings_ActionButton(Clay_ElementId id, Clay_String label, ButtonVariant variant, ButtonState* state,
                           UiMouseState mouse);
void Settings_Note(const char* title, const char* detail, const SettingsColors* c);
float Settings_TextWidth(const char* text, size_t length, int fontSize);
SDL_Texture* Settings_LoadImage(const char* path);
void Settings_ReleaseAppearanceImages(void);
void Settings_Divider(Clay_Color color);
void Settings_SectionHeader(const char* title, const SettingsColors* c);
void Settings_RowText(Clay_String title, Clay_String subtitle, const SettingsColors* c);
void Settings_InfoRow(Clay_String title, Clay_String subtitle, Clay_String value, const SettingsColors* c);
bool Settings_SegmentedRow(Clay_ElementId rowId, int idBase, Clay_String title, Clay_String subtitle,
                           const Clay_String* labels, int count, int activeIdx, SettingsState* s, int slotOffset,
                           const SettingsColors* c, UiMouseState mouse, int* outPicked);
bool Settings_SwitchRow(Clay_ElementId rowId, Clay_ElementId switchId, const char* title, const char* subtitle,
                        SwitchState* sw, const SettingsColors* c, UiMouseState mouse);
bool Settings_SliderRow(Clay_ElementId rowId, Clay_ElementId sliderId, const char* title, const char* subtitle,
                        const char* valueLabel, float sliderWidth, SliderState* sl, const SettingsColors* c,
                        UiMouseState mouse);
bool Settings_ButtonRow(Clay_ElementId rowId, Clay_ElementId btnId, const char* title, const char* subtitle,
                        const char* btnLabel, ButtonVariant variant, ButtonState* btn, const SettingsColors* c,
                        UiMouseState mouse);
bool Settings_ChoiceRow(Clay_ElementId rowId, int slotIdx, const char* title, const char* subtitle, const char* badge,
                        bool selected, SettingsState* s, const SettingsColors* c, UiMouseState mouse);
bool Settings_TextInputBox(Clay_ElementId id, SettingsTextInput* input, const char* placeholder, bool maskChars,
                           float width, SettingsState* s, const SettingsColors* c, UiMouseState mouse);
void Settings_HandleTextEvent(SettingsState* s, const SDL_Event* ev);
void Settings_HandleShortcutKeyEvent(SettingsState* s, const SDL_Event* ev);

/* Page renderers */
void Settings_RenderHomePage(SettingsState* s, const SettingsColors* c, const SystemStatusSnapshot* status,
                             UiMouseState mouse);
void Settings_RenderAppearanceTheme(SettingsState* s, const SettingsColors* c, UiMouseState mouse);
void Settings_RenderAppearanceWallpaper(SettingsState* s, const SettingsColors* c, UiMouseState mouse);
void Settings_RenderAppearanceIcons(SettingsState* s, const SettingsColors* c, UiMouseState mouse);
void Settings_RenderAppearanceCursor(SettingsState* s, const SettingsColors* c, UiMouseState mouse);
void Settings_RenderAppearanceFonts(SettingsState* s, const SettingsColors* c, UiMouseState mouse);
void Settings_RenderAppearanceWindowStyle(SettingsState* s, const SettingsColors* c, UiMouseState mouse);

void Settings_RenderDesktopPanel(SettingsState* s, const SettingsColors* c, UiMouseState mouse);
void Settings_RenderDesktopIconsPage(SettingsState* s, const SettingsColors* c, UiMouseState mouse);
void Settings_RenderDesktopWindowsPage(SettingsState* s, const SettingsColors* c, UiMouseState mouse);
void Settings_RenderNotificationsPage(SettingsState* s, const SettingsColors* c, UiMouseState mouse);
void Settings_RenderDesktopShortcutsPage(SettingsState* s, const SettingsColors* c, UiMouseState mouse);

void Settings_RenderDisplaysPage(SettingsState* s, const SettingsColors* c, UiMouseState mouse);
bool Settings_DisplayTrialActive(void);
void Settings_RevertDisplayTrial(SettingsState* s);
void Settings_RenderDisplayTrial(SettingsState* s, const SettingsColors* c, UiMouseState mouse);
void Settings_RenderSoundPage(SettingsState* s, const SettingsColors* c, const SystemStatusSnapshot* status,
                              UiMouseState mouse);
void Settings_RenderKeyboardPage(SettingsState* s, const SettingsColors* c, const SystemStatusSnapshot* status,
                                 UiMouseState mouse);
void Settings_RenderMousePage(SettingsState* s, const SettingsColors* c, UiMouseState mouse);
void Settings_RenderPrintersPage(SettingsState* s, const SettingsColors* c, UiMouseState mouse);
void Settings_RenderBluetoothPage(SettingsState* s, const SettingsColors* c, UiMouseState mouse);
void Settings_RenderCamMicPage(SettingsState* s, const SettingsColors* c, UiMouseState mouse);

void Settings_RenderWifiPage(SettingsState* s, const SettingsColors* c, const SystemStatusSnapshot* status,
                             UiMouseState mouse);
void Settings_RenderWiredPage(SettingsState* s, const SettingsColors* c, const SystemStatusSnapshot* status,
                              UiMouseState mouse);
void Settings_RenderVpnPage(SettingsState* s, const SettingsColors* c, UiMouseState mouse);
void Settings_RenderProxyPage(SettingsState* s, const SettingsColors* c, UiMouseState mouse);
void Settings_RenderSharingPage(SettingsState* s, const SettingsColors* c, UiMouseState mouse);

void Settings_RenderAppsDefaultPage(SettingsState* s, const SettingsColors* c, UiMouseState mouse);
void Settings_RenderAppsStartupPage(SettingsState* s, const SettingsColors* c, UiMouseState mouse);
void Settings_RenderAppsInstalledPage(SettingsState* s, const SettingsColors* c, UiMouseState mouse);
void Settings_RenderAppsPermissionsPage(SettingsState* s, const SettingsColors* c, UiMouseState mouse);

void Settings_RenderPrivPermissionsPage(SettingsState* s, const SettingsColors* c, UiMouseState mouse);
void Settings_RenderPrivTelemetryPage(SettingsState* s, const SettingsColors* c, UiMouseState mouse);
void Settings_RenderPrivFirewallPage(SettingsState* s, const SettingsColors* c, UiMouseState mouse);
void Settings_RenderPrivEncryptionPage(SettingsState* s, const SettingsColors* c, UiMouseState mouse);
void Settings_RenderPrivAuthPage(SettingsState* s, const SettingsColors* c, UiMouseState mouse);

void Settings_RenderPowerModesPage(SettingsState* s, const SettingsColors* c, UiMouseState mouse);
void Settings_RenderPowerSleepPage(SettingsState* s, const SettingsColors* c, UiMouseState mouse);
void Settings_RenderPowerLidPage(SettingsState* s, const SettingsColors* c, UiMouseState mouse);

void Settings_RenderA11yReaderPage(SettingsState* s, const SettingsColors* c, UiMouseState mouse);
void Settings_RenderA11yZoomPage(SettingsState* s, const SettingsColors* c, UiMouseState mouse);
void Settings_RenderA11yContrastPage(SettingsState* s, const SettingsColors* c, UiMouseState mouse);
void Settings_RenderA11yStickyPage(SettingsState* s, const SettingsColors* c, UiMouseState mouse);

bool Settings_RenderSystemAbout(SettingsState* s, const SettingsColors* c, const SystemStatusSnapshot* status,
                                UiMouseState mouse);
void Settings_RenderSystemUpdatesPage(SettingsState* s, const SettingsColors* c, UiMouseState mouse);
void Settings_RenderSystemDateTimePage(SettingsState* s, const SettingsColors* c, UiMouseState mouse);
void Settings_RenderSystemLangRegionPage(SettingsState* s, const SettingsColors* c, const SystemStatusSnapshot* status,
                                         UiMouseState mouse);
void Settings_RenderSystemUsersPage(SettingsState* s, const SettingsColors* c, UiMouseState mouse);
void Settings_RenderSystemBootPage(SettingsState* s, const SettingsColors* c, UiMouseState mouse);

#endif
