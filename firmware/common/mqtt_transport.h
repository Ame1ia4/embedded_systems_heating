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
} common_mqtt_stats_t;

esp_err_t common_mqtt_start(common_mqtt_event_handler_t event_handler, void *handler_arg);
esp_err_t common_mqtt_subscribe(const char *topic, int qos,
                                int *out_message_id);
esp_err_t common_mqtt_publish(const char *topic, const char *payload,
                              int payload_length, int qos, bool retained,
                              int *out_message_id);
bool common_mqtt_is_connected(void);
void common_mqtt_get_stats(common_mqtt_stats_t *out_stats);
