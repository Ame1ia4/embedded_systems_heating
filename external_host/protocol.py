"""Binary MQTT payload encoding and decoding for the heating controller."""

import struct


TELEMETRY = 0x01
SET_THRESHOLD = 0x02
ACK = 0x03
SET_MODE = 0x04
ACK_FAILURE = 0
ACK_SUCCESS = 1
MODE_OFF = 0
MODE_ON = 1


def encode_set_threshold(command_id, threshold_centi_c):
    if not 0 <= command_id <= 0xFFFFFFFF:
        raise ValueError("command_id must fit in uint32")
    if not -0x80000000 <= threshold_centi_c <= 0x7FFFFFFF:
        raise ValueError("threshold must fit in int32")
    return struct.pack(">BIi", SET_THRESHOLD, command_id, threshold_centi_c)


def encode_set_mode(command_id, enabled):
    if not 0 <= command_id <= 0xFFFFFFFF:
        raise ValueError("command_id must fit in uint32")
    return struct.pack(">BIB", SET_MODE, command_id,
                       MODE_ON if enabled else MODE_OFF)


def decode_ack(payload):
    if len(payload) != 6:
        return None
    message_type, command_id, status = struct.unpack(">BIB", payload)
    if message_type != ACK or status not in (ACK_FAILURE, ACK_SUCCESS):
        return None
    return command_id, status == ACK_SUCCESS
