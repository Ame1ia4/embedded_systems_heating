#include "sensor_mqtt.h"

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "ack_sender.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "heat_control.h"
#include "heating_config.h"
#include "heating_protocol.h"
#include "mqtt_transport.h"
#include "ota_update.h"
#include "sdkconfig.h"
#include "task_config.h"
#include "telemetry_publish.h"

typedef enum {
    CONTROL_SET_THRESHOLD,
    CONTROL_SET_MODE,
} control_kind_t;

typedef struct {
    control_kind_t kind;
    uint32_t command_id;
    int32_t threshold_centi_c;  // CONTROL_SET_THRESHOLD only.
    bool enabled;               // CONTROL_SET_MODE only.
} control_request_t;

static const char *TAG = "sensor_mqtt";
static QueueHandle_t control_queue;
static int threshold_subscription_id = -1;
static int mode_subscription_id = -1;
static int ota_subscription_id = -1;

// Written by the MQTT task, read by app_main. Counted, not logged, because
// anyone on the broker can send these (see CLAUDE.md).
static _Atomic uint32_t messages_rejected;
static _Atomic uint32_t control_queue_full;
// Written by the control task, read by app_main; app_main logs the resulting state.
static _Atomic uint32_t thresholds_applied;
static _Atomic uint32_t modes_applied;

static bool topic_equals(const char *topic, size_t topic_length,
                         const char *expected)
{
    return strlen(expected) == topic_length &&
           memcmp(topic, expected, topic_length) == 0;
}

static bool is_own_threshold_topic(const char *topic, size_t topic_length)
{
    char expected[HEATING_PROTOCOL_TOPIC_MAX_LEN];
    return heating_protocol_topic_set_threshold(expected, sizeof(expected),
                                                CONFIG_SENSOR_ROOM_ID) &&
           topic_equals(topic, topic_length, expected);
}

static bool is_own_mode_topic(const char *topic, size_t topic_length)
{
    char expected[HEATING_PROTOCOL_TOPIC_MAX_LEN];
    return heating_protocol_topic_set_mode(expected, sizeof(expected),
                                           CONFIG_SENSOR_ROOM_ID) &&
           topic_equals(topic, topic_length, expected);
}

static bool is_own_ota_topic(const char *topic, size_t topic_length)
{
    char expected[HEATING_PROTOCOL_TOPIC_MAX_LEN];
    return heating_protocol_topic_ota(expected, sizeof(expected),
                                      CONFIG_SENSOR_ROOM_ID) &&
           topic_equals(topic, topic_length, expected);
}

static void control_task(void *task_arg)
{
    (void)task_arg;
    for (;;) {
        control_request_t request;
        if (xQueueReceive(control_queue, &request, portMAX_DELAY) != pdPASS) {
            continue;
        }
        if (request.kind == CONTROL_SET_THRESHOLD) {
            heat_control_set_setpoint_centi_c(request.threshold_centi_c);
            atomic_fetch_add(&thresholds_applied, 1);
        } else {
            heat_control_set_enabled(request.enabled);
            atomic_fetch_add(&modes_applied, 1);
        }
        ack_sender_queue(request.command_id, true);
    }

    vTaskDelete(NULL);
}

// Subscribes to topic and returns the message ID, or -1 on failure.
static int subscribe_topic(const char *topic, const char *name)
{
    int message_id = -1;
    esp_err_t err = common_mqtt_subscribe(topic, HEATING_PROTOCOL_QOS,
                                          &message_id);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "%s subscription failed: %s", name, esp_err_to_name(err));
        return -1;
    }
    return message_id;
}

static void subscribe_to_commands(void)
{
    char topic[HEATING_PROTOCOL_TOPIC_MAX_LEN];
    threshold_subscription_id = -1;
    mode_subscription_id = -1;
    ota_subscription_id = -1;
    if (heating_protocol_topic_set_threshold(topic, sizeof(topic),
                                             CONFIG_SENSOR_ROOM_ID)) {
        threshold_subscription_id = subscribe_topic(topic, "set_threshold");
    } else {
        ESP_LOGE(TAG, "set_threshold topic too long");
    }
    if (heating_protocol_topic_set_mode(topic, sizeof(topic),
                                        CONFIG_SENSOR_ROOM_ID)) {
        mode_subscription_id = subscribe_topic(topic, "set_mode");
    } else {
        ESP_LOGE(TAG, "set_mode topic too long");
    }
    if (heating_protocol_topic_ota(topic, sizeof(topic), CONFIG_SENSOR_ROOM_ID)) {
        ota_subscription_id = subscribe_topic(topic, "ota");
    } else {
        ESP_LOGE(TAG, "ota topic too long");
    }
}

static void check_subscription_granted(const esp_mqtt_event_handle_t event)
{
    const char *name;
    if (event->msg_id == threshold_subscription_id) {
        name = "set_threshold";
    } else if (event->msg_id == mode_subscription_id) {
        name = "set_mode";
    } else if (event->msg_id == ota_subscription_id) {
        name = "ota";
    } else {
        return;
    }
    if (event->data == NULL || event->data_len != 1 ||
        (uint8_t)event->data[0] != HEATING_PROTOCOL_QOS) {
        ESP_LOGE(TAG, "Broker did not grant %s QoS %d", name,
                 HEATING_PROTOCOL_QOS);
    }
}

static void queue_control(const control_request_t *request)
{
    if (xQueueSend(control_queue, request, 0) != pdPASS) {
        atomic_fetch_add(&control_queue_full, 1);
        ack_sender_queue(request->command_id, false);
    }
}

static void handle_threshold_message(const esp_mqtt_event_handle_t event)
{
    control_request_t request = { .kind = CONTROL_SET_THRESHOLD };
    if (!heating_protocol_decode_set_threshold(
            (const uint8_t *)event->data, (size_t)event->data_len,
            &request.command_id, &request.threshold_centi_c)) {
        atomic_fetch_add(&messages_rejected, 1);
        return;
    }
    if (request.threshold_centi_c < SETPOINT_MIN_CENTI_C ||
        request.threshold_centi_c > SETPOINT_MAX_CENTI_C) {
        atomic_fetch_add(&messages_rejected, 1);
        ack_sender_queue(request.command_id, false);
        return;
    }
    queue_control(&request);
}

static void handle_mode_message(const esp_mqtt_event_handle_t event)
{
    control_request_t request = { .kind = CONTROL_SET_MODE };
    if (!heating_protocol_decode_set_mode(
            (const uint8_t *)event->data, (size_t)event->data_len,
            &request.command_id, &request.enabled)) {
        atomic_fetch_add(&messages_rejected, 1);
        return;
    }
    queue_control(&request);
}

static void handle_ota_message(const esp_mqtt_event_handle_t event)
{
    if (!heating_protocol_decode_ota_check((const uint8_t *)event->data,
                                           (size_t)event->data_len)) {
        ESP_LOGW(TAG, "Ignoring invalid ota request");
        return;
    }
    if (!ota_update_request_check()) {
        ESP_LOGW(TAG, "OTA check already running; request ignored");
    }
}

static void handle_data(const esp_mqtt_event_handle_t event)
{
    if (event->topic == NULL || event->data == NULL ||
        event->topic_len <= 0 || event->data_len <= 0 ||
        event->current_data_offset != 0 ||
        event->data_len != event->total_data_len) {
        atomic_fetch_add(&messages_rejected, 1);
        return;
    }
    size_t topic_length = (size_t)event->topic_len;
    if (is_own_threshold_topic(event->topic, topic_length)) {
        handle_threshold_message(event);
    } else if (is_own_mode_topic(event->topic, topic_length)) {
        handle_mode_message(event);
    } else if (is_own_ota_topic(event->topic, topic_length)) {
        handle_ota_message(event);
    } else {
        atomic_fetch_add(&messages_rejected, 1);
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
        subscribe_to_commands();
        ota_update_request_version_publish();
        break;
    case MQTT_EVENT_DISCONNECTED:
        threshold_subscription_id = -1;
        mode_subscription_id = -1;
        ota_subscription_id = -1;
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
        handle_data(event);
        break;
    default:
        break;
    }
}

esp_err_t sensor_mqtt_init(void)
{
    esp_err_t err = ack_sender_init();
    if (err != ESP_OK) {
        return err;
    }
    control_queue = xQueueCreate(HEAT_SENSOR_CONTROL_QUEUE_LENGTH,
                                 sizeof(control_request_t));
    if (control_queue == NULL) {
        return ESP_ERR_NO_MEM;
    }
    if (xTaskCreate(control_task, "heat_control_cmd",
                    HEAT_SENSOR_CONTROL_TASK_STACK_SIZE, NULL,
                    HEAT_SENSOR_CONTROL_TASK_PRIORITY, NULL) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

esp_err_t sensor_mqtt_start(void)
{
    return common_mqtt_start(mqtt_event_handler, NULL);
}

void sensor_mqtt_get_stats(sensor_mqtt_stats_t *out_stats)
{
    if (out_stats == NULL) {
        return;
    }
    out_stats->messages_rejected = atomic_load(&messages_rejected);
    out_stats->control_queue_full = atomic_load(&control_queue_full);
    out_stats->thresholds_applied = atomic_load(&thresholds_applied);
    out_stats->modes_applied = atomic_load(&modes_applied);
}
