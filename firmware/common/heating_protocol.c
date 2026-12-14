#include "heating_protocol.h"

#include <stdarg.h>
#include <stdio.h>

#include "sdkconfig.h"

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
        (payload_length != HEATING_PROTOCOL_TELEMETRY_LEGACY_LEN &&
         payload_length != HEATING_PROTOCOL_TELEMETRY_LEN) ||
        payload[0] != HEATING_PROTOCOL_TELEMETRY ||
        payload[1] < HEATING_PROTOCOL_ROOM_ID_MIN ||
        payload[1] > HEATING_PROTOCOL_ROOM_ID_MAX) {
        return false;
    }

    bool buffered = false;
    if (payload_length == HEATING_PROTOCOL_TELEMETRY_LEN) {
        uint8_t flags = payload[6];
        if ((flags & (uint8_t)~HEATING_PROTOCOL_TELEMETRY_FLAGS_MASK) != 0) {
            return false;
        }
        buffered =
            (flags & HEATING_PROTOCOL_TELEMETRY_FLAG_BUFFERED) != 0;
    }

    *out_room_id = payload[1];
    *out_temperature_centi_c = get_i32_be(&payload[2]);
    *out_buffered = buffered;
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

bool heating_protocol_topic_ack(char *topic, size_t capacity)
{
    return format_topic(topic, capacity, "%s/ack", CONFIG_TEAM_NAME);
}

bool heating_protocol_topic_node_status(char *topic, size_t capacity,
                                        const char *node_id)
{
    return node_id != NULL &&
           format_topic(topic, capacity, "%s/node/%s/status",
                        CONFIG_TEAM_NAME, node_id);
}
