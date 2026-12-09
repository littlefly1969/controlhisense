#include "dht22.h"

#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;

// Attende che la linea vada a `level`; ritorna i microsecondi trascorsi o -1.
static int wait_level(gpio_num_t pin, int level, int timeout_us)
{
    const int64_t start = esp_timer_get_time();
    while (gpio_get_level(pin) != level) {
        if (esp_timer_get_time() - start > timeout_us) return -1;
    }
    return (int)(esp_timer_get_time() - start);
}

esp_err_t dht22_init(gpio_num_t pin)
{
    const gpio_config_t cfg = {
        .pin_bit_mask = 1ULL << pin,
        .mode = GPIO_MODE_INPUT_OUTPUT_OD,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    esp_err_t err = gpio_config(&cfg);
    if (err == ESP_OK) err = gpio_set_level(pin, 1);
    return err;
}

esp_err_t dht22_read(gpio_num_t pin, float *temperature, float *humidity)
{
    uint8_t data[5] = {0};
    esp_err_t result = ESP_OK;

    // Start: linea bassa per >= 1 ms (fuori dalla sezione critica).
    gpio_set_level(pin, 0);
    esp_rom_delay_us(1200);

    // Lettura con interrupt disabilitati su questo core: dura circa 5 ms.
    portENTER_CRITICAL(&s_mux);
    gpio_set_level(pin, 1);
    if (wait_level(pin, 0, 100) < 0 ||    // risposta: basso ~80 us
        wait_level(pin, 1, 100) < 0 ||    // alto ~80 us
        wait_level(pin, 0, 100) < 0) {    // inizio primo bit
        result = ESP_ERR_TIMEOUT;
    } else {
        for (int i = 0; i < 40; i++) {
            const int low = wait_level(pin, 1, 80);    // ~50 us basso
            const int high = wait_level(pin, 0, 100);  // 26-28 us = 0, ~70 us = 1
            if (low < 0 || high < 0) {
                result = ESP_ERR_TIMEOUT;
                break;
            }
            data[i / 8] = (uint8_t)((data[i / 8] << 1) | (high > 40 ? 1 : 0));
        }
    }
    portEXIT_CRITICAL(&s_mux);
    gpio_set_level(pin, 1);

    if (result != ESP_OK) return result;
    if ((uint8_t)(data[0] + data[1] + data[2] + data[3]) != data[4]) return ESP_ERR_INVALID_CRC;

    const int raw_h = (data[0] << 8) | data[1];
    const int raw_t = ((data[2] & 0x7F) << 8) | data[3];
    *humidity = raw_h / 10.0f;
    *temperature = ((data[2] & 0x80) ? -raw_t : raw_t) / 10.0f;
    if (*humidity > 100.0f) return ESP_ERR_INVALID_RESPONSE;
    return ESP_OK;
}
