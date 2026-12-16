#pragma once

#include <stdint.h>

#include "esp_err.h"

// Starts Wi-Fi/MQTT and subscribes to all rooms' telemetry and node status.
// Call after room_state_start(). The display keeps working if this fails.
esp_err_t display_mqtt_start(void);

typedef struct {
    uint32_t messages_rejected;  // Incomplete, malformed, or an unknown status payload.
    uint32_t status_online;      // Node-status "online" messages received.
    uint32_t status_offline;     // Node-status "offline" messages received.
} display_mqtt_stats_t;

// Copies the message counters since boot.
void display_mqtt_get_stats(display_mqtt_stats_t *out_stats);
