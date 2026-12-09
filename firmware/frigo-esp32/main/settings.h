// Impostazioni persistenti (NVS). Un'unica struttura, salvata come blob con
// versione: semplice da leggere, scrivere e migrare.
#pragma once

#include <stdbool.h>
#include "esp_err.h"
#include "thermostat.h"

#define SETTINGS_MAX_WIFI  4

typedef struct {
    char ssid[33];
    char password[65];
    char static_ip[16];    // vuoto = DHCP
    char gateway[16];
    char netmask[16];
    char dns[16];
} wifi_net_t;

typedef struct {
    bool enabled;
    char uri[128];         // es. mqtts://broker.example.org:8883
    char username[64];
    char password[64];
    char topic[64];        // radice dei topic, es. frigo/roma
} mqtt_cfg_t;

typedef struct {
    char         name[32];          // nome mostrato e hostname
    char         web_password[64];  // utente HTTP: admin
    char         ap_password[64];   // access point di configurazione
    wifi_net_t   wifi[SETTINGS_MAX_WIFI];
    mqtt_cfg_t   mqtt;
    thermo_cfg_t thermo;
} settings_t;

// Limiti del setpoint (fissi nel firmware, da Kconfig).
float settings_setpoint_min(void);
float settings_setpoint_max(void);

// Carica da NVS (o valori di fabbrica da Kconfig al primo avvio).
esp_err_t settings_init(void);

// Copia thread-safe delle impostazioni correnti.
void settings_get(settings_t *out);

// Valida, salva su NVS e rende attive le impostazioni.
esp_err_t settings_set(const settings_t *in);
