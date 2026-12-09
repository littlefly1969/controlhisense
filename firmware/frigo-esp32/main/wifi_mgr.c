#include "wifi_mgr.h"

#include <string.h>
#include "cJSON.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"
#include "settings.h"

#define CONNECTED_BIT     BIT0
#define FAILED_BIT        BIT1
#define CONNECT_TIMEOUT_MS  20000
#define AP_AFTER_MS         60000    // senza rete per un minuto: access point
#define AP_OFF_DELAY_MS     120000   // dopo il collegamento l'AP resta 2 minuti
#define RETRY_PAUSE_MS      5000
#define RETRY_PAUSE_AP_MS   60000    // con AP attivo si riprova piu' di rado

static const char *TAG = "wifi";

static EventGroupHandle_t s_events;
static esp_netif_t *s_sta;
static esp_netif_t *s_ap;
static volatile bool s_ap_active;
static char s_ssid[33];

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg; (void)data;
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        xEventGroupClearBits(s_events, CONNECTED_BIT);
        xEventGroupSetBits(s_events, FAILED_BIT);
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        xEventGroupClearBits(s_events, FAILED_BIT);
        xEventGroupSetBits(s_events, CONNECTED_BIT);
    }
}

static bool parse_ip(const char *s, esp_ip4_addr_t *out)
{
    return s && s[0] && esp_netif_str_to_ip4(s, out) == ESP_OK;
}

static void apply_ip_config(const wifi_net_t *net)
{
    esp_netif_ip_info_t info = {0};
    if (parse_ip(net->static_ip, &info.ip) && parse_ip(net->gateway, &info.gw)) {
        if (!parse_ip(net->netmask, &info.netmask)) info.netmask.addr = ESP_IP4TOADDR(255, 255, 255, 0);
        esp_netif_dhcpc_stop(s_sta);
        ESP_ERROR_CHECK_WITHOUT_ABORT(esp_netif_set_ip_info(s_sta, &info));
        esp_netif_dns_info_t dns = { .ip.type = ESP_IPADDR_TYPE_V4 };
        if (!parse_ip(net->dns, &dns.ip.u_addr.ip4)) dns.ip.u_addr.ip4 = info.gw;
        ESP_ERROR_CHECK_WITHOUT_ABORT(esp_netif_set_dns_info(s_sta, ESP_NETIF_DNS_MAIN, &dns));
    } else {
        esp_netif_dhcpc_start(s_sta);   // ESP_ERR_..._ALREADY_STARTED e' normale
    }
}

static bool try_network(const wifi_net_t *net)
{
    wifi_config_t cfg = {0};
    strlcpy((char *)cfg.sta.ssid, net->ssid, sizeof(cfg.sta.ssid));
    strlcpy((char *)cfg.sta.password, net->password, sizeof(cfg.sta.password));
    cfg.sta.threshold.authmode = net->password[0] ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
    cfg.sta.pmf_cfg.capable = true;
    cfg.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
    cfg.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;

    esp_wifi_disconnect();
    xEventGroupClearBits(s_events, CONNECTED_BIT | FAILED_BIT);
    apply_ip_config(net);
    if (esp_wifi_set_config(WIFI_IF_STA, &cfg) != ESP_OK || esp_wifi_connect() != ESP_OK) return false;

    ESP_LOGI(TAG, "provo la rete \"%s\"", net->ssid);
    const EventBits_t bits = xEventGroupWaitBits(s_events, CONNECTED_BIT | FAILED_BIT, pdFALSE, pdFALSE,
                                                 pdMS_TO_TICKS(CONNECT_TIMEOUT_MS));
    if (bits & CONNECTED_BIT) {
        strlcpy(s_ssid, net->ssid, sizeof(s_ssid));
        ESP_LOGI(TAG, "collegato a \"%s\"", net->ssid);
        return true;
    }
    return false;
}

static void set_ap(bool on)
{
    if (on == s_ap_active) return;
    if (on) {
        settings_t s;
        settings_get(&s);
        wifi_config_t ap = {0};
        snprintf((char *)ap.ap.ssid, sizeof(ap.ap.ssid), "%.25s-setup", s.name);
        ap.ap.ssid_len = strlen((char *)ap.ap.ssid);
        strlcpy((char *)ap.ap.password, s.ap_password, sizeof(ap.ap.password));
        ap.ap.authmode = WIFI_AUTH_WPA2_PSK;
        ap.ap.max_connection = 2;
        ap.ap.pmf_cfg.required = false;
        esp_wifi_set_mode(WIFI_MODE_APSTA);
        esp_wifi_set_config(WIFI_IF_AP, &ap);
        ESP_LOGW(TAG, "access point di configurazione attivo: %s (http://192.168.4.1)", (char *)ap.ap.ssid);
    } else {
        esp_wifi_set_mode(WIFI_MODE_STA);
        ESP_LOGI(TAG, "access point di configurazione spento");
    }
    s_ap_active = on;
}

static void wifi_task(void *arg)
{
    (void)arg;
    TickType_t offline_since = xTaskGetTickCount();
    TickType_t online_since = 0;
    int next = 0;

    for (;;) {
        const EventBits_t bits = xEventGroupGetBits(s_events);
        if (bits & CONNECTED_BIT) {
            if (s_ap_active && xTaskGetTickCount() - online_since > pdMS_TO_TICKS(AP_OFF_DELAY_MS)) set_ap(false);
            // Attende la disconnessione (o ricontrolla l'AP ogni 10 s).
            xEventGroupWaitBits(s_events, FAILED_BIT, pdFALSE, pdFALSE, pdMS_TO_TICKS(10000));
            if (!(xEventGroupGetBits(s_events) & CONNECTED_BIT)) {
                ESP_LOGW(TAG, "rete persa");
                offline_since = xTaskGetTickCount();
            }
            continue;
        }

        settings_t s;
        settings_get(&s);
        bool any_network = false;
        for (int i = 0; i < SETTINGS_MAX_WIFI; i++) any_network |= s.wifi[i].ssid[0] != '\0';
        if (!any_network) {
            set_ap(true);   // nessuna rete salvata: subito l'access point
            vTaskDelay(pdMS_TO_TICKS(RETRY_PAUSE_AP_MS));
            continue;
        }
        bool connected = false;
        for (int i = 0; i < SETTINGS_MAX_WIFI && !connected; i++) {
            const int idx = (next + i) % SETTINGS_MAX_WIFI;   // parte dall'ultima rete buona
            if (s.wifi[idx].ssid[0] == '\0') continue;
            if (try_network(&s.wifi[idx])) {
                connected = true;
                next = idx;
            }
        }
        if (connected) {
            online_since = xTaskGetTickCount();
            continue;
        }
        if (xTaskGetTickCount() - offline_since > pdMS_TO_TICKS(AP_AFTER_MS)) set_ap(true);
        vTaskDelay(pdMS_TO_TICKS(s_ap_active ? RETRY_PAUSE_AP_MS : RETRY_PAUSE_MS));
    }
}

esp_err_t wifi_mgr_start(void)
{
    s_events = xEventGroupCreate();
    if (!s_events) return ESP_ERR_NO_MEM;
    s_sta = esp_netif_create_default_wifi_sta();
    s_ap = esp_netif_create_default_wifi_ap();

    settings_t s;
    settings_get(&s);
    ESP_ERROR_CHECK(esp_netif_set_hostname(s_sta, s.name));

    const wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&init));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));   // le reti stanno nelle nostre impostazioni
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, on_event, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, NULL));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_start());
    ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_NONE));   // risposte rapide, consumo irrilevante

    return xTaskCreatePinnedToCore(wifi_task, "wifi_mgr", 4096, NULL, 5, NULL, 0) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}

void wifi_mgr_get_status(wifi_status_t *out)
{
    memset(out, 0, sizeof(*out));
    out->ap_active = s_ap_active;
    out->connected = xEventGroupGetBits(s_events) & CONNECTED_BIT;
    if (!out->connected) return;
    strlcpy(out->ssid, s_ssid, sizeof(out->ssid));
    esp_netif_ip_info_t info;
    if (esp_netif_get_ip_info(s_sta, &info) == ESP_OK) {
        snprintf(out->ip, sizeof(out->ip), IPSTR, IP2STR(&info.ip));
    }
    wifi_ap_record_t ap;
    if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) out->rssi = ap.rssi;
}

bool wifi_mgr_wait_connected(uint32_t timeout_ms)
{
    return xEventGroupWaitBits(s_events, CONNECTED_BIT, pdFALSE, pdFALSE, pdMS_TO_TICKS(timeout_ms)) & CONNECTED_BIT;
}

char *wifi_mgr_scan_json(void)
{
    const wifi_scan_config_t scan = { .show_hidden = false };
    if (esp_wifi_scan_start(&scan, true) != ESP_OK) return NULL;
    uint16_t count = 20;
    wifi_ap_record_t *records = calloc(count, sizeof(*records));
    if (!records) return NULL;
    if (esp_wifi_scan_get_ap_records(&count, records) != ESP_OK) count = 0;

    cJSON *arr = cJSON_CreateArray();
    for (int i = 0; i < count; i++) {
        cJSON *o = cJSON_CreateObject();
        cJSON_AddStringToObject(o, "ssid", (const char *)records[i].ssid);
        cJSON_AddNumberToObject(o, "rssi", records[i].rssi);
        cJSON_AddBoolToObject(o, "open", records[i].authmode == WIFI_AUTH_OPEN);
        cJSON_AddItemToArray(arr, o);
    }
    free(records);
    char *json = cJSON_PrintUnformatted(arr);
    cJSON_Delete(arr);
    return json;
}
