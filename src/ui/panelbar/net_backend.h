#ifndef PANELBAR_NET_BACKEND_H
#define PANELBAR_NET_BACKEND_H

#include <stdbool.h>
#include <stddef.h>

#define NET_MAX_WIFI_NETWORKS 32

typedef struct {
    char ssid[96];
    int signal;
    int level;
    bool inUse;
    bool secured;
    char secLabel[24];
} NetWifiNetwork;

typedef struct {
    bool nmcliAvailable;
    bool busy;
    bool scanning;
    bool hasEthAdapter;
    bool ethUp;
    bool ethCarrier;
    int ethSpeedMbps;
    char ethIface[64];
    char ethIpv4[48];

    bool hasWifiAdapter;
    bool wifiRadioOn;
    bool wifiUp;
    int wifiLevel;
    char wifiIface[64];
    char wifiIpv4[48];
    char activeSsid[96];
    char connectingSsid[96];

    int wifiCount;
    NetWifiNetwork wifiList[NET_MAX_WIFI_NETWORKS];

    bool needPassword;
    char passwordSsid[96];
    char statusError[128];
} NetSnapshot;

void NetBackend_Init(void);
void NetBackend_Cleanup(void);
void NetBackend_GetSnapshot(NetSnapshot* out);
void NetBackend_ClearPasswordPrompt(void);

void NetBackend_RequestRefresh(bool rescan);
void NetBackend_RequestWifiRadio(bool enable);
void NetBackend_RequestEthConnect(bool connect);
void NetBackend_RequestWifiConnect(const char* ssid, const char* password);
void NetBackend_RequestWifiDisconnect(void);

#endif
