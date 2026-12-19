#ifndef XDE_WIDGET_IPC_H
#define XDE_WIDGET_IPC_H

#include <cjson/cJSON.h>
#include <stdbool.h>
#include <stddef.h>

#define XDE_WIDGET_MAX_CLIENTS 32
#define XDE_WIDGET_MAX_WIDGETS 64
#define XDE_WIDGET_LINE_BUF 65536

typedef enum {
    XDE_WIDGET_TARGET_NONE = 0,
    XDE_WIDGET_TARGET_DESKTOP,
    XDE_WIDGET_TARGET_PANELBAR
} XdeWidgetTarget;

typedef enum {
    XDE_WIDGET_CLIENT_APP = 0,
    XDE_WIDGET_CLIENT_HOST_DESKTOP,
    XDE_WIDGET_CLIENT_HOST_PANELBAR
} XdeWidgetClientRole;

typedef struct {
    int fd;
    XdeWidgetClientRole role;
    char* buf;
    int bufLen;
    int bufCap;
} XdeWidgetBrokerClient;

typedef struct {
    bool active;
    char id[64];
    XdeWidgetTarget target;
    int ownerFd;
    bool persist;
    cJSON* spec;
} XdeWidgetBrokerEntry;

typedef struct {
    int serverFd;
    char socketPath[256];
    XdeWidgetBrokerClient clients[XDE_WIDGET_MAX_CLIENTS];
    XdeWidgetBrokerEntry widgets[XDE_WIDGET_MAX_WIDGETS];
} XdeWidgetBroker;

typedef void (*XdeWidgetLinkMsgFn)(const char* jsonLine, cJSON* obj, void* userdata);

typedef struct {
    int fd;
    char hostTarget[32];
    char socketPath[256];
    char* buf;
    int bufLen;
    int bufCap;
    unsigned long long lastConnectAttemptMs;
} XdeWidgetLink;

void XdeWidgetIpc_GetSocketPath(char* out, size_t outSize);

/* Broker API (used by xde-wm) */
bool XdeWidgetBroker_Init(XdeWidgetBroker* b);
void XdeWidgetBroker_Destroy(XdeWidgetBroker* b);
void XdeWidgetBroker_Accept(XdeWidgetBroker* b);
void XdeWidgetBroker_Poll(XdeWidgetBroker* b);

/* Host link API (used by xde-desktop and xde-panelbar) */
void XdeWidgetLink_Init(XdeWidgetLink* link, const char* hostTarget);
void XdeWidgetLink_Destroy(XdeWidgetLink* link);
bool XdeWidgetLink_EnsureConnected(XdeWidgetLink* link);
bool XdeWidgetLink_SendJson(XdeWidgetLink* link, const cJSON* obj);
bool XdeWidgetLink_SendEvent(XdeWidgetLink* link, const char* widgetId, const char* eventName, const char* controlId,
                             const cJSON* valueOpt);
bool XdeWidgetLink_Poll(XdeWidgetLink* link, XdeWidgetLinkMsgFn onMsg, void* userdata);

#endif
