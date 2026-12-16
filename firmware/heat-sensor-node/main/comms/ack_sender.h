#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

typedef struct {
    uint32_t acks_sent;     // Acks taken by the MQTT client (QoS 1 from there on).
    uint32_t ack_retries;   // Publish attempts repeated after a temporary error.
    uint32_t acks_dropped;  // Ack queue full, retries used up, or a permanent error.
} ack_sender_stats_t;

// Creates the ack queue and the ack task. Call once at boot.
esp_err_t ack_sender_init(void);

// Queues an ack for command_id without blocking; counts a drop if the queue is full.
void ack_sender_queue(uint32_t command_id, bool success);

// Copies the ack counters since boot.
void ack_sender_get_stats(ack_sender_stats_t *out_stats);
