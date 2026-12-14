# MQTT transfer protocol

The host sets a room's target temperature. Each sensor controls its own
radiator automatically from its readings; the host never sends heating on/off
commands.

The protocol has three message types: `set_threshold`, `ack`, and `telemetry`.
There is no `command` message type.

## Topics and delivery

| Message | Direction | Topic | QoS / retained |
|---|---|---|---|
| `set_threshold` | Host → display → room sensor | `<team>/set_threshold`, relayed to `<team>/room/<room_id>/set_threshold` | QoS 1; host publish is not retained, room relay is retained |
| `ack` | Room sensor → host | `<team>/ack` | QoS 1, not retained |
| `telemetry` | Room sensor → display/host | `<team>/room/<room_id>/telemetry` | QoS 0, not retained |

The display node validates each threshold and relays it to the selected room.
The sensor applies the threshold to its local PI controller, then acknowledges
the request. The acknowledgement confirms that the sensor applied the target;
it does not indicate that the measured temperature has reached it.

## `set_threshold`

```json
{
  "type": "set_threshold",
  "room_id": 1,
  "value": 22.0,
  "request_id": "001"
}
```

`room_id` must be 1–9. `value` is the target in Celsius, from 5.00 to 35.00
with at most two decimal places. `request_id` is a unique 1–36 character
alphanumeric, hyphen, or underscore identifier used to match the acknowledgement.

## `ack`

Successful application:

```json
{
  "type": "ack",
  "request_id": "001",
  "status": "success"
}
```

If the sensor cannot queue the request, it responds with `"status": "error"`.
The host ignores acknowledgements with a different request ID.

## `telemetry`

```json
{
  "type": "telemetry",
  "room_id": 1,
  "temperature": 21.5,
  "heating": true,
  "sensor_status": "online",
  "ts": 5000,
  "buf": false
}
```

`temperature` is `null` when the sensor cannot provide a valid reading.
`sensor_status` is `"online"` for a valid reading and `"offline"` otherwise.
`heating` reports the locally controlled radiator state. `ts` is the sample's
uptime in milliseconds. `buf: true` marks a sample buffered while MQTT was
disconnected; buffered telemetry does not refresh the display's 15-second
freshness timer.

## Host usage

Install the MQTT client dependency and set a room's target:

```powershell
python -m pip install -r external_host\requirements.txt
python external_host\host.py --room 1 --value 22.0
```

The host waits up to 10 seconds for a matching sensor acknowledgement. Set
`TEAM_NAME` and `BROKER_URI` environment variables to override the defaults.
