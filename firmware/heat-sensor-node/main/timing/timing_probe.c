#include "timing_probe.h"
#include "pins.h"

#include <inttypes.h>
#include <stdatomic.h>
#include <stddef.h>

#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

#define TIMING_QUEUE_LEN 16

typedef struct {
    int64_t start_us;
    int64_t end_us;
} timing_sample_t;

static const char *TAG = "timing";
static QueueHandle_t sample_queue = NULL;
static int64_t cycle_start_us;  // Sensor task only, so no lock.
static _Atomic uint32_t dropped_count = 0;

esp_err_t timing_probe_init(void)
{
    sample_queue = xQueueCreate(TIMING_QUEUE_LEN, sizeof(timing_sample_t));
    if (sample_queue == NULL) {
        return ESP_ERR_NO_MEM;
    }
    gpio_config_t cfg = {
        .pin_bit_mask = 1ULL << TIMING_PIN,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    esp_err_t err = gpio_config(&cfg);
    return err == ESP_OK ? gpio_set_level(TIMING_PIN, 0) : err;
}

void timing_probe_begin(void)
{
    (void)gpio_set_level(TIMING_PIN, 1);
    cycle_start_us = esp_timer_get_time();
}

void timing_probe_end(void)
{
    timing_sample_t sample = {
        .start_us = cycle_start_us,
        .end_us = esp_timer_get_time(),
    };
    (void)gpio_set_level(TIMING_PIN, 0);
    // 0 timeout: a full queue drops the sample rather than delaying control.
    if (xQueueSend(sample_queue, &sample, 0) != pdPASS) {
        atomic_fetch_add(&dropped_count, 1);
    }
}

void timing_probe_log(void)
{
    timing_sample_t sample;
    while (xQueueReceive(sample_queue, &sample, 0) == pdPASS) {
        ESP_LOGI(TAG, "TIMING,control,%" PRId64 ",%" PRId64,
                 sample.start_us, sample.end_us - sample.start_us);
    }
    uint32_t dropped = atomic_load(&dropped_count);
    if (dropped > 0) {
        ESP_LOGW(TAG, "TIMING,dropped,%" PRIu32, dropped);
    }
}
