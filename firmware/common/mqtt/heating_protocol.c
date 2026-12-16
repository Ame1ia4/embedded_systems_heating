#include "heating_protocol.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "sdkconfig.h"

// Shared by the node-status builder and matcher so they cannot drift apart.
#define NODE_STATUS_PREFIX_FORMAT "%s/node/"
#define NODE_STATUS_SUFFIX        "/status"

static uint32_t get_u32_be(const uint8_t *bytes)
{
    return ((uint32_t)bytes[0] << 24) |
           ((uint32_t)bytes[1] << 16) |
           ((uint32_t)bytes[2] << 8) |
           (uint32_t)bytes[3];
}

static int32_t get_i32_be(const uint8_t *bytes)
{
    uint32_t value = get_u32_be(bytes);
    return value <= INT32_MAX
               ? (int32_t)value
               : (int32_t)((int64_t)value - INT64_C(0x100000000));
}

static void put_u32_be(uint8_t *bytes, uint32_t value)
{
    bytes[0] = (uint8_t)(value >> 24);
    bytes[1] = (uint8_t)(value >> 16);
    bytes[2] = (uint8_t)(value >> 8);
    bytes[3] = (uint8_t)value;
}

static void put_i32_be(uint8_t *bytes, int32_t value)
{
    put_u32_be(bytes, (uint32_t)value);
}

bool heating_protocol_decode_telemetry(const uint8_t *payload,
                                       size_t payload_length,
                                       uint8_t *out_room_id,
                                       int32_t *out_temperature_centi_c,
                                       bool *out_buffered)
{
    if (payload == NULL || out_room_id == NULL ||
        out_temperature_centi_c == NULL || out_buffered == NULL ||
        payload_length != HEATING_PROTOCOL_TELEMETRY_LEN ||
        payload[0] != HEATING_PROTOCOL_TELEMETRY ||
        payload[1] < HEATING_PROTOCOL_ROOM_ID_MIN ||
        payload[1] > HEATING_PROTOCOL_ROOM_ID_MAX) {
        return false;
    }

    uint8_t flags = payload[6];
    if ((flags & (uint8_t)~HEATING_PROTOCOL_TELEMETRY_FLAGS_MASK) != 0) {
        return false;
    }

    *out_room_id = payload[1];
    *out_temperature_centi_c = get_i32_be(&payload[2]);
    *out_buffered = (flags & HEATING_PROTOCOL_TELEMETRY_FLAG_BUFFERED) != 0;
    return true;
}

bool heating_protocol_decode_set_threshold(const uint8_t *payload,
                                           size_t payload_length,
                                           uint32_t *out_command_id,
                                           int32_t *out_threshold_centi_c)
{
    if (payload == NULL || out_command_id == NULL ||
        out_threshold_centi_c == NULL ||
        payload_length != HEATING_PROTOCOL_SET_THRESHOLD_LEN ||
        payload[0] != HEATING_PROTOCOL_SET_THRESHOLD) {
        return false;
    }

    *out_command_id = get_u32_be(&payload[1]);
    *out_threshold_centi_c = get_i32_be(&payload[5]);
    return true;
}

bool heating_protocol_decode_set_mode(const uint8_t *payload,
                                      size_t payload_length,
                                      uint32_t *out_command_id,
                                      bool *out_enabled)
{
    if (payload == NULL || out_command_id == NULL || out_enabled == NULL ||
        payload_length != HEATING_PROTOCOL_SET_MODE_LEN ||
        payload[0] != HEATING_PROTOCOL_SET_MODE ||
        (payload[5] != HEATING_PROTOCOL_MODE_OFF &&
         payload[5] != HEATING_PROTOCOL_MODE_ON)) {
        return false;
    }

    *out_command_id = get_u32_be(&payload[1]);
    *out_enabled = payload[5] == HEATING_PROTOCOL_MODE_ON;
    return true;
}

bool heating_protocol_decode_ota_check(const uint8_t *payload,
                                       size_t payload_length)
{
    return payload != NULL &&
           payload_length == HEATING_PROTOCOL_OTA_CHECK_LEN &&
           payload[0] == HEATING_PROTOCOL_OTA_CHECK;
}

bool heating_protocol_encode_telemetry(uint8_t *payload,
                                       size_t payload_capacity,
                                       uint8_t room_id,
                                       int32_t temperature_centi_c,
                                       bool buffered)
{
    if (payload == NULL || payload_capacity < HEATING_PROTOCOL_TELEMETRY_LEN ||
        room_id < HEATING_PROTOCOL_ROOM_ID_MIN ||
        room_id > HEATING_PROTOCOL_ROOM_ID_MAX) {
        return false;
    }

    payload[0] = HEATING_PROTOCOL_TELEMETRY;
    payload[1] = room_id;
    put_i32_be(&payload[2], temperature_centi_c);
    payload[6] = buffered ? HEATING_PROTOCOL_TELEMETRY_FLAG_BUFFERED : 0;
    return true;
}

bool heating_protocol_encode_ack(uint8_t *payload, size_t payload_capacity,
                                 uint32_t command_id, bool success)
{
    if (payload == NULL || payload_capacity < HEATING_PROTOCOL_ACK_LEN) {
        return false;
    }

    payload[0] = HEATING_PROTOCOL_ACK;
    put_u32_be(&payload[1], command_id);
    payload[5] = success ? HEATING_PROTOCOL_ACK_SUCCESS
                         : HEATING_PROTOCOL_ACK_FAILURE;
    return true;
}

static bool format_topic(char *topic, size_t capacity, const char *format, ...)
{
    if (topic == NULL || capacity == 0) {
        return false;
    }
    va_list args;
    va_start(args, format);
    int length = vsnprintf(topic, capacity, format, args);
    va_end(args);
    return length > 0 && (size_t)length < capacity;
}

bool heating_protocol_topic_telemetry(char *topic, size_t capacity, int room_id)
{
    return format_topic(topic, capacity, "%s/room/%d/telemetry",
                        CONFIG_TEAM_NAME, room_id);
}

bool heating_protocol_topic_all_telemetry(char *topic, size_t capacity)
{
    return format_topic(topic, capacity, "%s/room/+/telemetry",
                        CONFIG_TEAM_NAME);
}

bool heating_protocol_topic_set_threshold(char *topic, size_t capacity,
                                          int room_id)
{
    return format_topic(topic, capacity, "%s/room/%d/set_threshold",
                        CONFIG_TEAM_NAME, room_id);
}

bool heating_protocol_topic_set_mode(char *topic, size_t capacity, int room_id)
{
    return format_topic(topic, capacity, "%s/room/%d/set_mode",
                        CONFIG_TEAM_NAME, room_id);
}

bool heating_protocol_topic_ack(char *topic, size_t capacity)
{
    return format_topic(topic, capacity, "%s/ack", CONFIG_TEAM_NAME);
}

// Builds "<team>/room/<id>/<leaf>" or "<team>/display/<leaf>".
static bool format_node_topic(char *topic, size_t capacity, int room_id,
                              const char *leaf)
{
    if (room_id == HEATING_PROTOCOL_DISPLAY_NODE) {
        return format_topic(topic, capacity, "%s/display/%s",
                            CONFIG_TEAM_NAME, leaf);
    }
    if (room_id < HEATING_PROTOCOL_ROOM_ID_MIN ||
        room_id > HEATING_PROTOCOL_ROOM_ID_MAX) {
        return false;
    }
    return format_topic(topic, capacity, "%s/room/%d/%s",
                        CONFIG_TEAM_NAME, room_id, leaf);
}

bool heating_protocol_topic_ota(char *topic, size_t capacity, int room_id)
{
    return format_node_topic(topic, capacity, room_id, "ota");
}

bool heating_protocol_topic_ota_status(char *topic, size_t capacity,
                                       int room_id)
{
    return format_node_topic(topic, capacity, room_id, "ota_status");
}

bool heating_protocol_topic_version(char *topic, size_t capacity, int room_id)
{
    return format_node_topic(topic, capacity, room_id, "version");
}

bool heating_protocol_topic_node_status(char *topic, size_t capacity,
                                        const char *node_id)
{
    return node_id != NULL &&
           format_topic(topic, capacity,
                        NODE_STATUS_PREFIX_FORMAT "%s" NODE_STATUS_SUFFIX,
                        CONFIG_TEAM_NAME, node_id);
}

static bool is_lower_hex(char value)
{
    return (value >= '0' && value <= '9') || (value >= 'a' && value <= 'f');
}

bool heating_protocol_is_node_status_topic(const char *topic,
                                           size_t topic_length)
{
    char prefix[HEATING_PROTOCOL_TOPIC_MAX_LEN];
    if (topic == NULL ||
        !format_topic(prefix, sizeof(prefix), NODE_STATUS_PREFIX_FORMAT,
                      CONFIG_TEAM_NAME)) {
        return false;
    }
    size_t prefix_length = strlen(prefix);
    size_t suffix_length = sizeof(NODE_STATUS_SUFFIX) - 1U;
    if (topic_length != prefix_length + HEATING_PROTOCOL_NODE_ID_LEN + suffix_length ||
        memcmp(topic, prefix, prefix_length) != 0 ||
        memcmp(topic + prefix_length + HEATING_PROTOCOL_NODE_ID_LEN,
               NODE_STATUS_SUFFIX, suffix_length) != 0) {
        return false;
    }

    for (size_t i = 0; i < HEATING_PROTOCOL_NODE_ID_LEN; ++i) {
        if (!is_lower_hex(topic[prefix_length + i])) {
            return false;
        }
    }
    return true;
}
