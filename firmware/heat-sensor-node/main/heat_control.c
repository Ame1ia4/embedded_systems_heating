#include "heat_control.h"
#include "pi_ctrl.h"
#include "pins.h"
#include "task_config.h"

#include <math.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>

#include "driver/gpio.h"

#define HEAT_CONTROL_DEFAULT_SETPOINT_C 20.0f
#define HEAT_CONTROL_MIN_VALID_C 2.0f
#define HEAT_CONTROL_MAX_VALID_C 100.0f

#define HEAT_CONTROL_KP 0.5f
#define HEAT_CONTROL_KI 0.02f
#define HEAT_CONTROL_DUTY_MIN 0.0f
#define HEAT_CONTROL_DUTY_MAX 1.0f

// Time-proportioning window, in sensor periods (10 s at 1000 ms).
#define HEAT_CONTROL_WINDOW_STEPS 10
#define HEAT_CONTROL_WINDOW_S ((TEMP_SENSOR_TASK_PERIOD_MS / 1000.0f) * HEAT_CONTROL_WINDOW_STEPS)

#define RADIATOR_OFF 0
#define RADIATOR_ON  1

static float setpoint = HEAT_CONTROL_DEFAULT_SETPOINT_C;
static pi_ctrl_t pi_state;
static float duty;
static uint32_t window_step;
static _Atomic uint32_t implausible_count = 0;  // Written by the sensor task, read by app_main.

static void enter_safe_state(void)
{
    pi_ctrl_reset(&pi_state);
    duty = 0.0f;
    window_step = 0;
}

static bool reading_is_valid(const temp_reading_t *reading)
{
    return reading != NULL
           && reading->err == ESP_OK
           && reading->celsius >= HEAT_CONTROL_MIN_VALID_C
           && reading->celsius <= HEAT_CONTROL_MAX_VALID_C;
}

static bool next_window_step(float celsius)
{
    if (window_step == 0) {
        duty = pi_ctrl_update(&pi_state, setpoint, celsius, HEAT_CONTROL_WINDOW_S);
    }
    uint32_t on_steps = (uint32_t)lroundf(duty * HEAT_CONTROL_WINDOW_STEPS);
    bool radiator_on = window_step < on_steps;
    window_step = (window_step + 1) % HEAT_CONTROL_WINDOW_STEPS;
    return radiator_on;
}

static bool radiator_set(bool on)
{
    if (gpio_set_level(RADIATOR_LED_GPIO, on ? RADIATOR_ON : RADIATOR_OFF) != ESP_OK) {
        (void)gpio_set_level(RADIATOR_LED_GPIO, RADIATOR_OFF);
        return false;
    }
    return on;
}

esp_err_t heat_control_init(void)
{
    pi_ctrl_init(&pi_state, HEAT_CONTROL_KP, HEAT_CONTROL_KI,
                 HEAT_CONTROL_DUTY_MIN, HEAT_CONTROL_DUTY_MAX);
    enter_safe_state();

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

bool heat_control_update(const temp_reading_t *reading)
{
    if (!reading_is_valid(reading)) {
        if (reading != NULL && reading->err == ESP_OK) {
            atomic_fetch_add(&implausible_count, 1);
        }
        enter_safe_state();
        return radiator_set(false);
    }
    return radiator_set(next_window_step(reading->celsius));
}

uint32_t heat_control_implausible_count(void)
{
    return atomic_load(&implausible_count);
}
