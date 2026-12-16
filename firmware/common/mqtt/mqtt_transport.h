#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "mqtt_client.h"

typedef void (*common_mqtt_event_handler_t)(void *handler_arg,
                                            esp_mqtt_event_handle_t event);

typedef struct {
    uint32_t wifi_disconnects;
    uint32_t wifi_reconnect_failures;  // Failed esp_wifi_connect() or timer start.
    uint32_t wifi_retries_scheduled;
    uint32_t mqtt_connects;
    uint32_t mqtt_disconnects;
    uint32_t mqtt_errors;
    uint32_t publish_attempts;
    uint32_t publish_failures;
    uint32_t subscribe_attempts;
    uint32_t subscribe_failures;
    uint32_t status_publish_failures;  // Retained "online" could not be queued on connect.
} common_mqtt_stats_t;

esp_err_t common_mqtt_start(common_mqtt_event_handler_t event_handler, void *handler_arg);
esp_err_t common_mqtt_subscribe(const char *topic, int qos,
                                int *out_message_id);
esp_err_t common_mqtt_publish(const char *topic, const char *payload,
                              int payload_length, int qos, bool retained,
                              int *out_message_id);
// Like common_mqtt_publish(), but only queues the message for the MQTT task, so
// it never waits on the network: use it inside the MQTT event handler.
esp_err_t common_mqtt_enqueue(const char *topic, const char *payload,
                              int payload_length, int qos, bool retained);
bool common_mqtt_is_connected(void);
void common_mqtt_get_stats(common_mqtt_stats_t *out_stats);

// Logs the counters if they differ from *last_stats, then updates *last_stats.
// Call from a slow periodic task (app_main), never from the MQTT event handler.
void common_mqtt_log_stats_if_changed(common_mqtt_stats_t *last_stats);
