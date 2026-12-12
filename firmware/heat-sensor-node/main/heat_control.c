#include "heat_control.h"
#include "pi_ctrl.h"
#include "pins.h"
#include "task_config.h"

#include <math.h>
#include <stddef.h>
#include <stdint.h>

#include "driver/gpio.h"

#define HEAT_CONTROL_DEFAULT_SETPOINT_C 20.0f
#define HEAT_CONTROL_MIN_VALID_C 2.0f
#define HEAT_CONTROL_MAX_VALID_C 100.0f

// Time-proportioning window, in sensor periods (10 s at 1000 ms).
#define HEAT_CONTROL_WINDOW_STEPS 10
#define HEAT_CONTROL_WINDOW_S ((TEMP_SENSOR_TASK_PERIOD_MS / 1000.0f) * HEAT_CONTROL_WINDOW_STEPS)

#define RADIATOR_OFF 0
#define RADIATOR_ON  1

static float setpoint = HEAT_CONTROL_DEFAULT_SETPOINT_C;
static pi_ctrl_t pi;
static float duty;
static uint32_t window_step;

esp_err_t heat_control_init(void)
{
    pi_ctrl_init(&pi, PI_CTRL_DEFAULT_KP, PI_CTRL_DEFAULT_KI, PI_CTRL_OUT_MIN, PI_CTRL_OUT_MAX);
    duty = 0.0f;
    window_step = 0;

    // Latch off before enabling output so the pin never glitches high.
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

static bool reading_is_valid(const temp_reading_t *reading)
{
    return reading != NULL
           && reading->err == ESP_OK
           && reading->celsius >= HEAT_CONTROL_MIN_VALID_C
           && reading->celsius <= HEAT_CONTROL_MAX_VALID_C;
}

bool heat_control_update(const temp_reading_t *reading)
{
    bool on = false;

    if (!reading_is_valid(reading)) {
        // Fail safe: off, and start a fresh window once readings recover.
        pi_ctrl_reset(&pi);
        duty = 0.0f;
        window_step = 0;
    } else {
        if (window_step == 0) {
            duty = pi_ctrl_update(&pi, setpoint, reading->celsius, HEAT_CONTROL_WINDOW_S);
        }
        uint32_t on_steps = (uint32_t)lroundf(duty * HEAT_CONTROL_WINDOW_STEPS);
        on = window_step < on_steps;
        window_step = (window_step + 1) % HEAT_CONTROL_WINDOW_STEPS;
    }

    if (gpio_set_level(RADIATOR_LED_GPIO, on ? RADIATOR_ON : RADIATOR_OFF) != ESP_OK) {
        (void)gpio_set_level(RADIATOR_LED_GPIO, RADIATOR_OFF);
        return false;
    }
    return on;
}
