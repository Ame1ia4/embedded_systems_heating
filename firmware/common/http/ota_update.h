#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

// Node-specific part of the post-update self-test. MQTT is always checked too.
typedef bool (*ota_update_self_test_t)(void);

typedef struct {
    int room_id;                      // 1-9, or HEATING_PROTOCOL_DISPLAY_NODE.
    ota_update_self_test_t self_test; // NULL if MQTT is the only check.
    uint32_t task_stack_size;
    uint32_t task_priority;
} ota_update_config_t;

// Logs the running version and slot, builds the image URL and topics, and
// starts the OTA task. If this image was just installed by OTA, the task first
// runs the self-test and keeps the image or rolls back to the previous one.
esp_err_t ota_update_start(const ota_update_config_t *config);

// Asks the OTA task to check <CONFIG_OTA_BASE_URL>/<project>.bin and install
// it if newer. Never blocks, so it is safe in the MQTT event handler.
// False if a check is already running or the module is not started.
bool ota_update_request_check(void);

// Asks the OTA task to publish the running version (retained). Never blocks;
// call it on every MQTT connection.
void ota_update_request_version_publish(void);
