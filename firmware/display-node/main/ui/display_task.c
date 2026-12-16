#include "display_task.h"
#include "lcd.h"
#include "room_state.h"
#include "rooms.h"
#include "task_config.h"

#include <stdint.h>
#include <stdio.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

#define LINE_BUF_LEN 32

static const char *TAG = "display";

// Pads with spaces so old text is overwritten without a flickering clear.
static esp_err_t draw_line(uint8_t row, const char *text)
{
    char padded[LCD_COLS + 1];
    snprintf(padded, sizeof(padded), "%-*.*s", LCD_COLS, LCD_COLS, text);

    esp_err_t err = lcd_set_cursor(0, row);
    if (err == ESP_OK) {
        err = lcd_print(padded);
    }
    return err;
}

static esp_err_t draw_room(uint8_t room)
{
    room_reading_t reading;
    if (!room_state_get(room, &reading)) {
        return ESP_ERR_INVALID_ARG;
    }

    char line[LINE_BUF_LEN];
    const char *status;
    if (!reading.has_temperature) {
        snprintf(line, sizeof(line), "Room %u --.-C", (unsigned)room);
        status = "No data";
    } else {
        snprintf(line, sizeof(line), "Room %u %.1fC", (unsigned)room,
                 reading.temperature_centi_c / 100.0);
        status = reading.stale ? "Stale" : "Live";
    }

    esp_err_t err = draw_line(0, line);
    if (err == ESP_OK) {
        err = draw_line(1, status);
    }
    return err;
}

void display_task(void *arg)
{
    QueueHandle_t display_q = (QueueHandle_t)arg;
    uint8_t room = FIRST_ROOM;
    esp_err_t last_err = ESP_OK;

    for (;;) {
        // The LCD redraws every DISPLAY_REFRESH_PERIOD_MS, so log an error only when it changes.
        esp_err_t err = draw_room(room);
        if (err != last_err && err != ESP_OK) {
            ESP_LOGE(TAG, "drawing room %u failed: %s", (unsigned)room, esp_err_to_name(err));
        }
        last_err = err;
        // Wakes on a press, or on timeout to show new readings; room is unchanged on timeout.
        (void)xQueueReceive(display_q, &room, pdMS_TO_TICKS(DISPLAY_REFRESH_PERIOD_MS));
    }

    vTaskDelete(NULL);
}
