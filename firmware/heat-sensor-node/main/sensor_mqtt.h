#pragma once

#include <stdint.h>

#include "esp_err.h"

typedef struct {
    uint32_t acks_sent;     // Acks taken by the MQTT client (QoS 1 from there on).
    uint32_t ack_retries;   // Publish attempts repeated after a temporary error.
    uint32_t acks_dropped;  // Ack queue full, retries used up, or a permanent error.
} sensor_mqtt_stats_t;

// Creates the control (set_threshold/set_mode) and ack queues and tasks. Call once at boot.
esp_err_t sensor_mqtt_init(void);

// Starts Wi-Fi/MQTT. Heating keeps working locally if this fails.
esp_err_t sensor_mqtt_start(void);

// Copies the ack counters since boot.
void sensor_mqtt_get_stats(sensor_mqtt_stats_t *out_stats);
