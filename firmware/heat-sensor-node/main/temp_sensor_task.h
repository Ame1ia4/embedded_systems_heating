#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

typedef struct {
    esp_err_t err;
    float celsius;
    TickType_t tick;
    bool heating_on;
} temp_reading_t;

esp_err_t temp_sensor_task_start(QueueHandle_t output_queue);

// Copies the latest reading into out without blocking; false if none yet.
bool temp_sensor_task_get_latest(temp_reading_t *out);

// Smallest amount of stack (bytes) the task has ever had free; 0 if not started.
uint32_t temp_sensor_task_stack_free_min(void);

// Number of ADC/calibration read failures since boot.
uint32_t temp_sensor_task_read_error_count(void);
uint32_t temp_sensor_task_output_queue_error_count(void);
