#include "wifi_connect.h"

#include <stdatomic.h>
#include <stdint.h>
#include <string.h>

#include "esp_event.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "nvs_flash.h"
#include "sdkconfig.h"

#define BACKOFF_MIN_MS  500
#define BACKOFF_MAX_MS  30000

static esp_timer_handle_t retry_timer;
// Used by the event-loop task and the esp_timer task, so it is atomic.
static _Atomic uint32_t backoff_ms = BACKOFF_MIN_MS;

static atomic_uint wifi_disconnects;
static atomic_uint wifi_reconnect_failures;
static atomic_uint wifi_retries_scheduled;

// Arms retry_timer to call esp_wifi_connect() again after a jittered,
// doubling backoff. Does nothing if a retry is already pending.
static void schedule_wifi_retry(void)
{
    if (esp_timer_is_active(retry_timer)) {
        return;
    }
    uint32_t backoff = atomic_load_explicit(&backoff_ms, memory_order_relaxed);
    uint32_t jitter = esp_random() % (backoff / 2 + 1);
    uint32_t wait = backoff * 3 / 4 + jitter;
    if (esp_timer_start_once(retry_timer, (uint64_t)wait * 1000) == ESP_OK) {
        atomic_fetch_add_explicit(&wifi_retries_scheduled, 1,
                                  memory_order_relaxed);
    } else {
        atomic_fetch_add_explicit(&wifi_reconnect_failures, 1,
                                  memory_order_relaxed);
    }
    uint32_t next = (backoff * 2 > BACKOFF_MAX_MS) ? BACKOFF_MAX_MS : backoff * 2;
    atomic_store_explicit(&backoff_ms, next, memory_order_relaxed);
}

// A failed esp_wifi_connect() may not raise WIFI_EVENT_STA_DISCONNECTED,
// so every failed attempt schedules its own retry.
static void connect_or_schedule_retry(void)
{
    if (esp_wifi_connect() != ESP_OK) {
        atomic_fetch_add_explicit(&wifi_reconnect_failures, 1,
                                  memory_order_relaxed);
        schedule_wifi_retry();
    }
}

static void retry_cb(void *arg)
{
    (void)arg;
    connect_or_schedule_retry();
}

static void on_wifi(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    (void)data;

    if (id == WIFI_EVENT_STA_START) {
        connect_or_schedule_retry();
    } else if (id == WIFI_EVENT_STA_DISCONNECTED) {
        atomic_fetch_add_explicit(&wifi_disconnects, 1, memory_order_relaxed);
        schedule_wifi_retry();
    }
}

static void on_ip(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    (void)id;
    (void)data;
    atomic_store_explicit(&backoff_ms, BACKOFF_MIN_MS, memory_order_relaxed);
    // Connected: cancel any pending retry. ESP_ERR_INVALID_STATE means none was armed.
    esp_err_t err = esp_timer_stop(retry_timer);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        atomic_fetch_add_explicit(&wifi_reconnect_failures, 1,
                                  memory_order_relaxed);
    }
}

esp_err_t wifi_connect_start(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        err = nvs_flash_erase();
        if (err == ESP_OK) {
            err = nvs_flash_init();
        }
    }
    if (err != ESP_OK) {
        return err;
    }

    const esp_timer_create_args_t targs = { .callback = retry_cb, .name = "wifi_retry" };
    err = esp_timer_create(&targs, &retry_timer);
    if (err != ESP_OK) {
        return err;
    }

    err = esp_netif_init();
    if (err != ESP_OK) {
        return err;
    }
    /* Another component may already have created the default loop. */
    err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        return err;
    }
    if (esp_netif_create_default_wifi_sta() == NULL) {
        return ESP_FAIL;
    }

    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    err = esp_wifi_init(&init);
    if (err != ESP_OK) {
        return err;
    }
    err = esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_wifi, NULL, NULL);
    if (err != ESP_OK) {
        return err;
    }
    err = esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_ip, NULL, NULL);
    if (err != ESP_OK) {
        return err;
    }

    wifi_config_t cfg = { 0 };
    strlcpy((char *)cfg.sta.ssid, CONFIG_WIFI_SSID, sizeof cfg.sta.ssid);
    strlcpy((char *)cfg.sta.password, CONFIG_WIFI_PASSWORD, sizeof cfg.sta.password);
    cfg.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;   /* refuse weaker networks */

    err = esp_wifi_set_mode(WIFI_MODE_STA);
    if (err != ESP_OK) {
        return err;
    }
    err = esp_wifi_set_config(WIFI_IF_STA, &cfg);
    if (err != ESP_OK) {
        return err;
    }
    return esp_wifi_start();                        /* -> WIFI_EVENT_STA_START */
}

void wifi_connect_get_stats(wifi_connect_stats_t *out_stats)
{
    if (out_stats == NULL) {
        return;
    }
    out_stats->disconnects =
        (uint32_t)atomic_load_explicit(&wifi_disconnects, memory_order_relaxed);
    out_stats->reconnect_failures =
        (uint32_t)atomic_load_explicit(&wifi_reconnect_failures, memory_order_relaxed);
    out_stats->retries_scheduled =
        (uint32_t)atomic_load_explicit(&wifi_retries_scheduled, memory_order_relaxed);
}
