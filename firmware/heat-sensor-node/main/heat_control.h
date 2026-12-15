#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "temp_sensor_task.h"

esp_err_t heat_control_init(void);

// Sets the target. Until the first call the radiator stays off.
void heat_control_set_setpoint_centi_c(int32_t setpoint_centi_c);

// True once a target has been received since boot.
bool heat_control_has_setpoint(void);

// True if the reading has no error and is within the plausible 2-100 C range.
bool heat_control_reading_is_valid(const temp_reading_t *reading);

// Call once per sensor period. Runs the PI controller once per window and
// time-proportions the radiator; returns whether it is on. Off on bad readings
// and until a target has been received.
bool heat_control_update(const temp_reading_t *reading);

// Number of readings rejected as outside the plausible range since boot.
uint32_t heat_control_implausible_count(void);
