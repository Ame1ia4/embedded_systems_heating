#pragma once

#include <stdint.h>

#include "esp_err.h"

typedef struct {
    uint32_t disconnects;
    uint32_t reconnect_failures;  // Failed esp_wifi_connect() or timer start.
    uint32_t retries_scheduled;
} wifi_connect_stats_t;

// Initialises NVS, netif and Wi-Fi in station mode, then connects with a
// jittered backoff (0.5 s doubling to 30 s) and reconnects after every drop.
esp_err_t wifi_connect_start(void);

// Copies the Wi-Fi counters since boot.
void wifi_connect_get_stats(wifi_connect_stats_t *out_stats);
