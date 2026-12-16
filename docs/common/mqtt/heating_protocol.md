# Heating protocol helpers

Code: [`heating_protocol.c`](../../../firmware/common/mqtt/heating_protocol.c) and [`heating_protocol.h`](../../../firmware/common/mqtt/heating_protocol.h). The wire format itself is in [protocol.md](../../protocol.md).

- `heating_protocol_encode_*()` / `heating_protocol_decode_*()` turn the binary
  payloads (telemetry, set threshold, ack, set mode) into C values and back.
  Multibyte fields are big-endian. Decoders reject wrong lengths and unknown
  bytes.
- `heating_protocol_topic_*()` build every topic from `CONFIG_TEAM_NAME`.
  Nodes must use these and never call `snprintf` for topics themselves.
  `HEATING_PROTOCOL_TOPIC_MAX_LEN` is the buffer size to use.
- `HEATING_PROTOCOL_QOS` (1) is used for every message and subscription.
- The Python host has its own copy in `external_host/protocol.py`. Keep the two in step.
