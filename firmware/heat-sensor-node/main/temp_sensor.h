#pragma once

#include "esp_err.h"

// Call once at startup. Returns ESP_ERR_INVALID_STATE if already initialised.
esp_err_t temp_sensor_init(void);

// Averages several ADC reads; don't call while holding a lock shared with lower-priority tasks.
// Returns ESP_ERR_INVALID_STATE before init, ESP_ERR_INVALID_ARG if out_raw is NULL.
esp_err_t temp_sensor_read(int *out_raw);

// Returns ESP_ERR_INVALID_STATE before init, ESP_ERR_INVALID_ARG if out_celsius is NULL.
esp_err_t temp_sensor_raw_to_celsius(int raw, float *out_celsius);
