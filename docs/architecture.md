# Architecture

Per-room heating controller: three ESP32 boards and a laptop, talking through one MQTT broker.

```
  laptop: external_host/host.py ──set_threshold / set_mode──►┐
                    ▲                                          │
                    └──────────────── ack ◄──────────┐         ▼
                                              ┌──────┴──────────────┐
  display-node (1 board)  ◄──telemetry──────── │ heat-sensor-node ×2 │
  LCD1602 + button                             │ LM35 + radiator LED │
                                              └─────────────────────┘
        all boards also publish <team>/node/<mac>/status (online / offline Last Will)

  host.py --ota ──ota──► one node ──HTTP GET──► alderaan:8070/grp07heat/<project>.bin
                ◄── version / ota_status ──┘
```

- **heat-sensor-node**: reads the LM35, runs the PI heat control locally, and
  publishes telemetry. It keeps heating on its last target if the network drops.
- **display-node**: shows the selected room on the LCD. The button cycles rooms.
  It also tracks which rooms are stale.
- **external_host**: a laptop command-line tool that sets a room's target and
  mode, and asks a node to update its firmware over the air.

Every sensor board runs the same image; its room number comes from its own
`room_cfg` flash partition ([room_config](heat-sensor-node/room_config.md)).
OTA: [ota_update](common/http/ota_update.md).

Message formats and topics: [protocol.md](protocol.md).

## Heat-sensor-node tasks

| Task | Priority | Module | Job |
|---|---|---|---|
| temp_sensor | 5 | `sensing/temp_sensor_task.c` | Reads the LM35 every 1 s, calls `heat_control_update()`, submits telemetry. On the task watchdog. |
| mqtt_publish | 4 | `comms/telemetry_publish.c` | Drains the telemetry ring buffer with QoS 1. |
| heat_control_cmd | 4 | `comms/sensor_mqtt.c` | Applies `set_threshold` / `set_mode` commands. |
| mqtt_ack | 3 | `comms/ack_sender.c` | Publishes acks and retries them while MQTT is down. |
<<<<<<< HEAD
| app_main | 1 | `app_main.c` | Starts the modules, then logs sensor errors when they change and changed counters every 30 s. |
=======
| ota | 2 | `common/http/ota_update.c` | Self-test after an update; downloads a new image on request. |
| app_main | 1 | `app_main.c` | Starts the modules, then logs readings and counters. |
>>>>>>> 6f58949 (OTA)

All values live in `firmware/heat-sensor-node/main/task_config.h`.

## Display-node tasks

| Task | Priority | Module | Job |
|---|---|---|---|
| input_task | 8 | `ui/input_task.c` | Turns button presses into the selected room. |
| display_task | 6 | `ui/display_task.c` | Redraws the LCD for the selected room. |
| room_stale | 3 | `comms/room_state.c` | Logs rooms with no live telemetry for 15 s. |
| app_main | 1 | `app_main.c` | Starts the modules, then logs changed counters every 30 s. |
| ota | 2 | `common/http/ota_update.c` | Self-test after an update; downloads a new image on request. |

All values live in `firmware/display-node/main/task_config.h` (provisional).

## Where the code lives

```
firmware/
  common/                 shared ESP-IDF component used by both nodes
    wifi_connect.c/.h       Wi-Fi station and reconnect backoff
    heating_config.h        setpoint limits and OTA timings shared by all nodes
    Kconfig.projbuild       menuconfig: Wi-Fi, broker, team name, OTA URL
    mqtt/
      mqtt_transport.c/.h   MQTT client, online/offline status, publish/subscribe
      heating_protocol.c/.h binary payloads and topic builders
    http/
      ota_update.c/.h       OTA download, self-test and rollback
      fw_version.c/.h       MAJOR.MINOR.PATCH comparison
    test/                   host unit tests for fw_version (Unity)
  heat-sensor-node/
    partitions.csv          two OTA slots + room_cfg
    provisioning/           room_<n>.csv: room ID for each board's room_cfg
  heat-sensor-node/main/
    app_main.c, pins.h, task_config.h
    config/                 room ID from the room_cfg partition
    sensing/                LM35 driver and sensor task
    control/                heat control and PI controller
    comms/                  MQTT commands, acks, telemetry buffer and publisher
  display-node/
    partitions.csv          two OTA slots
  display-node/main/
    app_main.c, pins.h, rooms.h, task_config.h
    drivers/                LCD and button
    ui/                     display and input tasks
    comms/                  MQTT handler and room state
```

Inside each node, `main/` keeps the entry point and config headers at the top.
Each subfolder holds one area of the code, and each `.c/.h` pair is one module.
