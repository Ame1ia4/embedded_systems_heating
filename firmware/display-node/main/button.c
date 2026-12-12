#include "button.h"
#include "pins.h"

#include <stdint.h>

#include "driver/gpio.h"
#include "esp_attr.h"
#include "esp_timer.h"

static void IRAM_ATTR button_isr(void *arg)
{
    QueueHandle_t press_q = (QueueHandle_t)arg;
    int64_t now_us = esp_timer_get_time();
    BaseType_t woken = pdFALSE;

    // If the queue is full the edge is dropped: an ISR must never wait.
    xQueueSendFromISR(press_q, &now_us, &woken);
    portYIELD_FROM_ISR(woken);
}

esp_err_t button_init(QueueHandle_t press_q)
{
    if (press_q == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    gpio_config_t io_cfg = {
        .pin_bit_mask = 1ULL << BUTTON_PIN,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_NEGEDGE,  // Pressing pulls the pin from high to low.
    };
    esp_err_t err = gpio_config(&io_cfg);
    if (err != ESP_OK) {
        return err;
    }

    // ESP_ERR_INVALID_STATE means the service is already installed.
    err = gpio_install_isr_service(0);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        return err;
    }

    return gpio_isr_handler_add(BUTTON_PIN, button_isr, press_q);
}

bool button_is_pressed(void)
{
    return gpio_get_level(BUTTON_PIN) == 0;
}
