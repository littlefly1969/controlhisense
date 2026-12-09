// Collegamento MQTT (facoltativo): pubblica lo stato e riceve i comandi.
//   <topic>/state         stato JSON (retained), ogni 30 s e a ogni cambio
//   <topic>/availability  "online" / "offline" (retained, last will)
//   <topic>/set           comandi JSON, stesso formato di POST /api/set
//   <topic>/result        esito dell'ultimo comando
#pragma once

#include <stdbool.h>
#include "esp_err.h"

esp_err_t mqtt_link_start(void);
bool mqtt_link_connected(void);
