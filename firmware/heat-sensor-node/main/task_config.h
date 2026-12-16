#pragma once

#define TEMP_SENSOR_TASK_PRIORITY   5
#define TEMP_SENSOR_TASK_STACK_SIZE 2048
#define TEMP_SENSOR_TASK_PERIOD_MS  1000
// A loop starting this much later than its period is counted as late (watchdog is 5 s).
#define TEMP_SENSOR_LATE_MARGIN_MS  100U
#define APP_MAIN_LOG_PERIOD_MS      1000
// app_main logs changed counters at most this often.
#define STATS_LOG_PERIOD_MS         30000U
#define TELEMETRY_BUFFER_CAPACITY             300U
#define TELEMETRY_INPUT_QUEUE_LENGTH          16U
#define MQTT_PUBLISH_COMPLETION_QUEUE_LENGTH 8U
#define MQTT_PUBLISH_ACK_TIMEOUT_MS           10000U
#define TELEMETRY_LIVE_MAX_AGE_MS             2000U
// Below the display's 15 s stale time.
#define TELEMETRY_HEARTBEAT_MS                5000U
#define MQTT_PUBLISH_TASK_STACK_SIZE          4096U
#define MQTT_PUBLISH_TASK_PRIORITY            4U
#define MQTT_CONNECTION_POLL_PERIOD_MS        250U
#define HEAT_SENSOR_CONTROL_TASK_STACK_SIZE   3072U
#define HEAT_SENSOR_CONTROL_TASK_PRIORITY     4U
#define HEAT_SENSOR_CONTROL_QUEUE_LENGTH      4U
#define HEAT_SENSOR_ACK_QUEUE_LENGTH          8U
#define HEAT_SENSOR_ACK_TASK_STACK_SIZE       3072U
#define HEAT_SENSOR_ACK_TASK_PRIORITY         3U
#define HEAT_SENSOR_ACK_RETRY_DELAY_MS        1000U
// 10 x 1 s matches the host's default 10 s ack timeout; a later ack is ignored.
#define HEAT_SENSOR_ACK_MAX_RETRIES           10U
// OTA download and self-test (common/http/ota_update.c): lowest priority, HTTP needs a large stack.
#define OTA_TASK_STACK_SIZE                   8192U
#define OTA_TASK_PRIORITY                     2U
