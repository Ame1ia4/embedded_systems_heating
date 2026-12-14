#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "temp_sensor_task.h"

esp_err_t heat_control_init(void);

void heat_control_set_setpoint_centi_c(int32_t setpoint_centi_c);

// Call once per sensor period. Runs the PI controller once per window and
// time-proportions the radiator; returns whether it is on. Off on bad readings.
bool heat_control_update(const temp_reading_t *reading);

// Number of readings rejected as outside the plausible range since boot.
uint32_t heat_control_implausible_count(void);
