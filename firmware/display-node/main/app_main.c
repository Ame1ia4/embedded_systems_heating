#include "esp_err.h"
#include "esp_log.h"

#include "lcd.h"

// Hardcoded until readings arrive from the heat-sensor nodes.
#define DISPLAY_LABEL "Temp:"
#define DISPLAY_VALUE "21.5 C"

static const char *TAG = "display_node";

void app_main(void)
{
    ESP_ERROR_CHECK(lcd_init());

    esp_err_t err = lcd_set_cursor(0, 0);
    if (err == ESP_OK) {
        err = lcd_print(DISPLAY_LABEL);
    }
    if (err == ESP_OK) {
        err = lcd_set_cursor(0, 1);
    }
    if (err == ESP_OK) {
        err = lcd_print(DISPLAY_VALUE);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "LCD write failed: %s", esp_err_to_name(err));
    }

    ESP_LOGI(TAG, "started");
}
