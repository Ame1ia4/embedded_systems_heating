#include "heat_control.h"
#include "pi_ctrl.h"
#include "pins.h"
#include "task_config.h"

#include <math.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>

#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"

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

// No default target: the radiator stays off until the first set_threshold.
static _Atomic int32_t setpoint_centi_c = 0;
static _Atomic bool setpoint_received = false;
// Heat control mode (team decision): boots off; set_mode switches it.
static _Atomic bool control_enabled = false;
static int32_t active_setpoint_centi_c = 0;
static pi_ctrl_t pi_state;
static float duty;
static uint32_t window_step;
static _Atomic uint32_t implausible_count = 0;  // Written by the sensor task, read by app_main.
// Set before a reboot; keeps the radiator off until then. Guarded by radiator_mux
// with the GPIO write, so the sensor task on the other core cannot switch it back on.
static bool shut_down = false;
static portMUX_TYPE radiator_mux = portMUX_INITIALIZER_UNLOCKED;

static void enter_safe_state(void)
{
    pi_ctrl_reset(&pi_state);
    duty = 0.0f;
    window_step = 0;
}

bool heat_control_reading_is_valid(const temp_reading_t *reading)
{
    return reading != NULL
           && reading->err == ESP_OK
           && reading->celsius >= HEAT_CONTROL_MIN_VALID_C
           && reading->celsius <= HEAT_CONTROL_MAX_VALID_C;
}

static bool next_window_step(float celsius)
{
    if (window_step == 0) {
        float setpoint = active_setpoint_centi_c / 100.0f;
        duty = pi_ctrl_update(&pi_state, setpoint, celsius,
                              HEAT_CONTROL_WINDOW_S);
    }
    uint32_t on_steps = (uint32_t)lroundf(duty * HEAT_CONTROL_WINDOW_STEPS);
    bool radiator_on = window_step < on_steps;
    window_step = (window_step + 1) % HEAT_CONTROL_WINDOW_STEPS;
    return radiator_on;
}

static bool radiator_set(bool on)
{
    portENTER_CRITICAL(&radiator_mux);
    if (shut_down) {
        on = false;
    }
    if (gpio_set_level(RADIATOR_LED_GPIO, on ? RADIATOR_ON : RADIATOR_OFF) != ESP_OK) {
        (void)gpio_set_level(RADIATOR_LED_GPIO, RADIATOR_OFF);
        on = false;
    }
    portEXIT_CRITICAL(&radiator_mux);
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

void heat_control_set_setpoint_centi_c(int32_t new_setpoint_centi_c)
{
    atomic_store_explicit(&setpoint_centi_c, new_setpoint_centi_c,
                          memory_order_relaxed);
    // Release: a task that sees the flag also sees the setpoint stored above.
    atomic_store_explicit(&setpoint_received, true, memory_order_release);
}

bool heat_control_has_setpoint(void)
{
    return atomic_load_explicit(&setpoint_received, memory_order_acquire);
}

int32_t heat_control_get_setpoint_centi_c(void)
{
    return atomic_load(&setpoint_centi_c);
}

void heat_control_set_enabled(bool enabled)
{
    atomic_store(&control_enabled, enabled);
}

bool heat_control_is_enabled(void)
{
    return atomic_load(&control_enabled);
}

bool heat_control_update(const temp_reading_t *reading)
{
    if (!heat_control_reading_is_valid(reading)) {
        if (reading != NULL && reading->err == ESP_OK) {
            atomic_fetch_add(&implausible_count, 1);
        }
        enter_safe_state();
        return radiator_set(false);
    }
    // Off also resets the PI, so switching on starts from a clean integral.
    if (!heat_control_is_enabled() || !heat_control_has_setpoint()) {
        enter_safe_state();
        return radiator_set(false);
    }

    int32_t requested_setpoint_centi_c =
        atomic_load_explicit(&setpoint_centi_c, memory_order_relaxed);
    if (requested_setpoint_centi_c != active_setpoint_centi_c) {
        active_setpoint_centi_c = requested_setpoint_centi_c;
        pi_ctrl_reset(&pi_state);
        duty = 0.0f;
        window_step = 0;
    }

    return radiator_set(next_window_step(reading->celsius));
}

void heat_control_shut_down(void)
{
    portENTER_CRITICAL(&radiator_mux);
    shut_down = true;
    (void)gpio_set_level(RADIATOR_LED_GPIO, RADIATOR_OFF);
    portEXIT_CRITICAL(&radiator_mux);
}

uint32_t heat_control_implausible_count(void)
{
    return atomic_load(&implausible_count);
}
