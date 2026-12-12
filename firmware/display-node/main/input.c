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

        // Let the contacts settle, then check the button is still held. This
        // ignores bounce, and the falling edges a bouncy release can make.
        vTaskDelay(pdMS_TO_TICKS(DEBOUNCE_MS));
        bool pressed = button_is_pressed();
        xQueueReset(args->button_q);  // Drop the bounce edges queued while waiting.
        if (!pressed) {
            continue;
        }

        room = ((room - FIRST_ROOM + 1) % ROOM_COUNT) + FIRST_ROOM;  // Wraps last room back to the first.
        xQueueOverwrite(args->display_q, &room);  // Never blocks: replaces any unread room.

        // Not time-critical, so logging is fine here; this is our press-to-display timing evidence.
        ESP_LOGI(TAG, "room %u, %lld us after the press", (unsigned)room,
                 (long long)(esp_timer_get_time() - edge_us));
    }
}
