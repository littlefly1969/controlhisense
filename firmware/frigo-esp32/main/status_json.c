#include "status_json.h"

#include <math.h>
#include "control.h"
#include "esp_app_desc.h"
#include "mqtt_link.h"
#include "settings.h"
#include "wifi_mgr.h"

static void add_number_or_null(cJSON *o, const char *key, float v)
{
    if (isnan(v)) cJSON_AddNullToObject(o, key);
    else cJSON_AddNumberToObject(o, key, roundf(v * 10.0f) / 10.0f);
}

cJSON *status_json_build(void)
{
    control_status_t st;
    control_get_status(&st);
    settings_t s;
    settings_get(&s);
    wifi_status_t w;
    wifi_mgr_get_status(&w);
    const thermo_state_t *t = &st.thermo;
    const thermo_cfg_t *c = &s.thermo;

    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "name", s.name);
    cJSON_AddStringToObject(o, "fw", esp_app_get_description()->version);
    cJSON_AddNumberToObject(o, "uptime_s", st.uptime_s);

    add_number_or_null(o, "temperature", t->sensor_fault ? NAN : t->temperature);
    add_number_or_null(o, "humidity", t->sensor_fault ? NAN : st.humidity);
    cJSON_AddBoolToObject(o, "sensor_fault", t->sensor_fault);
    cJSON_AddNumberToObject(o, "sensor_errors", st.sensor_errors);
    cJSON_AddBoolToObject(o, "alarm", t->alarm);

    cJSON_AddBoolToObject(o, "enabled", c->enabled);
    cJSON_AddBoolToObject(o, "compressor", t->compressor);
    cJSON_AddNumberToObject(o, "compressor_since_s", st.uptime_s - t->last_change_s);
    cJSON_AddStringToObject(o, "reason", thermo_reason_str(t->reason));
    cJSON_AddNumberToObject(o, "wait_s", t->wait_s);
    cJSON_AddBoolToObject(o, "light", st.light);

    add_number_or_null(o, "setpoint", c->setpoint);
    add_number_or_null(o, "setpoint_min", settings_setpoint_min());
    add_number_or_null(o, "setpoint_max", settings_setpoint_max());
    add_number_or_null(o, "diff_on", c->diff_on);
    add_number_or_null(o, "diff_off", c->diff_off);
    cJSON_AddNumberToObject(o, "min_off_s", c->min_off_s);
    cJSON_AddNumberToObject(o, "min_on_s", c->min_on_s);
    cJSON_AddNumberToObject(o, "max_on_s", c->max_on_s);
    add_number_or_null(o, "alarm_delta", c->alarm_delta);
    cJSON_AddNumberToObject(o, "alarm_delay_s", c->alarm_delay_s);

    cJSON *wifi = cJSON_AddObjectToObject(o, "wifi");
    cJSON_AddBoolToObject(wifi, "connected", w.connected);
    cJSON_AddStringToObject(wifi, "ssid", w.ssid);
    cJSON_AddStringToObject(wifi, "ip", w.ip);
    cJSON_AddNumberToObject(wifi, "rssi", w.rssi);
    cJSON_AddBoolToObject(wifi, "ap", w.ap_active);
    cJSON_AddBoolToObject(o, "mqtt", mqtt_link_connected());
    return o;
}
