#ifndef UI_SETTINGS_BACKEND_H
#define UI_SETTINGS_BACKEND_H

#include "../../spotlight/apps.h"
#include "settings_common.h"

#include <stdbool.h>
#include <stddef.h>

/* ── System Hardware & OS Info ───────────────────────────────────────────── */
typedef struct {
    bool loaded;
    char osName[128];
    char kernel[96];
    char arch[32];
    char hostname[64];
    char cpuModel[128];
    int cpuCores;
    double memTotalGb;
    double memAvailGb;
    char gpuName[128];
    char productModel[128];
    char uptimeStr[64];
} SettingsSysInfo;

void Backend_GetSysInfo(SettingsSysInfo* out, bool forceRefresh);

/* ── Compositor Lua Config ───────────────────────────────────────────────── */
typedef struct {
    bool loaded;
    bool vsync;
    int targetFps;
    float defaultOpacity;
    int cornerRadius;
    int borderWidth;
    bool blurEnabled;
    bool animEnabled;
    int animDurationMs;
    char configPath[512];
} SettingsCompConfig;

bool Backend_LoadCompConfig(SettingsCompConfig* out);
bool Backend_SaveCompConfig(const SettingsCompConfig* cfg, bool* outNeedRestart);

/* ── Appearance Scanners & Appliers ──────────────────────────────────────── */
#define BACKEND_MAX_THEMES 64
#define BACKEND_MAX_WALLPAPERS 48
#define BACKEND_MAX_FONTS 64

typedef struct {
    bool loaded;
    char iconThemes[BACKEND_MAX_THEMES][64];
    int iconCount;
    char cursorThemes[BACKEND_MAX_THEMES][64];
    int cursorCount;
    char fonts[BACKEND_MAX_FONTS][64];
    int fontCount;
    char wallpapers[BACKEND_MAX_WALLPAPERS][256];
    int wallpaperCount;
    bool fontAntialias;
    int fontHinting; /* 0=none, 1=slight, 2=medium, 3=full */
} SettingsAppearanceCatalog;

void Backend_LoadAppearanceCatalog(SettingsAppearanceCatalog* out, bool forceRefresh);
void Backend_ApplyAppearance(const SettingsState* s, const SettingsAppearanceCatalog* cat);
/* Returns 1 for a selection, 0 for cancellation, and -1 if the picker is unavailable. */
int Backend_PickWallpaperDialog(char* outPath, size_t outSize);

/* ── Displays (xrandr) ───────────────────────────────────────────────────── */
#define BACKEND_MAX_DISPLAYS 6
#define BACKEND_MAX_MODES 24

typedef struct {
    char name[32];
    bool primary;
    int currentW;
    int currentH;
    float currentHz;
    int rotation; /* 0=normal, 1=left, 2=inverted, 3=right */
    char modes[BACKEND_MAX_MODES][32];
    int modeCount;
    int activeModeIdx;
    float brightness;
} SettingsDisplayOutput;

typedef struct {
    bool loaded;
    SettingsDisplayOutput outputs[BACKEND_MAX_DISPLAYS];
    int outputCount;
    int selectedIdx;
    bool nightLightEnabled;
    int nightLightTempK; /* 3000..6500 */
    bool hasSysBacklight;
    char backlightPath[256];
    int sysBrightnessPct;
} SettingsDisplayState;

void Backend_RefreshDisplays(SettingsDisplayState* st);
bool Backend_ApplyDisplayMode(SettingsDisplayState* st, int outputIdx, int modeIdx, int rotation, bool makePrimary);
void Backend_ApplyDisplayBrightness(SettingsDisplayState* st, float norm);
void Backend_ApplyNightLight(SettingsDisplayState* st, bool enabled, int tempK);

/* ── Input (Keyboard, Mouse, AccessX) ────────────────────────────────────── */
#define BACKEND_MAX_POINTERS 8

typedef struct {
    int id;
    char name[96];
    bool isTouchpad;
    bool hasAccelSpeed;
    float accelSpeed; /* -1..1 */
    bool hasAccelProfile;
    bool flatProfile;
    bool hasNaturalScroll;
    bool naturalScroll;
    bool hasTapping;
    bool tapping;
    bool hasLeftHanded;
    bool leftHanded;
} SettingsPointerDevice;

typedef struct {
    bool loaded;
    int repeatDelayMs;
    int repeatRate;
    bool canSetLayout;
    bool canSetRepeat;
    bool hasAccessX;
    char activeLayouts[64];
    char layoutOptions[512];
    int switchOption; /* 0=Alt+Shift, 1=Win+Space, 2=Ctrl+Shift, 3=CapsLock */
    bool stickyKeys;
    bool slowKeys;
    bool bounceKeys;
    bool accessXBell;
    SettingsPointerDevice pointers[BACKEND_MAX_POINTERS];
    int pointerCount;
    int selectedPointer;
} SettingsInputState;

void Backend_RefreshInput(SettingsInputState* st);
bool Backend_ApplyKeyboardRepeat(int delayMs, int rate);
bool Backend_ApplyKeyboardLayouts(SettingsInputState* state, const char* layouts, int switchOpt);
bool Backend_ApplyAccessX(SettingsInputState* st);
void Backend_ApplyPointerProps(const SettingsPointerDevice* dev);

/* ── Audio Sinks & Mic ───────────────────────────────────────────────────── */
#define BACKEND_MAX_SINKS 8

typedef struct {
    char id[64];
    char label[96];
    bool isDefault;
} SettingsAudioSink;

typedef struct {
    bool loaded;
    SettingsAudioSink sinks[BACKEND_MAX_SINKS];
    int sinkCount;
    int micVolumePct;
    bool micMuted;
    bool hasMic;
    bool hasOutput;
} SettingsAudioExtra;

void Backend_RefreshAudioExtra(SettingsAudioExtra* st);
bool Backend_SetDefaultSink(const char* sinkId);
bool Backend_SetMicVolume(int pct);
bool Backend_SetMicMute(bool muted);
void Backend_PlayTestSound(void);

/* ── Bluetooth, Printers & Scanners, Camera ──────────────────────────────── */
#define BACKEND_MAX_BT_DEVS 12
#define BACKEND_MAX_PRINTERS 8

typedef struct {
    char mac[32];
    char name[64];
    bool connected;
    bool paired;
} SettingsBtDevice;

typedef struct {
    bool hasAdapter;
    bool radioOn;
    bool hasBluetoothctl;
    bool scanning;
    SettingsBtDevice devices[BACKEND_MAX_BT_DEVS];
    int deviceCount;
    char statusMsg[96];
} SettingsBtState;

typedef struct {
    bool busy;
    bool loaded;
    bool hasLpstat;
    bool hasScanimage;
    char printers[BACKEND_MAX_PRINTERS][64];
    int printerCount;
    char defaultPrinter[64];
    char scanners[BACKEND_MAX_PRINTERS][96];
    int scannerCount;
} SettingsPrintersState;

typedef struct {
    bool loaded;
    char cameras[8][96];
    int cameraCount;
} SettingsDevicePrivState;

void Backend_RefreshBluetooth(SettingsBtState* st);
bool Backend_SetBluetoothRadio(SettingsBtState* st, bool on);
bool Backend_BtConnect(SettingsBtState* st, const char* mac, bool connect);
void Backend_RefreshPrintersAsync(SettingsPrintersState* st);
void Backend_PollPrinters(SettingsPrintersState* st);
bool Backend_SetDefaultPrinter(const char* name);
void Backend_RefreshCameras(SettingsDevicePrivState* st);

/* ── Keybinds ────────────────────────────────────────────────────────────── */
#define BACKEND_MAX_KEYBINDS 16

typedef struct {
    const char* actionId;
    const char* title;
    const char* subtitle;
    const char* defaultCombo;
    char combo[64];
} SettingsKeybindEntry;

void Backend_LoadKeybinds(SettingsKeybindEntry* entries, int* outCount);
bool Backend_SaveKeybinds(const SettingsKeybindEntry* entries, int count);
bool Backend_ResetKeybinds(SettingsKeybindEntry* entries, int count);

/* ── Network Extra (VPN, Proxy, Sharing) ─────────────────────────────────── */
#define BACKEND_MAX_VPNS 12

typedef struct {
    char name[64];
    char type[24];
    char uuid[40];
    bool active;
} SettingsVpnProfile;

typedef struct {
    bool loaded;
    SettingsVpnProfile vpns[BACKEND_MAX_VPNS];
    int vpnCount;
    char statusMsg[96];
} SettingsVpnState;

typedef struct {
    bool loaded;
    int mode; /* 0=Direct, 1=Manual, 2=PAC */
    char httpHost[128];
    char httpsHost[128];
    char socksHost[128];
    char ignoreHosts[192];
    char pacUrl[256];
} SettingsProxyState;

typedef struct {
    bool loaded;
    char hostname[64];
    char localIp[48];
    bool sshActive;
    bool sambaActive;
    bool vncActive;
    bool httpShareActive;
    int httpSharePid;
    char shareDir[256];
} SettingsSharingState;

void Backend_RefreshVpns(SettingsVpnState* st);
bool Backend_ToggleVpn(SettingsVpnState* st, const char* uuid, bool connect);
void Backend_LoadProxy(SettingsProxyState* st);
bool Backend_ApplyProxy(const SettingsProxyState* st, bool* desktopApplied);
bool Backend_ValidProxyEndpoint(const char* value);
void Backend_RefreshSharing(SettingsSharingState* st);
bool Backend_ToggleHttpShare(SettingsSharingState* st);

/* ── Applications (Default, Startup, Installed, Permissions) ─────────────── */
#define BACKEND_MAX_AUTOSTART 32
#define BACKEND_MAX_APP_CANDIDATES 16

typedef struct {
    char name[96];
    char execCmd[256];
    char filePath[512];
    bool enabled;
    bool isUser;
} SettingsAutostartEntry;

typedef struct {
    bool loaded;
    char browser[96];
    char fileManager[96];
    char terminal[96];
    char editor[96];
    char browserOpts[BACKEND_MAX_APP_CANDIDATES][96];
    int browserOptCount;
    char fmOpts[BACKEND_MAX_APP_CANDIDATES][96];
    int fmOptCount;
    char termOpts[BACKEND_MAX_APP_CANDIDATES][96];
    int termOptCount;
} SettingsDefaultApps;

typedef struct {
    bool loaded;
    bool compRunning;
    bool wmRunning;
    bool desktopRunning;
    bool panelRunning;
    bool notifydRunning;
    SettingsAutostartEntry items[BACKEND_MAX_AUTOSTART];
    int count;
} SettingsStartupState;

typedef struct {
    char appId[128];
    char name[96];
} SettingsAppPermEntry;

typedef struct {
    bool loaded;
    bool available;
    SettingsAppPermEntry items[64];
    int count;
} SettingsAppPermsState;

void Backend_LoadDefaultApps(SettingsDefaultApps* st);
bool Backend_SetDefaultApp(const char* kind, const char* desktopOrCmd);
void Backend_RefreshStartup(SettingsStartupState* st);
bool Backend_SetAutostartEnabled(SettingsAutostartEntry* item, bool enabled);
bool Backend_AddAutostart(const char* name, const char* cmd);
void Backend_EnsureAppCatalog(SpotlightCatalog* cat);
void Backend_LaunchAppCmd(const char* execCmd, bool terminal);
void Backend_LoadAppPermissions(SettingsAppPermsState* st);
int Backend_GetPortalCameraPermission(const char* appId);
bool Backend_SetPortalCameraPermission(const char* appId, int permission);
bool Backend_GetLocationEnabled(bool* enabled);
bool Backend_SetLocationEnabled(bool enabled);

/* ── Privacy (Telemetry, Firewall, Disks, Auth) ──────────────────────────── */
#define BACKEND_MAX_DISKS 16

typedef struct {
    bool loaded;
    bool recentFiles;
    bool canSetRecentFiles;
    int retentionDays;
    double thumbCacheMb;
    int thumbCount;
    double recentFileKb;
} SettingsTelemetryState;

typedef struct {
    bool loaded;
    char backend[32];
    bool active;
    char defaultPolicy[32];
    bool socketsAvailable;
    int openPortsCount;
    char openPortsSummary[256];
} SettingsFirewallState;

typedef struct {
    char device[64];
    char mountpoint[96];
    char fstype[24];
    double totalGb;
    double usedGb;
    bool encrypted;
} SettingsDiskInfo;

typedef struct {
    bool loaded;
    SettingsDiskInfo disks[BACKEND_MAX_DISKS];
    int count;
} SettingsDisksState;

typedef struct {
    bool loaded;
    char username[64];
    char passwordStatus[48];
    bool isAdmin;
    bool hasFingerprint;
    char lockTool[32];
} SettingsAuthState;

void Backend_LoadTelemetry(SettingsTelemetryState* st);
bool Backend_SetRecentFiles(SettingsTelemetryState* st, bool enabled);
bool Backend_SetHistoryRetention(SettingsTelemetryState* st, int days);
bool Backend_ClearRecentFiles(SettingsTelemetryState* st);
bool Backend_ClearThumbnails(SettingsTelemetryState* st);
void Backend_RefreshFirewall(SettingsFirewallState* st);
void Backend_RefreshDisks(SettingsDisksState* st);
void Backend_RefreshAuth(SettingsAuthState* st);
bool Backend_LockScreenNow(void);

/* ── Power & Battery ─────────────────────────────────────────────────────── */
typedef struct {
    bool loaded;
    bool hasBattery;
    int batteryPct;
    char batteryStatus[32];
    bool onAc;
    char governor[32];
    bool hasPowerProfilesCtl;
    int activeProfile; /* 0=power-saver, 1=balanced, 2=performance */
    bool canSetScreenTimeout;
    bool hasDpms;
    int screenOffMin;
    bool hasLid;
    char lidState[24];
    char lidBatteryAction[32];
    char lidAcAction[32];
} SettingsPowerState;

void Backend_RefreshPower(SettingsPowerState* st);
bool Backend_SetPowerProfile(SettingsPowerState* st, int profile);
bool Backend_SetScreenTimeout(SettingsPowerState* st, int minutes);
bool Backend_SuspendNow(void);

/* ── Accessibility (Reader, Zoom) ────────────────────────────────────────── */
typedef struct {
    bool loaded;
    bool hasOrca;
    bool hasSpeech;
    bool readerEnabled;
    int speechRate; /* 0=slow, 1=normal, 2=fast */
    int zoomPct;    /* 100, 125, 150, 175 */
    bool magnifierActive;
} SettingsA11yExtra;

void Backend_LoadA11yExtra(SettingsA11yExtra* st);
void Backend_SetScreenReader(SettingsA11yExtra* st, bool enabled);
void Backend_TestSpeech(int speechRate);
bool Backend_ApplyZoomScale(SettingsA11yExtra* st, int zoomPct);
int Backend_GetSavedZoom(void);
bool Backend_LaunchMagnifier(void);

/* ── System (Updates, DateTime, LangRegion, Users, Boot) ─────────────────── */
#define BACKEND_MAX_TIMEZONES 640
#define BACKEND_MAX_LOCALES 128
#define BACKEND_MAX_USERS 16
#define BACKEND_MAX_BOOT_ENTRIES 8

typedef struct {
    bool checking;
    bool checked;
    bool failed;
    char pkgManager[32];
    int pendingCount;
    char previewLines[512];
} SettingsUpdatesState;

typedef struct {
    bool loaded;
    bool ntpEnabled;
    bool hasTimedatectl;
    char timezone[64];
    char timezones[BACKEND_MAX_TIMEZONES][64];
    int tzCount;
} SettingsDateTimeState;

typedef struct {
    bool loaded;
    bool canSetLocale;
    char currentLang[64];
    char systemLang[64];
    char locales[BACKEND_MAX_LOCALES][48];
    int localeCount;
} SettingsLangRegionState;

typedef struct {
    char username[48];
    char fullName[64];
    int uid;
    char shell[48];
    bool isAdmin;
    char groups[128];
} SettingsUserEntry;

typedef struct {
    bool loaded;
    SettingsUserEntry users[BACKEND_MAX_USERS];
    int count;
} SettingsUsersState;

typedef struct {
    bool loaded;
    bool isUefi;
    char firmwareMode[32];
    char bootEntries[BACKEND_MAX_BOOT_ENTRIES][96];
    int entryCount;
    int bootTimeoutSec;
    char kernelCmdline[256];
    char bootDuration[48];
} SettingsBootState;

void Backend_LoadUpdateStatus(SettingsUpdatesState* st);
void Backend_CheckUpdatesAsync(SettingsUpdatesState* st);
void Backend_RefreshDateTime(SettingsDateTimeState* st);
bool Backend_SetNtp(SettingsDateTimeState* st, bool enabled);
bool Backend_SetTimezone(SettingsDateTimeState* st, const char* tz);
void Backend_LoadLangRegion(SettingsLangRegionState* st);
bool Backend_SetSystemLocale(SettingsLangRegionState* st, const char* newLang);
void Backend_RefreshUsers(SettingsUsersState* st);
void Backend_RefreshBoot(SettingsBootState* st);
bool Backend_RebootSystem(bool toFirmware);

/* ── Global Backend Cleanup ──────────────────────────────────────────────── */
void Backend_Cleanup(void);

#endif
