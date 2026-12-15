# embedded_systems_heating

## Evidence
### This section of the README may contain proof for requirement 7, that the system meets its real-time deadlines. Therefore, it may hold CSVs or other formats of results rather than code.

## MQTT room control

Both firmware projects use the shared Wi-Fi and MQTT settings from
`firmware/common/Kconfig.projbuild`. Configure the display project and sensor
project separately after setting up the ESP-IDF environment:

```powershell
idf.py -C firmware\display-node menuconfig
```

In **Project MQTT settings**, set the Wi-Fi SSID and password. Each project's
values are saved in its generated `sdkconfig`, which is gitignored; do not
commit it. Both projects and the laptop host default to team name `grp07heat`;
keep this value the same for all clients. MQTT client IDs are generated from
the team name and each board's full Wi-Fi MAC address. The host and firmware
connect anonymously, so the broker must allow anonymous access.

Each heat-sensor board needs its own room ID. The ID comes from a committed
overlay, `firmware/heat-sensor-node/sdkconfig.defaults.room_<n>`; a build
without one fails on purpose. Build each room in its own folder with its own
generated config (both gitignored), and set the Wi-Fi SSID and password once
per room in `menuconfig`:

```powershell
cd firmware\heat-sensor-node
$room = 2
$opts = "-B", "build_room_$room", "-D", "SDKCONFIG=sdkconfig.room_$room",
        "-D", "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.defaults.room_$room"
idf.py @opts menuconfig
idf.py @opts build flash monitor
```

Use `$room = 1` for the other board.

The binary message formats, MQTT topics, and delivery guarantees are
documented in [docs/transfer_protocol.md](docs/transfer_protocol.md). The
protocol consists of telemetry (`0x01`), set threshold (`0x02`), and
acknowledgement (`0x03`); nodes also publish retained online status and use a
retained offline Last Will. Heating is controlled locally by each sensor. A
sensor has no default target: after boot its radiator stays off until it
receives the room's retained `set_threshold`, so a sensor that cannot reach the
broker after a reboot does not heat.

To set a target temperature from a laptop, install `external_host/requirements.txt`
and run:

```powershell
python external_host\host.py --room 1 --value 22.0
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
and publish a `set_threshold` command to any room, and the sensors will accept
it if it is in the 10.00-35.00 C range. The firmware limits the damage only by
range-checking setpoints and keeping heating control local to each sensor.