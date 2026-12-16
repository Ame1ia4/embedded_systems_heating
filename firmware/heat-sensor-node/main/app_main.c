#include <inttypes.h>
#include <stdint.h>
#include <string.h>

#include "ack_sender.h"
#include "esp_err.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "heat_control.h"
#include "load_test.h"
#include "mqtt_transport.h"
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
#if CONFIG_SENSOR_ROOM_ID == 0
#error "SENSOR_ROOM_ID is unset: build with an sdkconfig.defaults.room_<n> overlay"
#endif

static const char *TAG = "heat_sensor_node";

// Logs good readings every period, but an error only when it starts or changes;
// how often errors happen is reported by log_error_counts_if_changed().
static void log_latest_reading(esp_err_t *last_err)
{
    temp_reading_t reading;
    if (!temp_sensor_task_get_latest(&reading)) {
        return;
    }
    if (reading.err == ESP_OK) {
        if (*last_err != ESP_OK) {
            ESP_LOGI(TAG, "sensor recovered");
        }
        const char *radiator = reading.heating_on ? "on" : "off";
        if (!heat_control_is_enabled()) {
            radiator = "off (control off)";
        } else if (!heat_control_has_setpoint()) {
            radiator = "off (no target yet)";
        }
        ESP_LOGI(TAG, "%.1f C, radiator %s", reading.celsius, radiator);
    } else if (reading.err != *last_err) {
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

static void log_error_counts_if_changed(uint32_t *last_read_errors,
                                        uint32_t *last_implausible,
                                        uint32_t *last_dropped_samples)
{
    uint32_t read_errors = temp_sensor_task_read_error_count();
    uint32_t implausible = heat_control_implausible_count();
    uint32_t dropped_samples = telemetry_buffer_dropped_count();
    if (read_errors != *last_read_errors || implausible != *last_implausible ||
        dropped_samples != *last_dropped_samples) {
        ESP_LOGW(TAG, "since boot: %" PRIu32 " read errors, %" PRIu32
                 " implausible readings, %" PRIu32
                 " telemetry samples dropped",
                 read_errors, implausible, dropped_samples);
        *last_read_errors = read_errors;
        *last_implausible = implausible;
        *last_dropped_samples = dropped_samples;
    }
}

static void log_mqtt_stats_if_changed(common_mqtt_stats_t *last_stats)
{
    common_mqtt_stats_t stats;
    common_mqtt_get_stats(&stats);
    if (memcmp(&stats, last_stats, sizeof(stats)) == 0) {
        return;
    }
    ESP_LOGI(TAG, "mqtt since boot: wifi disconnects %" PRIu32
             ", wifi reconnect failures %" PRIu32 ", connects %" PRIu32
             ", disconnects %" PRIu32 ", errors %" PRIu32
             ", publishes %" PRIu32 " (%" PRIu32 " failed)"
             ", subscribes %" PRIu32 " (%" PRIu32 " failed)"
             ", wifi retries scheduled %" PRIu32,
             stats.wifi_disconnects, stats.wifi_reconnect_failures,
             stats.mqtt_connects, stats.mqtt_disconnects, stats.mqtt_errors,
             stats.publish_attempts, stats.publish_failures,
             stats.subscribe_attempts, stats.subscribe_failures,
             stats.wifi_retries_scheduled);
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

void app_main(void)
{
    // The buffer queue must exist before the sensor task submits to it.
    esp_err_t mqtt_err = telemetry_buffer_init();

    ESP_ERROR_CHECK(timing_probe_init());
    // Control starts before any other MQTT-side setup so that failure there cannot stop heating.
    ESP_ERROR_CHECK(temp_sensor_task_start());

    if (mqtt_err == ESP_OK) {
        mqtt_err = telemetry_publish_init();
    }
    if (mqtt_err == ESP_OK) {
        mqtt_err = sensor_mqtt_init();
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
    uint32_t lowest_logged_stack_free = UINT32_MAX;
    uint32_t last_read_errors = 0;
    uint32_t last_implausible = 0;
    uint32_t last_dropped_samples = 0;
    esp_err_t last_err = ESP_OK;
    common_mqtt_stats_t last_mqtt_stats = { 0 };
    ack_sender_stats_t last_ack_stats = { 0 };
    for (;;) {
        vTaskDelayUntil(&last_wake, pdMS_TO_TICKS(APP_MAIN_LOG_PERIOD_MS));
        timing_probe_log();
        load_test_tick();
        log_latest_reading(&last_err);
        log_stack_if_new_low(&lowest_logged_stack_free);
        log_error_counts_if_changed(&last_read_errors, &last_implausible,
                                    &last_dropped_samples);
        log_mqtt_stats_if_changed(&last_mqtt_stats);
        log_ack_stats_if_changed(&last_ack_stats);
    }
}
