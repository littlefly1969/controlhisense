#include "settings.h"

#include <string.h>
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"
#include "sdkconfig.h"

#define NVS_NS       "frigo"
#define NVS_KEY      "settings"
#define BLOB_VERSION 1

static const char *TAG = "settings";

typedef struct {
    uint32_t   version;
    settings_t s;
} blob_t;

static settings_t s_current;
static SemaphoreHandle_t s_lock;

float settings_setpoint_min(void) { return CONFIG_FRIGO_SETPOINT_MIN_X10 / 10.0f; }
float settings_setpoint_max(void) { return CONFIG_FRIGO_SETPOINT_MAX_X10 / 10.0f; }

static void copy_str(char *dst, size_t size, const char *src)
{
    strlcpy(dst, src ? src : "", size);
}

static void factory_defaults(settings_t *s)
{
    memset(s, 0, sizeof(*s));
    copy_str(s->name, sizeof(s->name), CONFIG_FRIGO_NAME);
    copy_str(s->web_password, sizeof(s->web_password), CONFIG_FRIGO_WEB_PASSWORD);
    copy_str(s->ap_password, sizeof(s->ap_password), CONFIG_FRIGO_AP_PASSWORD);

    wifi_net_t *w = &s->wifi[0];
    copy_str(w->ssid, sizeof(w->ssid), CONFIG_FRIGO_WIFI_SSID);
    copy_str(w->password, sizeof(w->password), CONFIG_FRIGO_WIFI_PASSWORD);
    copy_str(w->static_ip, sizeof(w->static_ip), CONFIG_FRIGO_WIFI_STATIC_IP);
    copy_str(w->gateway, sizeof(w->gateway), CONFIG_FRIGO_WIFI_GATEWAY);
    copy_str(w->netmask, sizeof(w->netmask), CONFIG_FRIGO_WIFI_NETMASK);
    copy_str(w->dns, sizeof(w->dns), CONFIG_FRIGO_WIFI_DNS);

    s->mqtt.enabled = CONFIG_FRIGO_MQTT_URI[0] != '\0';
    copy_str(s->mqtt.uri, sizeof(s->mqtt.uri), CONFIG_FRIGO_MQTT_URI);
    copy_str(s->mqtt.username, sizeof(s->mqtt.username), CONFIG_FRIGO_MQTT_USERNAME);
    copy_str(s->mqtt.password, sizeof(s->mqtt.password), CONFIG_FRIGO_MQTT_PASSWORD);
    copy_str(s->mqtt.topic, sizeof(s->mqtt.topic), CONFIG_FRIGO_MQTT_TOPIC);

    s->thermo = (thermo_cfg_t){
        .enabled = true,
        .setpoint = CONFIG_FRIGO_SETPOINT_X10 / 10.0f,
        .diff_on = CONFIG_FRIGO_DIFF_ON_X10 / 10.0f,
        .diff_off = CONFIG_FRIGO_DIFF_OFF_X10 / 10.0f,
        .min_off_s = CONFIG_FRIGO_MIN_OFF_S,
        .min_on_s = CONFIG_FRIGO_MIN_ON_S,
        .max_on_s = 0,
        .sensor_timeout_s = 120,
        .alarm_delta = 4.0f,
        .alarm_delay_s = 30 * 60,
    };
}

// Garantisce stringhe terminate e parametri del termostato nei limiti.
static void sanitize(settings_t *s)
{
    s->name[sizeof(s->name) - 1] = '\0';
    s->web_password[sizeof(s->web_password) - 1] = '\0';
    s->ap_password[sizeof(s->ap_password) - 1] = '\0';
    for (int i = 0; i < SETTINGS_MAX_WIFI; i++) {
        wifi_net_t *w = &s->wifi[i];
        w->ssid[sizeof(w->ssid) - 1] = '\0';
        w->password[sizeof(w->password) - 1] = '\0';
        w->static_ip[sizeof(w->static_ip) - 1] = '\0';
        w->gateway[sizeof(w->gateway) - 1] = '\0';
        w->netmask[sizeof(w->netmask) - 1] = '\0';
        w->dns[sizeof(w->dns) - 1] = '\0';
    }
    s->mqtt.uri[sizeof(s->mqtt.uri) - 1] = '\0';
    s->mqtt.username[sizeof(s->mqtt.username) - 1] = '\0';
    s->mqtt.password[sizeof(s->mqtt.password) - 1] = '\0';
    s->mqtt.topic[sizeof(s->mqtt.topic) - 1] = '\0';
    if (s->name[0] == '\0') copy_str(s->name, sizeof(s->name), CONFIG_FRIGO_NAME);
    if (s->mqtt.topic[0] == '\0') copy_str(s->mqtt.topic, sizeof(s->mqtt.topic), CONFIG_FRIGO_MQTT_TOPIC);
    // Una password AP sotto 8 caratteri e' rifiutata da WPA2: torna al default.
    if (strlen(s->ap_password) < 8) copy_str(s->ap_password, sizeof(s->ap_password), CONFIG_FRIGO_AP_PASSWORD);
    thermo_sanitize(&s->thermo, settings_setpoint_min(), settings_setpoint_max());
}

static esp_err_t save(const settings_t *s)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NS, NVS_READWRITE, &h);
    if (err != ESP_OK) return err;
    blob_t blob = { .version = BLOB_VERSION, .s = *s };
    err = nvs_set_blob(h, NVS_KEY, &blob, sizeof(blob));
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    return err;
}

esp_err_t settings_init(void)
{
    s_lock = xSemaphoreCreateMutex();
    if (!s_lock) return ESP_ERR_NO_MEM;

    blob_t blob;
    size_t size = sizeof(blob);
    nvs_handle_t h;
    bool loaded = false;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        loaded = nvs_get_blob(h, NVS_KEY, &blob, &size) == ESP_OK
                 && size == sizeof(blob) && blob.version == BLOB_VERSION;
        nvs_close(h);
    }
    if (loaded) {
        s_current = blob.s;
    } else {
        ESP_LOGW(TAG, "nessuna impostazione valida salvata: uso i valori di fabbrica");
        factory_defaults(&s_current);
    }
    sanitize(&s_current);
    return loaded ? ESP_OK : save(&s_current);
}

void settings_get(settings_t *out)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *out = s_current;
    xSemaphoreGive(s_lock);
}

esp_err_t settings_set(const settings_t *in)
{
    settings_t s = *in;
    sanitize(&s);
    xSemaphoreTake(s_lock, portMAX_DELAY);
    esp_err_t err = ESP_OK;
    if (memcmp(&s, &s_current, sizeof(s)) != 0) {
        err = save(&s);
        if (err == ESP_OK) s_current = s;
    }
    xSemaphoreGive(s_lock);
    if (err != ESP_OK) ESP_LOGE(TAG, "salvataggio fallito: %s", esp_err_to_name(err));
    return err;
}
