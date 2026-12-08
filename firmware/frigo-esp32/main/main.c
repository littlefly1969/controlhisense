// Firmware frigo: termostato con protezione compressore, sensore DHT22,
// rele' compressore e luce. Web locale d'emergenza, MQTT facoltativo.
//
// Ordine di avvio pensato per la sicurezza: per prima cosa i rele' vengono
// portati a "spento", poi parte il controllo (che non dipende dalla rete),
// infine Wi-Fi, web e MQTT.

#include "control.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mqtt_link.h"
#include "nvs_flash.h"
#include "relays.h"
#include "settings.h"
#include "web.h"
#include "wifi_mgr.h"

#define OTA_CONFIRM_TIMEOUT_MS  (10 * 60 * 1000)
#define OTA_CONFIRM_HEALTHY_S   30

static const char *TAG = "main";

static void init_nvs(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGW(TAG, "NVS da reinizializzare");
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);
}

// Dopo un aggiornamento il nuovo firmware e' "in prova": lo confermiamo solo se
// il controllo gira e la rete funziona. Altrimenti riavviamo e il bootloader
// torna alla versione precedente.
static void confirm_ota_if_pending(void)
{
    esp_ota_img_states_t state;
    if (esp_ota_get_state_partition(esp_ota_get_running_partition(), &state) != ESP_OK ||
        state != ESP_OTA_IMG_PENDING_VERIFY) {
        return;
    }
    ESP_LOGW(TAG, "firmware nuovo in prova");
    const bool net_ok = wifi_mgr_wait_connected(OTA_CONFIRM_TIMEOUT_MS);
    while (!control_healthy_for(OTA_CONFIRM_HEALTHY_S)) vTaskDelay(pdMS_TO_TICKS(1000));
    if (net_ok) {
        esp_ota_mark_app_valid_cancel_rollback();
        ESP_LOGI(TAG, "firmware nuovo confermato");
    } else {
        ESP_LOGE(TAG, "nessuna rete col firmware nuovo: torno alla versione precedente");
        esp_ota_mark_app_invalid_rollback_and_reboot();
    }
}

void app_main(void)
{
    ESP_ERROR_CHECK(relays_init());
    init_nvs();
    ESP_ERROR_CHECK(settings_init());
    ESP_ERROR_CHECK(control_start());

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    ESP_ERROR_CHECK(wifi_mgr_start());
    ESP_ERROR_CHECK(web_start());
    if (mqtt_link_start() != ESP_OK) ESP_LOGE(TAG, "MQTT non avviato (il resto funziona)");

    confirm_ota_if_pending();
}
