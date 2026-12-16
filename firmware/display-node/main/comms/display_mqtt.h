#pragma once

#include "esp_err.h"

// Starts Wi-Fi/MQTT and subscribes to all rooms' telemetry and node status.
// Call after room_state_start(). The display keeps working if this fails.
esp_err_t display_mqtt_start(void);
