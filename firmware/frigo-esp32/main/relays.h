// Rele' compressore e luce. All'avvio entrambi spenti, prima ancora di
// configurare il pin come uscita (niente impulsi spuri).
#pragma once

#include <stdbool.h>
#include "esp_err.h"

esp_err_t relays_init(void);
void relays_set_compressor(bool on);
void relays_set_light(bool on);
bool relays_compressor(void);
bool relays_light(void);
