#ifndef UI_SYSTEM_STATUS_H
#define UI_SYSTEM_STATUS_H

#include <stdbool.h>

#define SYSTEM_MAX_LAYOUTS 8

typedef struct {
    char code[8];
    char name[48];
    unsigned int group;
} SystemLayoutInfo;

typedef struct {
    bool ethUp;
    bool wifiUp;
    bool hasWifiAdapter;
    int wifiLevel;
    bool audioAvailable;
    int volumePercent;
    bool volumeMuted;
    char layoutCode[8];
    int activeLayoutIndex;
    int layoutCount;
    SystemLayoutInfo layouts[SYSTEM_MAX_LAYOUTS];
} SystemStatusSnapshot;

void SystemStatus_Init(void);
void SystemStatus_Cleanup(void);
void SystemStatus_Poll(void);
void SystemStatus_GetSnapshot(SystemStatusSnapshot* out);
void SystemStatus_SetVolume(int percent);
void SystemStatus_SetMuted(bool muted);
void SystemStatus_ForceAudioSync(int percent, bool muted);
bool SystemStatus_SetLayoutGroup(int index);

#endif
