#define _POSIX_C_SOURCE 200809L
#include "date_center.h"
#include "clay_renderer_SDL3.c"
#include "common/xde_icon_lookup.h"
#include "net_backend.h"
#include "panelbar.h"
#include "weather.h"
#include "ui/notification_card.h"
#include "ui/svg_icon.h"
#include "ui/widgets/ui_common.h"
#include <X11/Xlib.h>
#include <X11/extensions/shape.h>
#include <fcntl.h>
#include <gio/gio.h>
#include <linux/rfkill.h>
#include <math.h>
#include <string.h>
#include <unistd.h>

#define SERVICE "org.freedesktop.Notifications"
#define OBJECT "/org/freedesktop/Notifications"
#define HISTORY "org.xde.History"
#define HEIGHT 320
#define MAX_ROWS 48
enum { WIFI, BLUETOOTH, QUIET, NIGHT, AIRPLANE, SETTINGS, RESTART, POWER, BUTTON_COUNT };
enum { GRID_X = 17, GRID_Y = 101, CELL_W = 46, CELL_H = 26, NAV_X = 349, BUTTON_Y = 292 };
enum { DAYS = 42, PREV_MONTH = DAYS, NEXT_MONTH, FIRST_BUTTON, MARK_ALL = FIRST_BUTTON + BUTTON_COUNT, HIT_COUNT };
enum { PANEL_ENTER_US = 205000, CARD_ENTER_US = 235000, CARD_DELAY_US = 48000, EXIT_US = 150000 };

extern bool Panelbar_InitPopupWindow(const char *, int, int, SDL_Window **, Clay_SDL3RendererData *, Clay_Context **,
                                     void **, bool);
extern void Panelbar_DestroyPopupWindow(SDL_Window **, Clay_SDL3RendererData *, Clay_Context **, void **);

typedef struct {
    guint id, revision;
    gint64 timestamp, start;
    char app[128], title[256], body[1024], stamp[32];
    SDL_Texture *icon, *avatar;
    int x;
    bool seen;
    float hover;
} Row;

static struct {
    SDL_Window *panel, *window;
    Clay_SDL3RendererData renderer;
    Clay_Context *clay;
    void *memory;
    XdeDesktopIconIndex *index;
    SDL_FRect rect;
    SDL_FPoint pointer;
    XdeIpcClient *client;
    GDBusConnection *bus;
    GArray *beforeFlight;
    guint subscription, request;
    bool quiet, dark, clock24h, top, visible, reshape, readAllPending;
    bool wifi, bluetooth, airplane;
    int firstMonday;
    struct {
        gint64 monthAt, selectedAt;
        int previousDay, previousMonth, held;
        float weeks, fromWeeks, press[HIT_COUNT], active[BUTTON_COUNT];
    } motion;
    int anchorX, anchorY, panelOffsetY;
    float theme, hoverAmount[HIT_COUNT];
    gint64 closing;
    SDL_Texture *icons[BUTTON_COUNT], *arrows[2], *close, *bell;
    GDateTime *month, *selected;
    int base, capacity, count, scroll, armed, hover, height;
    gint64 opened, armedAt, nextPresence, messageUntil;
    Row rows[MAX_ROWS];
    char message[128], name[256], date[128], time[48], monthName[32], year[8], digits[32][3], week[7][32];
} c;

static int slot_y(int i) {
    return c.top ? HEIGHT + (CARD_STEP - CARD_HEIGHT) + i * CARD_STEP : c.base - (i + 1) * CARD_STEP;
}
static int day_offset(void) { return g_date_time_get_day_of_week(c.month) - 1; }

static const int buttonX[BUTTON_COUNT] = {37, 80, 123, 166, 208, 252, 295, 338};
static const int arrowY[] = {115, 212};

// Keep the scroll position in weeks relative to the destination month's first Monday.
// Relative values preserve subpixel precision even for dates far from the epoch.
static int julian(GDateTime *day) {
    GDate date;
    g_date_set_dmy(&date, g_date_time_get_day_of_month(day), g_date_time_get_month(day), g_date_time_get_year(day));
    return g_date_get_julian(&date);
}

static float progress(gint64 now, gint64 start, int duration) {
    return CLAMP((float)(now - start) / duration, 0.f, 1.f);
}

// A short overshoot with zero velocity at rest.
static float pop(float t) {
    float u = t - 1;
    return 1 + u * u * (2.6f * u + 1.6f);
}

static void set_month(GDateTime *month) {
    if (!month)
        return;
    int monday = julian(month) - (g_date_time_get_day_of_week(month) - 1);
    if (c.month && monday == c.firstMonday) {
        g_date_time_unref(month);
        return;
    }
    if (c.month) {
        // Start a repeated click from the last rendered frame, including direction changes.
        c.motion.weeks += (c.firstMonday - monday) / 7;
        if (fabsf(c.motion.weeks) > 12)
            c.motion.weeks = 0;
        c.motion.previousMonth = g_date_time_get_month(c.month);
        c.motion.fromWeeks = c.motion.weeks;
        c.motion.monthAt = g_get_monotonic_time();
    }
    g_clear_pointer(&c.month, g_date_time_unref);
    c.month = month;
    c.firstMonday = monday;
    g_autofree char *name = g_date_time_format(month, "%b,");
    g_strlcpy(c.monthName, name, sizeof c.monthName);
    g_snprintf(c.year, sizeof c.year, "%04d", g_date_time_get_year(month));
    for (int j = 0; j < 7; j++) {
        g_autoptr(GDateTime) day = g_date_time_add_days(month, j - day_offset());
        g_autofree char *weekday = g_date_time_format(day, "%a");
        g_strlcpy(c.week[j], weekday, sizeof c.week[j]);
    }
}

static void select_day(GDateTime *day) {
    if (!day)
        return;
    if (c.selected) {
        c.motion.previousDay = julian(c.selected);
        c.motion.selectedAt = g_get_monotonic_time();
    }
    g_clear_pointer(&c.selected, g_date_time_unref);
    c.selected = day;
    set_month(g_date_time_add_days(day, 1 - g_date_time_get_day_of_month(day)));
}

static Clay_Color accent(void) {
    return Ui_LerpColor((Clay_Color){0, 128, 128, 255}, UI_DARK(ACCENT), c.theme);
}

static void disc(float x, float y, float radius, Clay_Color color, float opacity) {
    if (opacity < .005f || radius < .5f)
        return;
    color.a *= opacity;
    Card_Box(x - radius, y - radius, 2 * radius, 2 * radius, radius, color);
}

static void calendar(GDateTime *now, Clay_Color ink, gint64 frame) {
    int today = julian(now), selected = julian(c.selected);
    float selection = c.motion.selectedAt ? progress(frame, c.motion.selectedAt, 260000) : 1;
    float turn = c.motion.monthAt ? progress(frame, c.motion.monthAt, 265000) : 1;
    c.motion.weeks = c.motion.fromWeeks * (1 - Card_Ease(turn));
    for (int col = 0; col < 7; col++)
        Card_Text(c.week[col], GRID_X + col * CELL_W, 70, CELL_W, 24, 16, ink, CLAY_ALIGN_X_CENTER);

    // At most seven weeks intersect the viewport, including two partial rows.
    int first = (int)floorf(c.motion.weeks);
    for (int row = first; row <= first + 6; row++) {
        float pos = row - c.motion.weeks;
        // Fade the boundary rows before they reach the weekday labels or buttons.
        float edge = Card_Ease(MIN(pos + .55f, 5.55f - pos) / .55f);
        float reveal = Ui_EaseOutCubic(progress(frame, c.opened + 45000 + (row - first) * 17000, 180000));
        float opacity = edge * reveal;
        if (opacity < .005f)
            continue;
        float y = roundf(GRID_Y + pos * CELL_H + (1 - reveal) * 9);
        for (int col = 0; col < 7; col++) {
            int id = c.firstMonday + row * 7 + col;
            if (id < 1)
                continue;
            GDate date;
            g_date_set_julian(&date, id);
            int x = GRID_X + col * CELL_W;
            float cx = x + CELL_W / 2, cy = y + CELL_H / 2;
            int month = g_date_get_month(&date);
            float focus = Ui_LerpFloat(month == c.motion.previousMonth, month == g_date_time_get_month(c.month), turn);
            Clay_Color digit = Ui_LerpColor(Card_Color(c.theme, 123, UI_DARK(MUTED)), ink, focus);
            Clay_Color highlight = Card_Color(c.theme, 184, UI_DARK(SELECTION));
            float hover = (row >= 0 && row < 6) ? c.hoverAmount[row * 7 + col] * turn : 0;
            if (id == selected && selection < 1)
                disc(cx, cy, 11 + 7 * selection, accent(), opacity * .27f * (1 - selection));
            if (id == today) {
                float pulse = id == selected ? sinf(selection * SDL_PI_F) : 0;
                disc(cx, cy, 12 + 1.8f * pulse + hover, accent(), opacity);
                digit = Ui_LerpColor((Clay_Color){255, 255, 255, 255}, UI_DARK(ON_ACCENT), c.theme);
            } else if (id == selected) {
                float radius = 8 + 4 * pop(selection);
                disc(cx, cy, radius + 1, accent(), opacity * c.theme);
                disc(cx, cy, radius, highlight, opacity * (.5f + .5f * Card_Ease(selection * 2)));
            } else {
                float fade = id == c.motion.previousDay ? 1 - Card_Ease(selection * 1.6f) : 0;
                float amount = MAX(hover, fade);
                disc(cx, cy, 7 + 5 * amount, Ui_LerpColor(highlight, UI_DARK(BORDER), c.theme), opacity * amount);
            }
            digit.a *= opacity;
            Card_Text(c.digits[g_date_get_day(&date)], x, y, CELL_W, CELL_H, 14, digit, CLAY_ALIGN_X_CENTER);
        }
    }

    Clay_Color nav = Card_Ink(c.theme);
    for (int i = 0; i < 2; i++) {
        float hover = c.hoverAmount[PREV_MONTH + i];
        float push = c.motion.press[PREV_MONTH + i];
        float dy = (i ? 1 : -1) * (1.5f * hover + 2 * push);
        disc(NAV_X, arrowY[i], 8 + 4 * hover, Card_Color(c.theme, 187, UI_DARK(BORDER)), hover);
        if (c.arrows[i])
            SDL_SetTextureColorMod(c.arrows[i], nav.r, nav.g, nav.b);
        Card_Image(c.arrows[i], NAV_X - 6, arrowY[i] - 6 + dy, 12);
    }
    float shift = (c.motion.fromWeeks > 0 ? -1 : 1) * 12 * (1 - Ui_EaseOutCubic(turn));
    nav.a *= .35f + .65f * Ui_EaseOutCubic(turn);
    Card_Text(c.monthName, NAV_X - 14, 150 + shift, 28, 10, 8, nav, CLAY_ALIGN_X_CENTER);
    Card_Text(c.year, NAV_X - 14, 160 + shift, 28, 10, 8, nav, CLAY_ALIGN_X_CENTER);
}

static void header(GDateTime *now, Clay_Color ink) {
    int d = g_date_time_get_day_of_month(now);
    const char *suffix = (d >= 11 && d <= 13) ? "th"
                         : d % 10 == 1        ? "st"
                         : d % 10 == 2        ? "nd"
                         : d % 10 == 3        ? "rd"
                                              : "th";
    g_autofree char *month = g_date_time_format(now, "%B");
    g_snprintf(c.date, sizeof c.date, "%s %d%s, %d", month, d, suffix, g_date_time_get_year(now));
    g_autofree char *time = g_date_time_format(now, c.clock24h ? "%H:%M" : "%I:%M %p");
    g_strlcpy(c.time, time + (!c.clock24h && time[0] == '0'), sizeof c.time);
    Card_Text("Nice day,", 19, 14, 224, 21, 17, ink, CLAY_ALIGN_X_LEFT);
    if (*c.message)
        Card_Text(c.message, 19, 35, 224, 21, 13, ink, CLAY_ALIGN_X_LEFT);
    else
        Card_Text(c.name, 19, 35, 224, 21, 17, ink, CLAY_ALIGN_X_LEFT);
    Card_Text(c.time, 246, 12, 198, 27, 20, ink, CLAY_ALIGN_X_RIGHT);
    Card_Text(c.date, 246, 32, 198, 15, 13, ink, CLAY_ALIGN_X_RIGHT);
    if (c.count > 0) {
        float hover = c.hoverAmount[MARK_ALL], press = c.motion.press[MARK_ALL];
        Clay_Color fill = Ui_LerpColor(Card_Color(c.theme, 200, UI_DARK(BORDER)), accent(), .25f * hover);
        Clay_Color text = Ui_LerpColor(ink, accent(), .5f * hover);
        if (c.readAllPending)
            text.a *= .5f;
        Card_Box(342, 48, 102, 15, 7.5f, Ui_LerpColor(fill, ink, .1f * press));
        Card_Text("Mark all as read", 342, 48, 102, 15, 10, text, CLAY_ALIGN_X_CENTER);
    }
}

static void weather_panel(Clay_Color ink) {
    const Weather *w = Weather_Get();
    Clay_Color muted = Card_Color(c.theme, 112, UI_DARK(MUTED));
    Card_Text("WEATHER", 370, 80, 69, 16, 9, muted, CLAY_ALIGN_X_CENTER);
    if (!w->available) {
        Card_Text(w->loading ? "Loading" : w->needs_city ? "Set city" : "Weather", 370, 161, 69, 17, 11, muted, CLAY_ALIGN_X_CENTER);
        Card_Text(w->loading ? "..." : w->needs_city ? "in config" : "unavailable", 370, 179, 69, 17, 10, muted, CLAY_ALIGN_X_CENTER);
        return;
    }
    Clay_Color sun = {255, 190, 70, 255};
    Clay_Color cloud = Ui_LerpColor((Clay_Color){245, 247, 250, 255}, UI_DARK(TEXT), c.theme);
    bool clear = w->code == 0;
    bool rain = w->code >= 51 && w->code <= 82;
    disc(clear ? 404 : 411, 128, 14, sun, 1);
    if (!clear) {
        disc(395, 139, 10, cloud, 1);
        disc(408, 135, 13, cloud, 1);
        disc(419, 140, 9, cloud, 1);
        Card_Box(395, 139, 24, 9, 4, cloud);
    }
    if (rain) {
        Clay_Color drops = {92, 163, 212, 255};
        for (int i = 0; i < 3; i++) disc(395 + i * 10, 155, 2, drops, 1);
    }
    static char temp[24];
    g_snprintf(temp, sizeof temp, "%d°", w->temperature);
    Card_Text(temp, 370, 171, 69, 35, 25, ink, CLAY_ALIGN_X_CENTER);
    const char *description = clear ? "Clear" : w->code <= 3 ? "Cloudy" : w->code <= 48 ? "Fog" :
                              w->code <= 67 ? "Rain" : w->code <= 77 ? "Snow" :
                              w->code <= 82 ? "Showers" : w->code <= 86 ? "Snow" : "Storm";
    Card_Text(description, 370, 208, 69, 18, 11, ink, CLAY_ALIGN_X_CENTER);
    Card_Text(w->city, 369, 247, 71, 38, 10, muted, CLAY_ALIGN_X_CENTER);
}

static void panel(gint64 frame, float dt) {
    g_autoptr(GDateTime) now = g_date_time_new_now_local();
    Clay_Color ink = Card_Color(c.theme, 56, UI_DARK(TEXT));
    Clay_Color surface = Card_Color(c.theme, 210, UI_DARK(RAISED));
    header(now, ink);
    Card_Box(17, 65, 346, 200, 10.733f, surface);
    Card_Box(365, 65, 79, 247, 10.733f, surface);
    Card_Box(14, 272, 347, 40, 10.733f, surface);
    calendar(now, ink, frame);
    weather_panel(ink);

    const bool active[BUTTON_COUNT] = {c.wifi, c.bluetooth, c.quiet, c.dark, c.airplane};
    for (int i = 0; i < BUTTON_COUNT; i++) {
        float t = progress(frame, c.opened + 95000 + i * 15500, 210000);
        if (t == 0) {
            c.motion.active[i] = active[i];
            continue;
        }
        float hover = c.hoverAmount[FIRST_BUTTON + i];
        float press = c.motion.press[FIRST_BUTTON + i];
        float scale = (.48f + .52f * pop(t)) * (1 + .05f * hover - .15f * press);
        float opacity = Card_Ease(t * 2);
        float x = buttonX[i], y = BUTTON_Y + 7 * (1 - pop(t)) - hover;
        c.motion.active[i] = Ui_Damp(c.motion.active[i], active[i], 22, dt);
        Clay_Color fill = Ui_LerpColor(Card_Color(c.theme, 187, UI_DARK(BORDER)), accent(), c.motion.active[i]);
        if (c.armed == i)
            fill = Ui_LerpColor((Clay_Color){186, 70, 64, 255}, UI_DARK(DANGER), c.theme);
        fill = Ui_LerpColor(fill, Card_Ink(c.theme), .1f * hover);
        disc(x, y, 18 * scale, fill, opacity);
        if (c.icons[i]) {
            Clay_Color icon = Ui_LerpColor(UI_DARK(TEXT), UI_DARK(ON_ACCENT), c.armed == i ? 1 : c.motion.active[i]);
            icon = Ui_LerpColor((Clay_Color){236, 236, 242, 255}, icon, c.theme);
            SDL_SetTextureColorMod(c.icons[i], icon.r, icon.g, icon.b);
            SDL_SetTextureAlphaMod(c.icons[i], (Uint8)(255 * opacity));
            float size = 2 * roundf(13 * scale);
            Card_Image(c.icons[i], x - size / 2, y - size / 2, size);
        }
    }
}

static void message(const char *text) {
    c.armed = -1;
    g_strlcpy(c.message, text, sizeof c.message);
    c.messageUntil = g_get_monotonic_time() + 3000000;
}

// Opening rfkill queues an ADD event for each radio. Read only the current snapshot.
static void radios(int toggle) {
    int fd = open("/dev/rfkill", (toggle < 0 ? O_RDONLY : O_RDWR) | O_NONBLOCK | O_CLOEXEC);
    bool unblocked = false, hasBluetooth = false;
    c.bluetooth = c.airplane = false;
    if (fd < 0) {
        if (toggle >= 0)
            message("Radio controls unavailable");
        return;
    }
    g_autoptr(GArray) devices = g_array_new(false, false, sizeof(struct rfkill_event));
    struct rfkill_event event;
    while (read(fd, &event, sizeof event) == sizeof event) {
        if (event.op != RFKILL_OP_ADD)
            continue;
        g_array_append_val(devices, event);
        unblocked |= !event.soft;
        if (event.type == RFKILL_TYPE_BLUETOOTH) {
            hasBluetooth = true;
            c.bluetooth |= !event.soft && !event.hard;
        }
    }
    c.airplane = devices->len && !unblocked;
    if (toggle == BLUETOOTH && !hasBluetooth)
        message("Bluetooth unavailable");
    else if (toggle == AIRPLANE && !devices->len)
        message("No wireless adapters");
    else if (toggle >= 0) {
        // Restore only radios that were enabled when this panel entered airplane mode.
        bool restore = toggle == AIRPLANE && c.airplane && c.beforeFlight;
        GArray *targets = restore ? c.beforeFlight : devices;
        for (guint i = 0; i < targets->len; i++) {
            struct rfkill_event change = g_array_index(targets, struct rfkill_event, i);
            if ((toggle == BLUETOOTH && change.type != RFKILL_TYPE_BLUETOOTH) || (restore && change.soft))
                continue;
            change.op = RFKILL_OP_CHANGE;
            change.soft = toggle == BLUETOOTH ? c.bluetooth : !c.airplane;
            if (write(fd, &change, sizeof change) != sizeof change)
                message("Could not change radio state");
        }
        if (toggle == AIRPLANE) {
            g_clear_pointer(&c.beforeFlight, g_array_unref);
            if (!c.airplane)
                c.beforeFlight = g_array_ref(devices);
        }
        NetBackend_RequestRefresh(false);
    }
    close(fd);
}

static void control(int i) {
    gint64 now = g_get_monotonic_time();
    if (i == RESTART || i == POWER) {
        if (c.armed != i || now >= c.messageUntil) {
            message(i == RESTART ? "Press again to restart" : "Press again to power off");
            c.armed = i;
            c.armedAt = now;
            c.messageUntil = now + 8000000;
            return;
        }
        if (now - c.armedAt < 500000)
            return;
    }
    c.message[0] = 0;
    c.armed = -1;
    if (i == WIFI) {
        NetSnapshot net;
        NetBackend_GetSnapshot(&net);
        if (!net.hasWifiAdapter || !net.nmcliAvailable)
            message("Wi-Fi unavailable");
        else if (!net.busy)
            NetBackend_RequestWifiRadio(!net.wifiRadioOn);
        return;
    }
    if (i == BLUETOOTH || i == AIRPLANE) {
        radios(i);
        return;
    }
    if (i == QUIET || i == NIGHT) {
        const char *command = i == QUIET ? (c.quiet ? "SET_NOTIF_DND dnd=0\n" : "SET_NOTIF_DND dnd=1\n")
                                         : (c.dark ? "SET_THEME dark=0\n" : "SET_THEME dark=1\n");
        if (!XdeIpcClient_SendLine(c.client, command))
            message("Desktop unavailable");
        return;
    }
    g_autofree char *settings = g_build_filename(SDL_GetBasePath(), "xde-settings", NULL);
    const char *argv[] = {i == SETTINGS ? (access(settings, X_OK) == 0 ? settings : "xde-settings") : "systemctl",
                          i == RESTART ? "reboot" : i == POWER ? "poweroff" : NULL, NULL};
    g_autoptr(GError) error = NULL;
    g_autoptr(GSubprocess) proc = g_subprocess_newv(argv, G_SUBPROCESS_FLAGS_NONE, &error);
    if (proc)
        DateCenter_Close();
    else
        message(error->message);
}

static int hit(int x, int y) {
    if (c.count > 0 && x >= 342 && x < 444 && y >= 48 && y < 63)
        return MARK_ALL;
    if (x >= GRID_X && x < GRID_X + 7 * CELL_W && y >= GRID_Y && y < GRID_Y + 6 * CELL_H)
        return (y - GRID_Y) / CELL_H * 7 + (x - GRID_X) / CELL_W;
    for (int i = 0; i < 2; i++)
        if (abs(x - NAV_X) <= 13 && abs(y - arrowY[i]) <= 16)
            return PREV_MONTH + i;
    for (int i = 0; i < BUTTON_COUNT; i++) {
        int dx = x - buttonX[i], dy = y - BUTTON_Y;
        if (dx * dx + dy * dy <= 18 * 18)
            return FIRST_BUTTON + i;
    }
    return -1;
}

static void free_row(Row *r) {
    if (r->icon)
        SDL_DestroyTexture(r->icon);
    if (r->avatar)
        SDL_DestroyTexture(r->avatar);
    *r = (Row){0};
}
// Renew while open so a panel crash cannot permanently suppress banners.
static void presence(bool visible) {
    if (c.bus)
        g_dbus_connection_call(c.bus, SERVICE, OBJECT, HISTORY, "Visible", g_variant_new("(b)", visible), NULL,
                               G_DBUS_CALL_FLAGS_NO_AUTO_START, 1500, NULL, NULL, NULL);
    if (visible) {
        NetSnapshot net;
        NetBackend_GetSnapshot(&net);
        c.wifi = net.hasWifiAdapter && net.wifiRadioOn;
        radios(-1);
    }
    c.nextPresence = g_get_monotonic_time() + 1000000;
}
static void read_row(guint id, bool activate) {
    if (c.bus)
        g_dbus_connection_call(c.bus, SERVICE, OBJECT, HISTORY, activate ? "Activate" : "Read",
                               g_variant_new("(u)", id), NULL, G_DBUS_CALL_FLAGS_NO_AUTO_START, 1500, NULL, NULL, NULL);
}
static void read_all_done(GObject *source, GAsyncResult *res, gpointer data) {
    g_autoptr(GError) error = NULL;
    g_autoptr(GVariant) result = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source), res, &error);
    c.readAllPending = false;
    if (!result && c.visible)
        message("Could not mark notifications as read");
}
static void read_all(void) {
    if (!c.bus || c.readAllPending)
        return;
    c.readAllPending = true;
    g_dbus_connection_call(c.bus, SERVICE, OBJECT, HISTORY, "ReadAll", NULL, NULL,
                           G_DBUS_CALL_FLAGS_NO_AUTO_START, 1500, NULL, read_all_done, NULL);
}
static void fit_window(void) {
    int height = HEIGHT + MIN(c.capacity, c.count) * CARD_STEP;
    if (height == c.height)
        return;
    c.height = height;
    c.base = c.top ? 0 : height - HEIGHT;
    SDL_SetWindowSize(c.window, CARD_WIDTH, height);
    SDL_SetWindowPosition(c.window, c.anchorX, c.top ? c.anchorY : c.anchorY - height);
    c.reshape = true;
}
static void loaded(GObject *source, GAsyncResult *res, gpointer token) {
    g_autoptr(GVariant) result = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source), res, NULL);
    if (!result || !c.visible || GPOINTER_TO_UINT(token) != c.request)
        return;
    g_autoptr(GVariant) rows = g_variant_get_child_value(result, 0);
    GVariantIter iter;
    g_variant_iter_init(&iter, rows);
    guint id, revision;
    gint64 stamp;
    const char *app, *title, *body, *icon, *avatar;
    GVariant *pixels;
    Row next[MAX_ROWS] = {0};
    int count = 0;
    while (count < MAX_ROWS && g_variant_iter_next(&iter, "(ux&s&s&s&s&su@ay)", &id, &stamp, &app, &title, &body, &icon,
                                                   &avatar, &revision, &pixels)) {
        Row *r = &next[count++];
        for (int j = 0; j < c.count; j++) {
            Row *prev = &c.rows[j];
            if (prev->id == id && prev->revision == revision && prev->timestamp == stamp &&
                !strcmp(prev->title, title) && !strcmp(prev->body, body)) {
                *r = *prev;
                *prev = (Row){0};
                break;
            }
        }
        if (!r->id) {
            r->id = id;
            r->revision = revision;
            r->timestamp = stamp;
            r->x = CARD_WIDTH;
            g_strlcpy(r->app, app, sizeof r->app);
            g_strlcpy(r->title, title, sizeof r->title);
            g_strlcpy(r->body, body, sizeof r->body);
            char path[768] = {0};
            if (*icon == '/')
                g_strlcpy(path, icon, sizeof path);
            else if (c.index)
                XdeIconLookup_FindFile(c.index, app, icon, icon, false, path, sizeof path);
            r->icon = Card_Picture(c.renderer.renderer, path);
            gsize length = 0;
            const guint8 *data = g_variant_get_fixed_array(pixels, &length, 1);
            r->avatar = Card_Avatar(c.renderer.renderer, avatar, data, length);
        }
        g_variant_unref(pixels);
    }
    for (int j = 0; j < c.count; j++)
        free_row(&c.rows[j]);
    memcpy(c.rows, next, sizeof next);
    c.count = count;
    fit_window();
    c.scroll = MIN(c.scroll, MAX(0, c.count - c.capacity));
    c.reshape = true;
}
static void refresh(void) {
    if (c.bus && c.visible)
        g_dbus_connection_call(c.bus, SERVICE, OBJECT, HISTORY, "UnreadWithImages", NULL,
                               G_VARIANT_TYPE("(a(uxsssssuay))"), G_DBUS_CALL_FLAGS_NO_AUTO_START, 1500, NULL, loaded,
                               GUINT_TO_POINTER(++c.request));
}
static void show_center(void);
static void signal_received(GDBusConnection *bus, const char *sender, const char *path, const char *iface,
                            const char *signal, GVariant *params, gpointer data) {
    if (!strcmp(signal, "Open") && !c.visible)
        show_center();
    else
        refresh();
}
SDL_Window *DateCenter_Init(SDL_Window *panelWindow) {
    c.panel = panelWindow;
    for (int i = 1; i <= 31; i++)
        g_snprintf(c.digits[i], sizeof c.digits[i], "%d", i);
    if (!Panelbar_InitPopupWindow("Notification Center", CARD_WIDTH, HEIGHT, &c.window, &c.renderer, &c.clay, &c.memory,
                                  true))
        return NULL;
    c.bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL);
    if (c.bus)
        c.subscription = g_dbus_connection_signal_subscribe(c.bus, SERVICE, HISTORY, NULL, OBJECT, NULL, 0,
                                                            signal_received, NULL, NULL);
    c.index = XdeIconLookup_CreateIndex();
    const char *names[BUTTON_COUNT] = {"wifi", "bluetooth", "quiet", "night", "airplane", "settings", "restart", "power"};
    for (int i = 0; i < BUTTON_COUNT; i++) {
        char path[128];
        g_snprintf(path, sizeof path, "assets/svg/panelbar/center-%s.svg", names[i]);
        c.icons[i] = Ui_LoadWhiteSvgTexture(c.renderer.renderer, path, 26, 26);
    }
    c.arrows[0] = Ui_LoadWhiteSvgTexture(c.renderer.renderer, "assets/svg/panelbar/center-up.svg", 12, 12);
    c.arrows[1] = Ui_LoadWhiteSvgTexture(c.renderer.renderer, "assets/svg/panelbar/center-down.svg", 12, 12);
    c.close = Ui_LoadWhiteSvgTexture(c.renderer.renderer, "assets/svg/titlebar/close.svg", 8, 8);
    c.bell = Ui_LoadWhiteSvgTexture(c.renderer.renderer, "assets/svg/settings/desktop/notifications.svg", 52, 52);
    const char *user = g_get_real_name();
    if (!user || !*user || g_str_equal(user, "Unknown"))
        user = g_get_user_name();
    g_snprintf(c.name, sizeof c.name, "%s!", user);
    return c.window;
}
void DateCenter_Sync(XdeIpcClient *client, const XdeSettingsState *settings) {
    c.client = client;
    c.quiet = settings->notificationsDnd;
    c.dark = settings->darkTheme;
    c.clock24h = settings->clock24h;
}
void DateCenter_SetRect(SDL_FRect rect, float theme) {
    c.rect = rect;
    c.theme = theme;
}
bool DateCenter_Visible(void) { return c.visible; }
void DateCenter_Close(void) {
    if (c.visible && !c.closing)
        c.closing = g_get_monotonic_time();
}
static void finish_close(void) {
    if (!c.visible)
        return;
    c.visible = false;
    SDL_HideWindow(c.window);
    for (int i = 0; i < c.count; i++) {
        if (c.rows[i].seen)
            read_row(c.rows[i].id, false);
        free_row(&c.rows[i]);
    }
    presence(false);
    c.count = c.scroll = 0;
    g_clear_pointer(&c.month, g_date_time_unref);
    g_clear_pointer(&c.selected, g_date_time_unref);
}
void DateCenter_Cleanup(void) {
    finish_close();
    if (c.subscription)
        g_dbus_connection_signal_unsubscribe(c.bus, c.subscription);
    g_clear_object(&c.bus);
    g_clear_pointer(&c.beforeFlight, g_array_unref);
    for (int i = 0; i < BUTTON_COUNT; i++)
        if (c.icons[i])
            SDL_DestroyTexture(c.icons[i]);
    for (int i = 0; i < 2; i++)
        if (c.arrows[i])
            SDL_DestroyTexture(c.arrows[i]);
    if (c.bell)
        SDL_DestroyTexture(c.bell);
    if (c.close)
        SDL_DestroyTexture(c.close);
    XdeIconLookup_DestroyIndex(c.index);
    Panelbar_DestroyPopupWindow(&c.window, &c.renderer, &c.clay, &c.memory);
}
static void show_center(void) {
    if (!c.clay || !c.panel)
        return;
    SDL_Rect bounds;
    if (!SDL_GetDisplayBounds(SDL_GetDisplayForWindow(c.panel), &bounds))
        return;
    int x, y, w, h;
    SDL_GetWindowPosition(c.panel, &x, &y);
    SDL_GetWindowSize(c.panel, &w, &h);
    c.top = Panelbar_IsAtTop();
    int available = (c.top ? bounds.y + bounds.h - y - h : y - bounds.y) - 17;
    c.capacity = CLAMP((available - HEIGHT) / CARD_STEP, 0, MAX_ROWS);
    c.anchorX = x + w - CARD_WIDTH;
    c.anchorY = c.top ? y + h + 17 : y - 17;
    c.height = 0;
    c.closing = 0;
    memset(c.hoverAmount, 0, sizeof c.hoverAmount);
    memset(&c.motion, 0, sizeof c.motion);
    c.motion.held = -1;
    fit_window();
    select_day(g_date_time_new_now_local());
    c.armed = c.hover = -1;
    c.pointer = (SDL_FPoint){-1, -1};
    c.message[0] = 0;
    c.visible = c.reshape = true;
    c.opened = g_get_monotonic_time();
    presence(true);
    refresh();
    Weather_Refresh();
    DateCenter_Render(c.theme, 0);
    SDL_ShowWindow(c.window);
    SDL_RaiseWindow(c.window);
}

// Only shape input. A bounding mask prevents transparent pixels from being cleared by SDL.
static void shape(void) {
    SDL_PropertiesID props = SDL_GetWindowProperties(c.window);
    Display *display = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_X11_DISPLAY_POINTER, NULL);
    Window xid = SDL_GetNumberProperty(props, SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0);
    if (!display || !xid)
        return;
    XRectangle rects[HEIGHT + MAX_ROWS * CARD_HEIGHT];
    int n = 0;
    for (int i = -1; i < c.capacity && i + c.scroll < c.count; i++) {
        int y = i < 0 ? c.base + c.panelOffsetY : slot_y(i), x = i < 0 ? 0 : c.rows[c.scroll + i].x,
            h = i < 0 ? HEIGHT : CARD_HEIGHT;
        for (int j = 0; j < h; j++) {
            if (y + j < 0 || y + j >= c.height)
                continue;
            double dy = MAX(0, 16 - MIN(j, h - 1 - j) - .5);
            int inset = lround(16 - sqrt(256 - dy * dy));
            int width = MIN(CARD_WIDTH - 2 * inset, CARD_WIDTH - x - inset);
            if (width > 0)
                rects[n++] = (XRectangle){x + inset, y + j, width, 1};
        }
    }
    XShapeCombineRectangles(display, xid, ShapeInput, 0, 0, rects, n, ShapeSet, Unsorted);
    c.reshape = false;
}
void DateCenter_Render(float theme, float dt) {
    if (!c.visible)
        return;
    gint64 now = g_get_monotonic_time();
    if (!SDL_GetWindowFlags(c.panel) || (SDL_GetWindowFlags(c.panel) & SDL_WINDOW_HIDDEN)) {
        finish_close();
        return;
    }
    if (now >= c.nextPresence)
        presence(true);
    Weather_Refresh();
    // Follow the panel as it expands or contracts with the active window.
    int panelX, panelW;
    if (SDL_GetWindowPosition(c.panel, &panelX, NULL) && SDL_GetWindowSize(c.panel, &panelW, NULL) &&
        c.anchorX != panelX + panelW - CARD_WIDTH) {
        c.anchorX = panelX + panelW - CARD_WIDTH;
        SDL_SetWindowPosition(c.window, c.anchorX, c.top ? c.anchorY : c.anchorY - c.height);
    }
    c.theme = theme;
    // Both panel and cards retreat towards their own edge, even when closed during entry.
    float exit = c.closing ? progress(now, c.closing, EXIT_US) : 0;
    if (exit >= 1) {
        finish_close();
        return;
    }
    gint64 entryFrame = c.closing ? c.closing : now;
    float enter = Ui_EaseOutCubic(progress(entryFrame, c.opened, PANEL_ENTER_US));
    int panelOffsetY = lroundf((c.top ? -HEIGHT : HEIGHT) * (1 - enter * (1 - exit * exit)));
    if (panelOffsetY != c.panelOffsetY)
        c.reshape = true;
    c.panelOffsetY = panelOffsetY;
    c.hover = hit(c.pointer.x, c.pointer.y - c.base - c.panelOffsetY);
    for (int j = 0; j < HIT_COUNT; j++) {
        c.hoverAmount[j] = Ui_Damp(c.hoverAmount[j], c.hover == j, 24, dt);
        if (j >= PREV_MONTH)
            c.motion.press[j] = Ui_Damp(c.motion.press[j], c.motion.held == j && c.hover == j, 30, dt);
    }
    Card_TintIcons(theme, c.close, c.bell);
    if (*c.message && now >= c.messageUntil) {
        c.armed = -1;
        c.message[0] = 0;
    }
    Clay_Context *old = Clay_GetCurrentContext();
    Clay_SetCurrentContext(c.clay);
    Clay_SetLayoutDimensions((Clay_Dimensions){CARD_WIDTH, c.height});
    Clay_BeginLayout();
    CLAY(CLAY_ID("DatePanel"),
         {.layout = {.sizing = CARD_SIZE(CARD_WIDTH, HEIGHT)},
          .floating = {.attachTo = CLAY_ATTACH_TO_ROOT, .offset = {0, c.base + c.panelOffsetY}, .zIndex = 1},
          .backgroundColor = Card_Background(c.theme),
          .cornerRadius = CLAY_CORNER_RADIUS(16.43)}) {
        panel(now, dt);
    }
    for (int i = 0; i < c.capacity && c.scroll + i < c.count; i++) {
        Row *r = &c.rows[c.scroll + i];
        if (!r->start)
            r->start = MAX(c.opened + 120000 + i * CARD_DELAY_US, now);
        float slide = Ui_EaseOutCubic(progress(entryFrame, r->start, CARD_ENTER_US));
        int x = lroundf(CARD_WIDTH * (1 - slide * (1 - exit * exit)));
        if (x != r->x)
            c.reshape = true;
        r->x = x;
        if (x == CARD_WIDTH)
            continue;
        if (!x)
            r->seen = true;
        CLAY(CLAY_IDI("Unread", i),
             {.layout = {.sizing = CARD_SIZE(CARD_WIDTH, CARD_HEIGHT)},
              .floating = {.attachTo = CLAY_ATTACH_TO_ROOT, .offset = {x, slot_y(i)}, .zIndex = 1},
              .backgroundColor = Card_Background(c.theme),
              .cornerRadius = CLAY_CORNER_RADIUS(16.43)}) {
            SDL_FPoint local = {c.pointer.x - x, c.pointer.y - slot_y(i)};
            bool hovered = SDL_PointInRectFloat(&local, &Card_ReadButton);
            r->hover = Ui_Damp(r->hover, hovered, 22, dt);
            Card_Content(c.theme, r->app, r->title, r->body, r->timestamp, r->stamp, r->icon ? r->icon : c.bell,
                         r->avatar, c.close, true, r->hover);
        }
    }
    Clay_RenderCommandArray cmds = Clay_EndLayout(dt);
    if (c.reshape)
        shape();
    SDL_SetRenderDrawColor(c.renderer.renderer, 0, 0, 0, 0);
    SDL_RenderClear(c.renderer.renderer);
    SDL_Clay_RenderClayCommands(&c.renderer, &cmds);
    SDL_RenderPresent(c.renderer.renderer);
    Clay_SetCurrentContext(old);
}

void DateCenter_Outside(float gx, float gy) {
    if (!c.visible)
        return;
    int x, y;
    SDL_GetWindowPosition(c.panel, &x, &y);
    SDL_FPoint point = {gx - x, gy - y};
    if (SDL_PointInRectFloat(&point, &c.rect))
        return;
    SDL_GetWindowPosition(c.window, &x, &y);
    int px = gx - x, py = gy - y;
    if (px >= 0 && px < CARD_WIDTH && py >= 0 && py < c.height) {
        if (py >= c.base + c.panelOffsetY && py < c.base + c.panelOffsetY + HEIGHT)
            return;
        for (int i = 0; i < c.capacity && i + c.scroll < c.count; i++)
            if (py >= slot_y(i) && py < slot_y(i) + CARD_HEIGHT && px >= c.rows[c.scroll + i].x)
                return;
    }
    DateCenter_Close();
}
bool DateCenter_Click(const SDL_Event *e, SDL_Window *panelWindow) {
    if (e->type == SDL_EVENT_KEY_DOWN && c.visible && e->key.key == SDLK_ESCAPE) {
        DateCenter_Close();
        return true;
    }
    if (!c.window)
        return false;
    SDL_WindowID id = SDL_GetWindowID(c.window);
    if (c.visible && e->type == SDL_EVENT_MOUSE_WHEEL && e->wheel.windowID == id) {
        c.scroll = CLAMP(c.scroll + (e->wheel.y < 0 ? 1 : -1), 0, MAX(0, c.count - c.capacity));
        c.reshape = true;
        return true;
    }
    if (c.visible && e->type == SDL_EVENT_MOUSE_MOTION && e->motion.windowID == id) {
        c.pointer = (SDL_FPoint){e->motion.x, e->motion.y};
        return true;
    }
    if (e->type == SDL_EVENT_WINDOW_MOUSE_LEAVE && e->window.windowID == id) {
        c.motion.held = -1;
        c.pointer = (SDL_FPoint){-1, -1};
    }
    if (c.visible && e->type == SDL_EVENT_MOUSE_BUTTON_DOWN && e->button.windowID == id &&
        e->button.button == SDL_BUTTON_LEFT) {
        c.motion.held = hit(e->button.x, e->button.y - c.base - c.panelOffsetY);
        return true;
    }
    if (e->type != SDL_EVENT_MOUSE_BUTTON_UP || e->button.button != SDL_BUTTON_LEFT)
        return false;
    int held = c.motion.held;
    c.motion.held = -1;
    SDL_FPoint pt = {e->button.x, e->button.y};
    if (e->button.windowID == SDL_GetWindowID(panelWindow) && SDL_PointInRectFloat(&pt, &c.rect)) {
        if (c.visible)
            DateCenter_Close();
        else
            show_center();
        return true;
    }
    if (!c.visible || e->button.windowID != id)
        return false;
    if (c.closing || c.panelOffsetY != 0)
        return true;
    int x = pt.x, y = pt.y - c.base;
    for (int i = 0; i < c.capacity && i + c.scroll < c.count; i++) {
        Row *r = &c.rows[c.scroll + i];
        if (pt.y >= slot_y(i) && pt.y < slot_y(i) + CARD_HEIGHT && x >= r->x) {
            SDL_FPoint local = {x - r->x, pt.y - slot_y(i)};
            bool dismiss = SDL_PointInRectFloat(&local, &Card_CloseButton) ||
                           SDL_PointInRectFloat(&local, &Card_ReadButton);
            read_row(r->id, !dismiss);
            return true;
        }
    }
    int k = hit(x, y);
    if (k >= PREV_MONTH)
        c.motion.press[k] = 1;
    if (k == MARK_ALL) {
        if (held == MARK_ALL)
            read_all();
    } else if (k >= FIRST_BUTTON && k < MARK_ALL)
        control(k - FIRST_BUTTON);
    else if (k == PREV_MONTH || k == NEXT_MONTH)
        set_month(g_date_time_add_months(c.month, k == PREV_MONTH ? -1 : 1));
    else if (k >= 0) {
        // During a turn, select the date actually under the pointer.
        int week = (int)floorf((y - GRID_Y) / (float)CELL_H + c.motion.weeks);
        select_day(g_date_time_add_days(c.month, week * 7 + k % 7 - day_offset()));
    } else if (y >= 0 && y < 65)
        select_day(g_date_time_new_now_local());
    return true;
}
