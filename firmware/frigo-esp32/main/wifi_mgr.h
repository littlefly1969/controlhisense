// Wi-Fi: prova a turno le reti salvate (fino a 4, DHCP o IP statico).
// Se nessuna si collega entro un minuto accende un access point di
// configurazione ("<nome>-setup", indirizzo 192.168.4.1) e continua a
// riprovare le reti in sottofondo. Il frigo intanto funziona comunque.
#pragma once

#include <stdbool.h>
#include "esp_err.h"

typedef struct {
    bool connected;
    char ssid[33];
    char ip[16];
    int  rssi;
    bool ap_active;
} wifi_status_t;

esp_err_t wifi_mgr_start(void);
void wifi_mgr_get_status(wifi_status_t *out);

// Blocca fino al collegamento (o timeout). Ritorna true se collegato.
bool wifi_mgr_wait_connected(uint32_t timeout_ms);

// Scansione reti visibili in formato JSON (array). Il chiamante libera con free().
char *wifi_mgr_scan_json(void);
