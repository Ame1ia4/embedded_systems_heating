# README
## This folder contains documentation to guide through sections of code and its purpose as we deem fit.

- [LM35 temperature sensor](temp_sensor.md): wiring, how `temp_sensor.c` works, and analog vs digital sensors.
- [Heat control](heat_control.md): the PI + time-proportioning control that turns the radiator LED on GPIO 13 on and off, and its safe state.
- [PI controller](pi_ctrl.md): `pi_ctrl.c`, anti-windup, and why there's no D term.
- [LCD1602 display](lcd.md): wiring and how `lcd.c` drives the display.
- [Button, input_task and display_task](display_input.md): how a button press cycles the room shown on the LCD.
- [Display node MQTT and room state](display_mqtt.md): how `display_mqtt.c` receives telemetry and node status, and how `room_state.c` tracks stale rooms.
