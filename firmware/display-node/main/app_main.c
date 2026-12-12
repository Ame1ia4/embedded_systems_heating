#include <stdint.h>
#include <stdlib.h>

#include "esp_err.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

#include "display.h"
#include "lcd.h"
#include "task_config.h"

static const char *TAG = "display_node";

void app_main(void)
{
    ESP_ERROR_CHECK(lcd_init());

    QueueHandle_t display_q = xQueueCreate(DISPLAY_QUEUE_LEN, sizeof(uint8_t));
    if (display_q == NULL) {
        ESP_LOGE(TAG, "failed to create display_q");
        abort();
    }

    BaseType_t created = xTaskCreatePinnedToCore(display_task, "display_task",
                                                 DISPLAY_TASK_STACK_BYTES, display_q,
                                                 DISPLAY_TASK_PRIORITY, NULL, APP_CORE);
    if (created != pdPASS) {
        ESP_LOGE(TAG, "failed to create display_task");
        abort();
    }

    ESP_LOGI(TAG, "started");
}
