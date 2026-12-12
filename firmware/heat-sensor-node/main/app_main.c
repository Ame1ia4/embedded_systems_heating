#include "temp_sensor_task.h"
#include "heat_control.h"


#include <inttypes.h>
#include <stdint.h>
#include <stdlib.h>
#include <inttypes.h>
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdatomic.h>

#include "cJSON.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "mqtt_transport.h"
#include "sdkconfig.h"
#include "task_config.h"
#include "temp_sensor.h"

#if !CONFIG_NODE_ROLE_ROOM
#error "heat-sensor-node requires NODE_ROLE_ROOM"
#endif

#define MQTT_QOS 1
#define MQTT_JSON_MAX_LENGTH 128
#define MQTT_TOPIC_MAX_LENGTH 128

static const char *TAG = "heat_sensor_node";
static QueueHandle_t command_queue;
static QueueHandle_t sample_queue;
static atomic_uint setpoint_state;

typedef struct {
    int32_t threshold_centi_c;
    bool enabled;
} setpoint_t;

typedef struct {
    esp_err_t error;
    int32_t temperature_centi_c;
    uint64_t timestamp_ms;
    int32_t threshold_centi_c;
    bool enabled;
    bool buffered;
} telemetry_sample_t;

static bool parse_setpoint(const char *payload, size_t payload_length,
                           setpoint_t *out_setpoint)
{
    cJSON *json = cJSON_ParseWithLength(payload, payload_length);
    const cJSON *threshold = json == NULL ? NULL :
        cJSON_GetObjectItemCaseSensitive(json, "threshold");
    const cJSON *enabled = json == NULL ? NULL :
        cJSON_GetObjectItemCaseSensitive(json, "enabled");
    bool valid = cJSON_IsObject(json) && cJSON_IsNumber(threshold) &&
                 cJSON_IsBool(enabled);

    if (valid) {
        double centi_c = threshold->valuedouble * 100.0;
        valid = isfinite(centi_c) &&
                centi_c >= SETPOINT_MIN_CENTI_C &&
                centi_c <= SETPOINT_MAX_CENTI_C &&
                fabs(centi_c - round(centi_c)) <= 0.000001;
        if (valid) {
            out_setpoint->threshold_centi_c = (int32_t)round(centi_c);
            out_setpoint->enabled = cJSON_IsTrue(enabled);
        }
    }

    cJSON_Delete(json);
    return valid;
}

static bool is_own_setpoint_topic(const char *topic, size_t topic_length)
{
    char expected[MQTT_TOPIC_MAX_LENGTH];
    int length = snprintf(expected, sizeof(expected), "%s/room/%d/setpoint",
                          CONFIG_TEAM_NAME, CONFIG_SENSOR_ROOM_ID);
    return length > 0 && (size_t)length < sizeof(expected) &&
           (size_t)length == topic_length &&
           memcmp(topic, expected, topic_length) == 0;
}

static void mqtt_event_handler(void *handler_arg,
                               esp_mqtt_event_handle_t event)
{
    (void)handler_arg;
    if (event == NULL) {
        return;
    }

    if (event->event_id == MQTT_EVENT_CONNECTED) {
        char topic[MQTT_TOPIC_MAX_LENGTH];
        int length = snprintf(topic, sizeof(topic), "%s/room/%d/setpoint",
                              CONFIG_TEAM_NAME, CONFIG_SENSOR_ROOM_ID);
        if (length < 0 || (size_t)length >= sizeof(topic)) {
            ESP_LOGE(TAG, "Setpoint topic too long");
            return;
        }
        esp_err_t err = common_mqtt_subscribe(topic, MQTT_QOS);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Setpoint subscription failed: %s",
                     esp_err_to_name(err));
        }
    } else if (event->event_id == MQTT_EVENT_DATA) {
        if (event->topic == NULL || event->data == NULL ||
            event->topic_len <= 0 || event->data_len <= 0 ||
            event->data_len > MQTT_JSON_MAX_LENGTH ||
            event->current_data_offset != 0 ||
            event->data_len != event->total_data_len ||
            !is_own_setpoint_topic(event->topic,
                                   (size_t)event->topic_len)) {
            ESP_LOGW(TAG, "Ignoring incomplete or unexpected setpoint");
            return;
        }

        setpoint_t command = { 0 };
        if (!parse_setpoint(event->data, (size_t)event->data_len, &command)) {
            ESP_LOGW(TAG, "Ignoring invalid room setpoint");
            return;
        }
        if (xQueueSend(command_queue, &command, 0) != pdPASS) {
            ESP_LOGE(TAG, "Setpoint command queue is full");
        }
    }
}

static void setpoint_task(void *task_arg)
{
    (void)task_arg;
    for (;;) {
        setpoint_t command;
        if (xQueueReceive(command_queue, &command, portMAX_DELAY) == pdPASS) {
            uint32_t state = (uint32_t)command.threshold_centi_c << 1;
            if (command.enabled) {
                state |= 1U;
            }
            atomic_store_explicit(&setpoint_state, state,
                                  memory_order_relaxed);
            ESP_LOGI(TAG, "Applied setpoint %.2f C, enabled=%s",
                     command.threshold_centi_c / 100.0,
                     command.enabled ? "true" : "false");
        }
    }

    vTaskDelete(NULL);
}

static void sensor_sample_task(void *task_arg)
{
    (void)task_arg;
    TickType_t last_wake = xTaskGetTickCount();
    const TickType_t period =
        pdMS_TO_TICKS(HEAT_SENSOR_SAMPLE_PERIOD_MS);

    for (;;) {
        int raw = 0;
        float temperature_c = 0;
        telemetry_sample_t sample = { 0 };
        sample.error = temp_sensor_read(&raw);
        if (sample.error == ESP_OK) {
            sample.error = temp_sensor_raw_to_celsius(raw, &temperature_c);
        }
        if (sample.error == ESP_OK) {
            double centi_c = (double)temperature_c * 100.0;
            if (!isfinite(centi_c) || centi_c < INT32_MIN ||
                centi_c > INT32_MAX) {
                sample.error = ESP_ERR_INVALID_RESPONSE;
            } else {
                sample.temperature_centi_c = (int32_t)lround(centi_c);
                sample.timestamp_ms = (uint64_t)(esp_timer_get_time() / 1000);
                uint32_t state = atomic_load_explicit(
                    &setpoint_state, memory_order_relaxed);
                sample.threshold_centi_c = (int32_t)(state >> 1);
                sample.enabled = (state & 1U) != 0;
                sample.buffered = !common_mqtt_is_connected();
            }
        }

        if (xQueueOverwrite(sample_queue, &sample) != pdPASS) {
            ESP_LOGE(TAG, "Failed to queue sensor sample");
        }
        vTaskDelayUntil(&last_wake, period);
    }

    vTaskDelete(NULL);
}

static void mqtt_publish_task(void *task_arg)
{
    (void)task_arg;
    char topic[MQTT_TOPIC_MAX_LENGTH];
    int topic_length = snprintf(topic, sizeof(topic),
                                "%s/room/%d/telemetry",
                                CONFIG_TEAM_NAME, CONFIG_SENSOR_ROOM_ID);
    if (topic_length < 0 || (size_t)topic_length >= sizeof(topic)) {
        ESP_LOGE(TAG, "Telemetry topic too long");
        vTaskDelete(NULL);
    }

    for (;;) {
        while (!common_mqtt_is_connected()) {
            vTaskDelay(pdMS_TO_TICKS(MQTT_CONNECTION_POLL_PERIOD_MS));
        }

        telemetry_sample_t sample;
        if (xQueueReceive(sample_queue, &sample, portMAX_DELAY) != pdPASS) {
            continue;
        }
        if (sample.error != ESP_OK) {
            ESP_LOGE(TAG, "Temperature sample failed: %s",
                     esp_err_to_name(sample.error));
            continue;
        }

        char payload[MQTT_JSON_MAX_LENGTH];
        int64_t absolute_temp = sample.temperature_centi_c < 0
                                    ? -(int64_t)sample.temperature_centi_c
                                    : sample.temperature_centi_c;
        int payload_length = snprintf(
            payload, sizeof(payload),
            "{\"temp\":%s%" PRId64 ".%02" PRId64
            ",\"heater\":null,\"threshold\":%" PRId32 ".%02" PRId32
            ",\"enabled\":%s,\"ts\":%" PRIu64 ",\"buf\":%s}",
            sample.temperature_centi_c < 0 ? "-" : "",
            absolute_temp / 100,
            absolute_temp % 100,
            sample.threshold_centi_c / 100,
            sample.threshold_centi_c % 100,
            sample.enabled ? "true" : "false",
            sample.timestamp_ms,
            sample.buffered ? "true" : "false");
        if (payload_length < 0 || (size_t)payload_length >= sizeof(payload)) {
            ESP_LOGE(TAG, "Telemetry payload formatting failed");
            continue;
        }

        esp_err_t err = common_mqtt_publish(topic, payload, payload_length,
                                             0, false, NULL);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Telemetry publish failed: %s",
                     esp_err_to_name(err));
            sample.buffered = true;
            (void)xQueueSendToBack(sample_queue, &sample, 0);
        }
    }

    vTaskDelete(NULL);
}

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
        ESP_LOGI(TAG, "%.1f C, radiator %s", reading.celsius,
                 reading.heating_on ? "on" : "off");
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

static void log_error_counts_if_changed(uint32_t *last_read_errors, uint32_t *last_implausible)
{
    uint32_t read_errors = temp_sensor_task_read_error_count();
    uint32_t implausible = heat_control_implausible_count();
    if (read_errors != *last_read_errors || implausible != *last_implausible) {
        ESP_LOGW(TAG, "since boot: %" PRIu32 " read errors, %" PRIu32 " implausible readings",
                 read_errors, implausible);
        *last_read_errors = read_errors;
        *last_implausible = implausible;
    }
}

void app_main(void)
{
    ESP_ERROR_CHECK(temp_sensor_task_start());
    ESP_LOGI(TAG, "started");

    TickType_t last_wake = xTaskGetTickCount();
    uint32_t lowest_logged_stack_free = UINT32_MAX;
    uint32_t last_read_errors = 0;
    uint32_t last_implausible = 0;
    esp_err_t last_err = ESP_OK;
    while (1) {
        vTaskDelayUntil(&last_wake, pdMS_TO_TICKS(APP_MAIN_LOG_PERIOD_MS));
        log_latest_reading(&last_err);
        log_stack_if_new_low(&lowest_logged_stack_free);
        log_error_counts_if_changed(&last_read_errors, &last_implausible);
    ESP_ERROR_CHECK(temp_sensor_init());

    command_queue = xQueueCreate(HEAT_SENSOR_COMMAND_QUEUE_LENGTH,
                                 sizeof(setpoint_t));
    sample_queue = xQueueCreate(HEAT_SENSOR_SAMPLE_QUEUE_LENGTH,
                                sizeof(telemetry_sample_t));
    ESP_ERROR_CHECK(command_queue == NULL || sample_queue == NULL
                        ? ESP_ERR_NO_MEM
                        : ESP_OK);

    atomic_init(&setpoint_state, 2000U << 1);

    if (xTaskCreate(setpoint_task, "setpoint_control",
                    HEAT_SENSOR_CONTROL_TASK_STACK_SIZE, NULL,
                    HEAT_SENSOR_CONTROL_TASK_PRIORITY, NULL) != pdPASS ||
        xTaskCreate(sensor_sample_task, "sensor_sample",
                    HEAT_SENSOR_SAMPLE_TASK_STACK_SIZE, NULL,
                    HEAT_SENSOR_SAMPLE_TASK_PRIORITY, NULL) != pdPASS ||
        xTaskCreate(mqtt_publish_task, "mqtt_publish",
                    MQTT_PUBLISH_TASK_STACK_SIZE, NULL,
                    MQTT_PUBLISH_TASK_PRIORITY, NULL) != pdPASS) {
        ESP_LOGE(TAG, "Failed to create sensor tasks");
        abort();
    }

    ESP_ERROR_CHECK(common_mqtt_start(mqtt_event_handler, NULL));
}
