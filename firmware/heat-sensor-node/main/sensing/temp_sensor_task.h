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
// A 0-timeout queue peek with no lock shared with the sensor task, so any
// task may call it (the OTA self-test does).
bool temp_sensor_task_get_latest(temp_reading_t *out);

// Smallest amount of stack (bytes) the task has ever had free; 0 if not started.
uint32_t temp_sensor_task_stack_free_min(void);

// Number of ADC/calibration read failures since boot.
uint32_t temp_sensor_task_read_error_count(void);

// Loop timing since boot, to show how close the task came to its watchdog.
typedef struct {
    uint32_t max_period_us;  // Longest time between the starts of two loops.
    uint32_t late_periods;   // Loops that started more than TEMP_SENSOR_LATE_MARGIN_MS late.
} temp_sensor_timing_t;

// Copies the timing counters into out; never blocks.
void temp_sensor_task_get_timing(temp_sensor_timing_t *out);

// Rounds the reading to hundredths of a degree C, as in telemetry; false if out of range.
bool temp_sensor_task_centi_c(const temp_reading_t *reading, int32_t *out_centi_c);
