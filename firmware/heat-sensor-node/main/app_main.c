#include "temp_sensor_task.h"
#include "heat_control.h"


#include <inttypes.h>
#include <stdint.h>
#include <stdlib.h>
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdatomic.h>
#include <string.h>

#include "cJSON.h"
#include "esp_err.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "mqtt_transport.h"
#include "sdkconfig.h"
#include "task_config.h"
#include "../../common/task_config.h"

#if !CONFIG_NODE_ROLE_ROOM
#error "heat-sensor-node requires NODE_ROLE_ROOM"
#endif

#define MQTT_QOS 1
#define MQTT_JSON_MAX_LENGTH 256
#define MQTT_TOPIC_MAX_LENGTH 128
#define REQUEST_ID_MAX_LENGTH 36U

static const char *TAG = "heat_sensor_node";
static QueueHandle_t threshold_queue;
static QueueHandle_t sample_queue;

typedef struct {
    int32_t threshold_centi_c;
    char request_id[REQUEST_ID_MAX_LENGTH + 1U];
} threshold_request_t;

static bool request_id_is_valid(const char *request_id)
{
    if (request_id == NULL || request_id[0] == '\0') {
        return false;
    }

    size_t length = 0;
    for (const char *character = request_id; *character != '\0'; character++) {
        bool allowed = (*character >= 'a' && *character <= 'z') ||
                       (*character >= 'A' && *character <= 'Z') ||
                       (*character >= '0' && *character <= '9') ||
                       *character == '-' || *character == '_';
        if (!allowed || ++length > REQUEST_ID_MAX_LENGTH) {
            return false;
        }
    }
    return true;
}

static bool parse_threshold_request(const char *payload, size_t payload_length,
                                    threshold_request_t *out_request)
{
    cJSON *json = cJSON_ParseWithLength(payload, payload_length);
    const cJSON *type = json == NULL ? NULL :
        cJSON_GetObjectItemCaseSensitive(json, "type");
    const cJSON *room_id = json == NULL ? NULL :
        cJSON_GetObjectItemCaseSensitive(json, "room_id");
    const cJSON *value = json == NULL ? NULL :
        cJSON_GetObjectItemCaseSensitive(json, "value");
    const cJSON *request_id = json == NULL ? NULL :
        cJSON_GetObjectItemCaseSensitive(json, "request_id");
    bool valid = cJSON_IsObject(json) && cJSON_IsString(type) &&
                 strcmp(type->valuestring, "set_threshold") == 0 &&
                 cJSON_IsNumber(room_id) &&
                 room_id->valuedouble == CONFIG_SENSOR_ROOM_ID &&
                 cJSON_IsNumber(value) && isfinite(value->valuedouble) &&
                 cJSON_IsString(request_id) &&
                 request_id_is_valid(request_id->valuestring);

    if (valid) {
        double centi_c = value->valuedouble * 100.0;
        valid = isfinite(centi_c) &&
                centi_c >= SETPOINT_MIN_CENTI_C &&
                centi_c <= SETPOINT_MAX_CENTI_C &&
                fabs(centi_c - round(centi_c)) <= 0.000001;
        if (valid) {
            out_request->threshold_centi_c = (int32_t)round(centi_c);
            memcpy(out_request->request_id, request_id->valuestring,
                   strlen(request_id->valuestring) + 1);
        }
    }

    cJSON_Delete(json);
    return valid;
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

static esp_err_t publish_ack(const char *request_id, const char *status)
{
    char topic[MQTT_TOPIC_MAX_LENGTH];
    char payload[128];
    int topic_length = snprintf(topic, sizeof(topic), "%s/ack",
                                CONFIG_TEAM_NAME);
    int payload_length =
        snprintf(payload, sizeof(payload),
                 "{\"type\":\"ack\",\"request_id\":\"%s\",\"status\":\"%s\"}",
                 request_id, status);
    if (topic_length < 0 || (size_t)topic_length >= sizeof(topic) ||
        payload_length < 0 || (size_t)payload_length >= sizeof(payload)) {
        return ESP_ERR_INVALID_SIZE;
    }
    return common_mqtt_publish(topic, payload, payload_length, MQTT_QOS,
                               false, NULL);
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
            event->data_len > MQTT_JSON_MAX_LENGTH ||
            event->current_data_offset != 0 ||
            event->data_len != event->total_data_len ||
            !is_own_threshold_topic(event->topic,
                                    (size_t)event->topic_len)) {
            ESP_LOGW(TAG, "Ignoring incomplete or unexpected set_threshold");
            return;
        }

        threshold_request_t request = { 0 };
        if (!parse_threshold_request(event->data, (size_t)event->data_len,
                                     &request)) {
            ESP_LOGW(TAG, "Ignoring invalid set_threshold request");
            return;
        }
        if (xQueueSend(threshold_queue, &request, 0) != pdPASS) {
            ESP_LOGE(TAG, "Set_threshold queue is full");
            esp_err_t err = publish_ack(request.request_id, "error");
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
            esp_err_t err = publish_ack(request.request_id, "success");
            if (err != ESP_OK) {
                ESP_LOGE(TAG, "Success ack publish failed: %s",
                         esp_err_to_name(err));
            }
        }
    }

    vTaskDelete(NULL);
}

static esp_err_t publish_telemetry(const temp_reading_t *reading, bool buffered)
{
    double centi_c = (double)reading->celsius * 100.0;
    bool valid_temperature = reading->err == ESP_OK && isfinite(centi_c) &&
                             centi_c >= INT32_MIN && centi_c <= INT32_MAX;

    int32_t temperature_centi_c = 0;
    if (valid_temperature) {
        temperature_centi_c = (int32_t)lround(centi_c);
    }
    int64_t absolute_temp = temperature_centi_c < 0
                                ? -(int64_t)temperature_centi_c
                                : temperature_centi_c;
    char topic[MQTT_TOPIC_MAX_LENGTH];
    int topic_length = snprintf(topic, sizeof(topic), "%s/room/%d/telemetry",
                                CONFIG_TEAM_NAME, CONFIG_SENSOR_ROOM_ID);
    if (topic_length < 0 || (size_t)topic_length >= sizeof(topic)) {
        return ESP_ERR_INVALID_SIZE;
    }

    char payload[MQTT_JSON_MAX_LENGTH];
    char temperature[32];
    if (valid_temperature) {
        int temperature_length =
            snprintf(temperature, sizeof(temperature),
                     "%s%" PRId64 ".%02" PRId64,
                     temperature_centi_c < 0 ? "-" : "",
                     absolute_temp / 100, absolute_temp % 100);
        if (temperature_length < 0 ||
            (size_t)temperature_length >= sizeof(temperature)) {
            return ESP_ERR_INVALID_SIZE;
        }
    } else {
        memcpy(temperature, "null", sizeof("null"));
    }

    int payload_length = snprintf(
        payload, sizeof(payload),
        "{\"type\":\"telemetry\",\"room_id\":%d,\"temperature\":%s"
        ",\"heating\":%s,\"sensor_status\":\"%s\",\"ts\":%" PRIu64
        ",\"buf\":%s}",
        CONFIG_SENSOR_ROOM_ID,
        temperature,
        reading->heating_on ? "true" : "false",
        valid_temperature ? "online" : "offline",
        (uint64_t)reading->tick * portTICK_PERIOD_MS,
        buffered ? "true" : "false");
    if (payload_length < 0 || (size_t)payload_length >= sizeof(payload)) {
        return ESP_ERR_INVALID_SIZE;
    }

    return common_mqtt_publish(topic, payload, payload_length, 0, false, NULL);
}

static void mqtt_publish_task(void *task_arg)
{
    (void)task_arg;
    bool has_buffered_sample = false;
    temp_reading_t buffered_sample = { 0 };

    for (;;) {
        temp_reading_t reading;
        BaseType_t received = xQueueReceive(
            sample_queue, &reading,
            pdMS_TO_TICKS(MQTT_CONNECTION_POLL_PERIOD_MS));
        if (received == pdPASS && reading.err != ESP_OK) {
            ESP_LOGE(TAG, "Temperature sample failed: %s",
                     esp_err_to_name(reading.err));
        }

        if (!common_mqtt_is_connected()) {
            if (received == pdPASS) {
                buffered_sample = reading;
                has_buffered_sample = true;
            }
            continue;
        }

        if (has_buffered_sample) {
            esp_err_t err = publish_telemetry(&buffered_sample, true);
            if (err == ESP_OK) {
                has_buffered_sample = false;
            } else {
                ESP_LOGE(TAG, "Buffered telemetry publish failed: %s",
                         esp_err_to_name(err));
            }
        }

        if (received == pdPASS) {
            esp_err_t err = publish_telemetry(&reading, false);
            if (err != ESP_OK) {
                ESP_LOGE(TAG, "Telemetry publish failed: %s",
                         esp_err_to_name(err));
                buffered_sample = reading;
                has_buffered_sample = true;
            } else {
                has_buffered_sample = false;
            }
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
