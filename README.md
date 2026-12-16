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
tools/build.ps1        build / flash / menuconfig helper for either node
.github/workflows/     CI: builds all three images and runs cppcheck
```

## Quick start

From an ESP-IDF PowerShell, at the repository root:

```powershell
tools\build.ps1 -Node display menuconfig          # set Wi-Fi SSID and password
tools\build.ps1 -Node display build flash monitor
tools\build.ps1 -Node sensor -Room 1 menuconfig
tools\build.ps1 -Node sensor -Room 1 build flash monitor
```

## MQTT room control

Both firmware projects use the shared Wi-Fi and MQTT settings from
`firmware/common/Kconfig.projbuild`. Configure the display project and sensor
project separately after setting up the ESP-IDF environment:

```powershell
tools\build.ps1 -Node display menuconfig
```

In **Project MQTT settings**, set the Wi-Fi SSID and password. Each project's
values are saved in its generated `sdkconfig`, which is gitignored; do not
commit it. Both projects and the laptop host default to team name `grp07heat`;
keep this value the same for all clients. MQTT client IDs are generated from
the team name and each board's full Wi-Fi MAC address. The host and firmware
connect anonymously, so the broker must allow anonymous access.

Each heat-sensor board needs its own room ID. The ID comes from a committed
overlay, `firmware/heat-sensor-node/sdkconfig.defaults.room_<n>`; a build
without one fails on purpose. `tools\build.ps1 -Node sensor -Room <n>` builds
each room in its own folder (`build_room_<n>`) with its own generated config
(`sdkconfig.room_<n>`), both gitignored, so set the Wi-Fi SSID and password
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

To set a target temperature from a laptop, install `external_host/requirements.txt`
and run:

```powershell
python external_host\host.py --room 1 --value 22.0
python external_host\host.py --room 1 --mode on
```

The host waits up to 10 seconds for the sensor's matching acknowledgement.
Set `TEAM_NAME` and `BROKER_URI` environment variables to override the defaults.

The display node drives an LCD1602 and a push button (pins in
`firmware/display-node/main/pins.h`); the button cycles through the rooms. The
LCD still shows placeholder temperatures and setpoints: received readings and
stale-room changes are only logged for now. The display keeps running if Wi-Fi
or MQTT is unavailable.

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

### Security limitation

The broker connection is anonymous and unencrypted (`mqtt://`, port 1883, no
TLS or credentials). Anyone with access to the broker can read all telemetry
and publish a `set_threshold` or `set_mode` command to any room, and the sensors will accept
a threshold if it is in the 10.00-35.00 C range. The firmware limits the damage only by
range-checking setpoints and keeping heating control local to each sensor.

### Evidence

Real-time deadline results for requirement 7 go in
[docs/evidence/](docs/evidence/README.md).
