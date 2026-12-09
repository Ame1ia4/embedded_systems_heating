#pragma once

#include "esp_err.h"

esp_err_t temp_sensor_init(void);

// Reads the sensor: averages SAMPLES ADC readings into one raw value (0 to 4095).
esp_err_t read_temp_sensor(float *out_raw);

// Converts a raw ADC value to °C. Pure maths, no hardware access.
float adc_reading_to_celsius(float raw);
