"""Binary MQTT payload encoding and decoding for the heating controller."""

import struct


TELEMETRY = 0x01
SET_THRESHOLD = 0x02
ACK = 0x03
SET_MODE = 0x04
OTA_CHECK = 0x05
ACK_FAILURE = 0
ACK_SUCCESS = 1
MODE_OFF = 0
MODE_ON = 1
TELEMETRY_LEN = 7
TELEMETRY_FLAG_BUFFERED = 0x01
ROOM_ID_MIN = 1
ROOM_ID_MAX = 9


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


def encode_ota_check():
    return bytes([OTA_CHECK])


def decode_ack(payload):
    if len(payload) != 6:
        return None
    message_type, command_id, status = struct.unpack(">BIB", payload)
    if message_type != ACK or status not in (ACK_FAILURE, ACK_SUCCESS):
        return None
    return command_id, status == ACK_SUCCESS


def decode_telemetry(payload):
    """Return (room_id, temperature_centi_c, buffered), or None if malformed.

    Applies the same checks as heating_protocol_decode_telemetry() in the firmware.
    """
    if len(payload) != TELEMETRY_LEN:
        return None
    message_type, room_id, temperature_centi_c, flags = struct.unpack(
        ">BBiB", payload)
    if message_type != TELEMETRY:
        return None
    if not ROOM_ID_MIN <= room_id <= ROOM_ID_MAX:
        return None
    if flags & ~TELEMETRY_FLAG_BUFFERED:
        return None
    return room_id, temperature_centi_c, bool(flags & TELEMETRY_FLAG_BUFFERED)
