#include "lcd.h"
#include "pins.h"

#include <stdbool.h>
#include <stddef.h>

#include "driver/gpio.h"
#include "esp_rom_sys.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

// HD44780 commands.
#define CMD_CLEAR          0x01
#define CMD_ENTRY_MODE     0x06  // Cursor moves right after each character.
#define CMD_DISPLAY_ON     0x0C  // Display on, cursor and blink off.
#define CMD_FUNCTION_SET   0x28  // 4-bit bus, 2 lines, 5x8 font.
#define CMD_SET_ADDRESS    0x80  // OR'd with the character position.

#define WAKE_NIBBLE_8BIT 0x3
#define WAKE_NIBBLE_4BIT 0x2
#define NIBBLE_BITS      4
#define LOW_NIBBLE_MASK  0x0F

// Timings from the HD44780 datasheet, with some margin.
#define POWER_ON_DELAY_MS   50
#define WAKE_LONG_DELAY_US  4500
#define WAKE_SHORT_DELAY_US 150
#define ENABLE_PULSE_US     1
#define COMMAND_DELAY_US    50
#define CLEAR_DELAY_US      2000

static const gpio_num_t data_pins[NIBBLE_BITS] = {
    LCD_PIN_D4, LCD_PIN_D5, LCD_PIN_D6, LCD_PIN_D7,
};

// Memory address of the first character on each row.
static const uint8_t row_start[LCD_ROWS] = { 0x00, 0x40 };

static bool initialised = false;
static uint8_t cursor_col = 0;

// Puts 4 bits on D4-D7 and pulses E; the LCD reads them when E goes low.
static esp_err_t write_nibble(uint8_t nibble)
{
    for (size_t i = 0; i < NIBBLE_BITS; i++) {
        esp_err_t err = gpio_set_level(data_pins[i], (nibble >> i) & 1);
        if (err != ESP_OK) {
            return err;
        }
    }

    esp_err_t err = gpio_set_level(LCD_PIN_E, 1);
    if (err != ESP_OK) {
        return err;
    }
    esp_rom_delay_us(ENABLE_PULSE_US);
    err = gpio_set_level(LCD_PIN_E, 0);
    if (err != ESP_OK) {
        return err;
    }
    esp_rom_delay_us(ENABLE_PULSE_US);
    return ESP_OK;
}

// Sends a byte as two nibbles, high first. RS low = command, RS high = character.
static esp_err_t write_byte(uint8_t value, bool is_char)
{
    esp_err_t err = gpio_set_level(LCD_PIN_RS, is_char ? 1 : 0);
    if (err == ESP_OK) {
        err = write_nibble(value >> NIBBLE_BITS);
    }
    if (err == ESP_OK) {
        err = write_nibble(value & LOW_NIBBLE_MASK);
    }
    if (err == ESP_OK) {
        esp_rom_delay_us(COMMAND_DELAY_US);
    }
    return err;
}

static esp_err_t clear_display(void)
{
    esp_err_t err = write_byte(CMD_CLEAR, false);
    if (err != ESP_OK) {
        return err;
    }
    esp_rom_delay_us(CLEAR_DELAY_US);
    cursor_col = 0;
    return ESP_OK;
}

// The LCD may power up in 8-bit mode, so this sequence works from any state.
static esp_err_t enter_4bit_mode(void)
{
    esp_err_t err = write_nibble(WAKE_NIBBLE_8BIT);
    if (err != ESP_OK) {
        return err;
    }
    esp_rom_delay_us(WAKE_LONG_DELAY_US);

    err = write_nibble(WAKE_NIBBLE_8BIT);
    if (err != ESP_OK) {
        return err;
    }
    esp_rom_delay_us(WAKE_SHORT_DELAY_US);

    err = write_nibble(WAKE_NIBBLE_8BIT);
    if (err != ESP_OK) {
        return err;
    }
    esp_rom_delay_us(WAKE_SHORT_DELAY_US);

    err = write_nibble(WAKE_NIBBLE_4BIT);
    if (err != ESP_OK) {
        return err;
    }
    esp_rom_delay_us(WAKE_SHORT_DELAY_US);
    return ESP_OK;
}

esp_err_t lcd_init(void)
{
    if (initialised) {
        return ESP_ERR_INVALID_STATE;
    }

    gpio_config_t io_cfg = {
        .pin_bit_mask = (1ULL << LCD_PIN_RS) | (1ULL << LCD_PIN_E) |
                        (1ULL << LCD_PIN_D4) | (1ULL << LCD_PIN_D5) |
                        (1ULL << LCD_PIN_D6) | (1ULL << LCD_PIN_D7),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    esp_err_t err = gpio_config(&io_cfg);
    if (err == ESP_OK) {
        err = gpio_set_level(LCD_PIN_E, 0);
    }
    if (err == ESP_OK) {
        err = gpio_set_level(LCD_PIN_RS, 0);
    }
    if (err != ESP_OK) {
        return err;
    }

    vTaskDelay(pdMS_TO_TICKS(POWER_ON_DELAY_MS));

    err = enter_4bit_mode();
    if (err == ESP_OK) {
        err = write_byte(CMD_FUNCTION_SET, false);
    }
    if (err == ESP_OK) {
        err = write_byte(CMD_DISPLAY_ON, false);
    }
    if (err == ESP_OK) {
        err = write_byte(CMD_ENTRY_MODE, false);
    }
    if (err == ESP_OK) {
        err = clear_display();
    }
    if (err != ESP_OK) {
        return err;
    }

    initialised = true;
    return ESP_OK;
}

esp_err_t lcd_clear(void)
{
    if (!initialised) {
        return ESP_ERR_INVALID_STATE;
    }
    return clear_display();
}

esp_err_t lcd_set_cursor(uint8_t col, uint8_t row)
{
    if (col >= LCD_COLS || row >= LCD_ROWS) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!initialised) {
        return ESP_ERR_INVALID_STATE;
    }

    esp_err_t err = write_byte(CMD_SET_ADDRESS | (row_start[row] + col), false);
    if (err != ESP_OK) {
        return err;
    }
    cursor_col = col;
    return ESP_OK;
}

esp_err_t lcd_print(const char *text)
{
    if (text == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!initialised) {
        return ESP_ERR_INVALID_STATE;
    }

    // Text past the end of the row is dropped.
    for (; *text != '\0' && cursor_col < LCD_COLS; text++) {
        esp_err_t err = write_byte((uint8_t)*text, true);
        if (err != ESP_OK) {
            return err;
        }
        cursor_col++;
    }
    return ESP_OK;
}
