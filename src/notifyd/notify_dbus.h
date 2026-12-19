#ifndef XDE_NOTIFY_DBUS_H
#define XDE_NOTIFY_DBUS_H

#include <stdbool.h>
#include <stdint.h>

#define NOTIFY_AVATAR_SIZE 64
#define NOTIFY_AVATAR_BYTES (NOTIFY_AVATAR_SIZE * NOTIFY_AVATAR_SIZE * 4)
#define NOTIFY_MAX_ITEMS 16
#define NOTIFY_MAX_ACTIONS 4
#define NOTIFY_DEFAULT_TIMEOUT_MS 5000

typedef enum {
    NOTIFY_URGENCY_LOW = 0,
    NOTIFY_URGENCY_NORMAL = 1,
    NOTIFY_URGENCY_CRITICAL = 2,
} NotifyUrgency;

typedef enum {
    NOTIFY_CLOSE_EXPIRED = 1,
    NOTIFY_CLOSE_DISMISSED = 2,
    NOTIFY_CLOSE_CALL = 3,
    NOTIFY_CLOSE_UNDEFINED = 4,
} NotifyCloseReason;

typedef struct {
    char key[64];
    char label[64];
} NotifyAction;

typedef struct {
    uint32_t id;
    char appName[128];
    char appIcon[256];
    char desktopEntry[128];
    char imagePath[512];
    bool hasAvatar;
    uint8_t avatar[NOTIFY_AVATAR_BYTES];
    char summary[256];
    char body[1024];
    NotifyAction actions[NOTIFY_MAX_ACTIONS];
    int actionCount;
    bool hasDefaultAction;
    bool transient;
    bool viewed;
    NotifyUrgency urgency;
    int32_t timeoutMs;       /* <= 0 means persistent (no auto-expire) */
    int64_t timestamp;
    uint32_t revision;
    uint64_t elapsedMs;      /* Accumulated non-paused display time */
    float animProgress;      /* 0.0 -> 1.0 slide/fade */
    bool closing;            /* Animating out before removal */
    NotifyCloseReason closeReason;
    bool active;
} NotifyItem;

typedef struct {
    NotifyItem items[NOTIFY_MAX_ITEMS];
    int count;
    NotifyItem history[48];
    int historyCount;
    uint32_t nextId, revision;
    bool dndEnabled;
    uint64_t centerUntil;
    int32_t defaultTimeoutMs;
    void* dbusConn;
} NotifyDaemon;

bool NotifyDbus_Init(NotifyDaemon* d);
void NotifyDbus_Destroy(NotifyDaemon* d);
bool NotifyDbus_CenterVisible(NotifyDaemon* d);
void NotifyDbus_OpenCenter(NotifyDaemon* d);
void NotifyDbus_Poll(NotifyDaemon* d);

void NotifyDbus_CloseItem(NotifyDaemon* d, int index, NotifyCloseReason reason);
void NotifyDbus_InvokeAction(NotifyDaemon* d, int index, const char* actionKey);
void NotifyDbus_PushLocal(NotifyDaemon* d, const char* appName, const char* summary, const char* body,
                          NotifyUrgency urgency, int32_t timeoutMs);

#endif
