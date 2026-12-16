#pragma once

#include <stdbool.h>

#include "esp_err.h"

// Creates the publish task that sends buffered readings with MQTT QoS 1.
// Call after telemetry_buffer_init().
esp_err_t telemetry_publish_init(void);

// MQTT event handler: a QoS 1 publish was acknowledged (true) or dropped (false).
void telemetry_publish_on_complete(int message_id, bool acknowledged);
