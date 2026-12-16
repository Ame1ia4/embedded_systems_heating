# Display node MQTT and room state

How the display node receives readings from the sensors and decides when a room has gone quiet.

Code: [`display_mqtt.c`](../../firmware/display-node/main/comms/display_mqtt.c), [`room_state.c`](../../firmware/display-node/main/comms/room_state.c) and [`app_main.c`](../../firmware/display-node/main/app_main.c). For the message formats, see the [MQTT protocol](../protocol.md).

## How the files fit together

| File | Role |
|------|------|
| `app_main.c` | Starts everything: LCD, queues, `display_task`, `input_task`, room state, button, the OTA task, then MQTT. It contains no MQTT logic. Afterwards it logs changed counters every 30 s (provisional, see CLAUDE.md). |
| `comms/display_mqtt.c/.h` | Owns the MQTT event handler. Subscribes on connect, checks the granted QoS, decodes telemetry and node-status messages, and counts node `online`/`offline` messages and the ones it ignores (`display_mqtt_get_stats()`). Logs only errors. |
| `comms/room_state.c/.h` | Owns the per-room table (latest temperature, last seen, stale) and the `room_stale` task that logs when a room goes stale. |
| `rooms.h` | `FIRST_ROOM` and `ROOM_COUNT`. |
| `task_config.h` | Stale timeout, check period, stack size and priority of `room_stale`. |

The split matches the sensor node, where `comms/` (`sensor_mqtt.c`, `ack_sender.c`, `telemetry_publish.c`) holds the MQTT code and `app_main.c` only starts the modules.

## Using the modules

```c
esp_err_t room_state_start(void);
void room_state_record(int room_id, int32_t temperature_centi_c);
bool room_state_get(int room_id, room_reading_t *out_reading);
esp_err_t display_mqtt_start(void);
```

| Function | Job |
|----------|-----|
| `room_state_start()` | Marks every room as just seen, then starts the `room_stale` task. Returns `ESP_ERR_NO_MEM` if the task can't be created. Call it once, before `display_mqtt_start()`. |
| `room_state_record(room_id, temperature_centi_c)` | Records a live reading for `room_id` (1-based). Ignores out-of-range IDs. Safe to call from any task. |
| `room_state_get(room_id, out_reading)` | Copies the room's latest reading for `display_task`. Returns `false` for out-of-range IDs. Safe to call from any task. |
| `display_mqtt_start()` | Starts Wi-Fi and MQTT with the display's event handler. If it fails, `app_main` logs the error and the LCD and button keep working. |

## `display_mqtt.c`

| Event | What happens |
|-------|--------------|
| `MQTT_EVENT_CONNECTED` | Subscribes to every room's telemetry and to `<team>/node/+/status`, both at QoS 1. Saves the message IDs. |
| `MQTT_EVENT_SUBSCRIBED` | Checks that the broker granted QoS 1 for each subscription, and logs an error if not. |
| `MQTT_EVENT_DATA` | Node-status topic → `handle_node_status()` (counts `online` or `offline`; anyone on the broker can send these, so they aren't logged, and `host.py --monitor` shows which node changed). Anything else → `handle_telemetry()`. |
| `MQTT_EVENT_DISCONNECTED` | Clears the saved subscription IDs. They are set again on the next connect. |

`handle_telemetry()` ignores fragmented messages, unknown topics, and payloads whose room ID doesn't match the topic, and counts the fragmented and mismatched ones in `display_mqtt_get_stats()` (anyone on the broker can send them, so they aren't logged; `app_main` logs the count every 30 s if it changed). A valid reading is not logged: the LCD shows it. It calls `room_state_record()` only if the reading is **live**: not flagged buffered by the sensor and not an MQTT duplicate. Replayed readings therefore never make a quiet room look fresh or replace the temperature on the LCD.

## `room_state.c`

The `rooms[]` table is written by the MQTT task (through `room_state_record()`), read by `display_task` (through `room_state_get()`), and checked by the `room_stale` task. Those tasks can run on different cores, so every access holds the spinlock `rooms_mux` (`portENTER_CRITICAL`). The table is `static`, so no other file can reach it without the lock.

`room_stale` runs every `DISPLAY_STALE_CHECK_PERIOD_MS` (1000 ms) with `vTaskDelayUntil`. A room is stale once `DISPLAY_STALE_AFTER_MS` (15 s) has passed since its last live reading. The task logs a warning only when a room *becomes* stale, and it logs outside the critical section. The LCD shows `Stale` for that room, with its last temperature.
