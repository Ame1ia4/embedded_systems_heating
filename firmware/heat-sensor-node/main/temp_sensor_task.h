#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "freertos/FreeRTOS.h"

typedef struct {
    esp_err_t err;     // ESP_OK if celsius is valid.
    float celsius;
    TickType_t tick;   // When the reading was taken.
    bool heating_on;   // Radiator state set from this reading.
} temp_reading_t;

esp_err_t temp_sensor_task_start(void);

// Copies the latest reading into out without blocking; false if none yet.
bool temp_sensor_task_get_latest(temp_reading_t *out);

// Smallest amount of stack (bytes) the task has ever had free; 0 if not started.
uint32_t temp_sensor_task_stack_free_min(void);
