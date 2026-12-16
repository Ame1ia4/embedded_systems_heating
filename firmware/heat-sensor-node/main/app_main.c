#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "ack_sender.h"
#include "esp_attr.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "heat_control.h"
#include "load_test.h"
#include "mqtt_transport.h"
#include "ota_update.h"
#include "room_config.h"
#include "sdkconfig.h"
#include "sensor_mqtt.h"
#include "task_config.h"
#include "telemetry_buffer.h"
#include "telemetry_publish.h"
#include "temp_sensor_task.h"
#include "timing_probe.h"

#if !CONFIG_NODE_ROLE_ROOM
#error "heat-sensor-node requires NODE_ROLE_ROOM"
#endif

typedef struct {
    uint32_t read_errors;
    uint32_t implausible;
    uint32_t dropped_samples;
} sensor_counts_t;

typedef struct {
    bool has_setpoint;
    int32_t setpoint_centi_c;
    bool enabled;
} control_state_t;

// Every module's counters, as they were when last logged.
typedef struct {
    sensor_counts_t sensor;
    telemetry_publish_stats_t telemetry;
    ack_sender_stats_t acks;
    sensor_mqtt_stats_t commands;
    control_state_t control;
    common_mqtt_stats_t mqtt;
} node_stats_t;

static const char *TAG = "heat_sensor_node";

// Logs a sensor error when it starts or changes, and the recovery; how often
// errors happen is in the stats.
static void log_sensor_error_changes(esp_err_t *last_err)
// Marks the RTC counters below as initialised (RTC memory is random at power-on).
#define RESET_STATS_MAGIC 0x57445447U
#define US_PER_MS         1000U

// In RTC memory: survives every reset except power loss.
static RTC_NOINIT_ATTR uint32_t reset_stats_magic;
static RTC_NOINIT_ATTR uint32_t watchdog_resets;

static const char *reset_reason_name(esp_reset_reason_t reason)
{
    switch (reason) {
    case ESP_RST_POWERON:  return "power-on";
    case ESP_RST_SW:       return "software restart (OTA or esp_restart)";
    case ESP_RST_PANIC:    return "panic";
    case ESP_RST_INT_WDT:  return "interrupt watchdog";
    case ESP_RST_TASK_WDT: return "task watchdog";
    case ESP_RST_WDT:      return "other watchdog";
    case ESP_RST_BROWNOUT: return "brownout";
    default:               return "other";
    }
}

// Counts watchdog resets since power-on and reports why this boot happened.
static void report_reset_reason(void)
{
    esp_reset_reason_t reason = esp_reset_reason();
    if (reset_stats_magic != RESET_STATS_MAGIC || reason == ESP_RST_POWERON) {
        reset_stats_magic = RESET_STATS_MAGIC;
        watchdog_resets = 0;
    }
    if (reason == ESP_RST_TASK_WDT || reason == ESP_RST_INT_WDT ||
        reason == ESP_RST_WDT) {
        watchdog_resets++;
    }
    ESP_LOGI(TAG, "reset reason: %s; watchdog resets since power-on: %" PRIu32,
             reset_reason_name(reason), watchdog_resets);
}

// Reports the sensor loop's worst period only when it grows by a whole ms.
static void log_timing_if_changed(temp_sensor_timing_t *last_timing)
{
    temp_sensor_timing_t timing;
    temp_sensor_task_get_timing(&timing);
    if (timing.max_period_us / US_PER_MS == last_timing->max_period_us / US_PER_MS &&
        timing.late_periods == last_timing->late_periods) {
        return;
    }
    ESP_LOGI(TAG, "sensor loop since boot: worst period %" PRIu32 " ms (watchdog %d s), %"
             PRIu32 " late", timing.max_period_us / US_PER_MS,
             CONFIG_ESP_TASK_WDT_TIMEOUT_S, timing.late_periods);
    *last_timing = timing;
}

// Logs good readings every period, but an error only when it starts or changes;
// how often errors happen is reported by log_error_counts_if_changed().
static void log_latest_reading(esp_err_t *last_err)
{
    temp_reading_t reading;
    if (!temp_sensor_task_get_latest(&reading) || reading.err == *last_err) {
        return;
    }
    if (reading.err == ESP_OK) {
        ESP_LOGI(TAG, "sensor recovered");
    } else {
        ESP_LOGE(TAG, "sensor task error: %s, radiator off", esp_err_to_name(reading.err));
    }
    *last_err = reading.err;
}

static void log_stack_if_new_low(uint32_t *lowest_logged_stack_free)
{
    uint32_t stack_free = temp_sensor_task_stack_free_min();
    if (stack_free < *lowest_logged_stack_free) {
        ESP_LOGI(TAG, "temp_sensor stack free (min): %" PRIu32 " of %d bytes",
                 stack_free, TEMP_SENSOR_TASK_STACK_SIZE);
        *lowest_logged_stack_free = stack_free;
    }
}

static void log_sensor_counts_if_changed(sensor_counts_t *last_counts)
{
    sensor_counts_t counts = {
        .read_errors = temp_sensor_task_read_error_count(),
        .implausible = heat_control_implausible_count(),
        .dropped_samples = telemetry_buffer_dropped_count(),
    };
    if (memcmp(&counts, last_counts, sizeof(counts)) == 0) {
        return;
    }
    ESP_LOGW(TAG, "since boot: %" PRIu32 " read errors, %" PRIu32
             " implausible readings, %" PRIu32 " telemetry samples dropped",
             counts.read_errors, counts.implausible, counts.dropped_samples);
    *last_counts = counts;
}

static void log_telemetry_stats_if_changed(telemetry_publish_stats_t *last_stats)
{
    telemetry_publish_stats_t stats;
    telemetry_publish_get_stats(&stats);
    if (memcmp(&stats, last_stats, sizeof(stats)) == 0) {
        return;
    }
    ESP_LOGW(TAG, "telemetry since boot: %" PRIu32 " ack timeouts, %" PRIu32
             " publish results lost",
             stats.ack_timeouts, stats.completions_dropped);
    *last_stats = stats;
}

static void log_ack_stats_if_changed(ack_sender_stats_t *last_stats)
{
    ack_sender_stats_t stats;
    ack_sender_get_stats(&stats);
    if (memcmp(&stats, last_stats, sizeof(stats)) == 0) {
        return;
    }
    ESP_LOGI(TAG, "acks since boot: %" PRIu32 " sent, %" PRIu32
             " retries, %" PRIu32 " dropped",
             stats.acks_sent, stats.ack_retries, stats.acks_dropped);
    *last_stats = stats;
}

static void log_command_stats_if_changed(sensor_mqtt_stats_t *last_stats)
{
    sensor_mqtt_stats_t stats;
    sensor_mqtt_get_stats(&stats);
    if (memcmp(&stats, last_stats, sizeof(stats)) == 0) {
        return;
    }
    ESP_LOGI(TAG, "commands since boot: %" PRIu32 " thresholds applied, %" PRIu32
             " modes applied, %" PRIu32 " messages rejected, %" PRIu32
             " refused (control queue full)",
             stats.thresholds_applied, stats.modes_applied,
             stats.messages_rejected, stats.control_queue_full);
    *last_stats = stats;
}

// Logs the target and mode if they changed since the last stats tick, so
// commands sent in a loop give at most one line per STATS_LOG_PERIOD_MS.
static void log_control_state_if_changed(control_state_t *last_state)
{
    // Flag first, as its own statement (initializer order is unspecified):
    // once it reads true, the setpoint read after it is a real target.
    control_state_t state;
    state.has_setpoint = heat_control_has_setpoint();
    state.setpoint_centi_c = heat_control_get_setpoint_centi_c();
    state.enabled = heat_control_is_enabled();
    if (state.has_setpoint == last_state->has_setpoint &&
        state.setpoint_centi_c == last_state->setpoint_centi_c &&
        state.enabled == last_state->enabled) {
        return;
    }
    const char *mode = state.enabled ? "on" : "off";
    if (state.has_setpoint) {
        // Integer formatting avoids float printf stack; setpoints are always positive.
        ESP_LOGI(TAG, "target %" PRId32 ".%02" PRId32 " C, heat control %s",
                 state.setpoint_centi_c / 100, state.setpoint_centi_c % 100, mode);
    } else {
        ESP_LOGI(TAG, "no target yet, heat control %s", mode);
    }
    *last_state = state;
}

// Each line is logged only if its counters changed since it was last logged.
static void log_stats_if_changed(node_stats_t *last_stats)
{
    log_sensor_counts_if_changed(&last_stats->sensor);
    log_telemetry_stats_if_changed(&last_stats->telemetry);
    log_ack_stats_if_changed(&last_stats->acks);
    log_command_stats_if_changed(&last_stats->commands);
    log_control_state_if_changed(&last_stats->control);
    common_mqtt_log_stats_if_changed(&last_stats->mqtt);
// Post-update self-test, on top of the MQTT check in ota_update: one valid reading.
static bool sensor_self_test(void)
{
    temp_reading_t reading;
    return temp_sensor_task_get_latest(&reading) &&
           heat_control_reading_is_valid(&reading);
}

static esp_err_t start_ota(void)
{
    const ota_update_config_t config = {
        .room_id = room_config_get_id(),
        .self_test = sensor_self_test,
        .task_stack_size = OTA_TASK_STACK_SIZE,
        .task_priority = OTA_TASK_PRIORITY,
    };
    return ota_update_start(&config);
}

void app_main(void)
{
    report_reset_reason();

    // The buffer queue must exist before the sensor task submits to it.
    esp_err_t mqtt_err = telemetry_buffer_init();

    ESP_ERROR_CHECK(timing_probe_init());
    // Control starts before any other MQTT-side setup so that failure there cannot stop heating.
    ESP_ERROR_CHECK(temp_sensor_task_start());

    // Without a room ID the board has no topics: it reads but never gets a target.
    esp_err_t room_err = room_config_load();
    if (room_err != ESP_OK) {
        ESP_LOGE(TAG, "no room ID in room_cfg (provision this board, see README): %s",
                 esp_err_to_name(room_err));
        mqtt_err = room_err;
    } else {
        ESP_LOGI(TAG, "room %d", room_config_get_id());
    }

    if (mqtt_err == ESP_OK) {
        mqtt_err = telemetry_publish_init();
    }
    if (mqtt_err == ESP_OK) {
        mqtt_err = sensor_mqtt_init();
    }
    // OTA failing to start must not stop MQTT or heating.
    bool ota_started = false;
    if (mqtt_err == ESP_OK) {
        esp_err_t ota_err = start_ota();
        ota_started = (ota_err == ESP_OK);
        if (!ota_started) {
            ESP_LOGE(TAG, "OTA disabled: %s", esp_err_to_name(ota_err));
        }
    }
    if (!ota_started) {
        ota_update_warn_if_unconfirmed();
    }
    // The MQTT event handler uses the queues above, so start MQTT only if they all exist.
    if (mqtt_err == ESP_OK) {
        mqtt_err = sensor_mqtt_start();
    }
    if (mqtt_err != ESP_OK) {
        ESP_LOGE(TAG, "MQTT disabled; local heating remains active: %s",
                 esp_err_to_name(mqtt_err));
    }

    ESP_LOGI(TAG, "started");
    TickType_t last_wake = xTaskGetTickCount();
    TickType_t last_stats_log = last_wake;
    uint32_t lowest_logged_stack_free = UINT32_MAX;
    esp_err_t last_err = ESP_OK;
    node_stats_t last_stats;
    memset(&last_stats, 0, sizeof(last_stats));
    common_mqtt_stats_t last_mqtt_stats = { 0 };
    ack_sender_stats_t last_ack_stats = { 0 };
    temp_sensor_timing_t last_timing = { 0 };
    for (;;) {
        vTaskDelayUntil(&last_wake, pdMS_TO_TICKS(APP_MAIN_LOG_PERIOD_MS));
        timing_probe_log();
        load_test_tick();
        log_sensor_error_changes(&last_err);
        log_stack_if_new_low(&lowest_logged_stack_free);
        // Counters can change every second, so they are summarised less often.
        if ((TickType_t)(last_wake - last_stats_log) >= pdMS_TO_TICKS(STATS_LOG_PERIOD_MS)) {
            last_stats_log = last_wake;
            log_stats_if_changed(&last_stats);
        }
    }
}
