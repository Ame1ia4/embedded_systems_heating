#include "sensor_mqtt.h"

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "heat_control.h"
#include "heating_config.h"
#include "heating_protocol.h"
#include "mqtt_transport.h"
#include "sdkconfig.h"
#include "task_config.h"
#include "telemetry_publish.h"

typedef struct {
    uint32_t command_id;
    bool success;
} ack_request_t;

typedef struct {
    uint32_t command_id;
    int32_t threshold_centi_c;
} threshold_request_t;

static const char *TAG = "sensor_mqtt";
static QueueHandle_t threshold_queue;
static QueueHandle_t ack_queue;
static int threshold_subscription_id = -1;

// Written by the MQTT and ack tasks, read by app_main.
static _Atomic uint32_t acks_sent;
static _Atomic uint32_t ack_retries;
static _Atomic uint32_t acks_dropped;

static bool is_own_threshold_topic(const char *topic, size_t topic_length)
{
    char expected[HEATING_PROTOCOL_TOPIC_MAX_LEN];
    return heating_protocol_topic_set_threshold(expected, sizeof(expected),
                                                CONFIG_SENSOR_ROOM_ID) &&
           strlen(expected) == topic_length &&
           memcmp(topic, expected, topic_length) == 0;
}

static esp_err_t publish_ack(uint32_t command_id, bool success)
{
    char topic[HEATING_PROTOCOL_TOPIC_MAX_LEN];
    uint8_t payload[HEATING_PROTOCOL_ACK_LEN];
    if (!heating_protocol_topic_ack(topic, sizeof(topic)) ||
        !heating_protocol_encode_ack(payload, sizeof(payload), command_id,
                                     success)) {
        return ESP_ERR_INVALID_SIZE;
    }
    return common_mqtt_publish(topic, (const char *)payload,
                               (int)sizeof(payload), HEATING_PROTOCOL_QOS,
                               false, NULL);
}

static void queue_ack(uint32_t command_id, bool success)
{
    ack_request_t request = {
        .command_id = command_id,
        .success = success,
    };
    if (xQueueSend(ack_queue, &request, 0) != pdPASS) {
        atomic_fetch_add(&acks_dropped, 1);
    }
}

// Not connected, or the MQTT client could not take the message right now.
static bool ack_error_is_temporary(esp_err_t err)
{
    return err == ESP_ERR_INVALID_STATE || err == ESP_FAIL;
}

static void ack_publish_task(void *task_arg)
{
    (void)task_arg;
    for (;;) {
        ack_request_t request;
        if (xQueueReceive(ack_queue, &request, portMAX_DELAY) != pdPASS) {
            continue;
        }
        esp_err_t err = publish_ack(request.command_id, request.success);
        // Retry for about as long as the host waits, then drop the ack.
        for (uint32_t retry = 0U;
             ack_error_is_temporary(err) && retry < HEAT_SENSOR_ACK_MAX_RETRIES;
             retry++) {
            atomic_fetch_add(&ack_retries, 1);
            vTaskDelay(pdMS_TO_TICKS(HEAT_SENSOR_ACK_RETRY_DELAY_MS));
            err = publish_ack(request.command_id, request.success);
        }
        if (err == ESP_OK) {
            atomic_fetch_add(&acks_sent, 1);
        } else {
            atomic_fetch_add(&acks_dropped, 1);
        }
    }

    vTaskDelete(NULL);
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
            queue_ack(request.command_id, true);
        }
    }

    vTaskDelete(NULL);
}

static void subscribe_to_threshold(void)
{
    char topic[HEATING_PROTOCOL_TOPIC_MAX_LEN];
    if (!heating_protocol_topic_set_threshold(topic, sizeof(topic),
                                              CONFIG_SENSOR_ROOM_ID)) {
        ESP_LOGE(TAG, "Set_threshold topic too long");
        return;
    }
    threshold_subscription_id = -1;
    int message_id = -1;
    esp_err_t err = common_mqtt_subscribe(topic, HEATING_PROTOCOL_QOS,
                                          &message_id);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Set_threshold subscription failed: %s",
                 esp_err_to_name(err));
    } else {
        threshold_subscription_id = message_id;
    }
}

static void check_subscription_granted(const esp_mqtt_event_handle_t event)
{
    if (event->msg_id != threshold_subscription_id) {
        ESP_LOGW(TAG, "Unexpected set_threshold subscription response");
    } else if (event->data == NULL || event->data_len != 1 ||
               (uint8_t)event->data[0] != HEATING_PROTOCOL_QOS) {
        ESP_LOGE(TAG, "Broker did not grant set_threshold QoS %d",
                 HEATING_PROTOCOL_QOS);
    } else {
        ESP_LOGI(TAG, "set_threshold subscription granted QoS %d",
                 HEATING_PROTOCOL_QOS);
    }
}

static void handle_threshold_message(const esp_mqtt_event_handle_t event)
{
    if (event->topic == NULL || event->data == NULL ||
        event->topic_len <= 0 || event->data_len <= 0 ||
        event->current_data_offset != 0 ||
        event->data_len != event->total_data_len ||
        !is_own_threshold_topic(event->topic, (size_t)event->topic_len)) {
        ESP_LOGW(TAG, "Ignoring incomplete or unexpected set_threshold");
        return;
    }

    threshold_request_t request = { 0 };
    if (!heating_protocol_decode_set_threshold(
            (const uint8_t *)event->data, (size_t)event->data_len,
            &request.command_id, &request.threshold_centi_c)) {
        ESP_LOGW(TAG, "Ignoring invalid set_threshold request");
        return;
    }
    if (request.threshold_centi_c < SETPOINT_MIN_CENTI_C ||
        request.threshold_centi_c > SETPOINT_MAX_CENTI_C) {
        ESP_LOGW(TAG, "Rejecting out-of-range threshold request");
        queue_ack(request.command_id, false);
        return;
    }
    if (xQueueSend(threshold_queue, &request, 0) != pdPASS) {
        ESP_LOGE(TAG, "Set_threshold queue is full");
        queue_ack(request.command_id, false);
    }
}

static void mqtt_event_handler(void *handler_arg,
                               esp_mqtt_event_handle_t event)
{
    (void)handler_arg;
    if (event == NULL) {
        return;
    }

    switch (event->event_id) {
    case MQTT_EVENT_CONNECTED:
        subscribe_to_threshold();
        break;
    case MQTT_EVENT_DISCONNECTED:
        threshold_subscription_id = -1;
        break;
    case MQTT_EVENT_SUBSCRIBED:
        check_subscription_granted(event);
        break;
    case MQTT_EVENT_PUBLISHED:
        telemetry_publish_on_complete(event->msg_id, true);
        break;
    case MQTT_EVENT_DELETED:
        telemetry_publish_on_complete(event->msg_id, false);
        break;
    case MQTT_EVENT_DATA:
        handle_threshold_message(event);
        break;
    default:
        break;
    }
}

esp_err_t sensor_mqtt_init(void)
{
    threshold_queue = xQueueCreate(HEAT_SENSOR_THRESHOLD_QUEUE_LENGTH,
                                   sizeof(threshold_request_t));
    ack_queue = xQueueCreate(HEAT_SENSOR_ACK_QUEUE_LENGTH,
                             sizeof(ack_request_t));
    if (threshold_queue == NULL || ack_queue == NULL) {
        return ESP_ERR_NO_MEM;
    }
    if (xTaskCreate(threshold_task, "threshold_control",
                    HEAT_SENSOR_CONTROL_TASK_STACK_SIZE, NULL,
                    HEAT_SENSOR_CONTROL_TASK_PRIORITY, NULL) != pdPASS ||
        xTaskCreate(ack_publish_task, "mqtt_ack",
                    HEAT_SENSOR_ACK_TASK_STACK_SIZE, NULL,
                    HEAT_SENSOR_ACK_TASK_PRIORITY, NULL) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

void sensor_mqtt_get_stats(sensor_mqtt_stats_t *out_stats)
{
    if (out_stats == NULL) {
        return;
    }
    out_stats->acks_sent = atomic_load(&acks_sent);
    out_stats->ack_retries = atomic_load(&ack_retries);
    out_stats->acks_dropped = atomic_load(&acks_dropped);
}

esp_err_t sensor_mqtt_start(void)
{
    return common_mqtt_start(mqtt_event_handler, NULL);
}
