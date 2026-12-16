#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

// Node-specific part of the post-update self-test. MQTT is always checked too.
typedef bool (*ota_update_self_test_t)(void);

// Puts the node's outputs in their safe state before an OTA reboot or rollback.
typedef void (*ota_update_before_restart_t)(void);

typedef struct {
    int room_id;                      // 1-9, or HEATING_PROTOCOL_DISPLAY_NODE.
    ota_update_self_test_t self_test; // NULL if MQTT is the only check.
    ota_update_before_restart_t before_restart; // NULL if no output needs it.
    uint32_t task_stack_size;
    uint32_t task_priority;
} ota_update_config_t;

typedef struct {
    uint32_t busy_replies;          // Check requests refused because one was running.
    uint32_t busy_status_failures;  // "busy" could not be queued on ota_status.
    uint32_t checks_run;            // Check requests accepted and run.
    uint32_t status_failures;       // Unlogged statuses that could not be published.
} ota_update_stats_t;

// Logs the running version and slot, builds the image URL and topics, and
// starts the OTA task. If this image was just installed by OTA, the task first
// runs the self-test and keeps the image or rolls back to the previous one.
esp_err_t ota_update_start(const ota_update_config_t *config);

// Asks the OTA task to check <CONFIG_OTA_BASE_URL>/<project>.bin (sensors:
// <project>_room<n>.bin) and install it if newer. Never blocks, so it is safe
// in the MQTT event handler.
// False if the module is not started, or if a check or self-test is already
// running; then it queues "busy" on the ota_status topic for the host.
bool ota_update_request_check(void);

// Call if ota_update_start() was skipped or failed: logs a warning when this
// image is still unconfirmed, because nothing will confirm it and the
// bootloader rolls it back on the next reset.
void ota_update_warn_if_unconfirmed(void);

// Asks the OTA task to publish the running version (retained). Never blocks;
// call it on every MQTT connection.
void ota_update_request_version_publish(void);

void ota_update_get_stats(ota_update_stats_t *out_stats);

// Logs the counters if they differ from *last_stats, then updates *last_stats.
// Call from a slow periodic task (app_main), never from the MQTT event handler.
void ota_update_log_stats_if_changed(ota_update_stats_t *last_stats);
