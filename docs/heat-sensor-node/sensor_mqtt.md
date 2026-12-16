# Sensor MQTT: commands and acks

Code: [`sensor_mqtt.c`](../../firmware/heat-sensor-node/main/comms/sensor_mqtt.c) and [`ack_sender.c`](../../firmware/heat-sensor-node/main/comms/ack_sender.c). Message formats: [protocol](../protocol.md).

## `sensor_mqtt.c`

- Owns the MQTT event handler (`sensor_mqtt_start()` passes it to `common_mqtt_start()`).
- On connect, subscribes to this room's `set_threshold` and `set_mode` topics and checks that the broker granted QoS 1.
- Decodes each command and range-checks the threshold (10.00–35.00 °C). Then it
  queues the command for the `heat_control_cmd` task, which calls
  `heat_control_set_setpoint_centi_c()` or `heat_control_set_enabled()`.
- Passes publish-complete events on to `telemetry_publish_on_complete()`.
- Counts, rather than logs, messages it ignores (incomplete, malformed, out of range, or on an unexpected topic) and commands refused because the control queue was full: anyone on the broker can send these. `sensor_mqtt_get_stats()` returns the counts.
- Also subscribes to this room's `ota` topic. A valid `0x05` calls
  `ota_update_request_check()`, which never blocks, and every connection asks
  the `ota` task to publish the version
  ([OTA update](../common/http/ota_update.md)). The room ID in every topic
  is `CONFIG_SENSOR_ROOM_ID`, set by the `sdkconfig.defaults.room_<n>` overlay.

## `ack_sender.c`

- `ack_sender_queue()` puts an ack on a queue with a 0 timeout and never blocks. If the queue is full, the ack is counted as dropped.
- The `mqtt_ack` task publishes each ack. If MQTT is down or busy, it retries
  every `HEAT_SENSOR_ACK_RETRY_DELAY_MS`, up to `HEAT_SENSOR_ACK_MAX_RETRIES`
  times (about the host's 10 s timeout), and then drops the ack.
- `ack_sender_get_stats()` returns the sent, retried and dropped counts.
  `app_main` logs them every 30 s (`STATS_LOG_PERIOD_MS`) if they changed.

A successful ack means the sensor applied the target. It does not mean the room has reached it.
