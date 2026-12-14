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

// Creates the input queue; call once before any task uses the buffer.
esp_err_t telemetry_buffer_init(void);

// Sensor task: hands a reading to the publisher without blocking.
esp_err_t telemetry_buffer_submit(const temp_reading_t *reading);

// Everything below is called only by mqtt_publish_task, which owns the ring.
void telemetry_buffer_drain(bool connected);
bool telemetry_buffer_peek(telemetry_buffer_entry_t *out);
bool telemetry_buffer_remove(uint32_t sequence);
void telemetry_buffer_mark_buffered(uint32_t sequence);
void telemetry_buffer_mark_all_buffered(void);

// Safe from any task: readings lost to a full queue or a full ring.
uint32_t telemetry_buffer_dropped_count(void);
