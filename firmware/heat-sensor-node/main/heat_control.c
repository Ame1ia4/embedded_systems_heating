#include "heat_control.h"
#include "pins.h"

#include <stddef.h>

#include "driver/gpio.h"

#define HEAT_CONTROL_DEFAULT_THRESHOLD_C 20.0f
#define HEAT_CONTROL_MIN_VALID_C 2.0f
#define HEAT_CONTROL_MAX_VALID_C 100.0f

#define RADIATOR_OFF 0
#define RADIATOR_ON  1

static float threshold = HEAT_CONTROL_DEFAULT_THRESHOLD_C;

esp_err_t heat_control_init(void)
{
    esp_err_t err = gpio_set_level(RADIATOR_LED_GPIO, RADIATOR_OFF);
    if (err != ESP_OK) {
        return err;
    }

    gpio_config_t cfg = {
        .pin_bit_mask = 1ULL << RADIATOR_LED_GPIO,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_ENABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    return gpio_config(&cfg);
}

bool heat_control_update(const temp_reading_t *reading)
{
    bool on = reading != NULL
              && reading->err == ESP_OK
              && reading->celsius >= HEAT_CONTROL_MIN_VALID_C
              && reading->celsius <= HEAT_CONTROL_MAX_VALID_C
              && reading->celsius < threshold;

    if (gpio_set_level(RADIATOR_LED_GPIO, on ? RADIATOR_ON : RADIATOR_OFF) != ESP_OK) {
        (void)gpio_set_level(RADIATOR_LED_GPIO, RADIATOR_OFF);
        return false;
    }
    return on;
}
