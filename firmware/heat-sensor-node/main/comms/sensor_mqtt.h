#pragma once

#include <stdint.h>

#include "esp_err.h"

typedef struct {
    uint32_t messages_rejected;   // Incomplete, malformed, out of range, or on an unexpected topic.
    uint32_t control_queue_full;  // Valid commands refused (and nacked) because the queue was full.
} sensor_mqtt_stats_t;

// Creates the ack sender and the control (set_threshold/set_mode) queue and task. Call once at boot.
esp_err_t sensor_mqtt_init(void);

// Starts Wi-Fi/MQTT. Heating keeps working locally if this fails.
esp_err_t sensor_mqtt_start(void);

// Copies the command counters since boot.
void sensor_mqtt_get_stats(sensor_mqtt_stats_t *out_stats);
