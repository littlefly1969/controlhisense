#include "mqtt_link.h"

#include <string.h>
#include "cJSON.h"
#include "control.h"
#include "esp_crt_bundle.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mqtt_client.h"
#include "settings.h"
#include "status_json.h"

#define PUBLISH_PERIOD_MS  30000
#define MAX_COMMAND_LEN    512

static const char *TAG = "mqtt";

static esp_mqtt_client_handle_t s_client;
static TaskHandle_t s_publisher;
static volatile bool s_connected;
static char s_topic_state[80], s_topic_avail[80], s_topic_set[80], s_topic_result[80];

bool mqtt_link_connected(void) { return s_connected; }

static void request_publish(void)
{
    if (s_publisher) xTaskNotifyGive(s_publisher);
}

static void publish_state(void)
{
    cJSON *st = status_json_build();
    char *json = cJSON_PrintUnformatted(st);
    cJSON_Delete(st);
    if (json) {
        esp_mqtt_client_publish(s_client, s_topic_state, json, 0, 0, 1);
        free(json);
    }
}

static void handle_command(const char *data, int len)
{
    char err[96] = "";
    esp_err_t res = ESP_ERR_INVALID_SIZE;
    if (len > 0 && len <= MAX_COMMAND_LEN) {
        cJSON *cmd = cJSON_ParseWithLength(data, len);
        res = cmd ? control_apply_json(cmd, err, sizeof(err)) : ESP_ERR_INVALID_ARG;
        if (!cmd) strlcpy(err, "JSON non valido", sizeof(err));
        cJSON_Delete(cmd);
    } else {
        strlcpy(err, "comando troppo lungo", sizeof(err));
    }
    cJSON *r = cJSON_CreateObject();
    cJSON_AddBoolToObject(r, "ok", res == ESP_OK);
    if (res != ESP_OK) cJSON_AddStringToObject(r, "error", err);
    char *json = cJSON_PrintUnformatted(r);
    cJSON_Delete(r);
    if (json) {
        esp_mqtt_client_publish(s_client, s_topic_result, json, 0, 1, 0);
        free(json);
    }
    if (res != ESP_OK) ESP_LOGW(TAG, "comando rifiutato: %s", err);
    request_publish();
}

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg; (void)base;
    esp_mqtt_event_handle_t ev = data;
    switch ((esp_mqtt_event_id_t)id) {
    case MQTT_EVENT_CONNECTED:
        s_connected = true;
        ESP_LOGI(TAG, "collegato al broker");
        esp_mqtt_client_publish(s_client, s_topic_avail, "online", 0, 1, 1);
        esp_mqtt_client_subscribe(s_client, s_topic_set, 1);
        request_publish();
        break;
    case MQTT_EVENT_DISCONNECTED:
        s_connected = false;
        ESP_LOGW(TAG, "scollegato dal broker");
        break;
    case MQTT_EVENT_DATA:
        // Solo messaggi interi sul topic dei comandi (i comandi sono piccoli).
        if (ev->current_data_offset == 0 && ev->data_len == ev->total_data_len &&
            ev->topic_len == (int)strlen(s_topic_set) &&
            strncmp(ev->topic, s_topic_set, ev->topic_len) == 0) {
            handle_command(ev->data, ev->data_len);
        }
        break;
    default:
        break;
    }
}

static void publisher_task(void *arg)
{
    (void)arg;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(PUBLISH_PERIOD_MS));
        if (s_connected) publish_state();
        vTaskDelay(pdMS_TO_TICKS(200));   // raggruppa cambi ravvicinati
    }
}

esp_err_t mqtt_link_start(void)
{
    settings_t s;
    settings_get(&s);
    if (!s.mqtt.enabled || s.mqtt.uri[0] == '\0') {
        ESP_LOGI(TAG, "MQTT disattivato");
        return ESP_OK;
    }
    snprintf(s_topic_state, sizeof(s_topic_state), "%s/state", s.mqtt.topic);
    snprintf(s_topic_avail, sizeof(s_topic_avail), "%s/availability", s.mqtt.topic);
    snprintf(s_topic_set, sizeof(s_topic_set), "%s/set", s.mqtt.topic);
    snprintf(s_topic_result, sizeof(s_topic_result), "%s/result", s.mqtt.topic);

    const esp_mqtt_client_config_t cfg = {
        .broker.address.uri = s.mqtt.uri,
        .broker.verification.crt_bundle_attach = esp_crt_bundle_attach,   // mqtts:// con certificati pubblici
        .credentials.username = s.mqtt.username[0] ? s.mqtt.username : NULL,
        .credentials.authentication.password = s.mqtt.password[0] ? s.mqtt.password : NULL,
        .credentials.client_id = s.name,
        .session.keepalive = 30,
        .session.last_will = { .topic = s_topic_avail, .msg = "offline", .qos = 1, .retain = 1 },
        .network.reconnect_timeout_ms = 10000,
    };
    s_client = esp_mqtt_client_init(&cfg);
    if (!s_client) return ESP_FAIL;
    esp_mqtt_client_register_event(s_client, ESP_EVENT_ANY_ID, on_event, NULL);
    if (xTaskCreate(publisher_task, "mqtt_pub", 4096, NULL, 4, &s_publisher) != pdPASS) return ESP_ERR_NO_MEM;
    control_set_change_cb(request_publish);
    return esp_mqtt_client_start(s_client);
}
