# embedded_systems_heating

Per-room home heating controller. Two **heat-sensor nodes** read an LM35 and
switch a radiator (an LED) with a PI controller. A **display node** shows the
rooms on an LCD1602. A laptop **host** script sets each room's target and mode.
Everything talks through one MQTT broker. Firmware is C on ESP-IDF v6.1.1
(ESP32, DFRobot FireBeetle).

See [docs/architecture.md](docs/architecture.md) for the big picture. See
[docs/README.md](docs/README.md) for every module doc.

## Repository layout

```
firmware/
  common/              shared component: Wi-Fi, MQTT transport, protocol, Kconfig
  heat-sensor-node/    ESP-IDF project, flashed to both sensor boards
    main/                app_main.c, pins.h, task_config.h
      sensing/           LM35 driver and sensor task
      control/           heat control and PI controller
      comms/             MQTT commands, acks, telemetry buffer and publisher
    sdkconfig.defaults.room_<n>   per-room ID overlay
  display-node/        ESP-IDF project for the display board
    main/                app_main.c, pins.h, rooms.h, task_config.h
      drivers/           LCD and button
      ui/                display and input tasks
      comms/             MQTT handler and room state
external_host/         laptop command-line tool (Python) and its unit tests
docs/                  architecture, protocol, one doc per module, evidence/
.github/workflows/     CI: builds all three images and runs cppcheck
```

## MQTT room control

Both firmware projects use the shared Wi-Fi and MQTT settings from
`firmware/common/Kconfig.projbuild`.

Using idf.py menuconfig, navigate to **Project MQTT settings**, and set the Wi-Fi SSID and password. Each project's values are saved in its generated `sdkconfig`, which is gitignored; do not
commit it. Both projects and the laptop host default to team name `grp07heat`;
keep this value the same for all clients. MQTT client IDs are generated from
the team name and each board's full Wi-Fi MAC address. The host and firmware
connect anonymously, so the broker must allow anonymous access.

Each heat-sensor board needs its own room ID. The ID comes from a committed
overlay, `firmware/heat-sensor-node/sdkconfig.defaults.room_<n>`; a build
without one fails on purpose. Set the Wi-Fi SSID and password
once per room in `menuconfig`.

The binary message formats, MQTT topics, and delivery guarantees are
documented in [docs/protocol.md](docs/protocol.md). The
protocol consists of telemetry (`0x01`), set threshold (`0x02`),
acknowledgement (`0x03`) and set mode (`0x04`); nodes also publish retained
online status and use a retained offline Last Will. Heating is controlled locally by each sensor. A
sensor has no default target: after boot its radiator stays off until it
receives the room's retained `set_threshold`, and heat control starts off until
a retained `set_mode` turns it on, so a sensor that cannot reach the broker
after a reboot does not heat.

### Running the host (`external_host/host.py`)

The host is a command-line tool on a laptop. It does one of two jobs: it
**sends a command** to one room and waits for the sensor's acknowledgement,
or it **monitors** live telemetry and node status. Run every command from the
repository root. Install the dependency once:

```powershell
python -m pip install -r external_host\requirements.txt
```

#### 1. Start the live monitor (dashboard)

Open a terminal and leave the monitor running while you work, so you can
see what every board is doing:

```powershell
python external_host\host.py --monitor            # all rooms
python external_host\host.py --monitor --room 1   # room 1 only
```


- `node <mac>  online|offline` is each board's retained status. `offline` is
  the board's Last Will: the broker publishes it when the board drops off
  without disconnecting cleanly, which can take up to the MQTT keepalive time.
- `(buffered)` means the sensor stored the reading while it was offline and
  sent it later. `(duplicate)` means the broker re-delivered a QoS 1 message.
- A sensor sends a reading when the value changes, or at least every 5 s.
  If a room is silent for 15 s, the LCD shows `Stale`.
- If the broker connection drops, the monitor reconnects and resubscribes by
  itself. Press Ctrl+C to stop it.

#### 2. Send commands

In a second terminal, set a room's target and then turn its heat control on:

```powershell
python external_host\host.py --room 1 --value 22.5   # target 22.50 C
python external_host\host.py --room 1 --mode on      # start heating control
python external_host\host.py --room 1 --mode off     # radiator off, sensor keeps reporting
```

- A room heats only after it has **both** a target and `--mode on`. Both start
  unset/off at boot, so the order does not matter, but both are needed.
- `--value` must be 10.00–35.00 °C with at most two decimal places.
- Each command waits up to 10 s for the sensor's acknowledgement. A success
  ack means the sensor **applied** the target, not that the room has reached
  it. Watch the monitor to see the temperature change.
- Exit codes: `0` acknowledged, `1` failed (no ack, failure ack, or MQTT
  error), `2` invalid arguments (nothing is sent).

#### Options

| Option | Default | Meaning |
|---|---|---|
| `--room <1-9>` | required for commands | Room to command; with `--monitor`, filters to that room |
| `--value <C>` | | Set the target temperature |
| `--mode on\|off` | | Switch the room's heat control on or off |
| `--monitor` | | Show live telemetry and node status |
| `--timeout <s>` | `10` | How long to wait for the ack |
| `--team <name>` | `grp07heat` (or `TEAM_NAME`) | Topic prefix; must match the firmware |
| `--broker <uri>` | `mqtt://alderaan.software-engineering.ie:1883` (or `BROKER_URI`) | `mqtt://` or `tcp://` URI |

Use only one of `--value`, `--mode` and `--monitor` per run.

#### Things to know

- **Commands are retained.** The broker keeps the last target and mode for
  each room and re-delivers them whenever the sensor reconnects or reboots.
  A room keeps its last command until you send a new one. To leave a room
  safe after a demo, send `--mode off`.
- **No ack does not mean nothing happened.** If the sensor is offline, the host
  times out (`No ack received ...`, exit 1), but the broker still keeps the
  retained command, and the sensor applies it when it comes back. Check the
  monitor for `node <mac>  online` before sending.
- **Team name must match.** If the host uses a different `--team` than the
  firmware, commands go to topics nobody listens to and the monitor shows
  nothing.

The display node drives an LCD1602 and a push button (pins in
`firmware/display-node/main/pins.h`); the button cycles through the rooms. The
LCD shows the selected room's last live temperature received over MQTT, and
`Live`, `Stale` (nothing for 15 s) or `No data`. The display keeps running if
Wi-Fi or MQTT is unavailable.

### ESP-MQTT dependency

In ESP-IDF v6 the ESP-MQTT client is no longer bundled with IDF; it is a
managed component (`espressif/mqtt`, declared in
`firmware/common/idf_component.yml`). `idf.py build` downloads it into
`managed_components/` automatically. Each project's `dependencies.lock` is
committed so every build uses the same component version.

### Tests

The host-side protocol and command tool have unit tests. From the repository
root:

```powershell
python -m pip install -r external_host\requirements.txt
python -m unittest discover -s external_host/tests -t .
```

If the tests fail with `ModuleNotFoundError: No module named 'paho'`, the
`pip install` step was skipped or went to a different Python.

### Host tests (manual)

These checks exercise `host.py` against the real system. Keep the monitor
running in another terminal throughout.

#### Invalid input: rejected by the host

The host checks its arguments before connecting, so none of these reach the
broker. Each prints an error and exits with code `2`. Check the code in
PowerShell with `$LASTEXITCODE`.

| Command | Expected error |
|---|---|
| `--room 1 --value 9.99` | `--value must be between 10.00 and 35.00 C` |
| `--room 1 --value 35.01` | `--value must be between 10.00 and 35.00 C` |
| `--room 1 --value abc` | `argument --value: threshold must be a decimal number` |
| `--room 1 --value nan` | `--value must be a finite number` |
| `--room 0 --value 22` | `argument --room: invalid choice: 0 ...` |
| `--monitor --value 22` | `argument --value: not allowed with argument --monitor` |
| `--room 1 --value 22 --broker http://x` | `Broker URI must use mqtt:// or tcp:// and include a hostname.` |

Run each one as `python external_host\host.py <command>`.

#### Valid input: accepted by the sensor

With room 1's sensor online, each of these should print a success line and
exit with `0`:

| Command | Expected output |
|---|---|
| `--room 1 --value 10.00` (lower limit) | `Updated room 1 threshold to 10.00 C.` |
| `--room 1 --value 35.00` (upper limit) | `Updated room 1 threshold to 35.00 C.` |
| `--room 1 --value 22.5` | `Updated room 1 threshold to 22.5 C.` |
| `--room 1 --mode on` | `Room 1 heat control is on.` |
| `--room 1 --mode off` | `Room 1 heat control is off.` |

With mode on and the target above the room temperature, the radiator LED
should start switching. With mode off, the LED stays off, but the monitor still
shows the room's telemetry.

#### Out-of-range target: rejected by the sensor

The host never sends an out-of-range target, so to test the sensor's own
check, publish one directly. This script sends 40.00 °C to room 1 **without
retain**, so the room's stored target on the broker is not replaced:

```powershell
@'
import secrets, sys, threading
sys.path.insert(0, "external_host")
import paho.mqtt.client as mqtt
from protocol import decode_ack, encode_set_threshold

TEAM, ROOM, CENTI_C = "grp07heat", 1, 4000  # 40.00 C, above the 35.00 C limit
command_id = secrets.randbits(32)
done = threading.Event()

def on_connect(client, userdata, flags, reason_code, properties):
    client.subscribe(f"{TEAM}/ack", qos=1)

def on_subscribe(client, userdata, mid, reason_codes, properties):
    client.publish(f"{TEAM}/room/{ROOM}/set_threshold",
                   encode_set_threshold(command_id, CENTI_C), qos=1, retain=False)

def on_message(client, userdata, message):
    ack = decode_ack(message.payload)
    if ack and ack[0] == command_id:
        print("ack:", "success" if ack[1] else "failure")
        done.set()

client = mqtt.Client(callback_api_version=mqtt.CallbackAPIVersion.VERSION2)
client.on_connect, client.on_subscribe, client.on_message = on_connect, on_subscribe, on_message
client.connect("alderaan.software-engineering.ie", 1883)
client.loop_start()
if not done.wait(10):
    print("no ack within 10 s")
client.loop_stop()
'@ | python -
```

Expected: `ack: failure`, and the sensor logs
`Rejecting out-of-range threshold request`. The sensor keeps its previous
target. Change `CENTI_C` to `999` (9.99 °C) to test the lower limit.

#### Sensor offline

Unplug room 1's sensor and wait for `node <mac>  offline` on the monitor. Then
run `--room 1 --value 21`. Expected: `No ack received for command_id=0x...`,
exit code `1`. Plug the sensor back in. It should come back `online`, apply the
retained 21 °C target, and log `Applied threshold 21.00 C`.

### Security limitation

The broker connection is anonymous and unencrypted (`mqtt://`, port 1883, no
TLS or credentials). Anyone with access to the broker can read all telemetry
and publish a `set_threshold` or `set_mode` command to any room, and the sensors will accept
a threshold if it is in the 10.00-35.00 C range. The firmware limits the damage only by
range-checking setpoints and keeping heating control local to each sensor.

### Evidence

Real-time deadline results for requirement 7 go in
[docs/evidence/](docs/evidence/README.md).
