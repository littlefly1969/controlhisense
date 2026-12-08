#include "relays.h"

#include "driver/gpio.h"
#include "sdkconfig.h"

#define PIN_COMPRESSOR ((gpio_num_t)CONFIG_FRIGO_PIN_COMPRESSOR)
#define PIN_LIGHT      ((gpio_num_t)CONFIG_FRIGO_PIN_LIGHT)

#if CONFIG_FRIGO_RELAY_ACTIVE_LOW
#define LEVEL(on) ((on) ? 0 : 1)
#else
#define LEVEL(on) ((on) ? 1 : 0)
#endif

static volatile bool s_compressor;
static volatile bool s_light;

static esp_err_t init_pin(gpio_num_t pin)
{
    // Livello "spento" impostato prima di abilitare l'uscita.
    ESP_ERROR_CHECK(gpio_set_level(pin, LEVEL(false)));
    const gpio_config_t cfg = {
        .pin_bit_mask = 1ULL << pin,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = CONFIG_FRIGO_RELAY_ACTIVE_LOW ? GPIO_PULLUP_ENABLE : GPIO_PULLUP_DISABLE,
        .pull_down_en = CONFIG_FRIGO_RELAY_ACTIVE_LOW ? GPIO_PULLDOWN_DISABLE : GPIO_PULLDOWN_ENABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    esp_err_t err = gpio_config(&cfg);
    if (err == ESP_OK) err = gpio_set_level(pin, LEVEL(false));
    return err;
}

esp_err_t relays_init(void)
{
    esp_err_t err = init_pin(PIN_COMPRESSOR);
    if (err == ESP_OK) err = init_pin(PIN_LIGHT);
    return err;
}

void relays_set_compressor(bool on)
{
    gpio_set_level(PIN_COMPRESSOR, LEVEL(on));
    s_compressor = on;
}

void relays_set_light(bool on)
{
    gpio_set_level(PIN_LIGHT, LEVEL(on));
    s_light = on;
}

bool relays_compressor(void) { return s_compressor; }
bool relays_light(void) { return s_light; }
