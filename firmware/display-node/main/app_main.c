#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#include "esp_err.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "esp_timer.h"
#include "heating_protocol.h"
#include "mqtt_transport.h"
#include "sdkconfig.h"
#include "task_config.h"

#include "button.h"
#include "display.h"
#include "input.h"
#include "lcd.h"
#include "rooms.h"

#if !CONFIG_NODE_ROLE_CENTRAL
#error "display-node requires NODE_ROLE_CENTRAL"
#endif

#define MQTT_QOS 1
#define MQTT_TOPIC_MAX_LENGTH 128

static const char *TAG = "display_node";

static input_task_args_t input_args;

typedef struct {
    bool stale;
    int64_t last_seen_ms;
} room_state_t;

static room_state_t rooms[ROOM_COUNT];
static portMUX_TYPE rooms_mux = portMUX_INITIALIZER_UNLOCKED;
static int telemetry_subscription_id = -1;
static int status_subscription_id = -1;

static bool is_node_status_topic(const char *topic, size_t topic_length)
{
    char prefix[MQTT_TOPIC_MAX_LENGTH];
    static const char suffix[] = "/status";
    int prefix_length = snprintf(prefix, sizeof(prefix), "%s/node/",
                                 CONFIG_TEAM_NAME);
    if (prefix_length < 0 || (size_t)prefix_length >= sizeof(prefix) ||
        topic_length != (size_t)prefix_length + 12U + sizeof(suffix) - 1U ||
        memcmp(topic, prefix, (size_t)prefix_length) != 0 ||
        memcmp(topic + prefix_length + 12U, suffix,
               sizeof(suffix) - 1U) != 0) {
        return false;
    }

    for (size_t i = 0; i < 12U; ++i) {
        char value = topic[prefix_length + i];
        if (!((value >= '0' && value <= '9') ||
              (value >= 'a' && value <= 'f'))) {
            return false;
        }
    }
    return true;
}

static bool subscription_granted_qos_one(
    const esp_mqtt_event_handle_t event)
{
    return event->data != NULL && event->data_len == 1 &&
           (uint8_t)event->data[0] == MQTT_QOS;
}

static bool topic_room_id(const char *topic, size_t topic_length,
                          int *out_room_id)
{
    char expected[MQTT_TOPIC_MAX_LENGTH];
    for (int room_id = FIRST_ROOM; room_id < FIRST_ROOM + ROOM_COUNT;
         room_id++) {
        int length = snprintf(expected, sizeof(expected),
                              "%s/room/%d/telemetry",
                              CONFIG_TEAM_NAME, room_id);
        if (length > 0 && (size_t)length == topic_length &&
            (size_t)length < sizeof(expected) &&
            memcmp(topic, expected, topic_length) == 0) {
            *out_room_id = room_id;
            return true;
        }
    }
    return false;
}

static void handle_telemetry(const esp_mqtt_event_handle_t event)
{
    if (event->topic == NULL || event->data == NULL ||
        event->topic_len <= 0 || event->data_len <= 0 ||
        event->current_data_offset != 0 ||
        event->data_len != event->total_data_len) {
        ESP_LOGW(TAG, "Ignoring incomplete telemetry");
        return;
    }

    int room_id = 0;
    if (!topic_room_id(event->topic, (size_t)event->topic_len, &room_id)) {
        return;
    }

    uint8_t payload_room = 0;
    int32_t temperature_centi_c = 0;
    bool buffered = false;
    if (!heating_protocol_decode_telemetry(
            (const uint8_t *)event->data, (size_t)event->data_len,
            &payload_room, &temperature_centi_c, &buffered) ||
        payload_room != room_id) {
        ESP_LOGW(TAG, "Ignoring invalid telemetry for room %d", room_id);
        return;
    }

    if (!buffered && !event->dup) {
        portENTER_CRITICAL(&rooms_mux);
        rooms[room_id - FIRST_ROOM].stale = false;
        rooms[room_id - FIRST_ROOM].last_seen_ms = esp_timer_get_time() / 1000;
        portEXIT_CRITICAL(&rooms_mux);
    }
    const char *delivery = "";
    if (buffered) {
        delivery = " (buffered)";
    } else if (event->dup) {
        delivery = " (duplicate)";
    }
    ESP_LOGI(TAG, "room %d temperature=%.2f C%s", room_id,
             temperature_centi_c / 100.0,
             delivery);
}

static void handle_node_status(const esp_mqtt_event_handle_t event)
{
    if (event->topic == NULL || event->data == NULL ||
        event->topic_len <= 0 || event->data_len <= 0 ||
        event->current_data_offset != 0 ||
        event->data_len != event->total_data_len ||
        !is_node_status_topic(event->topic, (size_t)event->topic_len)) {
        ESP_LOGW(TAG, "Ignoring incomplete or invalid node status");
        return;
    }

    if ((event->data_len == (int)(sizeof("online") - 1U) &&
         memcmp(event->data, "online", sizeof("online") - 1U) == 0) ||
        (event->data_len == (int)(sizeof("offline") - 1U) &&
         memcmp(event->data, "offline", sizeof("offline") - 1U) == 0)) {
        ESP_LOGI(TAG, "node status %.*s: %.*s",
                 event->topic_len, event->topic,
                 event->data_len, event->data);
        return;
    }
    ESP_LOGW(TAG, "Ignoring unknown node status payload");
}

static void mqtt_event_handler(void *handler_arg,
                               esp_mqtt_event_handle_t event)
{
    (void)handler_arg;
    if (event == NULL) {
        return;
    }

    if (event->event_id == MQTT_EVENT_CONNECTED) {
        char telemetry_topic[MQTT_TOPIC_MAX_LENGTH];
        char status_topic[MQTT_TOPIC_MAX_LENGTH];
        int telemetry_length = snprintf(telemetry_topic, sizeof(telemetry_topic),
                                        "%s/room/+/telemetry",
                                        CONFIG_TEAM_NAME);
        int status_length = snprintf(status_topic, sizeof(status_topic),
                                     "%s/node/+/status", CONFIG_TEAM_NAME);
        if (telemetry_length < 0 ||
            (size_t)telemetry_length >= sizeof(telemetry_topic)) {
            ESP_LOGE(TAG, "MQTT subscription topic too long");
            return;
        }
        if (status_length < 0 ||
            (size_t)status_length >= sizeof(status_topic)) {
            ESP_LOGE(TAG, "MQTT status topic too long");
            return;
        }

        telemetry_subscription_id = -1;
        status_subscription_id = -1;
        int message_id = -1;
        esp_err_t err = common_mqtt_subscribe(telemetry_topic, MQTT_QOS,
                                               &message_id);
        if (err == ESP_OK) {
            telemetry_subscription_id = message_id;
        } else {
            ESP_LOGE(TAG, "Telemetry subscription failed: %s",
                     esp_err_to_name(err));
        }
        err = common_mqtt_subscribe(status_topic, MQTT_QOS, &message_id);
        if (err == ESP_OK) {
            status_subscription_id = message_id;
        } else {
            ESP_LOGE(TAG, "Node-status subscription failed: %s",
                     esp_err_to_name(err));
        }
    } else if (event->event_id == MQTT_EVENT_DATA) {
        if (event->topic != NULL && event->topic_len > 0 &&
            is_node_status_topic(event->topic, (size_t)event->topic_len)) {
            handle_node_status(event);
        } else {
            handle_telemetry(event);
        }
    } else if (event->event_id == MQTT_EVENT_DISCONNECTED) {
        telemetry_subscription_id = -1;
        status_subscription_id = -1;
    } else if (event->event_id == MQTT_EVENT_SUBSCRIBED) {
        if (event->msg_id == telemetry_subscription_id) {
            if (subscription_granted_qos_one(event)) {
                ESP_LOGI(TAG, "Telemetry subscription granted QoS %d",
                         MQTT_QOS);
            } else {
                ESP_LOGE(TAG, "Broker did not grant telemetry QoS %d",
                         MQTT_QOS);
            }
        } else if (event->msg_id == status_subscription_id) {
            if (subscription_granted_qos_one(event)) {
                ESP_LOGI(TAG, "Node-status subscription granted QoS %d",
                         MQTT_QOS);
            } else {
                ESP_LOGE(TAG, "Broker did not grant node-status QoS %d",
                         MQTT_QOS);
            }
        } else {
            ESP_LOGW(TAG, "Unexpected MQTT subscription response");
        }
    }
}

static QueueHandle_t create_queue_or_abort(UBaseType_t length, UBaseType_t item_size, const char *name)
{
    QueueHandle_t q = xQueueCreate(length, item_size);
    if (q == NULL) {
        ESP_LOGE(TAG, "failed to create %s", name);
        abort();
    }
    return q;
}

static void create_task_or_abort(TaskFunction_t fn, const char *name, uint32_t stack_bytes,
                                 void *arg, UBaseType_t priority)
{
    if (xTaskCreatePinnedToCore(fn, name, stack_bytes, arg, priority, NULL, APP_CORE) != pdPASS) {
        ESP_LOGE(TAG, "failed to create %s", name);
        abort();
    }
}

static void stale_room_task(void *task_arg)
{
    (void)task_arg;
    TickType_t last_wake = xTaskGetTickCount();
    const TickType_t period =
        pdMS_TO_TICKS(DISPLAY_STALE_CHECK_PERIOD_MS);

    for (;;) {
        int64_t now_ms = esp_timer_get_time() / 1000;
        for (int i = 0; i < ROOM_COUNT; i++) {
            portENTER_CRITICAL(&rooms_mux);
            bool stale = now_ms - rooms[i].last_seen_ms >=
                             DISPLAY_STALE_AFTER_MS;
            bool became_stale = stale && !rooms[i].stale;
            rooms[i].stale = stale;
            portEXIT_CRITICAL(&rooms_mux);
            if (became_stale) {
                ESP_LOGW(TAG, "room %d telemetry is stale", i + FIRST_ROOM);
            }
        }
        vTaskDelayUntil(&last_wake, period);
    }

    vTaskDelete(NULL);
}

void app_main(void)
{
    ESP_ERROR_CHECK(lcd_init());

    QueueHandle_t button_q = create_queue_or_abort(BUTTON_QUEUE_LEN, sizeof(int64_t), "button_q");
    QueueHandle_t display_q = create_queue_or_abort(DISPLAY_QUEUE_LEN, sizeof(uint8_t), "display_q");

    create_task_or_abort(display_task, "display_task", DISPLAY_TASK_STACK_SIZE,
                         display_q, DISPLAY_TASK_PRIORITY);

    input_args.button_q = button_q;
    input_args.display_q = display_q;
    create_task_or_abort(input_task, "input_task", INPUT_TASK_STACK_SIZE,
                         &input_args, INPUT_TASK_PRIORITY);

    ESP_ERROR_CHECK(button_init(button_q));

    ESP_LOGI(TAG, "started");
    int64_t now_ms = esp_timer_get_time() / 1000;
    for (int i = 0; i < ROOM_COUNT; i++) {
        rooms[i].last_seen_ms = now_ms;
        rooms[i].stale = false;
    }

    if (xTaskCreate(stale_room_task, "room_stale",
                    DISPLAY_STALE_TASK_STACK_SIZE, NULL,
                    DISPLAY_STALE_TASK_PRIORITY, NULL) != pdPASS) {
        ESP_LOGE(TAG, "Failed to create stale-room task");
        return;
    }
    esp_err_t mqtt_err = common_mqtt_start(mqtt_event_handler, NULL);
    if (mqtt_err != ESP_OK) {
        ESP_LOGE(TAG, "MQTT startup failed; local display remains active: %s",
                 esp_err_to_name(mqtt_err));
    }
}
