#pragma once

#include <stdbool.h>

#include "esp_err.h"
#include "freertos/FreeRTOS.h"

typedef struct {
    esp_err_t err;     // ESP_OK if celsius is valid.
    float celsius;
    TickType_t tick;   // When the reading was taken.
} temp_reading_t;

esp_err_t temp_sensor_task_start(void);

// Copies the latest reading into out without blocking; false if none yet.
bool temp_sensor_task_get_latest(temp_reading_t *out);
