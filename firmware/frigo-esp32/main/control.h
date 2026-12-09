// Task di controllo: legge il sensore, esegue il termostato e comanda i rele'.
// Gira da solo, indipendente da Wi-Fi, web e MQTT, ed e' sorvegliato dal
// watchdog: se si blocca il chip si riavvia e i rele' tornano spenti.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "cJSON.h"
#include "esp_err.h"
#include "thermostat.h"

typedef struct {
    thermo_state_t thermo;
    float    humidity;          // NAN se non disponibile
    bool     light;
    uint32_t uptime_s;
    uint32_t sensor_errors;     // letture fallite dall'avvio
} control_status_t;

esp_err_t control_start(void);

// Vero dopo che il ciclo di controllo ha girato regolarmente per `seconds`.
bool control_healthy_for(uint32_t seconds);

void control_get_status(control_status_t *out);

// Applica un comando JSON, es. {"setpoint": 7.5, "enabled": true, "light": false}.
// Chiavi ammesse: setpoint, enabled, light, diff_on, diff_off, min_off_s,
// min_on_s, max_on_s, alarm_delta, alarm_delay_s. Le impostazioni vengono
// salvate e riportate nei limiti di sicurezza. In caso di errore non applica nulla
// e scrive il motivo in `err`.
esp_err_t control_apply_json(const cJSON *cmd, char *err, size_t err_size);

// Chiamata (dal task di controllo) quando cambia qualcosa di rilevante.
typedef void (*control_change_cb_t)(void);
void control_set_change_cb(control_change_cb_t cb);
