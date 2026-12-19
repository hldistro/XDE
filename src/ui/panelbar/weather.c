#include "weather.h"
#include <gio/gio.h>
#include <curl/curl.h>
#include <cjson/cJSON.h>
#include <math.h>
#include <string.h>

static Weather weather;
static gint64 next_fetch;

typedef struct { double lat, lon; char city[80]; } Location;

static size_t append_data(char *ptr, size_t size, size_t count, void *data) {
    GString *s = data;
    size_t n = size * count;
    if (s->len + n > 1024 * 1024) return 0;
    g_string_append_len(s, ptr, n);
    return n;
}

static cJSON *get_json(const char *url) {
    CURL *curl = curl_easy_init();
    if (!curl) return NULL;
    GString *body = g_string_new(NULL);
    curl_easy_setopt(curl, CURLOPT_URL, url);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, append_data);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, body);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 12L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 5L);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "xde-panelbar/1.0");
    CURLcode result = curl_easy_perform(curl);
    long status = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    cJSON *json = result == CURLE_OK && status == 200 ? cJSON_Parse(body->str) : NULL;
    curl_easy_cleanup(curl);
    g_string_free(body, TRUE);
    return json;
}

static bool city_location(const char *city, Location *loc) {
    CURL *curl = curl_easy_init();
    if (!curl) return false;
    char *escaped = curl_easy_escape(curl, city, 0);
    if (!escaped) { curl_easy_cleanup(curl); return false; }
    g_autofree char *url = g_strdup_printf("https://geocoding-api.open-meteo.com/v1/search?name=%s&count=1&language=en&format=json", escaped);
    curl_free(escaped);
    curl_easy_cleanup(curl);
    cJSON *json = get_json(url);
    const cJSON *entry = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(json, "results"), 0);
    const cJSON *lat = cJSON_GetObjectItemCaseSensitive(entry, "latitude");
    const cJSON *lon = cJSON_GetObjectItemCaseSensitive(entry, "longitude");
    const cJSON *name = cJSON_GetObjectItemCaseSensitive(entry, "name");
    bool ok = cJSON_IsNumber(lat) && cJSON_IsNumber(lon) && cJSON_IsString(name);
    if (ok) { loc->lat = lat->valuedouble; loc->lon = lon->valuedouble; g_strlcpy(loc->city, name->valuestring, sizeof loc->city); }
    cJSON_Delete(json);
    return ok;
}

static void fetch(GTask *task, gpointer source, gpointer data, GCancellable *cancel) {
    Location loc = {0};
    g_autofree char *path = g_build_filename(g_get_user_config_dir(), "xde", "weather.ini", NULL);
    g_autoptr(GKeyFile) config = g_key_file_new();
    g_key_file_load_from_file(config, path, G_KEY_FILE_NONE, NULL);
    g_autofree char *city = g_key_file_get_string(config, "Weather", "city", NULL);
    Weather *out = g_new0(Weather, 1);
    out->needs_city = !city || !*g_strstrip(city);
    bool found = !out->needs_city && city_location(city, &loc);
    if (found) {
        char lat[G_ASCII_DTOSTR_BUF_SIZE], lon[G_ASCII_DTOSTR_BUF_SIZE];
        g_ascii_dtostr(lat, sizeof lat, loc.lat); g_ascii_dtostr(lon, sizeof lon, loc.lon);
        g_autofree char *url = g_strdup_printf("https://api.open-meteo.com/v1/forecast?latitude=%s&longitude=%s&current=temperature_2m,weather_code", lat, lon);
        cJSON *json = get_json(url);
        const cJSON *current = cJSON_GetObjectItemCaseSensitive(json, "current");
        const cJSON *temp = cJSON_GetObjectItemCaseSensitive(current, "temperature_2m");
        const cJSON *code = cJSON_GetObjectItemCaseSensitive(current, "weather_code");
        if (cJSON_IsNumber(temp) && cJSON_IsNumber(code) && isfinite(temp->valuedouble) && temp->valuedouble >= -100 && temp->valuedouble <= 100) {
            out->available = true; out->temperature = (int)lround(temp->valuedouble); out->code = code->valueint;
            g_strlcpy(out->city, loc.city, sizeof out->city);
        }
        cJSON_Delete(json);
    }
    g_task_return_pointer(task, out, g_free);
}

static void fetched(GObject *source, GAsyncResult *result, gpointer data) {
    Weather *out = g_task_propagate_pointer(G_TASK(result), NULL);
    if (out) weather = *out;
    weather.loading = false;
    next_fetch = g_get_monotonic_time() + (out && out->available ? 30 : 5) * 60 * G_USEC_PER_SEC;
    g_free(out);
}

void Weather_Refresh(void) {
    if (weather.loading || g_get_monotonic_time() < next_fetch) return;
    static bool initialized;
    if (!initialized) {
        if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK) return;
        initialized = true;
    }
    weather.loading = true;
    GTask *task = g_task_new(NULL, NULL, fetched, NULL);
    g_task_run_in_thread(task, fetch);
    g_object_unref(task);
}
const Weather *Weather_Get(void) { return &weather; }
