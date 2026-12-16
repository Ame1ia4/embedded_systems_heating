# MQTT transport

Code: [`mqtt_transport.c`](../../../firmware/common/mqtt/mqtt_transport.c). Used by both nodes.

- `common_mqtt_start(handler, arg)` checks the Kconfig settings. It builds the
  client ID `<team>-<mac>`, starts Wi-Fi ([wifi_connect](../wifi_connect.md)),
  and starts the ESP-MQTT client with a retained QoS 1 `offline` Last Will on
  `<team>/node/<mac>/status`.
- On connect it publishes a retained QoS 1 `online` status to the same topic.
  Every MQTT event is then passed to the node's own handler.
- `common_mqtt_publish()` and `common_mqtt_subscribe()` return
  `ESP_ERR_INVALID_STATE` while disconnected, so callers can retry later.
- `common_mqtt_is_connected()` and `common_mqtt_get_stats()` are safe from any task (atomics).
