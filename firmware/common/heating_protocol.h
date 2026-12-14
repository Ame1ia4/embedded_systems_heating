#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define HEATING_PROTOCOL_TELEMETRY_LEGACY_LEN 6U
#define HEATING_PROTOCOL_TELEMETRY_LEN 7U
#define HEATING_PROTOCOL_SET_THRESHOLD_LEN 9U
#define HEATING_PROTOCOL_ACK_LEN 6U

enum {
    HEATING_PROTOCOL_TELEMETRY = 0x01,
    HEATING_PROTOCOL_SET_THRESHOLD = 0x02,
    HEATING_PROTOCOL_ACK = 0x03,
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
bool heating_protocol_encode_telemetry(uint8_t *payload,
                                       size_t payload_capacity,
                                       uint8_t room_id,
                                       int32_t temperature_centi_c,
                                       bool buffered);
bool heating_protocol_encode_ack(uint8_t *payload, size_t payload_capacity,
                                 uint32_t command_id, bool success);
