#include "room_state.h"

#include <stdbool.h>
#include <stdint.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "rooms.h"
#include "task_config.h"

typedef struct {
    bool stale;
    int64_t last_seen_ms;
} room_state_t;

static const char *TAG = "room_state";

// Written by the MQTT task, read by the stale task: always under rooms_mux.
static room_state_t rooms[ROOM_COUNT];
static portMUX_TYPE rooms_mux = portMUX_INITIALIZER_UNLOCKED;

static int64_t now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

static void stale_room_task(void *task_arg)
{
    (void)task_arg;
    TickType_t last_wake = xTaskGetTickCount();
    const TickType_t period = pdMS_TO_TICKS(DISPLAY_STALE_CHECK_PERIOD_MS);

    for (;;) {
        int64_t now = now_ms();
        for (int i = 0; i < ROOM_COUNT; i++) {
            portENTER_CRITICAL(&rooms_mux);
            bool stale = now - rooms[i].last_seen_ms >= DISPLAY_STALE_AFTER_MS;
            bool became_stale = stale && !rooms[i].stale;
            rooms[i].stale = stale;
            portEXIT_CRITICAL(&rooms_mux);
            if (became_stale) {
                ESP_LOGW(TAG, "room %d telemetry is stale", i + FIRST_ROOM);
            }
        }
        vTaskDelayUntil(&last_wake, period);
    }

    vTaskDelete(NULL);
}

esp_err_t room_state_start(void)
{
    int64_t now = now_ms();
    for (int i = 0; i < ROOM_COUNT; i++) {
        rooms[i].last_seen_ms = now;
        rooms[i].stale = false;
    }

    if (xTaskCreatePinnedToCore(stale_room_task, "room_stale",
                                DISPLAY_STALE_TASK_STACK_SIZE, NULL,
                                DISPLAY_STALE_TASK_PRIORITY, NULL,
                                APP_CORE) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

void room_state_mark_seen(int room_id)
{
    if (room_id < FIRST_ROOM || room_id >= FIRST_ROOM + ROOM_COUNT) {
        return;
    }
    int64_t now = now_ms();
    portENTER_CRITICAL(&rooms_mux);
    rooms[room_id - FIRST_ROOM].stale = false;
    rooms[room_id - FIRST_ROOM].last_seen_ms = now;
    portEXIT_CRITICAL(&rooms_mux);
}
