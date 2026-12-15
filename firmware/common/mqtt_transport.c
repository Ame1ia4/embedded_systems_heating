#include "mqtt_transport.h"
#include "heating_protocol.h"

#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "esp_event.h"
#include "esp_mac.h"
#include "esp_wifi.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_random.h"
#include "esp_log.h"
#include "nvs_flash.h"
#include "sdkconfig.h"

#define BACKOFF_MIN_MS  500
#define BACKOFF_MAX_MS  30000
#define MQTT_CLIENT_ID_SIZE 64

static const char *TAG = "mqtt_transport";
static esp_timer_handle_t retry_timer;
// Used by the event-loop task and the esp_timer task, so it is atomic.
static _Atomic uint32_t backoff_ms = BACKOFF_MIN_MS;
static esp_mqtt_client_handle_t mqtt_client;
static common_mqtt_event_handler_t mqtt_event_handler;
static void *mqtt_event_handler_arg;
static char mqtt_client_id[MQTT_CLIENT_ID_SIZE];
static char mqtt_node_id[HEATING_PROTOCOL_NODE_ID_LEN + 1U];
static char mqtt_status_topic[HEATING_PROTOCOL_TOPIC_MAX_LEN];

static atomic_uint wifi_disconnects;
static atomic_uint mqtt_connects;
static atomic_uint mqtt_disconnects;
static atomic_uint mqtt_errors;
static atomic_uint publish_attempts;
static atomic_uint publish_failures;
static atomic_uint subscribe_attempts;
static atomic_uint subscribe_failures;
static atomic_uint wifi_reconnect_failures;
static atomic_uint wifi_retries_scheduled;
static atomic_bool mqtt_connected;

// Arms retry_timer to call esp_wifi_connect() again after a jittered,
// doubling backoff. Does nothing if a retry is already pending.
static void schedule_wifi_retry(void)
{
    if (esp_timer_is_active(retry_timer)) {
        return;
    }
    uint32_t backoff = atomic_load_explicit(&backoff_ms, memory_order_relaxed);
    uint32_t jitter = esp_random() % (backoff / 2 + 1);
    uint32_t wait = backoff * 3 / 4 + jitter;
    if (esp_timer_start_once(retry_timer, (uint64_t)wait * 1000) == ESP_OK) {
        atomic_fetch_add_explicit(&wifi_retries_scheduled, 1,
                                  memory_order_relaxed);
    } else {
        atomic_fetch_add_explicit(&wifi_reconnect_failures, 1,
                                  memory_order_relaxed);
    }
    uint32_t next = (backoff * 2 > BACKOFF_MAX_MS) ? BACKOFF_MAX_MS : backoff * 2;
    atomic_store_explicit(&backoff_ms, next, memory_order_relaxed);
}

// A failed esp_wifi_connect() may not raise WIFI_EVENT_STA_DISCONNECTED,
// so every failed attempt schedules its own retry.
static void connect_or_schedule_retry(void)
{
    if (esp_wifi_connect() != ESP_OK) {
        atomic_fetch_add_explicit(&wifi_reconnect_failures, 1,
                                  memory_order_relaxed);
        schedule_wifi_retry();
    }
}

static void retry_cb(void *arg)
{
    (void)arg;
    connect_or_schedule_retry();
}

static void on_wifi(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    (void)data;

    if (id == WIFI_EVENT_STA_START) {
        connect_or_schedule_retry();
    } else if (id == WIFI_EVENT_STA_DISCONNECTED) {
        atomic_fetch_add_explicit(&wifi_disconnects, 1, memory_order_relaxed);
        schedule_wifi_retry();
    }
}

static void on_ip(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    (void)id;
    (void)data;
    atomic_store_explicit(&backoff_ms, BACKOFF_MIN_MS, memory_order_relaxed);
    // Connected: cancel any pending retry. ESP_ERR_INVALID_STATE means none was armed.
    esp_err_t err = esp_timer_stop(retry_timer);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        atomic_fetch_add_explicit(&wifi_reconnect_failures, 1,
                                  memory_order_relaxed);
    }
}

static esp_err_t wifi_start(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        err = nvs_flash_erase();
        if (err == ESP_OK) {
            err = nvs_flash_init();
        }
    }
    if (err != ESP_OK) {
        return err;
    }

    const esp_timer_create_args_t targs = { .callback = retry_cb, .name = "wifi_retry" };
    err = esp_timer_create(&targs, &retry_timer);
    if (err != ESP_OK) {
        return err;
    }

    err = esp_netif_init();
    if (err != ESP_OK) {
        return err;
    }
    /* Another component may already have created the default loop. */
    err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        return err;
    }
    if (esp_netif_create_default_wifi_sta() == NULL) {
        return ESP_FAIL;
    }

    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    err = esp_wifi_init(&init);
    if (err != ESP_OK) {
        return err;
    }
    err = esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_wifi, NULL, NULL);
    if (err != ESP_OK) {
        return err;
    }
    err = esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_ip, NULL, NULL);
    if (err != ESP_OK) {
        return err;
    }

    wifi_config_t cfg = { 0 };
    strlcpy((char *)cfg.sta.ssid, CONFIG_WIFI_SSID, sizeof cfg.sta.ssid);
    strlcpy((char *)cfg.sta.password, CONFIG_WIFI_PASSWORD, sizeof cfg.sta.password);
    cfg.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;   /* refuse weaker networks */

    err = esp_wifi_set_mode(WIFI_MODE_STA);
    if (err != ESP_OK) {
        return err;
    }
    err = esp_wifi_set_config(WIFI_IF_STA, &cfg);
    if (err != ESP_OK) {
        return err;
    }
    return esp_wifi_start();                        /* -> WIFI_EVENT_STA_START */
}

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
            ESP_LOGE(TAG, "Failed to queue online status: %d", message_id);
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

    err = wifi_start();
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

esp_err_t common_mqtt_publish(const char *topic, const char *payload,
                              int payload_length, int qos, bool retained,
                              int *out_message_id)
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
    int message_id = esp_mqtt_client_publish(
        mqtt_client, topic, payload, payload_length, qos, retained ? 1 : 0);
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

bool common_mqtt_is_connected(void)
{
    return atomic_load_explicit(&mqtt_connected, memory_order_relaxed);
}

void common_mqtt_get_stats(common_mqtt_stats_t *out_stats)
{
    if (out_stats == NULL) {
        return;
    }

    out_stats->wifi_disconnects =
        (uint32_t)atomic_load_explicit(&wifi_disconnects, memory_order_relaxed);
    out_stats->wifi_reconnect_failures =
        (uint32_t)atomic_load_explicit(&wifi_reconnect_failures, memory_order_relaxed);
    out_stats->wifi_retries_scheduled =
        (uint32_t)atomic_load_explicit(&wifi_retries_scheduled, memory_order_relaxed);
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
}