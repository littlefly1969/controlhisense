#include "control.h"

#include <math.h>
#include <string.h>
#include "dht22.h"
#include "esp_log.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "relays.h"
#include "sdkconfig.h"
#include "settings.h"

#define TICK_MS              1000
#define SENSOR_PERIOD_S      5      // il DHT22 accetta al massimo una lettura ogni 2 s
#define TASK_STACK           4096
#define TASK_PRIORITY        10     // sopra web e MQTT
#define TASK_CORE            1      // il Wi-Fi gira sul core 0

static const char *TAG = "control";

static SemaphoreHandle_t s_lock;
static control_status_t s_status;
static control_change_cb_t s_change_cb;
static volatile uint32_t s_loop_ok_since_s = UINT32_MAX;

static uint32_t now_s(void) { return (uint32_t)(esp_timer_get_time() / 1000000); }

void control_set_change_cb(control_change_cb_t cb) { s_change_cb = cb; }

void control_get_status(control_status_t *out)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *out = s_status;
    out->light = relays_light();
    out->uptime_s = now_s();
    xSemaphoreGive(s_lock);
}

bool control_healthy_for(uint32_t seconds)
{
    const uint32_t since = s_loop_ok_since_s;
    return since != UINT32_MAX && now_s() - since >= seconds;
}

static void notify_change(void)
{
    if (s_change_cb) s_change_cb();
}

static void control_task(void *arg)
{
    (void)arg;
    const gpio_num_t dht_pin = (gpio_num_t)CONFIG_FRIGO_PIN_DHT;
    ESP_ERROR_CHECK(dht22_init(dht_pin));
    ESP_ERROR_CHECK(esp_task_wdt_add(NULL));

    thermo_state_t thermo;
    thermo_init(&thermo);
    float humidity = NAN;
    uint32_t sensor_errors = 0;
    uint32_t next_read_s = 2;   // il DHT22 vuole ~1-2 s dopo l'accensione
    settings_t cfg;
    s_loop_ok_since_s = now_s();
    TickType_t last_wake = xTaskGetTickCount();

    for (;;) {
        esp_task_wdt_reset();
        const uint32_t now = now_s();

        bool reading_ok = false;
        float temperature = NAN;
        if (now >= next_read_s) {
            next_read_s = now + SENSOR_PERIOD_S;
            float h;
            const esp_err_t err = dht22_read(dht_pin, &temperature, &h);
            reading_ok = err == ESP_OK;
            if (reading_ok) {
                humidity = h;
            } else {
                sensor_errors++;
                ESP_LOGD(TAG, "lettura DHT22 fallita: %s", esp_err_to_name(err));
            }
        }

        settings_get(&cfg);
        const bool was_on = thermo.compressor;
        const bool was_fault = thermo.sensor_fault;
        const bool was_alarm = thermo.alarm;
        const bool on = thermo_step(&thermo, &cfg.thermo, now, reading_ok, temperature);
        relays_set_compressor(on);   // riscritto a ogni giro: robusto a disturbi
        if (on != was_on) {
            ESP_LOGI(TAG, "compressore %s (%s, T=%.1f)", on ? "ON" : "OFF",
                     thermo_reason_str(thermo.reason), thermo.temperature);
        }
        if (thermo.sensor_fault && !was_fault) ESP_LOGW(TAG, "sensore guasto: compressore fermo");

        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_status.thermo = thermo;
        s_status.humidity = humidity;
        s_status.sensor_errors = sensor_errors;
        xSemaphoreGive(s_lock);

        if (on != was_on || thermo.sensor_fault != was_fault || thermo.alarm != was_alarm) notify_change();
        vTaskDelayUntil(&last_wake, pdMS_TO_TICKS(TICK_MS));
    }
}

esp_err_t control_start(void)
{
    s_lock = xSemaphoreCreateMutex();
    if (!s_lock) return ESP_ERR_NO_MEM;
    thermo_init(&s_status.thermo);
    s_status.humidity = NAN;
    const BaseType_t ok = xTaskCreatePinnedToCore(control_task, "control", TASK_STACK, NULL,
                                                  TASK_PRIORITY, NULL, TASK_CORE);
    return ok == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}

/* --------------------------------------------------------------------------
   Comandi
   -------------------------------------------------------------------------- */

typedef enum { KEY_FLOAT, KEY_U32, KEY_BOOL } key_type_t;

typedef struct {
    const char *name;
    key_type_t  type;
    size_t      offset;   // dentro thermo_cfg_t (non usato per "light")
} key_def_t;

#define THERMO_FIELD(f) offsetof(thermo_cfg_t, f)

static const key_def_t KEYS[] = {
    { "setpoint",      KEY_FLOAT, THERMO_FIELD(setpoint) },
    { "enabled",       KEY_BOOL,  THERMO_FIELD(enabled) },
    { "diff_on",       KEY_FLOAT, THERMO_FIELD(diff_on) },
    { "diff_off",      KEY_FLOAT, THERMO_FIELD(diff_off) },
    { "min_off_s",     KEY_U32,   THERMO_FIELD(min_off_s) },
    { "min_on_s",      KEY_U32,   THERMO_FIELD(min_on_s) },
    { "max_on_s",      KEY_U32,   THERMO_FIELD(max_on_s) },
    { "alarm_delta",   KEY_FLOAT, THERMO_FIELD(alarm_delta) },
    { "alarm_delay_s", KEY_U32,   THERMO_FIELD(alarm_delay_s) },
    { "light",         KEY_BOOL,  0 },
};

static const key_def_t *find_key(const char *name)
{
    for (size_t i = 0; i < sizeof(KEYS) / sizeof(KEYS[0]); i++) {
        if (strcmp(KEYS[i].name, name) == 0) return &KEYS[i];
    }
    return NULL;
}

#define FAIL(...) do { snprintf(err, err_size, __VA_ARGS__); return ESP_ERR_INVALID_ARG; } while (0)

esp_err_t control_apply_json(const cJSON *cmd, char *err, size_t err_size)
{
    if (!cJSON_IsObject(cmd)) FAIL("serve un oggetto JSON");

    settings_t s;
    settings_get(&s);
    thermo_cfg_t t = s.thermo;
    int light = -1;   // -1 = non richiesto

    // Prima si valida tutto, poi si applica: o tutto o niente.
    const cJSON *item;
    cJSON_ArrayForEach(item, cmd) {
        const key_def_t *key = find_key(item->string);
        if (!key) FAIL("chiave sconosciuta: %s", item->string);
        if (key->type == KEY_BOOL) {
            if (!cJSON_IsBool(item)) FAIL("%s deve essere true o false", key->name);
            if (strcmp(key->name, "light") == 0) light = cJSON_IsTrue(item);
            else *(bool *)((char *)&t + key->offset) = cJSON_IsTrue(item);
            continue;
        }
        if (!cJSON_IsNumber(item) || isnan(item->valuedouble)) FAIL("%s deve essere un numero", key->name);
        if (key->type == KEY_FLOAT) {
            *(float *)((char *)&t + key->offset) = (float)item->valuedouble;
        } else {
            if (item->valuedouble < 0 || item->valuedouble > 86400) FAIL("%s fuori range", key->name);
            *(uint32_t *)((char *)&t + key->offset) = (uint32_t)item->valuedouble;
        }
    }
    if (t.setpoint < settings_setpoint_min() || t.setpoint > settings_setpoint_max()) {
        FAIL("setpoint fuori range (%.1f-%.1f)", settings_setpoint_min(), settings_setpoint_max());
    }

    s.thermo = t;   // gli altri parametri vengono riportati nei limiti da settings_set
    const esp_err_t res = settings_set(&s);
    if (res != ESP_OK) FAIL("salvataggio fallito: %s", esp_err_to_name(res));
    if (light >= 0) relays_set_light(light);
    notify_change();
    return ESP_OK;
}
