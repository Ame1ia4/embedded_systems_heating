#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "temp_sensor_task.h"

typedef struct {
    temp_reading_t reading;
    uint32_t sequence;
    bool buffered;
} telemetry_buffer_entry_t;

esp_err_t telemetry_buffer_push(const temp_reading_t *reading);
bool telemetry_buffer_peek(telemetry_buffer_entry_t *out);
bool telemetry_buffer_remove(uint32_t sequence);
void telemetry_buffer_mark_buffered(uint32_t sequence);
void telemetry_buffer_set_connected(bool connected);
uint32_t telemetry_buffer_dropped_count(void);
