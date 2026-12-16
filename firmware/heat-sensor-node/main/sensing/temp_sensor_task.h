#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "freertos/FreeRTOS.h"

typedef struct {
    esp_err_t err;
    float celsius;
    TickType_t tick;
    bool heating_on;
} temp_reading_t;

esp_err_t temp_sensor_task_start(void);

// Copies the latest reading into out without blocking; false if none yet.
bool temp_sensor_task_get_latest(temp_reading_t *out);

// Smallest amount of stack (bytes) the task has ever had free; 0 if not started.
uint32_t temp_sensor_task_stack_free_min(void);

// Number of ADC/calibration read failures since boot.
uint32_t temp_sensor_task_read_error_count(void);

// Rounds the reading to hundredths of a degree C, as in telemetry; false if out of range.
bool temp_sensor_task_centi_c(const temp_reading_t *reading, int32_t *out_centi_c);
