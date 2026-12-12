# embedded_systems_heating

## Evidence
### This section of the README may contain proof for requirement 7, that the system meets its real-time deadlines. Therefore, it may hold CSVs or other formats of results rather than code.

## MQTT room control

Both firmware projects use the shared Wi-Fi and MQTT settings from
`firmware/common/Kconfig.projbuild`. Configure the display project and sensor
project separately after setting up the ESP-IDF environment:

```powershell
idf.py -C firmware\display-node menuconfig
idf.py -C firmware\heat-sensor-node menuconfig
```

In **Project MQTT settings**, set the Wi-Fi SSID and password. Each project's
values are saved in its generated `sdkconfig`, which is gitignored; do not
commit it. MQTT client IDs are generated from the team name and each board's
full Wi-Fi MAC address.

Each heat-sensor image has a **Sensor room ID** from 1 to 9. Give the two
sensors different IDs by selecting the ID in `menuconfig`, then building and
flashing each board before changing the setting for the other board.

The host publishes QoS 1, non-retained commands to `<team>/cmd`, for example:

```json
{"seq":12,"room":1,"threshold":21.0,"enabled":true}
```

The display validates the sequence, room, and 5.00-35.00 C threshold; it
publishes a QoS 1 acknowledgement to `<team>/ack` and relays a valid setpoint
as a retained QoS 1 message to `<team>/room/<id>/setpoint`. Sensors subscribe
to their own setpoint topic and apply it through a command queue. Sequence
numbers are unsigned 32-bit integers; exact duplicates are acknowledged
idempotently, conflicting/replayed sequence numbers are rejected.
`ok:true` is sent after the broker confirms the retained relay; it confirms
the display-to-broker handoff, not sensor receipt or physical heater actuation.

Sensors publish unretained QoS 0 JSON to `<team>/room/<id>/telemetry` every
five seconds. `buf:true` means the sample was held while MQTT was unavailable;
the display does not treat it as fresh telemetry. A room becomes stale after
15 seconds without a live sample. The heater actuator is not defined yet, so
the current telemetry reports `"heater":null`; `enabled` and `threshold` show
the applied control settings, not physical heater output.

To send a command from a laptop, install `external_host/requirements.txt` and
run:

```powershell
# Step 1: prove sensor setpoint subscription/retention without the relay
python external_host\host.py --room 1 --threshold 21.0 --enabled --direct

# Step 2: exercise command -> display ack/relay -> sensor
python external_host\host.py --room 1 --threshold 21.0 --enabled
python external_host\host.py --room 1 --threshold 21.0 --no-enabled
```

`--direct` publishes a retained setpoint and waits for the broker's QoS 1
acknowledgement; it is the step-1 fallback and does not use the command relay.
Normal mode subscribes to the app ack topic before publishing, waits up to 10
seconds for the matching `seq`, and persists its sequence counter in a
gitignored local state file. Set `TEAM_NAME` and `BROKER_URI` environment
variables to override the defaults.

The display application currently logs readings and stale-room changes;
physical display rendering and button-based room selection remain pending
selection of display/button hardware and pins.