#include "display_mqtt.h"

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "esp_log.h"
#include "heating_protocol.h"
#include "mqtt_transport.h"
#include "ota_update.h"
#include "room_state.h"
#include "rooms.h"

static const char *TAG = "display_mqtt";
static int telemetry_subscription_id = -1;
static int status_subscription_id = -1;
static int ota_subscription_id = -1;

// Written by the MQTT task, read by app_main. Counted, not logged, because
// anyone on the broker can send these (see CLAUDE.md).
static _Atomic uint32_t messages_rejected;
static _Atomic uint32_t status_online;
static _Atomic uint32_t status_offline;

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
        atomic_fetch_add(&messages_rejected, 1);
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
        atomic_fetch_add(&messages_rejected, 1);
        return;
    }

    if (!buffered && !event->dup) {
        room_state_record(room_id, temperature_centi_c);
    }
}

static void handle_node_status(const esp_mqtt_event_handle_t event)
{
    if (event->topic == NULL || event->data == NULL ||
        event->topic_len <= 0 || event->data_len <= 0 ||
        event->current_data_offset != 0 ||
        event->data_len != event->total_data_len ||
        !heating_protocol_is_node_status_topic(event->topic, (size_t)event->topic_len)) {
        atomic_fetch_add(&messages_rejected, 1);
        return;
    }

    if (event->data_len == (int)(sizeof("online") - 1U) &&
        memcmp(event->data, "online", sizeof("online") - 1U) == 0) {
        atomic_fetch_add(&status_online, 1);
    } else if (event->data_len == (int)(sizeof("offline") - 1U) &&
               memcmp(event->data, "offline", sizeof("offline") - 1U) == 0) {
        atomic_fetch_add(&status_offline, 1);
    } else {
        atomic_fetch_add(&messages_rejected, 1);
    }
}

static void check_subscription_granted(const esp_mqtt_event_handle_t event)
{
    const char *name;
    if (event->msg_id == telemetry_subscription_id) {
        name = "telemetry";
    } else if (event->msg_id == status_subscription_id) {
        name = "node-status";
    } else if (event->msg_id == ota_subscription_id) {
        name = "ota";
    } else {
        return;
    }
    if (!subscription_granted_qos_one(event)) {
        ESP_LOGE(TAG, "Broker did not grant %s QoS %d", name,
                 HEATING_PROTOCOL_QOS);
    }
}

static bool is_ota_topic(const esp_mqtt_event_handle_t event)
{
    char expected[HEATING_PROTOCOL_TOPIC_MAX_LEN];
    return event->topic != NULL && event->topic_len > 0 &&
           heating_protocol_topic_ota(expected, sizeof(expected),
                                      HEATING_PROTOCOL_DISPLAY_NODE) &&
           strlen(expected) == (size_t)event->topic_len &&
           memcmp(event->topic, expected, (size_t)event->topic_len) == 0;
}

static void handle_ota(const esp_mqtt_event_handle_t event)
{
    if (event->data == NULL || event->data_len <= 0 ||
        event->current_data_offset != 0 ||
        event->data_len != event->total_data_len ||
        !heating_protocol_decode_ota_check((const uint8_t *)event->data,
                                           (size_t)event->data_len)) {
        atomic_fetch_add(&messages_rejected, 1);
        return;
    }
    // A busy refusal is counted in ota_update.
    (void)ota_update_request_check();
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
        char ota_topic[HEATING_PROTOCOL_TOPIC_MAX_LEN];
        ota_update_request_version_publish();
        if (!heating_protocol_topic_all_telemetry(telemetry_topic,
                                                  sizeof(telemetry_topic)) ||
            !heating_protocol_topic_node_status(status_topic,
                                                sizeof(status_topic), "+") ||
            !heating_protocol_topic_ota(ota_topic, sizeof(ota_topic),
                                        HEATING_PROTOCOL_DISPLAY_NODE)) {
            ESP_LOGE(TAG, "MQTT subscription topic too long");
            return;
        }

        telemetry_subscription_id = -1;
        status_subscription_id = -1;
        ota_subscription_id = -1;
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
        err = common_mqtt_subscribe(ota_topic, HEATING_PROTOCOL_QOS, &message_id);
        if (err == ESP_OK) {
            ota_subscription_id = message_id;
        } else {
            ESP_LOGE(TAG, "OTA subscription failed: %s", esp_err_to_name(err));
        }
    } else if (event->event_id == MQTT_EVENT_DATA) {
        if (event->topic != NULL && event->topic_len > 0 &&
            heating_protocol_is_node_status_topic(event->topic, (size_t)event->topic_len)) {
            handle_node_status(event);
        } else if (is_ota_topic(event)) {
            handle_ota(event);
        } else {
            handle_telemetry(event);
        }
    } else if (event->event_id == MQTT_EVENT_DISCONNECTED) {
        telemetry_subscription_id = -1;
        status_subscription_id = -1;
        ota_subscription_id = -1;
    } else if (event->event_id == MQTT_EVENT_SUBSCRIBED) {
        check_subscription_granted(event);
    }
}

esp_err_t display_mqtt_start(void)
{
    return common_mqtt_start(mqtt_event_handler, NULL);
}

void display_mqtt_get_stats(display_mqtt_stats_t *out_stats)
{
    if (out_stats == NULL) {
        return;
    }
    out_stats->messages_rejected = atomic_load(&messages_rejected);
    out_stats->status_online = atomic_load(&status_online);
    out_stats->status_offline = atomic_load(&status_offline);
}
