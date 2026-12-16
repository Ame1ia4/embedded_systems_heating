#include "telemetry_buffer.h"

#include <stdatomic.h>
#include <stddef.h>

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "task_config.h"

static QueueHandle_t input_queue = NULL;
static _Atomic uint32_t dropped_count = 0;  // Written by two tasks, read by app_main.

// Ring state below is touched only by mqtt_publish_task, so it needs no lock.
static telemetry_buffer_entry_t entries[TELEMETRY_BUFFER_CAPACITY];
static size_t head;
static size_t count;
static uint32_t next_sequence = 1;

esp_err_t telemetry_buffer_init(void)
{
    if (input_queue != NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    input_queue = xQueueCreate(TELEMETRY_INPUT_QUEUE_LENGTH,
                               sizeof(temp_reading_t));
    return input_queue == NULL ? ESP_ERR_NO_MEM : ESP_OK;
}

esp_err_t telemetry_buffer_submit(const temp_reading_t *reading)
{
    if (reading == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (input_queue == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    if (xQueueSend(input_queue, reading, 0) != pdPASS) {
        atomic_fetch_add(&dropped_count, 1);
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

static void push(const temp_reading_t *reading, bool connected)
{
    if (count == TELEMETRY_BUFFER_CAPACITY) {
        head = (head + 1U) % TELEMETRY_BUFFER_CAPACITY;
        --count;
        atomic_fetch_add(&dropped_count, 1);
    }

    size_t tail = (head + count) % TELEMETRY_BUFFER_CAPACITY;
    entries[tail] = (telemetry_buffer_entry_t) {
        .reading = *reading,
        .sequence = next_sequence++,
        .buffered = !connected,
    };
    ++count;
}

void telemetry_buffer_drain(bool connected)
{
    if (input_queue == NULL) {
        return;
    }
    temp_reading_t reading;
    while (xQueueReceive(input_queue, &reading, 0) == pdPASS) {
        push(&reading, connected);
    }
}

bool telemetry_buffer_peek(telemetry_buffer_entry_t *out)
{
    if (out == NULL || count == 0) {
        return false;
    }
    *out = entries[head];
    return true;
}

bool telemetry_buffer_remove(uint32_t sequence)
{
    if (count == 0 || entries[head].sequence != sequence) {
        return false;
    }
    head = (head + 1U) % TELEMETRY_BUFFER_CAPACITY;
    --count;
    return true;
}

void telemetry_buffer_mark_buffered(uint32_t sequence)
{
    for (size_t offset = 0; offset < count; ++offset) {
        size_t index = (head + offset) % TELEMETRY_BUFFER_CAPACITY;
        if (entries[index].sequence == sequence) {
            entries[index].buffered = true;
            break;
        }
    }
}

void telemetry_buffer_mark_all_buffered(void)
{
    for (size_t offset = 0; offset < count; ++offset) {
        size_t index = (head + offset) % TELEMETRY_BUFFER_CAPACITY;
        entries[index].buffered = true;
    }
}

uint32_t telemetry_buffer_dropped_count(void)
{
    return atomic_load(&dropped_count);
}
