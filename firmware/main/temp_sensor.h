#pragma once

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t temp_sensor_init(void);

esp_err_t temp_sensor_read_celsius(float *out_celsius);

#ifdef __cplusplus
}
#endif
