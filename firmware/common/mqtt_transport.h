#pragma once

#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "mqtt_client.h"

typedef void (*common_mqtt_event_handler_t)(void *handler_arg,
                                            esp_mqtt_event_handle_t event);

typedef struct {
    uint32_t wifi_disconnects;
    uint32_t wifi_reconnect_failures;
    uint32_t mqtt_connects;
    uint32_t mqtt_disconnects;
    uint32_t mqtt_errors;
    uint32_t publish_attempts;
    uint32_t publish_failures;
    uint32_t subscribe_attempts;
    uint32_t subscribe_failures;
} common_mqtt_stats_t;

esp_err_t common_mqtt_start(common_mqtt_event_handler_t event_handler, void *handler_arg);
esp_err_t common_mqtt_subscribe_temperatures(void);
esp_err_t common_mqtt_publish_temperature(float temperature_c);
void common_mqtt_get_stats(common_mqtt_stats_t *out_stats);
esp_err_t common_mqtt_parse_room_topic(const char *topic, size_t topic_length, int *out_room_id);
esp_err_t common_mqtt_parse_temperature_centi_c(const char *payload, size_t payload_length, int32_t *out_centi_c);
