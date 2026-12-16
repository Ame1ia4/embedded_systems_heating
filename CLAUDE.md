# CLAUDE.md

Per-room home heating controller: three ESP32 boards, firmware in C on ESP-IDF.
Any team member may be asked to explain any part of the code, so prefer clear,
simple code over clever code. Keep this file short, and update it in the same
PR whenever the team makes a decision.

## Confirmed
- ESP-IDF v6.1.1, target `esp32`, C only.
- Boards: DFRobot FireBeetle ESP32 (all three).
- **display-node** (1 board): the central node; drives the display.
- **heat-sensor-node** (2 boards, identical firmware): read temperature sensors
  and publish readings to the cloud over MQTT.
- heat-sensor-node sensor: LM35 analog temperature sensor on A0 (GPIO 36,
  ADC1 channel 0), powered from 3V3, read at `ADC_ATTEN_DB_2_5`. Pins live in
  `firmware/heat-sensor-node/main/pins.h`.
- display-node display: LCD1602 (HD44780) in 4-bit mode, powered from VCC
  (5 V), RW and V0 tied to GND (V0 on GND gives full contrast). Pins live
  in `firmware/display-node/main/pins.h`.
- Two rooms (`ROOM_COUNT` in `firmware/display-node/main/rooms.h`).
- display-node button: push button from GPIO 13 to GND, internal pull-up,
  falling-edge ISR.
- Broker: `mqtt://alderaan.software-engineering.ie:1883` (`CONFIG_BROKER_URI`),
  plain MQTT with anonymous access and no TLS for now. Wi-Fi SSID and password
  are set locally in `menuconfig`, never committed.
- Security is a known limitation, out of scope (team decision; README "Known
  limitations: security"): MQTT has no auth or TLS, so anyone on the broker can
  set a room's target (still 10.00-35.00 C) or mode, or fake telemetry, status
  or acks. OTA images are unsigned plain HTTP. The Wi-Fi password is compiled
  into every image, including the OTA `.bin`. Secure Boot and Flash Encryption
  stay off (eFuses are irreversible).
- All boards connect to the shared MQTT broker. The five MQTT message types
  and topic details are documented in `docs/protocol.md`:
  `set_threshold`, `set_mode`, `ack`, `telemetry` and `ota` (OTA check). MQTT client IDs use the team name and
  the board's full Wi-Fi MAC address. Node status uses
  `<team>/node/<mac>/status`: retained QoS 1 `online` on connection, with a
  retained QoS 1 `offline` Last Will. Wi-Fi reconnects use a jittered backoff
  (0.5 s doubling to 30 s, `wifi_connect.c`); every failed `esp_wifi_connect()`
  re-arms the retry timer, because a failed call may not raise a disconnect event.
- MQTT payloads are binary: `0x01` telemetry, `0x02` set threshold, `0x03`
  acknowledgement, `0x04` set mode, and `0x05` OTA check; multibyte values use big-endian byte order. The host
  publishes retained QoS 1 threshold and mode commands directly to each room; sensor
  acknowledgements and telemetry use QoS 1. Telemetry includes a buffered flag;
  the display does not refresh freshness from replayed or duplicate readings. Setpoints are
  limited to 10.00-35.00 C (below 10 C is not a realistic room target). The display node treats a room as stale after 15 s
  without valid live telemetry (logged, and shown as `Stale` on the LCD).
  Telemetry older than 2 s when published is flagged buffered. A successful ack confirms that the sensor applied the
  target, not that the room has reached it.
- Host (`external_host/host.py`): sends `set_threshold`/`set_mode` and waits for
  the ack, or with `--monitor` displays live telemetry and node status,
  resubscribing after every reconnect.
- Each sensor firmware image has its own `SENSOR_ROOM_ID` (1-9), set by a
  committed overlay `firmware/heat-sensor-node/sdkconfig.defaults.room_<n>`.
  The default is 0 (unset), which fails the build.
- OTA (`common/http/ota_update.c`): both projects use two app slots
  (`partitions.csv`, 4 MB) with bootloader rollback. The host sends a
  non-retained `0x05` to `<team>/room/<id>/ota` or `<team>/display/ota`; the node
  fetches `CONFIG_OTA_BASE_URL/heat_sensor_node_room<n>.bin` (one image per
  room) or `/display_node.bin` over plain HTTP (served from the demo laptop, `python -m http.server 8070`), installs it only if the project name matches and
  `PROJECT_VER` is newer, and reports on `.../ota_status` (`busy` if a check or
  self-test is already running); the running version
  is retained on `.../version`. A new image must reach MQTT (sensor: plus one
  valid reading) within 60 s or it rolls back. The `ota` task is priority 2.
  Before an OTA reboot or rollback it calls the node's `before_restart` hook;
  the sensor passes `heat_control_shut_down()`, which latches the radiator off.
- Layout: `firmware/display-node/`, `firmware/heat-sensor-node/` (ESP-IDF
  projects), `firmware/common/` (shared component, split into `mqtt/` and
  `http/`, with `wifi_connect` and `heating_config.h` at its top), `external_host/` (laptop code),
  `docs/` (`architecture.md`, `protocol.md`, one folder of module docs per
  node plus `common/`, and `evidence/`).
- Each node's `main/` keeps `app_main.c` and its config headers (`pins.h`,
  `task_config.h`) at the top, with modules in subfolders. heat-sensor-node:
  `sensing/`, `control/`, `comms/`, `timing/` (test only). display-node: `drivers/`, `ui/`, `comms/`.
  New subfolders go in `INCLUDE_DIRS` in `main/CMakeLists.txt`, so includes
  stay bare (`#include "lcd.h"`).
- `firmware/common/` holds Wi-Fi (`wifi_connect`), `mqtt/` (the transport
  `mqtt_transport` and the protocol `heating_protocol`: payloads, topic
  builders, `HEATING_PROTOCOL_QOS`, `HEATING_PROTOCOL_TOPIC_MAX_LEN`), `http/`
  (`ota_update`, `fw_version`) and `heating_config.h`. Nodes build topics
  with the `heating_protocol_topic_*()` helpers, never their own `snprintf`.
- CI builds the display node and the sensor node for rooms 1 and 2, runs cppcheck, the
  `fw_version` Unity tests and the host Python tests on every PR.
- Config headers: each project's `main/task_config.h` holds its own task
  priorities, stack sizes, periods and queue lengths; only values shared by
  all nodes (the setpoint limits and OTA timings) live in `firmware/common/heating_config.h`.
- heat-sensor-node tasks: the sensor task (priority 5, 1000 ms period) reads
  the LM35 and `xQueueOverwrite`s a `temp_reading_t` into a length-1 "latest
  reading" queue. Only readings that pass `heat_control_reading_is_valid()` (no
  error, 2–100 °C) become telemetry, and only when the value differs from the
  last one sent or 5 s have passed (`TELEMETRY_HEARTBEAT_MS`, under the
  display's 15 s stale time); they are sent with a 0-timeout `xQueueSend` to a
  16-entry input queue; the `mqtt_publish` task (priority 4,
  `telemetry_publish.c`) alone drains it
  into a 300-reading RAM ring buffer, so the sensor task shares no lock with it.
  When full, the ring drops the oldest. Entries leave only after the matching
  MQTT QoS 1 publish acknowledgement. It never logs; `app_main` (priority 1) does.
  `sensor_mqtt.c` owns the MQTT event handler and `set_threshold`/`set_mode`
  handling; `ack_sender.c` owns the ack queue and task. The ack task retries an ack every `HEAT_SENSOR_ACK_RETRY_DELAY_MS` (1 s) while
  MQTT is down or busy, at most `HEAT_SENSOR_ACK_MAX_RETRIES` (10) times, about the
  host's default 10 s timeout, then drops it (counted in `acks_dropped`). A later
  ack would be ignored, and a reconnect re-delivers the retained target, which
  is acked again. Ack results go to counters
  (`ack_sender_get_stats()`), not the log; `app_main` logs them (see Logging).
  Priorities, stack sizes, periods and buffer capacity live in
  `firmware/heat-sensor-node/main/task_config.h`.
  The 2048-byte sensor task stack is provisional until measured on a board with
  `uxTaskGetStackHighWaterMark()`.
- display-node modules: `app_main.c` creates queues and tasks and starts
  the modules, then runs a provisional stats loop (see Not decided yet); `ui/display_task.c` and `ui/input_task.c` hold the LCD and button tasks; `display_mqtt.c` owns the MQTT event handler, subscriptions and
  telemetry/status decoding; `room_state.c` owns the per-room table (latest
  temperature, last seen, stale; spinlock `rooms_mux`) and the `room_stale` task.
  Other modules use it only through `room_state_record()` and `room_state_get()`.
- The LCD shows the selected room's last live temperature and `Live`, `Stale` or
  `No data`, refreshed every 500 ms. Target and heater state are not shown: the
  display node subscribes only to telemetry, node status and its own `ota` topic.
- Radiator (simulated by an LED on GPIO 13, `RADIATOR_LED_GPIO`): after each
  reading the sensor task calls `heat_control_update()`. A PI controller
  (`pi_ctrl.c`, Kp 0.5, Ki 0.02, untuned) computes a 0–1 duty toward the
  requested target temperature once per 10-reading window; the
  LED is on for duty × window
  (time-proportioning). Read error or implausible reading (outside 2–100 °C)
  → off and integral reset. Off is the safe state.
- No default target (team decision): the radiator stays off until the first
  valid `set_threshold` since boot (`heat_control_has_setpoint()`). The target is
  kept in RAM only, not NVS. After any reboot (including a watchdog reboot) it
  comes back from the retained `set_threshold` once MQTT reconnects; while
  Wi-Fi/MQTT is down after boot the heater stays off. Once a target has
  arrived, control keeps running on it if the network drops.
- Heat control mode (team decision): per room, on or off, set by the host's
  retained QoS 1 `set_mode` (`heat_control_set_enabled()`). Boots off, RAM only.
  Off = radiator off and PI reset; the sensor still reads and sends telemetry.
  The radiator heats only when mode is on and a target has arrived.
- Logging (team decision, for the FireBeetle's limited resources): log
  changes and errors, not every period. Good readings are not logged (they are in
  telemetry, and the LCD shows them). Repeating events are atomic counters
  (`*_get_stats()`); each node's `app_main` (priority 1) logs the ones that changed
  every `STATS_LOG_PERIOD_MS` (30 s). `common_mqtt_log_stats_if_changed()` is shared.
  Applied `set_threshold`/`set_mode` commands are counted, not logged; the
  sensor node's `app_main` logs the target and mode at that tick if they changed.
  Default log level stays INFO; `common_mqtt_start()` sets ESP-IDF's `wifi` and
  `mqtt_client` tags to WARN.
- The sensor task is on the task watchdog (`CONFIG_ESP_TASK_WDT_PANIC=y`): if it
  stalls the board reboots, and boot sets the radiator off. No watchdog → no heating.
- Timing test (requirement 7): `timing/` in heat-sensor-node, built only with
  `CONFIG_TIMING_TEST` (off by default). It overloads both cores on purpose, so
  never turn it on for normal use. `TIMING_PIN` (GPIO 26) is for this test only. Results: `docs/evidence/README.md`.
  The display node keeps panic off (it only warns): it drives no safety output.
- Firmware version: `FW_VERSION` in each project's `CMakeLists.txt`; a
  `-D PROJECT_VER=` override lasts one configure (it is cleared from the cache).

## Not decided yet
Don't assume any of these. If a PR settles one, ask for this file to be updated.
- Rest of the pin map and number of sensors per board.
- display-node task structure and priorities. The
  display-node values in `firmware/display-node/main/task_config.h` are provisional,
  including the `room_stale` task (priority 3, 1000 ms period), which marks
  and logs stale rooms, and the `app_main` stats loop (priority 1, logs changed
  counters every `STATS_LOG_PERIOD_MS`, 30 s). Node-status messages are counted,
  not logged; `host.py --monitor` shows which node changed.

## Review rules
Prioritise real bugs over style. Be concise and cite the line.

**Real-time**
- Time-critical tasks (control, sensing) must never block: no waiting on the
  network, no mutex shared with lower-priority tasks, no logging in the loop.
  Their queue operations use a 0 timeout.
- Control and local display must keep working when Wi-Fi/MQTT is down.
  Exception by design: with no target since boot the radiator stays off.
- Periodic tasks use `vTaskDelayUntil`. Convert times with `pdMS_TO_TICKS()` and
  flag delays shorter than one tick (10 ms at the default 100 Hz): they round to 0.
- Task priorities, stack sizes and periods live in one config header, not scattered.
- Never log once per MQTT message received, or once per period: anyone on the
  broker can send messages. Count them, or log only when a state changes.

**ISRs**
- Short: no blocking, `ESP_LOG*`/`printf`, `malloc`, or mutexes. Use only
  `...FromISR` APIs and `portYIELD_FROM_ISR`. Mark handlers `IRAM_ATTR`.
- Data shared with an ISR is `volatile`; multi-byte data needs a queue or critical section.

**FreeRTOS and memory**
- Data shared between tasks is protected by a queue, mutex, or critical section.
- The ESP32 is dual-core: tasks on the other core run in parallel. Critical
  sections need a spinlock (`portENTER_CRITICAL(&mux)`, `..._ISR` in ISRs);
  disabling interrupts or suspending the scheduler is not enough.
- `volatile` is not atomic. Use `<stdatomic.h>` for shared flags and counters,
  and a queue or mutex for anything larger.
- Check the results of `xTaskCreate`, `xQueueCreate`, `xSemaphoreCreate*`, and `malloc`.
- Task functions never return; end with `vTaskDelete(NULL)`.
- Flag large stack arrays and heap allocation in loops or ISRs.

**Errors**
- Check every `esp_err_t`. `ESP_ERROR_CHECK` only during init; at runtime,
  handle or propagate and log with `esp_err_to_name()`.

**ESP32 hardware**
- Analog sensors must use ADC1; ADC2 can't be read while Wi-Fi is on.
- GPIO 34–39 are input-only with no internal pull-ups.
- Pins are defined in one header per project, never as literals in code.

**C style**
- `snake_case`; public functions prefixed with their module (`temp_sensor_read()`);
  everything file-local is `static`; no non-static globals.
- One module per `.c`/`.h` pair; headers use `#pragma once`.
- `<stdint.h>`/`<stdbool.h>` types; `const` on read-only pointer parameters.
- Named constants instead of magic numbers for timings, thresholds, and sizes.
- Log with `ESP_LOGx(TAG, ...)`, not `printf`.
- No dead or commented-out code. Keep comments short, ideally one line.
- No credentials or Wi-Fi passwords in source or `sdkconfig.defaults`.
