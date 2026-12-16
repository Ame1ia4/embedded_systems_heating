#pragma once

#include <stdint.h>

#include "esp_err.h"

// Starts Wi-Fi/MQTT and subscribes to all rooms' telemetry and node status.
// Call after room_state_start(). The display keeps working if this fails.
esp_err_t display_mqtt_start(void);

// Telemetry or node-status messages ignored since boot: incomplete, malformed,
// or an unknown status payload.
uint32_t display_mqtt_rejected_count(void);
