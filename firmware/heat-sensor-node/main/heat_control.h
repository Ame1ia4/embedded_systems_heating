#pragma once

#include <stdbool.h>

#include "esp_err.h"
#include "temp_sensor_task.h"

esp_err_t heat_control_init(void);

// Call once per sensor period. Runs the PI controller once per window and
// time-proportions the radiator; returns whether it is on. Off on bad readings.
bool heat_control_update(const temp_reading_t *reading);
