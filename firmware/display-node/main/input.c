#include "input.h"
#include "button.h"
#include "rooms.h"

#include <stdbool.h>
#include <stdint.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/task.h"

#define DEBOUNCE_MS 50

static const char *TAG = "input";

void input_task(void *arg)
{
    const input_task_args_t *args = arg;
    uint8_t room = FIRST_ROOM;

    for (;;) {
        int64_t edge_us;
        if (xQueueReceive(args->button_q, &edge_us, portMAX_DELAY) != pdTRUE) {
            continue;
        }

        // Wait for bounce to settle, then check it's still held; this also rejects release edges.
        vTaskDelay(pdMS_TO_TICKS(DEBOUNCE_MS));
        bool pressed = button_is_pressed();
        xQueueReset(args->button_q);
        if (!pressed) {
            continue;
        }

        room = ((room - FIRST_ROOM + 1) % ROOM_COUNT) + FIRST_ROOM;
        xQueueOverwrite(args->display_q, &room);

        // Press-to-display latency, for timing evidence. input_task isn't time-critical.
        ESP_LOGI(TAG, "room %u, %lld us after the press", (unsigned)room,
                 (long long)(esp_timer_get_time() - edge_us));
    }
}
