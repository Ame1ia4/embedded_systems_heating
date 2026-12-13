#include "temp_sensor_task.h"
#include "heat_control.h"


#include <inttypes.h>
#include <stdint.h>
#include <stdlib.h>
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "esp_err.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "heating_protocol.h"
#include "mqtt_transport.h"
#include "sdkconfig.h"
#include "task_config.h"
#include "../../common/task_config.h"

#if !CONFIG_NODE_ROLE_ROOM
#error "heat-sensor-node requires NODE_ROLE_ROOM"
#endif

#define MQTT_QOS 1
#define MQTT_TOPIC_MAX_LENGTH 128

static const char *TAG = "heat_sensor_node";
static QueueHandle_t threshold_queue;
static QueueHandle_t sample_queue;

typedef struct {
    uint32_t command_id;
    int32_t threshold_centi_c;
} threshold_request_t;

static bool parse_threshold_request(const uint8_t *payload,
                                    size_t payload_length,
                                    threshold_request_t *out_request)
{
    return heating_protocol_decode_set_threshold(
               payload, payload_length, &out_request->command_id,
               &out_request->threshold_centi_c) &&
           out_request->threshold_centi_c >= SETPOINT_MIN_CENTI_C &&
           out_request->threshold_centi_c <= SETPOINT_MAX_CENTI_C;
}

static bool is_own_threshold_topic(const char *topic, size_t topic_length)
{
    char expected[MQTT_TOPIC_MAX_LENGTH];
    int length = snprintf(expected, sizeof(expected),
                          "%s/room/%d/set_threshold",
                          CONFIG_TEAM_NAME, CONFIG_SENSOR_ROOM_ID);
    return length > 0 && (size_t)length < sizeof(expected) &&
           (size_t)length == topic_length &&
           memcmp(topic, expected, topic_length) == 0;
}

static esp_err_t publish_ack(uint32_t command_id, bool success)
{
    char topic[MQTT_TOPIC_MAX_LENGTH];
    uint8_t payload[HEATING_PROTOCOL_ACK_LEN];
    int topic_length = snprintf(topic, sizeof(topic), "%s/ack",
                                CONFIG_TEAM_NAME);
    if (topic_length < 0 || (size_t)topic_length >= sizeof(topic) ||
        !heating_protocol_encode_ack(payload, sizeof(payload), command_id,
                                     success)) {
        return ESP_ERR_INVALID_SIZE;
    }
    return common_mqtt_publish(topic, (const char *)payload,
                               (int)sizeof(payload), MQTT_QOS, false, NULL);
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
        int length = snprintf(topic, sizeof(topic),
                              "%s/room/%d/set_threshold",
                              CONFIG_TEAM_NAME, CONFIG_SENSOR_ROOM_ID);
        if (length < 0 || (size_t)length >= sizeof(topic)) {
            ESP_LOGE(TAG, "Set_threshold topic too long");
            return;
        }
        esp_err_t err = common_mqtt_subscribe(topic, MQTT_QOS);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Set_threshold subscription failed: %s",
                     esp_err_to_name(err));
        }
    } else if (event->event_id == MQTT_EVENT_DATA) {
        if (event->topic == NULL || event->data == NULL ||
            event->topic_len <= 0 || event->data_len <= 0 ||
            event->current_data_offset != 0 ||
            event->data_len != event->total_data_len ||
            !is_own_threshold_topic(event->topic,
                                    (size_t)event->topic_len)) {
            ESP_LOGW(TAG, "Ignoring incomplete or unexpected set_threshold");
            return;
        }

        threshold_request_t request = { 0 };
        if (!parse_threshold_request((const uint8_t *)event->data,
                                     (size_t)event->data_len,
                                     &request)) {
            ESP_LOGW(TAG, "Ignoring invalid set_threshold request");
            return;
        }
        if (xQueueSend(threshold_queue, &request, 0) != pdPASS) {
            ESP_LOGE(TAG, "Set_threshold queue is full");
            esp_err_t err = publish_ack(request.command_id, false);
            if (err != ESP_OK) {
                ESP_LOGE(TAG, "Error ack publish failed: %s",
                         esp_err_to_name(err));
            }
        }
    }
}

static void threshold_task(void *task_arg)
{
    (void)task_arg;
    for (;;) {
        threshold_request_t request;
        if (xQueueReceive(threshold_queue, &request, portMAX_DELAY) == pdPASS) {
            heat_control_set_setpoint_centi_c(request.threshold_centi_c);
            ESP_LOGI(TAG, "Applied threshold %.2f C",
                     request.threshold_centi_c / 100.0);
            esp_err_t err = publish_ack(request.command_id, true);
            if (err != ESP_OK) {
                ESP_LOGE(TAG, "Success ack publish failed: %s",
                         esp_err_to_name(err));
            }
        }
    }

    vTaskDelete(NULL);
}

static esp_err_t publish_telemetry(const temp_reading_t *reading)
{
    double centi_c = (double)reading->celsius * 100.0;
    if (reading->err != ESP_OK || !isfinite(centi_c) ||
        centi_c < INT32_MIN || centi_c > INT32_MAX) {
        return ESP_ERR_INVALID_ARG;
    }

    int32_t temperature_centi_c = (int32_t)lround(centi_c);
    char topic[MQTT_TOPIC_MAX_LENGTH];
    int topic_length = snprintf(topic, sizeof(topic), "%s/room/%d/telemetry",
                                CONFIG_TEAM_NAME, CONFIG_SENSOR_ROOM_ID);
    if (topic_length < 0 || (size_t)topic_length >= sizeof(topic)) {
        return ESP_ERR_INVALID_SIZE;
    }

    uint8_t payload[HEATING_PROTOCOL_TELEMETRY_LEN];
    if (!heating_protocol_encode_telemetry(
            payload, sizeof(payload), (uint8_t)CONFIG_SENSOR_ROOM_ID,
            temperature_centi_c)) {
        return ESP_ERR_INVALID_SIZE;
    }

    return common_mqtt_publish(topic, (const char *)payload,
                               (int)sizeof(payload), 0, false, NULL);
}

static void mqtt_publish_task(void *task_arg)
{
    (void)task_arg;
    for (;;) {
        temp_reading_t reading;
        BaseType_t received = xQueueReceive(
            sample_queue, &reading,
            pdMS_TO_TICKS(MQTT_CONNECTION_POLL_PERIOD_MS));
        if (received == pdPASS && reading.err != ESP_OK) {
            ESP_LOGE(TAG, "Temperature sample failed: %s",
                     esp_err_to_name(reading.err));
        }

        if (received != pdPASS || !common_mqtt_is_connected() ||
            reading.err != ESP_OK) {
            continue;
        }

        esp_err_t err = publish_telemetry(&reading);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Telemetry publish failed: %s",
                     esp_err_to_name(err));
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

static void log_error_counts_if_changed(uint32_t *last_read_errors,
                                        uint32_t *last_implausible,
                                        uint32_t *last_output_queue_errors)
{
    uint32_t read_errors = temp_sensor_task_read_error_count();
    uint32_t implausible = heat_control_implausible_count();
    uint32_t queue_errors = temp_sensor_task_output_queue_error_count();
    if (read_errors != *last_read_errors || implausible != *last_implausible ||
        queue_errors != *last_output_queue_errors) {
        ESP_LOGW(TAG, "since boot: %" PRIu32 " read errors, %" PRIu32
                 " implausible readings, %" PRIu32 " output queue errors",
                 read_errors, implausible, queue_errors);
        *last_read_errors = read_errors;
        *last_implausible = implausible;
        *last_output_queue_errors = queue_errors;
    }
}

void app_main(void)
{
    threshold_queue = xQueueCreate(HEAT_SENSOR_THRESHOLD_QUEUE_LENGTH,
                                   sizeof(threshold_request_t));
    sample_queue = xQueueCreate(HEAT_SENSOR_SAMPLE_QUEUE_LENGTH,
                                sizeof(temp_reading_t));
    ESP_ERROR_CHECK(threshold_queue == NULL || sample_queue == NULL
                        ? ESP_ERR_NO_MEM
                        : ESP_OK);

    if (xTaskCreate(threshold_task, "threshold_control",
                    HEAT_SENSOR_CONTROL_TASK_STACK_SIZE, NULL,
                    HEAT_SENSOR_CONTROL_TASK_PRIORITY, NULL) != pdPASS ||
        xTaskCreate(mqtt_publish_task, "mqtt_publish",
                    MQTT_PUBLISH_TASK_STACK_SIZE, NULL,
                    MQTT_PUBLISH_TASK_PRIORITY, NULL) != pdPASS) {
        ESP_LOGE(TAG, "Failed to create MQTT tasks");
        abort();
    }

    ESP_ERROR_CHECK(temp_sensor_task_start(sample_queue));

    esp_err_t mqtt_err = common_mqtt_start(mqtt_event_handler, NULL);
    if (mqtt_err != ESP_OK) {
        ESP_LOGE(TAG, "MQTT startup failed; local heating remains active: %s",
                 esp_err_to_name(mqtt_err));
    }

    ESP_LOGI(TAG, "started");
    TickType_t last_wake = xTaskGetTickCount();
    uint32_t lowest_logged_stack_free = UINT32_MAX;
    uint32_t last_read_errors = 0;
    uint32_t last_implausible = 0;
    uint32_t last_output_queue_errors = 0;
    esp_err_t last_err = ESP_OK;
    for (;;) {
        vTaskDelayUntil(&last_wake, pdMS_TO_TICKS(APP_MAIN_LOG_PERIOD_MS));
        log_latest_reading(&last_err);
        log_stack_if_new_low(&lowest_logged_stack_free);
        log_error_counts_if_changed(&last_read_errors, &last_implausible,
                                    &last_output_queue_errors);
    }
}
