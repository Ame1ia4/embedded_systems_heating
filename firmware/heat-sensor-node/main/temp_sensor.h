#pragma once

#include "esp_err.h"

esp_err_t temp_sensor_init(void);

esp_err_t read_temp_sensor(int *out_raw);

esp_err_t adc_reading_to_celsius(int raw, float *out_celsius);
