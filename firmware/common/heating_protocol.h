#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define HEATING_PROTOCOL_TELEMETRY_LEN 7U
#define HEATING_PROTOCOL_SET_THRESHOLD_LEN 9U
#define HEATING_PROTOCOL_ACK_LEN 6U
#define HEATING_PROTOCOL_SET_MODE_LEN 6U

// Every protocol message and subscription uses QoS 1 (docs/transfer_protocol.md).
#define HEATING_PROTOCOL_QOS 1
#define HEATING_PROTOCOL_TOPIC_MAX_LEN 128U
#define HEATING_PROTOCOL_ROOM_ID_MIN 1
#define HEATING_PROTOCOL_ROOM_ID_MAX 9
// Node ID: the Wi-Fi MAC as 12 lowercase hex digits.
#define HEATING_PROTOCOL_NODE_ID_LEN 12U

enum {
    HEATING_PROTOCOL_TELEMETRY = 0x01,
    HEATING_PROTOCOL_SET_THRESHOLD = 0x02,
    HEATING_PROTOCOL_ACK = 0x03,
    HEATING_PROTOCOL_SET_MODE = 0x04,
};

enum {
    HEATING_PROTOCOL_MODE_OFF = 0,
    HEATING_PROTOCOL_MODE_ON = 1,
};

enum {
    HEATING_PROTOCOL_ACK_FAILURE = 0,
    HEATING_PROTOCOL_ACK_SUCCESS = 1,
};

enum {
    HEATING_PROTOCOL_TELEMETRY_FLAG_BUFFERED = 0x01,
    HEATING_PROTOCOL_TELEMETRY_FLAGS_MASK =
        HEATING_PROTOCOL_TELEMETRY_FLAG_BUFFERED,
};

bool heating_protocol_decode_telemetry(const uint8_t *payload,
                                       size_t payload_length,
                                       uint8_t *out_room_id,
                                       int32_t *out_temperature_centi_c,
                                       bool *out_buffered);
bool heating_protocol_decode_set_threshold(const uint8_t *payload,
                                           size_t payload_length,
                                           uint32_t *out_command_id,
                                           int32_t *out_threshold_centi_c);
// Rejects any mode byte other than off or on.
bool heating_protocol_decode_set_mode(const uint8_t *payload,
                                      size_t payload_length,
                                      uint32_t *out_command_id,
                                      bool *out_enabled);
bool heating_protocol_encode_telemetry(uint8_t *payload,
                                       size_t payload_capacity,
                                       uint8_t room_id,
                                       int32_t temperature_centi_c,
                                       bool buffered);
bool heating_protocol_encode_ack(uint8_t *payload, size_t payload_capacity,
                                 uint32_t command_id, bool success);

// Topic builders: write "<team>/..." into topic; false if it does not fit.
bool heating_protocol_topic_telemetry(char *topic, size_t capacity, int room_id);
bool heating_protocol_topic_all_telemetry(char *topic, size_t capacity);
bool heating_protocol_topic_set_threshold(char *topic, size_t capacity,
                                          int room_id);
bool heating_protocol_topic_set_mode(char *topic, size_t capacity, int room_id);
bool heating_protocol_topic_ack(char *topic, size_t capacity);
// node_id is the 12-digit MAC, or "+" to match every node.
bool heating_protocol_topic_node_status(char *topic, size_t capacity,
                                        const char *node_id);
// True if topic is "<team>/node/<node id>/status" for any valid node ID.
bool heating_protocol_is_node_status_topic(const char *topic,
                                           size_t topic_length);
