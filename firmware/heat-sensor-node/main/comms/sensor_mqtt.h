#pragma once

#include "esp_err.h"

// Creates the ack sender and the control (set_threshold/set_mode) queue and task. Call once at boot.
esp_err_t sensor_mqtt_init(void);

// Starts Wi-Fi/MQTT. Heating keeps working locally if this fails.
esp_err_t sensor_mqtt_start(void);
