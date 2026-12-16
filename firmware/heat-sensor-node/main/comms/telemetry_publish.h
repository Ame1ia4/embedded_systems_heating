#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

typedef struct {
    uint32_t completions_dropped;  // Publish results lost because the completion queue was full.
    uint32_t ack_timeouts;         // Publishes with no QoS 1 ack in time; they are resent.
} telemetry_publish_stats_t;

// Creates the publish task that sends buffered readings with MQTT QoS 1.
// Call after telemetry_buffer_init().
esp_err_t telemetry_publish_init(void);

// MQTT event handler: a QoS 1 publish was acknowledged (true) or dropped (false).
void telemetry_publish_on_complete(int message_id, bool acknowledged);

// Copies the publish counters since boot.
void telemetry_publish_get_stats(telemetry_publish_stats_t *out_stats);
