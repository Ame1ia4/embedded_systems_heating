#pragma once

// Setpoint limits shared by all nodes (10.00-35.00 C). Below 10 C is not a realistic room target.
#define SETPOINT_MIN_CENTI_C 1000
#define SETPOINT_MAX_CENTI_C 3500

// OTA timings shared by all nodes (http/ota_update.c).
// A new image must reach MQTT (and pass the node's own check) within this time.
#define OTA_SELF_TEST_TIMEOUT_MS 60000U
#define OTA_SELF_TEST_POLL_MS    500U
#define OTA_HTTP_TIMEOUT_MS      10000U
// Time for the "rebooting" status to reach the broker before the restart.
#define OTA_REBOOT_DELAY_MS      1000U
