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
  common/              shared component: Wi-Fi, Kconfig, shared limits
    mqtt/                MQTT transport and protocol
    http/                OTA update and version comparison
    test/                host unit tests (Unity)
  heat-sensor-node/    ESP-IDF project for the two sensor boards
    sdkconfig.defaults.room_<n>   per-room ID overlay
    main/                app_main.c, pins.h, task_config.h
      sensing/           LM35 driver and sensor task
      control/           heat control and PI controller
      comms/             MQTT commands, acks, telemetry buffer and publisher
      timing/            timing and overload test (CONFIG_TIMING_TEST only)
  display-node/        ESP-IDF project for the display board
    main/                app_main.c, pins.h, rooms.h, task_config.h
      drivers/           LCD and button
      ui/                display and input tasks
      comms/             MQTT handler and room state
external_host/         laptop command-line tool (Python) and its unit tests
docs/                  architecture, protocol, one doc per module, evidence/
.github/workflows/     CI: builds all three images, runs cppcheck and the unit tests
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
without one fails on purpose. Build each room in its own folder with its own
`sdkconfig`, and set the Wi-Fi SSID and password once per room. For room 1:

```powershell
cd firmware\heat-sensor-node
idf.py -B build_room1 -D SDKCONFIG=build_room1\sdkconfig -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.defaults.room_1" build
idf.py -B build_room1 -p COM5 flash
```

Use `room_2` and `build_room2` for room 2. The overlay only fills in a missing
value, so never build two rooms from the same `sdkconfig`.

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

## Flashing (Windows)

Use the **ESP-IDF 6.1.1 PowerShell** shortcut: it sets `IDF_PATH` and puts
`idf.py` on the path. In CMD, write `%IDF_PATH%` instead of `$env:IDF_PATH`.
Find the board's port (`COM5` below) in Device Manager under "Ports (COM & LPT)".

The OTA partition table changed the flash layout. Do this **once per board**:

1. Delete the project's old `sdkconfig`, so the new `sdkconfig.defaults` apply.
   Note your Wi-Fi SSID and password first. Then set them again with
   `idf.py menuconfig`.
2. Erase and flash over USB. This writes the new bootloader and partition table.
   For a sensor, add the room's `-B`, `SDKCONFIG` and `SDKCONFIG_DEFAULTS`
   options shown above:

   ```powershell
   cd firmware\display-node      # or firmware\heat-sensor-node
   idf.py -p COM5 erase-flash flash
   ```

## Over-the-air updates

For the demo, the images are served from a laptop on the same network as the
boards. Each node downloads its image from `<OTA_BASE_URL>` (menuconfig,
**Project MQTT settings**; default `http://10.245.198.252:8070`, the demo
laptop): `heat_sensor_node_room<n>.bin` for the sensor in room `<n>` (the room
is compiled in, so each room has its own image), `display_node.bin` for the
display. It installs the image only if its version is newer. Details:
[docs/common/http/ota_update.md](docs/common/http/ota_update.md).

```powershell
python external_host\host.py --room 1 --ota       # one room's sensor
python external_host\host.py --display --ota      # the display
```

**Serving the images from the demo laptop.**

1. Give the laptop the address in `OTA_BASE_URL` on the demo network (check it
   with `ipconfig`). If it gets a different address, set `OTA_BASE_URL` to
   `http://<laptop IP>:8070` in `menuconfig` and reflash the boards over USB.
2. Put the images in one folder and serve it:
   `python -m http.server 8070`.
3. Allow Python through Windows Firewall on that network, and put the boards
   on the same network.

**Releasing an image.** Raise `FW_VERSION` in the project's `CMakeLists.txt`,
or override it with `-D PROJECT_VER=1.0.1`. The override applies to that
configure only; the next configure goes back to `FW_VERSION`, and the build
prints `Firmware version: ...` either way. Build each room's
sensor image as shown above, then copy it into the served folder under its
room's name:

```powershell
Copy-Item build_room1\heat_sensor_node.bin heat_sensor_node_room1.bin
```

Serve `heat_sensor_node_room1.bin`, `heat_sensor_node_room2.bin` and
`display-node\build\display_node.bin`. Serve only those files: not
`bootloader.bin`, not `partition-table.bin`, and not a merged image. Serving
one room's image under the other room's name would move that board to the
wrong room.

**Practising without new versions.** Serve version `1.0.1` once. Then reset
the board to `1.0.0` over USB as often as you like:

```powershell
cd firmware\heat-sensor-node
idf.py -B build_old -D SDKCONFIG=build_room1\sdkconfig -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.defaults.room_1" -D PROJECT_VER=1.0.0 build   # once
idf.py -B build_old -p COM5 flash                  # reset: about 20 s
python ..\..\external_host\host.py --room 1 --ota # 1.0.0 -> 1.0.1
```

`flash` rewrites `otadata`, so the board boots the old image again. To build
the `1.0.1` image, build `build_new` like `build_old` above with
`-D PROJECT_VER=1.0.1`; both build folders share room 1's `sdkconfig`.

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

### Evidence

Real-time deadline results for requirement 7 go in
[docs/evidence/](docs/evidence/README.md).

## Known limitations: security

Security is out of scope for this project. The system is **not secure**, and
should only run on a class or test network.

- **MQTT has no authentication or encryption** (`mqtt://`, port 1883, no TLS,
  anonymous). Anyone who can reach the broker can read all telemetry and
  publish under the team prefix. They can set any room's target (still only
  10.00-35.00 C) or mode, fake telemetry so a room looks fresh, fake node
  status, and fake an ack, which makes the host report success.
- **OTA images are not signed** and come over plain HTTP. Anyone on the broker
  can make a node check for an update. A node installs only a newer image with
  its own project name from its configured URL, but anyone who can change that
  file or intercept the HTTP download can install their own firmware.
- **The Wi-Fi password is in every firmware image.** `CONFIG_WIFI_PASSWORD` is
  compiled into the app, so anyone who downloads the OTA `.bin` can read it.
  Use a network whose password you don't mind sharing.
- **Secure Boot and Flash Encryption are off.** Anyone with USB access can
  read or replace the firmware. Do not enable them on the class boards: they
  burn eFuses, which can't be undone.

What limits the damage: setpoints are range-checked, control runs locally on
each sensor and fails safe (radiator off), and an OTA image that fails its
self-test rolls back.
