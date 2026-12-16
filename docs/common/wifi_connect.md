# Wi-Fi connection

Code: [`wifi_connect.c`](../../firmware/common/wifi_connect.c). Called once, from `common_mqtt_start()`.

- `wifi_connect_start()` sets up NVS, netif and the default event loop, then
  starts Wi-Fi in station mode with the SSID and password from `menuconfig`.
  It accepts WPA2 or stronger only.
- **Reconnect backoff:** after a disconnect or a failed `esp_wifi_connect()`,
  a one-shot timer retries after a jittered delay. The delay starts at 0.5 s
  and doubles up to 30 s. Getting an IP address resets the delay and cancels
  any pending retry.
- A failed `esp_wifi_connect()` may not raise a disconnect event, so every failure schedules its own retry.
- `wifi_connect_get_stats()` returns the disconnect, failure and scheduled-retry counts. `common_mqtt_get_stats()` includes them.
