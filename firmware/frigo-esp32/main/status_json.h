// Stato completo del frigo in JSON: lo stesso documento per API web e MQTT.
#pragma once

#include "cJSON.h"

// Il chiamante libera con cJSON_Delete().
cJSON *status_json_build(void);
