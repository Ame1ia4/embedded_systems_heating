#include "mqtt_transport.h"

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_event.h"
#include "esp_mac.h"
#include "esp_wifi.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_random.h"
#include "nvs_flash.h"
#include "sdkconfig.h"

#define BACKOFF_MIN_MS  500
#define BACKOFF_MAX_MS  30000
#define MQTT_CLIENT_ID_SIZE 64
#define MQTT_TOPIC_SIZE 128
#define MQTT_PAYLOAD_SIZE 16
#define MQTT_QOS 1

static EventGroupHandle_t events;
static esp_timer_handle_t retry_timer;
static uint32_t backoff_ms = BACKOFF_MIN_MS;
static esp_mqtt_client_handle_t mqtt_client;
static common_mqtt_event_handler_t mqtt_event_handler;
static void *mqtt_event_handler_arg;
static char mqtt_client_id[MQTT_CLIENT_ID_SIZE];

static atomic_uint wifi_disconnects;
static atomic_uint mqtt_connects;
static atomic_uint mqtt_disconnects;
static atomic_uint mqtt_errors;
static atomic_uint publish_attempts;
static atomic_uint publish_failures;
static atomic_uint subscribe_attempts;
static atomic_uint subscribe_failures;
static atomic_uint wifi_reconnect_failures;

static void retry_cb(void *arg)
{
    (void)arg;
    esp_err_t err = esp_wifi_connect();
    if (err != ESP_OK) {
        atomic_fetch_add_explicit(&wifi_reconnect_failures, 1,
                                  memory_order_relaxed);
    }
}

static void on_wifi(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;

    if (id == WIFI_EVENT_STA_START) {
        esp_err_t err = esp_wifi_connect();
        if (err != ESP_OK) {
            atomic_fetch_add_explicit(&wifi_reconnect_failures, 1,
                                      memory_order_relaxed);
        }
    } else if (id == WIFI_EVENT_STA_DISCONNECTED) {
        atomic_fetch_add_explicit(&wifi_disconnects, 1, memory_order_relaxed);
        wifi_event_sta_disconnected_t *d = data;
        xEventGroupClearBits(events, WIFI_CONNECTED_BIT);
        uint32_t jitter = esp_random() % (backoff_ms / 2 + 1);
        uint32_t wait = backoff_ms * 3 / 4 + jitter;
        (void)d;
        esp_err_t err = esp_timer_start_once(retry_timer,
                                             (uint64_t)wait * 1000);
        if (err != ESP_OK) {
            atomic_fetch_add_explicit(&wifi_reconnect_failures, 1,
                                      memory_order_relaxed);
        }
        if (backoff_ms < BACKOFF_MAX_MS) backoff_ms *= 2;
    }
}

static void on_ip(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    (void)id;
    (void)data;
    backoff_ms = BACKOFF_MIN_MS;
    xEventGroupSetBits(events, WIFI_CONNECTED_BIT);
}

static EventGroupHandle_t wifi_start(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);

    events = xEventGroupCreate();
    const esp_timer_create_args_t targs = { .callback = retry_cb, .name = "wifi_retry" };
    ESP_ERROR_CHECK(esp_timer_create(&targs, &retry_timer));

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();

    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&init));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_wifi, NULL, NULL));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_ip, NULL, NULL));

    wifi_config_t cfg = { 0 };
    strlcpy((char *)cfg.sta.ssid, CONFIG_WIFI_SSID, sizeof cfg.sta.ssid);
    strlcpy((char *)cfg.sta.password, CONFIG_WIFI_PASSWORD, sizeof cfg.sta.password);
    cfg.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;   /* refuse weaker networks */

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &cfg));
    ESP_ERROR_CHECK(esp_wifi_start());              /* -> WIFI_EVENT_STA_START */
    return events;
}

static esp_err_t create_mqtt_client_id(void)
{
    uint8_t mac[6];
    esp_err_t err = esp_read_mac(mac, ESP_MAC_WIFI_STA);
    if (err != ESP_OK) {
        return err;
    }

    int written = snprintf(mqtt_client_id, sizeof(mqtt_client_id),
                           "%s-%02x%02x%02x%02x%02x%02x",
                           CONFIG_TEAM_NAME, mac[0], mac[1], mac[2],
                           mac[3], mac[4], mac[5]);
    if (written < 0 || (size_t)written >= sizeof(mqtt_client_id)) {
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
        atomic_fetch_add_explicit(&mqtt_connects, 1, memory_order_relaxed);
    } else if (event->event_id == MQTT_EVENT_DISCONNECTED) {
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
    if (CONFIG_BROKER_URI[0] == '\0' ||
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

esp_err_t common_mqtt_subscribe_temperatures(void)
{
#if CONFIG_NODE_ROLE_CENTRAL
    if (mqtt_client == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    char topic[MQTT_TOPIC_SIZE];
    int written = snprintf(topic, sizeof(topic),
                           "%s/room/+/temperature", CONFIG_TEAM_NAME);
    if (written < 0 || (size_t)written >= sizeof(topic)) {
        return ESP_ERR_INVALID_SIZE;
    }

    atomic_fetch_add_explicit(&subscribe_attempts, 1, memory_order_relaxed);
    int message_id = esp_mqtt_client_subscribe(mqtt_client, topic, MQTT_QOS);
    if (message_id < 0) {
        atomic_fetch_add_explicit(&subscribe_failures, 1,
                                  memory_order_relaxed);
        return ESP_FAIL;
    }
    return ESP_OK;
#else
    return ESP_ERR_INVALID_STATE;
#endif
}

esp_err_t common_mqtt_publish_temperature(float temperature_c)
{
#if CONFIG_NODE_ROLE_ROOM
    if (mqtt_client == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    if (esp_mqtt_client_get_state(mqtt_client) !=
        MQTT_CLIENT_STATE_CONNECTED) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!isfinite(temperature_c)) {
        return ESP_ERR_INVALID_ARG;
    }

    double centi_c_value = (double)temperature_c * 100.0;
    if (centi_c_value > INT32_MAX || centi_c_value < INT32_MIN) {
        return ESP_ERR_INVALID_ARG;
    }

    int32_t centi_c = (int32_t)centi_c_value;
    char topic[MQTT_TOPIC_SIZE];
    int topic_length = snprintf(topic, sizeof(topic),
                                "%s/room/%d/temperature",
                                CONFIG_TEAM_NAME, CONFIG_SENSOR_ROOM_ID);
    if (topic_length < 0 || (size_t)topic_length >= sizeof(topic)) {
        return ESP_ERR_INVALID_SIZE;
    }

    char payload[MQTT_PAYLOAD_SIZE];
    int payload_length = snprintf(payload, sizeof(payload), "%ld",
                                  (long)centi_c);
    if (payload_length < 0 || (size_t)payload_length >= sizeof(payload)) {
        return ESP_ERR_INVALID_SIZE;
    }

    atomic_fetch_add_explicit(&publish_attempts, 1, memory_order_relaxed);
    int message_id = esp_mqtt_client_publish(
        mqtt_client, topic, payload, payload_length, MQTT_QOS, 1);
    if (message_id < 0) {
        atomic_fetch_add_explicit(&publish_failures, 1,
                                  memory_order_relaxed);
        return ESP_FAIL;
    }
    return ESP_OK;
#else
    (void)temperature_c;
    return ESP_ERR_INVALID_STATE;
#endif
}

esp_err_t common_mqtt_parse_room_topic(const char *topic,
                                       size_t topic_length,
                                       int *out_room_id)
{
    if (topic == NULL || out_room_id == NULL ||
        topic_length == 0 || topic_length >= MQTT_TOPIC_SIZE) {
        return ESP_ERR_INVALID_ARG;
    }

    char topic_copy[MQTT_TOPIC_SIZE];
    char prefix[MQTT_TOPIC_SIZE];
    memcpy(topic_copy, topic, topic_length);
    topic_copy[topic_length] = '\0';

    int prefix_length = snprintf(prefix, sizeof(prefix), "%s/room/",
                                 CONFIG_TEAM_NAME);
    if (prefix_length < 0 || (size_t)prefix_length >= sizeof(prefix)) {
        return ESP_ERR_INVALID_SIZE;
    }
    if (topic_length <= (size_t)prefix_length ||
        strncmp(topic_copy, prefix, (size_t)prefix_length) != 0) {
        return ESP_ERR_NOT_FOUND;
    }

    const char *room_text = topic_copy + prefix_length;
    if (!isdigit((unsigned char)room_text[0])) {
        return ESP_ERR_NOT_FOUND;
    }

    errno = 0;
    char *suffix = NULL;
    long room_id = strtol(room_text, &suffix, 10);
    if (errno != 0 || room_id < 1 || room_id > 9 ||
        suffix == room_text || strcmp(suffix, "/temperature") != 0) {
        return ESP_ERR_NOT_FOUND;
    }

    *out_room_id = (int)room_id;
    return ESP_OK;
}

esp_err_t common_mqtt_parse_temperature_centi_c(const char *payload,
                                                size_t payload_length,
                                                int32_t *out_centi_c)
{
    if (payload == NULL || out_centi_c == NULL ||
        payload_length == 0 || payload_length >= MQTT_PAYLOAD_SIZE) {
        return ESP_ERR_INVALID_ARG;
    }

    char payload_copy[MQTT_PAYLOAD_SIZE];
    memcpy(payload_copy, payload, payload_length);
    payload_copy[payload_length] = '\0';

    errno = 0;
    char *end = NULL;
    long value = strtol(payload_copy, &end, 10);
    if (errno != 0 || end == payload_copy ||
        (size_t)(end - payload_copy) != payload_length ||
        value < INT32_MIN || value > INT32_MAX) {
        return ESP_ERR_INVALID_ARG;
    }

    *out_centi_c = (int32_t)value;
    return ESP_OK;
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