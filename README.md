# embedded_systems_heating

## Evidence
### This section of the README may contain proof for requirement 7, that the system meets its real-time deadlines. Therefore, it may hold CSVs or other formats of results rather than code.

## MQTT room temperatures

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
flashing each board before changing the setting for the other board. The
display node subscribes to `<team>/room/+/temperature`; each sensor publishes
retained messages to `<team>/room/<id>/temperature`. The payload is a signed
integer in hundredths of a degree Celsius (for example, `2145` means 21.45 C).
Samples are taken every five seconds and queued before publishing so network
activity does not block the sensing task.

The display application currently receives and logs room readings. Physical
display rendering and button-based room selection remain to be implemented
once the display and button hardware/pins are specified.