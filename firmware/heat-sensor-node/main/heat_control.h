#pragma once

#include <stdbool.h>

#include "esp_err.h"
#include "temp_sensor_task.h"

esp_err_t heat_control_init(void);

bool heat_control_update(const temp_reading_t *reading);
