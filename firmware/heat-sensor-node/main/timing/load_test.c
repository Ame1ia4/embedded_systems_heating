#include "load_test.h"

#include <stdint.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define LOAD_TEST_START_S       120U
#define LOAD_TEST_STATS_EVERY_S 60U
#define LOAD_TASK_PRIORITY      1
#define LOAD_TASK_STACK_SIZE    2048
#define LOAD_BUSY_US            1000000
// Short sleep so the idle tasks run; otherwise the 5 s watchdog reboots the board.
#define LOAD_REST_TICKS         2
#define STATS_BUF_LEN           2048

static const char *TAG = "load_test";

static void busy_task(void *arg)
{
    (void)arg;
    for (;;) {
        int64_t stop_us = esp_timer_get_time() + LOAD_BUSY_US;
        while (esp_timer_get_time() < stop_us) {
            // Deliberately waste CPU time.
        }
        vTaskDelay(LOAD_REST_TICKS);
    }
}

static void start_overload(void)
{
    for (int core = 0; core < portNUM_PROCESSORS; core++) {
        if (xTaskCreatePinnedToCore(busy_task, "overload", LOAD_TASK_STACK_SIZE,
                                    NULL, LOAD_TASK_PRIORITY, NULL, core) != pdPASS) {
            ESP_LOGE(TAG, "could not start overload on core %d", core);
            return;
        }
    }
    ESP_LOGW(TAG, "TIMING,overload,started");
}

static void print_stats(void)
{
    static char buf[STATS_BUF_LEN];  // app_main only; too big for its stack.
    vTaskGetRunTimeStats(buf);
    ESP_LOGI(TAG, "CPU load: task, time in us, percent\n%s", buf);
    vTaskList(buf);
    ESP_LOGI(TAG, "Tasks: name, state, priority, min free stack, number\n%s", buf);
}

void load_test_tick(void)
{
    static uint32_t seconds = 0;
    seconds++;
    if (seconds % LOAD_TEST_STATS_EVERY_S == 0) {
        print_stats();
    }
    if (seconds == LOAD_TEST_START_S) {
        start_overload();
    }
}
