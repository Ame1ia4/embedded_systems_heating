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
commit it. Both projects and the laptop host default to team name `grp07heat`;
keep this value the same for all clients. MQTT client IDs are generated from
the team name and each board's full Wi-Fi MAC address. The host and firmware
connect anonymously, so the broker must allow anonymous access.

The first heat-sensor image defaults to **Sensor room ID 1**. Before building
and flashing the second sensor, select **Sensor room ID 2** in `menuconfig`.
Each board must be flashed with its own room ID; do not use the same image for
both sensors.

The binary message formats, MQTT topics, and delivery guarantees are
documented in [docs/transfer_protocol.md](docs/transfer_protocol.md). The
protocol consists of telemetry (`0x01`), set threshold (`0x02`), and
acknowledgement (`0x03`); nodes also publish retained online status and use a
retained offline Last Will. Heating is controlled locally by each sensor.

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