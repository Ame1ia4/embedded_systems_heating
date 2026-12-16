#include "display_mqtt.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "esp_log.h"
#include "heating_protocol.h"
#include "mqtt_transport.h"
#include "room_state.h"
#include "rooms.h"

static const char *TAG = "display_mqtt";
static int telemetry_subscription_id = -1;
static int status_subscription_id = -1;

static bool subscription_granted_qos_one(
    const esp_mqtt_event_handle_t event)
{
    return event->data != NULL && event->data_len == 1 &&
           (uint8_t)event->data[0] == HEATING_PROTOCOL_QOS;
}

static bool topic_room_id(const char *topic, size_t topic_length,
                          int *out_room_id)
{
    char expected[HEATING_PROTOCOL_TOPIC_MAX_LEN];
    for (int room_id = FIRST_ROOM; room_id < FIRST_ROOM + ROOM_COUNT;
         room_id++) {
        if (heating_protocol_topic_telemetry(expected, sizeof(expected), room_id) &&
            strlen(expected) == topic_length &&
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
        room_state_record(room_id, temperature_centi_c);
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
        !heating_protocol_is_node_status_topic(event->topic, (size_t)event->topic_len)) {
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
        char telemetry_topic[HEATING_PROTOCOL_TOPIC_MAX_LEN];
        char status_topic[HEATING_PROTOCOL_TOPIC_MAX_LEN];
        if (!heating_protocol_topic_all_telemetry(telemetry_topic,
                                                  sizeof(telemetry_topic)) ||
            !heating_protocol_topic_node_status(status_topic,
                                                sizeof(status_topic), "+")) {
            ESP_LOGE(TAG, "MQTT subscription topic too long");
            return;
        }

        telemetry_subscription_id = -1;
        status_subscription_id = -1;
        int message_id = -1;
        esp_err_t err = common_mqtt_subscribe(telemetry_topic, HEATING_PROTOCOL_QOS,
                                               &message_id);
        if (err == ESP_OK) {
            telemetry_subscription_id = message_id;
        } else {
            ESP_LOGE(TAG, "Telemetry subscription failed: %s",
                     esp_err_to_name(err));
        }
        err = common_mqtt_subscribe(status_topic, HEATING_PROTOCOL_QOS, &message_id);
        if (err == ESP_OK) {
            status_subscription_id = message_id;
        } else {
            ESP_LOGE(TAG, "Node-status subscription failed: %s",
                     esp_err_to_name(err));
        }
    } else if (event->event_id == MQTT_EVENT_DATA) {
        if (event->topic != NULL && event->topic_len > 0 &&
            heating_protocol_is_node_status_topic(event->topic, (size_t)event->topic_len)) {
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
                         HEATING_PROTOCOL_QOS);
            } else {
                ESP_LOGE(TAG, "Broker did not grant telemetry QoS %d",
                         HEATING_PROTOCOL_QOS);
            }
        } else if (event->msg_id == status_subscription_id) {
            if (subscription_granted_qos_one(event)) {
                ESP_LOGI(TAG, "Node-status subscription granted QoS %d",
                         HEATING_PROTOCOL_QOS);
            } else {
                ESP_LOGE(TAG, "Broker did not grant node-status QoS %d",
                         HEATING_PROTOCOL_QOS);
            }
        } else {
            ESP_LOGW(TAG, "Unexpected MQTT subscription response");
        }
    }
}

esp_err_t display_mqtt_start(void)
{
    return common_mqtt_start(mqtt_event_handler, NULL);
}
