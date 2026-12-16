# OTA update

Code: [`ota_update.c`](../../../firmware/common/http/ota_update.c) and
[`fw_version.c`](../../../firmware/common/http/fw_version.c). Both nodes use
them. The MQTT side (topics, statuses, what the host sees) is in
[protocol.md](../../protocol.md#over-the-air-updates).

## How an update works

1. **The host sends a check.** The node's MQTT handler calls
   `ota_update_request_check()`. It only sets a task-notification bit, so it
   never blocks the MQTT task. A check that arrives while one is running is
   refused.
2. **The `ota` task downloads the image.** It runs at priority 2, below
   sensing and control, with its stack and priority set in each node's
   `task_config.h`. It fetches `<CONFIG_OTA_BASE_URL>/<project name>.bin`
   (sensors: `heat_sensor_node_room<n>.bin`, since the room is compiled in)
   with `esp_https_ota`, and checks the image header before downloading the
   rest (see [protocol.md](../../protocol.md#over-the-air-updates)).
   `fw_version_is_newer()` compares `MAJOR.MINOR.PATCH` as numbers, and
   refuses anything malformed.
3. **The image goes into the other slot.** `partitions.csv` has two app slots,
   `ota_0` and `ota_1`. The download writes the slot we are **not** running
   from, one 4 KB sector at a time, so a power cut or a bad download never
   touches the working firmware. `esp_https_ota_finish()` checks the image
   and only then tells the bootloader (through `otadata`) to boot the new slot.
4. **The new image proves itself.** After the restart the image is
   `PENDING_VERIFY`. The `ota` task waits up to `OTA_SELF_TEST_TIMEOUT_MS`
   (60 s, `heating_config.h`) for MQTT to connect, and for the node's own
   `self_test` callback to pass. The sensor's callback needs one valid
   reading; the display has none. If the test passes, the image is marked
   valid. If it fails, the task rolls back and reboots. If the board crashes
   before deciding, the bootloader rolls back by itself
   (`CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE`).

   Only the `ota` task confirms an image. If it never starts, the new image
   runs normally but stays `PENDING_VERIFY`, and the bootloader rolls it back
   on the next reset. This happens when `ota_update_start()` fails on either
   node, and on the sensor when `telemetry_publish_init()` or
   `sensor_mqtt_init()` fails, because OTA is then skipped. Rolling back is the safe choice: an image that cannot run OTA
   could not take a fix over the air either. `ota_update_warn_if_unconfirmed()`
   logs a warning when this happens. The host sees no `valid` status and times
   out.

`ota_update_request_version_publish()` is called on every MQTT connection. It
makes the `ota` task publish the running version (retained), so a publish
never runs inside the MQTT event handler.

If a check arrives while one is running, or while a new image is on
probation, `ota_update_request_check()` returns false and queues `busy` on
`ota_status` with `common_mqtt_enqueue()`, which never waits on the network.
The host reports it and exits 1 at once instead of waiting 120 s.
Anyone on the broker can send requests, so these refusals are counted, not
logged: `ota_update_log_stats_if_changed()` reports them from each node's
`app_main` every 30 s, only when they changed. Invalid requests count as
`messages_rejected` in the node's MQTT module.

## Versions

Each project's `CMakeLists.txt` sets `FW_VERSION` (now `1.0.0`). Raise it
for every image you want boards to install. To build one version without
editing the file, use `idf.py -B build_new -D PROJECT_VER=1.0.1 build`.
The override applies to that configure only: `CMakeLists.txt` removes it
from the CMake cache, so an old override never hides a later edit to
`FW_VERSION`. Each configure prints `Firmware version: ...`.

## Limitations

- Images come over plain HTTP (`CONFIG_ESP_HTTPS_OTA_ALLOW_HTTP=y`) and are not
  signed. Anyone on the broker can trigger a check, but a node only installs a
  newer image of its own project from its configured URL.
- Do **not** enable Secure Boot or Flash Encryption on the class boards. They
  burn eFuses, which can't be undone.
- OTA can't change the partition table or bootloader. Those only go over USB.
