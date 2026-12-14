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

The host/display/sensor message formats, MQTT topics, and delivery guarantees
are documented in [docs/transfer_protocol.md](docs/transfer_protocol.md).
The protocol consists of `set_threshold`, `ack`, and `telemetry`; heating is
controlled locally by each sensor.

To set a target temperature from a laptop, install `external_host/requirements.txt`
and run:

```powershell
python external_host\host.py --room 1 --value 22.0
```

The host waits up to 10 seconds for the sensor's matching acknowledgement.
Set `TEAM_NAME` and `BROKER_URI` environment variables to override the defaults.

The display application currently logs readings and stale-room changes;
physical display rendering and button-based room selection remain pending
selection of display/button hardware and pins.