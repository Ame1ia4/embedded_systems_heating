#include "display.h"
#include "lcd.h"
#include "rooms.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

#define LINE_BUF_LEN 32  // Longer than a row; draw_line cuts it to LCD_COLS.

// Placeholder values until readings arrive from the heat-sensor nodes.
#define PLACEHOLDER_SETPOINT_C 22
#define PLACEHOLDER_SOURCE     "Cloud"
static const int placeholder_temp_c[ROOM_COUNT] = { 21, 19, 23 };
static const bool placeholder_heater_on[ROOM_COUNT] = { true, true, false };

static const char *TAG = "display";

// Writes a whole row, padded with spaces so old text is overwritten without a clear (no flicker).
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

static void draw_room(uint8_t room)
{
    if (room < FIRST_ROOM || room >= FIRST_ROOM + ROOM_COUNT) {
        ESP_LOGE(TAG, "invalid room %u", (unsigned)room);
        return;
    }
    int index = room - FIRST_ROOM;

    char line[LINE_BUF_LEN];
    snprintf(line, sizeof(line), "Room %u %dC %s", (unsigned)room, placeholder_temp_c[index],
             placeholder_heater_on[index] ? "ON" : "OFF");
    esp_err_t err = draw_line(0, line);

    if (err == ESP_OK) {
        snprintf(line, sizeof(line), "Set %d %s", PLACEHOLDER_SETPOINT_C, PLACEHOLDER_SOURCE);
        err = draw_line(1, line);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "LCD write failed: %s", esp_err_to_name(err));
    }
}

void display_task(void *arg)
{
    QueueHandle_t display_q = (QueueHandle_t)arg;
    uint8_t room = FIRST_ROOM;

    draw_room(room);
    for (;;) {
        if (xQueueReceive(display_q, &room, portMAX_DELAY) == pdTRUE) {
            draw_room(room);
        }
    }
}
