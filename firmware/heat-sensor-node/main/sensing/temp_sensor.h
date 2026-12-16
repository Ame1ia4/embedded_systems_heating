#pragma once

#include "esp_err.h"

esp_err_t temp_sensor_init(void);

esp_err_t temp_sensor_deinit(void);

esp_err_t temp_sensor_read(int *out_raw);

esp_err_t temp_sensor_raw_to_celsius(int raw, float *out_celsius);
