#include "mqtt_transport.h"
#include "heating_protocol.h"

#include <inttypes.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "esp_event.h"
#include "esp_mac.h"
#include "esp_log.h"
#include "sdkconfig.h"
#include "wifi_connect.h"

#define MQTT_CLIENT_ID_SIZE 64
// ESP-IDF component tags, quietened to warnings: at INFO they print more than our code.
#define WIFI_LOG_TAG        "wifi"
#define MQTT_CLIENT_LOG_TAG "mqtt_client"

static const char *TAG = "mqtt_transport";
static esp_mqtt_client_handle_t mqtt_client;
static common_mqtt_event_handler_t mqtt_event_handler;
static void *mqtt_event_handler_arg;
static char mqtt_client_id[MQTT_CLIENT_ID_SIZE];
static char mqtt_node_id[HEATING_PROTOCOL_NODE_ID_LEN + 1U];
static char mqtt_status_topic[HEATING_PROTOCOL_TOPIC_MAX_LEN];

static atomic_uint mqtt_connects;
static atomic_uint mqtt_disconnects;
static atomic_uint mqtt_errors;
static atomic_uint publish_attempts;
static atomic_uint publish_failures;
static atomic_uint subscribe_attempts;
static atomic_uint subscribe_failures;
static atomic_uint status_publish_failures;
static atomic_bool mqtt_connected;

static esp_err_t create_mqtt_client_id(void)
{
    uint8_t mac[6];
    esp_err_t err = esp_read_mac(mac, ESP_MAC_WIFI_STA);
    if (err != ESP_OK) {
        return err;
    }

    int node_id_length = snprintf(mqtt_node_id, sizeof(mqtt_node_id),
                                  "%02x%02x%02x%02x%02x%02x",
                                  mac[0], mac[1], mac[2], mac[3], mac[4],
                                  mac[5]);
    int client_id_length = snprintf(mqtt_client_id, sizeof(mqtt_client_id),
                                    "%s-%s", CONFIG_TEAM_NAME, mqtt_node_id);
    if (node_id_length != (int)HEATING_PROTOCOL_NODE_ID_LEN ||
        client_id_length < 0 ||
        (size_t)client_id_length >= sizeof(mqtt_client_id) ||
        !heating_protocol_topic_node_status(mqtt_status_topic,
                                            sizeof(mqtt_status_topic),
                                            mqtt_node_id)) {
        return ESP_ERR_INVALID_SIZE;
    }

    return ESP_OK;
}

static void mqtt_event_bridge(void *handler_arg,
                              esp_event_base_t event_base,
                              int32_t event_id,
                              void *event_data)
{
    (void)handler_arg;
    (void)event_base;
    (void)event_id;

    esp_mqtt_event_handle_t event = event_data;
    if (event == NULL) {
        return;
    }

    if (event->event_id == MQTT_EVENT_ERROR && event->error_handle != NULL) {
        atomic_fetch_add_explicit(&mqtt_errors, 1, memory_order_relaxed);
    } else if (event->event_id == MQTT_EVENT_CONNECTED) {
        atomic_store_explicit(&mqtt_connected, true, memory_order_relaxed);
        atomic_fetch_add_explicit(&mqtt_connects, 1, memory_order_relaxed);
        int message_id = esp_mqtt_client_enqueue(
            mqtt_client, mqtt_status_topic, "online",
            (int)(sizeof("online") - 1U), HEATING_PROTOCOL_QOS, 1, true);
        if (message_id < 0) {
            atomic_fetch_add_explicit(&status_publish_failures, 1,
                                      memory_order_relaxed);
        }
    } else if (event->event_id == MQTT_EVENT_DISCONNECTED) {
        atomic_store_explicit(&mqtt_connected, false, memory_order_relaxed);
        atomic_fetch_add_explicit(&mqtt_disconnects, 1, memory_order_relaxed);
    }

    if (mqtt_event_handler != NULL) {
        mqtt_event_handler(mqtt_event_handler_arg, event);
    }
}

esp_err_t common_mqtt_start(common_mqtt_event_handler_t event_handler,
                            void *handler_arg)
{
    if (mqtt_client != NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    if (CONFIG_WIFI_SSID[0] == '\0' ||
        CONFIG_BROKER_URI[0] == '\0' ||
        CONFIG_TEAM_NAME[0] == '\0' ||
        strpbrk(CONFIG_TEAM_NAME, "/+#") != NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    esp_err_t err = create_mqtt_client_id();
    if (err != ESP_OK) {
        return err;
    }

    mqtt_event_handler = event_handler;
    mqtt_event_handler_arg = handler_arg;

    esp_log_level_set(WIFI_LOG_TAG, ESP_LOG_WARN);
    esp_log_level_set(MQTT_CLIENT_LOG_TAG, ESP_LOG_WARN);

    err = wifi_connect_start();
    if (err != ESP_OK) {
        return err;
    }

    esp_mqtt_client_config_t mqtt_config = {
        .broker.address.uri = CONFIG_BROKER_URI,
        .credentials.client_id = mqtt_client_id,
        .session.last_will.topic = mqtt_status_topic,
        .session.last_will.msg = "offline",
        .session.last_will.msg_len = (int)(sizeof("offline") - 1U),
        .session.last_will.qos = HEATING_PROTOCOL_QOS,
        .session.last_will.retain = 1,
    };

    mqtt_client = esp_mqtt_client_init(&mqtt_config);
    if (mqtt_client == NULL) {
        return ESP_ERR_NO_MEM;
    }

    err = esp_mqtt_client_register_event(mqtt_client, MQTT_EVENT_ANY,
                                         mqtt_event_bridge, NULL);
    if (err != ESP_OK) {
        esp_err_t destroy_err = esp_mqtt_client_destroy(mqtt_client);
        (void)destroy_err;
        mqtt_client = NULL;
        return err;
    }

    err = esp_mqtt_client_start(mqtt_client);
    if (err != ESP_OK) {
        esp_err_t destroy_err = esp_mqtt_client_destroy(mqtt_client);
        (void)destroy_err;
        mqtt_client = NULL;
        return err;
    }

    return ESP_OK;
}

esp_err_t common_mqtt_subscribe(const char *topic, int qos,
                                int *out_message_id)
{
    if (mqtt_client == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    if (topic == NULL || topic[0] == '\0' || qos < 0 || qos > 2) {
        return ESP_ERR_INVALID_ARG;
    }

    atomic_fetch_add_explicit(&subscribe_attempts, 1, memory_order_relaxed);
    int message_id = esp_mqtt_client_subscribe(mqtt_client, topic, qos);
    if (message_id < 0) {
        atomic_fetch_add_explicit(&subscribe_failures, 1,
                                  memory_order_relaxed);
        return ESP_FAIL;
    }
    if (out_message_id != NULL) {
        *out_message_id = message_id;
    }
    return ESP_OK;
}

// Publishes now (may wait on the client lock and socket), or only queues the
// message for the MQTT task to send.
static esp_err_t send_message(const char *topic, const char *payload,
                              int payload_length, int qos, bool retained,
                              bool queue_only, int *out_message_id)
{
    if (mqtt_client == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    if (topic == NULL || topic[0] == '\0' || payload == NULL ||
        payload_length < 0 || qos < 0 || qos > 2) {
        return ESP_ERR_INVALID_ARG;
    }

    if (!common_mqtt_is_connected()) {
        return ESP_ERR_INVALID_STATE;
    }
    atomic_fetch_add_explicit(&publish_attempts, 1, memory_order_relaxed);
    int message_id = queue_only
        ? esp_mqtt_client_enqueue(mqtt_client, topic, payload, payload_length,
                                  qos, retained ? 1 : 0, true)
        : esp_mqtt_client_publish(mqtt_client, topic, payload, payload_length,
                                  qos, retained ? 1 : 0);
    if (message_id < 0) {
        atomic_fetch_add_explicit(&publish_failures, 1,
                                  memory_order_relaxed);
        return ESP_FAIL;
    }
    if (out_message_id != NULL) {
        *out_message_id = message_id;
    }
    return ESP_OK;
}

esp_err_t common_mqtt_publish(const char *topic, const char *payload,
                              int payload_length, int qos, bool retained,
                              int *out_message_id)
{
    return send_message(topic, payload, payload_length, qos, retained, false,
                        out_message_id);
}

esp_err_t common_mqtt_enqueue(const char *topic, const char *payload,
                              int payload_length, int qos, bool retained)
{
    return send_message(topic, payload, payload_length, qos, retained, true,
                        NULL);
}

bool common_mqtt_is_connected(void)
{
    return atomic_load_explicit(&mqtt_connected, memory_order_relaxed);
}

void common_mqtt_get_stats(common_mqtt_stats_t *out_stats)
{
    if (out_stats == NULL) {
        return;
    }

    wifi_connect_stats_t wifi_stats;
    wifi_connect_get_stats(&wifi_stats);
    out_stats->wifi_disconnects = wifi_stats.disconnects;
    out_stats->wifi_reconnect_failures = wifi_stats.reconnect_failures;
    out_stats->wifi_retries_scheduled = wifi_stats.retries_scheduled;
    out_stats->mqtt_connects =
        (uint32_t)atomic_load_explicit(&mqtt_connects, memory_order_relaxed);
    out_stats->mqtt_disconnects =
        (uint32_t)atomic_load_explicit(&mqtt_disconnects, memory_order_relaxed);
    out_stats->mqtt_errors =
        (uint32_t)atomic_load_explicit(&mqtt_errors, memory_order_relaxed);
    out_stats->publish_attempts =
        (uint32_t)atomic_load_explicit(&publish_attempts, memory_order_relaxed);
    out_stats->publish_failures =
        (uint32_t)atomic_load_explicit(&publish_failures, memory_order_relaxed);
    out_stats->subscribe_attempts =
        (uint32_t)atomic_load_explicit(&subscribe_attempts, memory_order_relaxed);
    out_stats->subscribe_failures =
        (uint32_t)atomic_load_explicit(&subscribe_failures, memory_order_relaxed);
    out_stats->status_publish_failures =
        (uint32_t)atomic_load_explicit(&status_publish_failures, memory_order_relaxed);
}

void common_mqtt_log_stats_if_changed(common_mqtt_stats_t *last_stats)
{
    common_mqtt_stats_t stats;
    common_mqtt_get_stats(&stats);
    if (memcmp(&stats, last_stats, sizeof(stats)) == 0) {
        return;
    }
    ESP_LOGI(TAG, "since boot: wifi disconnects %" PRIu32
             ", wifi reconnect failures %" PRIu32
             ", wifi retries scheduled %" PRIu32
             ", mqtt connects %" PRIu32 ", disconnects %" PRIu32
             ", errors %" PRIu32
             ", publishes %" PRIu32 " (%" PRIu32 " failed)"
             ", subscribes %" PRIu32 " (%" PRIu32 " failed)"
             ", online status failures %" PRIu32,
             stats.wifi_disconnects, stats.wifi_reconnect_failures,
             stats.wifi_retries_scheduled,
             stats.mqtt_connects, stats.mqtt_disconnects, stats.mqtt_errors,
             stats.publish_attempts, stats.publish_failures,
             stats.subscribe_attempts, stats.subscribe_failures,
             stats.status_publish_failures);
    *last_stats = stats;
}