# MQTT transfer protocol

The host sets a room's target temperature and switches the room's heat
control on or off. When heat control is on, the sensor controls its own
radiator automatically from its readings; the host never switches the radiator
itself. When it is off, the radiator stays off, but the sensor keeps reading
and publishing telemetry.

Telemetry, threshold, mode, acknowledgement and OTA check payloads are binary.
Each starts with one message-type byte. Node-status, version and OTA status
payloads are plain ASCII:

| Type | Message | Direction |
|---|---|---|
| `0x01` | Telemetry | Room sensor → display/host |
| `0x02` | Set threshold | Host → room sensor |
| `0x03` | Acknowledgement | Room sensor → host |
| `0x04` | Set mode (heat control on/off) | Host → room sensor |
| `0x05` | OTA check | Host → room sensor or display |

Multi-byte fields use network byte order (big-endian). Temperatures are signed
32-bit two's-complement integers in hundredths of a degree Celsius. Each MQTT
publication contains exactly one complete payload; no extra framing is used.

## Topics and delivery

| Message | Topic | QoS / retained |
|---|---|---|
| `set_threshold` | `<team>/room/<room_id>/set_threshold` | QoS 1, retained |
| `set_mode` | `<team>/room/<room_id>/set_mode` | QoS 1, retained |
| `ack` | `<team>/ack` | QoS 1, not retained |
| `telemetry` | `<team>/room/<room_id>/telemetry` | QoS 1, not retained |
| Node status | `<team>/node/<mac>/status` | QoS 1, retained |
| OTA check | `<team>/room/<room_id>/ota`, `<team>/display/ota` | QoS 1, not retained |
| Running version | `<team>/room/<room_id>/version`, `<team>/display/version` | QoS 1, retained |
| OTA status | `<team>/room/<room_id>/ota_status`, `<team>/display/ota_status` | QoS 1, not retained |

The host publishes threshold commands directly to the selected room's topic.
The sensor subscribes to its own threshold topic, applies a valid target to its
local PI controller, and acknowledges the command. Retaining the threshold
lets the sensor apply the latest target after reconnecting. The sensor keeps its
target only in RAM and has no default, so after a reboot the radiator stays off
until this retained message arrives; with no broker connection it stays off.
The host publishes `set_mode` the same way, and the sensor acknowledges it
once applied. Heat control starts **off** at boot and is kept only in RAM, so
after a reboot the radiator stays off until the retained `set_mode` (on) and
`set_threshold` have both arrived. The radiator heats only while heat control
is on and a target has been received.
The sensor publishes only valid readings (no error, 2–100 °C) as telemetry. The acknowledgement
confirms that the sensor applied the target; it does not mean the room has
reached it.

Each node uses its 12-character lowercase Wi-Fi MAC address (no separators) in
its node-status topic. The MQTT Last Will is `offline`, QoS 1 and retained.
After each successful connection, the node publishes `online` to the same
retained topic. The display subscribes to `<team>/node/+/status` and logs the
reported state. On an unexpected loss, `offline` appears only after the broker
detects the lost connection and publishes the will.

The display subscribes to room telemetry topics. It updates a room's freshness
timer only for a valid, live telemetry payload; a room with no readings becomes
stale 15 seconds after display startup, and a room with readings becomes stale
15 seconds after its last valid live sample. Buffered readings and MQTT
duplicate deliveries do not refresh the display's freshness timer. The sensor
flags a reading as buffered if it was taken while MQTT was down, or if it is
more than 2 seconds old when published (for example, queued behind a backlog
after a reconnect).

The sensor samples once per second but sends telemetry only when the
temperature differs from the last value sent (any change, even 0.01 C), or when
nothing has been sent for 5 seconds (`TELEMETRY_HEARTBEAT_MS`). The heartbeat
keeps a room with a steady temperature inside the display's 15-second freshness
window.

The sensor buffers up to 300 valid readings in RAM (at least five minutes,
longer when the temperature is steady). While MQTT is unavailable it drops the oldest sample
when the buffer fills; after reconnecting it replays the remaining samples
oldest first. The buffer is cleared by a device reboot.

Telemetry uses MQTT QoS 1. The sensor removes a reading from its local buffer
only after receiving the MQTT publish acknowledgement for that message. QoS 1
is at-least-once delivery, so subscribers may receive duplicates. The MQTT
publish acknowledgement confirms broker receipt; it does not confirm that
every subscriber processed the reading. Subscribers that require QoS 1 delivery
must request QoS 1 in their subscriptions. If ESP-MQTT expires an unacknowledged
outbox message, the sensor retries the still-buffered sample.

## Payload layouts

### `0x01` — Telemetry

| Offset | Size | Field |
|---:|---:|---|
| 0 | 1 byte | Message type (`0x01`) |
| 1 | 1 byte | Room ID (`1`–`9`) |
| 2 | 4 bytes | Temperature, signed int32 centi-C |
| 6 | 1 byte | Flags: bit 0 is `buffered`; other bits are reserved and must be zero |

For example, room 1 at 21.50 °C is `01 01 00 00 08 66 00`; the final byte is
`01` for a buffered sample. Receivers reject any other length.

### `0x02` — Set threshold

| Offset | Size | Field |
|---:|---:|---|
| 0 | 1 byte | Message type (`0x02`) |
| 1 | 4 bytes | Command ID, uint32 |
| 5 | 4 bytes | Target, signed int32 centi-C |

The command ID is generated by the host and echoed in the acknowledgement.
Targets are limited to 10.00–35.00 °C. For command ID `0x12345678` and target
22.00 °C, the payload is `02 12 34 56 78 00 00 08 98`.

### `0x03` — Acknowledgement

| Offset | Size | Field |
|---:|---:|---|
| 0 | 1 byte | Message type (`0x03`) |
| 1 | 4 bytes | Command ID, uint32 |
| 5 | 1 byte | Result: `0x00` failure, `0x01` success |

The host accepts only an acknowledgement matching its command ID. For command
ID `0x12345678`, success is `03 12 34 56 78 01`; failure ends in `00`.
The sensor reports failure for an out-of-range threshold or if it cannot queue
a valid command. If MQTT is down when an ack is ready, the sensor retries every
second, up to 10 times (about the host's default 10 s timeout), until the MQTT
client accepts it; from then on QoS 1 delivery applies. After 10 failed retries
the ack is dropped, because the host would ignore it. On reconnect the broker
re-delivers the retained `set_threshold`, and the sensor acks it again. A host
run with a longer `--timeout` still gets no ack retries after about 10 s. Malformed commands that cannot be decoded (including an
unknown message type) are ignored without an acknowledgement. Threshold values
must be in the inclusive range 10.00-35.00 C.

### `0x04` — Set mode

| Offset | Size | Field |
|---:|---:|---|
| 0 | 1 byte | Message type (`0x04`) |
| 1 | 4 bytes | Command ID, uint32 |
| 5 | 1 byte | Mode: `0x00` off, `0x01` on |

For command ID `0x12345678`, on is `04 12 34 56 78 01`; off ends in `00`. Any
other length or mode byte is malformed and ignored without an acknowledgement.
Acknowledgements, retries and retained re-delivery work as for `set_threshold`.

### `0x05` — OTA check

| Offset | Size | Field |
|---:|---:|---|
| 0 | 1 byte | Message type (`0x05`) |

The payload is exactly `05`; anything else is ignored. There is no command ID
and no `ack`: progress is reported on the node's `ota_status` topic.

## Over-the-air updates

The host asks one node to check for a newer image; it never sends a URL. Each
node downloads its image from `<CONFIG_OTA_BASE_URL>` over plain HTTP
(default base `http://10.245.198.252:8070`, the laptop that serves the images
for the demo):

| Node | Image |
|---|---|
| Heat-sensor node, room `<n>` | `heat_sensor_node_room<n>.bin` (room compiled in) |
| Display node | `display_node.bin` |

The OTA check is not retained, so it cannot re-run after a reconnect. A check
that arrives while one is already running, or while a new image is on
probation, is not run: the node replies `busy`. Before downloading the
rest of the image, the node reads its header and refuses it, without
installing anything, if:

- the project name differs from its own (a display image on a sensor, or the
  other way round): `failed wrong image <name>`;
- its version was rolled back on this board before:
  `failed <version> was rolled back before`;
- its version is not strictly newer (`MAJOR.MINOR.PATCH`, compared as numbers):
  `up_to_date`.

Otherwise it writes the image to the other app slot and publishes
`downloading <n>%` every 10 %, then `rebooting <version>`, and restarts. A
network or HTTP error publishes `failed <reason>` and the node keeps running
its current image. Sensing and heat control keep running during the download.

After the restart the new image is on probation. It must connect to MQTT within
60 s; a sensor must also produce one valid reading. If it passes it is kept and
publishes `valid <version>`. If not, it publishes `failed self-test <version>,
rolling back` (only if MQTT is up) and goes back to the previous image; if it
crashes first, the bootloader goes back on its own.
The radiator boots off, and the retained `set_threshold` and `set_mode` bring
heating back once MQTT reconnects. The telemetry RAM buffer is lost, as on any
reboot.

On every MQTT connection each node publishes its running version, for example
`1.0.1`, retained on its `version` topic.

## Host usage

Install the MQTT client dependency and set a room's target:

```powershell
python -m pip install -r external_host\requirements.txt
python external_host\host.py --room 1 --value 22.0
python external_host\host.py --room 1 --mode on
```

Each run sends either `--value` or `--mode` (`on` or `off`), not both.

`python external_host\host.py --monitor` displays live data instead: it
subscribes with QoS 1 to `<team>/room/+/telemetry` (or one room with `--room`)
and `<team>/node/+/status`, and prints each valid reading and status change.
It applies the same checks as the display node: a payload whose room differs
from its topic is ignored, and buffered and duplicate readings are labelled.
It subscribes again after every reconnect.
To update a node over the air:

```powershell
python external_host\host.py --room 1 --ota
python external_host\host.py --display --ota
```

The host prints the node's version and OTA status. It exits 0 on `valid ...`
(the new image passed its self-test) or `up_to_date`, and 1 on `failed ...`,
on `busy`,
on a rollback (after `rebooting X` the node reports a version other than X),
or after 120 seconds.

The host waits up to 10 seconds for a matching sensor acknowledgement. Set
`TEAM_NAME` and `BROKER_URI` environment variables to override the defaults.
