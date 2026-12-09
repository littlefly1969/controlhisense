#include "web.h"

#include <string.h>
#include "cJSON.h"
#include "control.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mbedtls/base64.h"
#include "settings.h"
#include "status_json.h"
#include "wifi_mgr.h"

#define MAX_JSON_BODY   4096
#define OTA_CHUNK       4096
#define WEB_USER        "admin"

static const char *TAG = "web";

extern const char index_html_start[] asm("_binary_index_html_start");
extern const char index_html_end[] asm("_binary_index_html_end");

/* --------------------------------------------------------------------------
   Utilita'
   -------------------------------------------------------------------------- */

static bool consttime_equal(const char *a, const char *b)
{
    const size_t len = strlen(a);
    if (len != strlen(b)) return false;
    unsigned char diff = 0;
    for (size_t i = 0; i < len; i++) diff |= (unsigned char)(a[i] ^ b[i]);
    return diff == 0;
}

// HTTP Basic: confronta l'header con "Basic base64(admin:password)".
static bool authorized(httpd_req_t *req)
{
    settings_t s;
    settings_get(&s);
    if (s.web_password[0] == '\0') return true;   // nessuna password impostata

    char header[160] = "";
    if (httpd_req_get_hdr_value_str(req, "Authorization", header, sizeof(header)) != ESP_OK) goto deny;

    char plain[sizeof(WEB_USER) + sizeof(s.web_password) + 1];
    snprintf(plain, sizeof(plain), WEB_USER ":%s", s.web_password);
    unsigned char b64[160];
    size_t olen = 0;
    if (mbedtls_base64_encode(b64, sizeof(b64) - 1, &olen, (const unsigned char *)plain, strlen(plain)) != 0) goto deny;
    b64[olen] = '\0';
    char expected[170];
    snprintf(expected, sizeof(expected), "Basic %s", (char *)b64);
    if (consttime_equal(header, expected)) return true;

deny:
    httpd_resp_set_status(req, "401 Unauthorized");
    httpd_resp_set_hdr(req, "WWW-Authenticate", "Basic realm=\"frigo\", charset=\"UTF-8\"");
    httpd_resp_sendstr(req, "password richiesta");
    return false;
}

static esp_err_t send_json(httpd_req_t *req, cJSON *body)
{
    char *json = cJSON_PrintUnformatted(body);
    cJSON_Delete(body);
    if (!json) return httpd_resp_send_500(req);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    const esp_err_t err = httpd_resp_sendstr(req, json);
    free(json);
    return err;
}

static esp_err_t send_error(httpd_req_t *req, const char *status, const char *msg)
{
    cJSON *r = cJSON_CreateObject();
    cJSON_AddBoolToObject(r, "ok", false);
    cJSON_AddStringToObject(r, "error", msg);
    httpd_resp_set_status(req, status);
    return send_json(req, r);
}

// Legge il corpo JSON (max MAX_JSON_BODY). Ritorna NULL e risponde in caso di errore.
static cJSON *read_json(httpd_req_t *req)
{
    if (req->content_len == 0 || req->content_len > MAX_JSON_BODY) {
        send_error(req, "400 Bad Request", "corpo mancante o troppo grande");
        return NULL;
    }
    char *buf = malloc(req->content_len + 1);
    if (!buf) {
        httpd_resp_send_500(req);
        return NULL;
    }
    size_t got = 0;
    while (got < req->content_len) {
        const int r = httpd_req_recv(req, buf + got, req->content_len - got);
        if (r == HTTPD_SOCK_ERR_TIMEOUT) continue;
        if (r <= 0) {
            free(buf);
            return NULL;
        }
        got += r;
    }
    buf[got] = '\0';
    cJSON *json = cJSON_Parse(buf);
    free(buf);
    if (!json) send_error(req, "400 Bad Request", "JSON non valido");
    return json;
}

static void restart_task(void *arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(1500));   // lascia partire la risposta
    esp_restart();
}

static void schedule_restart(void)
{
    xTaskCreate(restart_task, "restart", 2048, NULL, 5, NULL);
}

/* --------------------------------------------------------------------------
   Handler
   -------------------------------------------------------------------------- */

static esp_err_t h_index(httpd_req_t *req)
{
    if (!authorized(req)) return ESP_OK;
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, index_html_start, index_html_end - index_html_start - 1);
}

static esp_err_t h_status(httpd_req_t *req)
{
    if (!authorized(req)) return ESP_OK;
    return send_json(req, status_json_build());
}

static esp_err_t h_set(httpd_req_t *req)
{
    if (!authorized(req)) return ESP_OK;
    cJSON *cmd = read_json(req);
    if (!cmd) return ESP_OK;
    char err[96];
    const esp_err_t res = control_apply_json(cmd, err, sizeof(err));
    cJSON_Delete(cmd);
    if (res != ESP_OK) return send_error(req, "400 Bad Request", err);
    cJSON *st = status_json_build();
    cJSON_AddBoolToObject(st, "ok", true);
    return send_json(req, st);
}

static esp_err_t h_config_get(httpd_req_t *req)
{
    if (!authorized(req)) return ESP_OK;
    settings_t s;
    settings_get(&s);
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "name", s.name);
    cJSON *nets = cJSON_AddArrayToObject(o, "wifi");
    for (int i = 0; i < SETTINGS_MAX_WIFI; i++) {
        const wifi_net_t *w = &s.wifi[i];
        cJSON *n = cJSON_CreateObject();
        cJSON_AddStringToObject(n, "ssid", w->ssid);
        cJSON_AddBoolToObject(n, "has_password", w->password[0] != '\0');
        cJSON_AddStringToObject(n, "static_ip", w->static_ip);
        cJSON_AddStringToObject(n, "gateway", w->gateway);
        cJSON_AddStringToObject(n, "netmask", w->netmask);
        cJSON_AddStringToObject(n, "dns", w->dns);
        cJSON_AddItemToArray(nets, n);
    }
    cJSON *m = cJSON_AddObjectToObject(o, "mqtt");
    cJSON_AddBoolToObject(m, "enabled", s.mqtt.enabled);
    cJSON_AddStringToObject(m, "uri", s.mqtt.uri);
    cJSON_AddStringToObject(m, "username", s.mqtt.username);
    cJSON_AddBoolToObject(m, "has_password", s.mqtt.password[0] != '\0');
    cJSON_AddStringToObject(m, "topic", s.mqtt.topic);
    return send_json(req, o);
}

// Copia una stringa JSON se presente. Le password assenti o null restano invariate.
static bool take_str(const cJSON *obj, const char *key, char *dst, size_t size)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(obj, key);
    if (!cJSON_IsString(v)) return false;
    if (strlen(v->valuestring) >= size) return false;
    strlcpy(dst, v->valuestring, size);
    return true;
}

static esp_err_t h_config_post(httpd_req_t *req)
{
    if (!authorized(req)) return ESP_OK;
    cJSON *in = read_json(req);
    if (!in) return ESP_OK;

    settings_t s;
    settings_get(&s);
    take_str(in, "name", s.name, sizeof(s.name));
    take_str(in, "web_password", s.web_password, sizeof(s.web_password));
    take_str(in, "ap_password", s.ap_password, sizeof(s.ap_password));

    const cJSON *nets = cJSON_GetObjectItemCaseSensitive(in, "wifi");
    if (cJSON_IsArray(nets)) {
        for (int i = 0; i < SETTINGS_MAX_WIFI; i++) {
            const cJSON *n = cJSON_GetArrayItem(nets, i);
            wifi_net_t *w = &s.wifi[i];
            if (!cJSON_IsObject(n)) {
                memset(w, 0, sizeof(*w));
                continue;
            }
            char old_ssid[sizeof(w->ssid)];
            strlcpy(old_ssid, w->ssid, sizeof(old_ssid));
            take_str(n, "ssid", w->ssid, sizeof(w->ssid));
            if (strcmp(old_ssid, w->ssid) != 0) w->password[0] = '\0';   // rete diversa: nuova password
            take_str(n, "password", w->password, sizeof(w->password));
            take_str(n, "static_ip", w->static_ip, sizeof(w->static_ip));
            take_str(n, "gateway", w->gateway, sizeof(w->gateway));
            take_str(n, "netmask", w->netmask, sizeof(w->netmask));
            take_str(n, "dns", w->dns, sizeof(w->dns));
            if (w->ssid[0] == '\0') memset(w, 0, sizeof(*w));
        }
    }
    const cJSON *m = cJSON_GetObjectItemCaseSensitive(in, "mqtt");
    if (cJSON_IsObject(m)) {
        const cJSON *en = cJSON_GetObjectItemCaseSensitive(m, "enabled");
        if (cJSON_IsBool(en)) s.mqtt.enabled = cJSON_IsTrue(en);
        take_str(m, "uri", s.mqtt.uri, sizeof(s.mqtt.uri));
        take_str(m, "username", s.mqtt.username, sizeof(s.mqtt.username));
        take_str(m, "password", s.mqtt.password, sizeof(s.mqtt.password));
        take_str(m, "topic", s.mqtt.topic, sizeof(s.mqtt.topic));
    }
    cJSON_Delete(in);

    if (settings_set(&s) != ESP_OK) return send_error(req, "500 Internal Server Error", "salvataggio fallito");
    cJSON *r = cJSON_CreateObject();
    cJSON_AddBoolToObject(r, "ok", true);
    cJSON_AddStringToObject(r, "message", "salvato, riavvio in corso");
    send_json(req, r);
    schedule_restart();
    return ESP_OK;
}

static esp_err_t h_scan(httpd_req_t *req)
{
    if (!authorized(req)) return ESP_OK;
    char *json = wifi_mgr_scan_json();
    if (!json) return send_error(req, "503 Service Unavailable", "scansione non disponibile, riprova");
    httpd_resp_set_type(req, "application/json");
    const esp_err_t err = httpd_resp_sendstr(req, json);
    free(json);
    return err;
}

static esp_err_t h_ota(httpd_req_t *req)
{
    if (!authorized(req)) return ESP_OK;
    const esp_partition_t *part = esp_ota_get_next_update_partition(NULL);
    if (!part || req->content_len == 0 || req->content_len > part->size) {
        return send_error(req, "400 Bad Request", "firmware mancante o troppo grande");
    }
    esp_ota_handle_t ota;
    esp_err_t err = esp_ota_begin(part, OTA_WITH_SEQUENTIAL_WRITES, &ota);
    if (err != ESP_OK) return send_error(req, "500 Internal Server Error", esp_err_to_name(err));

    char *buf = malloc(OTA_CHUNK);
    size_t remaining = req->content_len;
    while (buf && remaining > 0 && err == ESP_OK) {
        const int r = httpd_req_recv(req, buf, remaining < OTA_CHUNK ? remaining : OTA_CHUNK);
        if (r == HTTPD_SOCK_ERR_TIMEOUT) continue;
        if (r <= 0) {
            err = ESP_FAIL;
            break;
        }
        err = esp_ota_write(ota, buf, r);
        remaining -= r;
    }
    free(buf);
    if (!buf) err = ESP_ERR_NO_MEM;
    if (err != ESP_OK) {
        esp_ota_abort(ota);
        return send_error(req, "500 Internal Server Error", esp_err_to_name(err));
    }
    err = esp_ota_end(ota);   // verifica l'immagine
    if (err == ESP_OK) err = esp_ota_set_boot_partition(part);
    if (err != ESP_OK) return send_error(req, "400 Bad Request", esp_err_to_name(err));

    ESP_LOGW(TAG, "nuovo firmware scritto su %s, riavvio", part->label);
    cJSON *r = cJSON_CreateObject();
    cJSON_AddBoolToObject(r, "ok", true);
    cJSON_AddStringToObject(r, "message", "firmware caricato, riavvio in corso");
    send_json(req, r);
    schedule_restart();
    return ESP_OK;
}

static esp_err_t h_reboot(httpd_req_t *req)
{
    if (!authorized(req)) return ESP_OK;
    cJSON *r = cJSON_CreateObject();
    cJSON_AddBoolToObject(r, "ok", true);
    send_json(req, r);
    schedule_restart();
    return ESP_OK;
}

esp_err_t web_start(void)
{
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.max_uri_handlers = 10;
    cfg.stack_size = 8192;
    cfg.lru_purge_enable = true;
    cfg.recv_wait_timeout = 10;
    cfg.core_id = 0;
    httpd_handle_t server;
    esp_err_t err = httpd_start(&server, &cfg);
    if (err != ESP_OK) return err;

    const httpd_uri_t routes[] = {
        { .uri = "/",              .method = HTTP_GET,  .handler = h_index },
        { .uri = "/api/status",    .method = HTTP_GET,  .handler = h_status },
        { .uri = "/api/set",       .method = HTTP_POST, .handler = h_set },
        { .uri = "/api/config",    .method = HTTP_GET,  .handler = h_config_get },
        { .uri = "/api/config",    .method = HTTP_POST, .handler = h_config_post },
        { .uri = "/api/wifi/scan", .method = HTTP_GET,  .handler = h_scan },
        { .uri = "/api/ota",       .method = HTTP_POST, .handler = h_ota },
        { .uri = "/api/reboot",    .method = HTTP_POST, .handler = h_reboot },
    };
    for (size_t i = 0; i < sizeof(routes) / sizeof(routes[0]); i++) {
        ESP_ERROR_CHECK(httpd_register_uri_handler(server, &routes[i]));
    }
    ESP_LOGI(TAG, "server web avviato");
    return ESP_OK;
}
