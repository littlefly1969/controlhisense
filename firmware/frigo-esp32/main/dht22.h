// Driver minimo DHT22 / AM2302 (protocollo a un filo, bit-bang).
#pragma once

#include "driver/gpio.h"
#include "esp_err.h"

esp_err_t dht22_init(gpio_num_t pin);

// Legge temperatura (°C) e umidita' (%). Non chiamare piu' di una volta ogni 2 s.
// Ritorna ESP_ERR_TIMEOUT se il sensore non risponde, ESP_ERR_INVALID_CRC se il
// checksum e' sbagliato.
esp_err_t dht22_read(gpio_num_t pin, float *temperature, float *humidity);
