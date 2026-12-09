// Server web locale: pagina d'emergenza + API JSON, protetti da password
// (HTTP Basic, utente "admin").
//   GET  /                 pagina di controllo e configurazione
//   GET  /api/status       stato completo
//   POST /api/set          comandi: {"setpoint":7.5,"enabled":true,"light":false,...}
//   GET  /api/config       reti Wi-Fi, MQTT, nome (senza password)
//   POST /api/config       salva la configurazione e riavvia
//   GET  /api/wifi/scan    reti visibili
//   POST /api/ota          nuovo firmware (.bin nel corpo), poi riavvio
//   POST /api/reboot
#pragma once

#include "esp_err.h"

esp_err_t web_start(void);
