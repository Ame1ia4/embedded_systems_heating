#include "telemetry_buffer.h"

#include <stddef.h>

#include "freertos/FreeRTOS.h"
#include "task_config.h"

static telemetry_buffer_entry_t entries[TELEMETRY_BUFFER_CAPACITY];
static portMUX_TYPE buffer_mux = portMUX_INITIALIZER_UNLOCKED;
static size_t head;
static size_t count;
static uint32_t next_sequence = 1;
static uint32_t dropped_count;
static bool mqtt_connected;

esp_err_t telemetry_buffer_push(const temp_reading_t *reading)
{
    if (reading == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    portENTER_CRITICAL(&buffer_mux);
    if (count == TELEMETRY_BUFFER_CAPACITY) {
        head = (head + 1U) % TELEMETRY_BUFFER_CAPACITY;
        --count;
        ++dropped_count;
    }

    size_t tail = (head + count) % TELEMETRY_BUFFER_CAPACITY;
    entries[tail] = (telemetry_buffer_entry_t) {
        .reading = *reading,
        .sequence = next_sequence++,
        .buffered = !mqtt_connected,
    };
    ++count;
    portEXIT_CRITICAL(&buffer_mux);
    return ESP_OK;
}

bool telemetry_buffer_peek(telemetry_buffer_entry_t *out)
{
    if (out == NULL) {
        return false;
    }

    portENTER_CRITICAL(&buffer_mux);
    bool has_entry = count > 0;
    if (has_entry) {
        *out = entries[head];
    }
    portEXIT_CRITICAL(&buffer_mux);
    return has_entry;
}

bool telemetry_buffer_remove(uint32_t sequence)
{
    portENTER_CRITICAL(&buffer_mux);
    bool removed = count > 0 && entries[head].sequence == sequence;
    if (removed) {
        head = (head + 1U) % TELEMETRY_BUFFER_CAPACITY;
        --count;
    }
    portEXIT_CRITICAL(&buffer_mux);
    return removed;
}

void telemetry_buffer_mark_buffered(uint32_t sequence)
{
    portENTER_CRITICAL(&buffer_mux);
    for (size_t offset = 0; offset < count; ++offset) {
        size_t index = (head + offset) % TELEMETRY_BUFFER_CAPACITY;
        if (entries[index].sequence == sequence) {
            entries[index].buffered = true;
            break;
        }
    }
    portEXIT_CRITICAL(&buffer_mux);
}

void telemetry_buffer_set_connected(bool connected)
{
    portENTER_CRITICAL(&buffer_mux);
    mqtt_connected = connected;
    if (!connected) {
        for (size_t offset = 0; offset < count; ++offset) {
            size_t index = (head + offset) % TELEMETRY_BUFFER_CAPACITY;
            entries[index].buffered = true;
        }
    }
    portEXIT_CRITICAL(&buffer_mux);
}

uint32_t telemetry_buffer_dropped_count(void)
{
    portENTER_CRITICAL(&buffer_mux);
    uint32_t value = dropped_count;
    portEXIT_CRITICAL(&buffer_mux);
    return value;
}
