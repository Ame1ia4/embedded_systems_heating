# Docs

Start with [Architecture](architecture.md) for the big picture and where each file lives.

- [Architecture](architecture.md): the three boards, their tasks, and the code layout.
- [MQTT protocol](protocol.md): topics, binary payloads and delivery guarantees.

## Common (both nodes)
- [Wi-Fi connection](common/wifi_connect.md): station setup and the reconnect backoff.
- [MQTT transport](common/mqtt/mqtt_transport.md): client, online/offline status, publish and subscribe.
- [Heating protocol helpers](common/mqtt/heating_protocol.md): payload encode/decode and topic builders.
- [OTA update](common/http/ota_update.md): downloading a new image over HTTP, the self-test and rollback.

## Heat-sensor node
- [LM35 temperature sensor](heat-sensor-node/temp_sensor.md): wiring, how `temp_sensor.c` works, and analog vs digital sensors.
- [Temperature sensor task](heat-sensor-node/temp_sensor_task.md): the 1 s sensing loop, the watchdog, and how the sensor-node files fit together.
- [Heat control](heat-sensor-node/heat_control.md): the PI + time-proportioning control that turns the radiator LED on GPIO 13 on and off, and its safe state.
- [PI controller](heat-sensor-node/pi_ctrl.md): `pi_ctrl.c`, anti-windup, and why there's no D term.
- [Telemetry buffer and publisher](heat-sensor-node/telemetry.md): how readings reach the broker without blocking the sensor task.
- [Room ID](heat-sensor-node/room_config.md): one image for every room, and how to provision a board's room number.
- [Sensor MQTT: commands and acks](heat-sensor-node/sensor_mqtt.md): `set_threshold` / `set_mode` handling and ack retries.

## Display node
- [LCD1602 display](display-node/lcd.md): wiring and how `lcd.c` drives the display.
- [Button, input_task and display_task](display-node/display_input.md): how a button press cycles the room shown on the LCD.
- [Display node MQTT and room state](display-node/display_mqtt.md): how `display_mqtt.c` receives telemetry and node status, and how `room_state.c` tracks stale rooms.

## Evidence
- [Evidence](evidence/README.md): real-time deadline results (requirement 7).
