# LCD1602 display

16x2 character LCD (HD44780 controller) on the display-node. Code: [`lcd.c`](../../firmware/display-node/main/drivers/lcd.c), [`lcd.h`](../../firmware/display-node/main/drivers/lcd.h), pins in [`pins.h`](../../firmware/display-node/main/pins.h).

## Wiring

4-bit mode: only D4–D7 carry data, so it needs 6 GPIOs instead of 10.

| LCD pin | Name | Connect to |
|---------|------|------------|
| 1  | VSS | GND |
| 2  | VDD | VCC (5 V on USB) |
| 3  | V0  | GND (full contrast) |
| 4  | RS  | GPIO 25 |
| 5  | RW  | GND, never a GPIO |
| 6  | E   | GPIO 26 |
| 7–10 | D0–D3 | Not connected |
| 11 | D4  | GPIO 27 |
| 12 | D5  | GPIO 18 |
| 13 | D6  | GPIO 19 |
| 14 | D7  | GPIO 23 |
| 15 | A   | 5 V through 220 Ω |
| 16 | K   | GND |

- The pins avoid input-only (34–39), boot (0, 2, 5, 12, 15), flash (6–11) and USB serial (1, 3) pins.
- The LCD runs on 5 V but treats anything above 2.2 V as high, so 3.3 V outputs work. RW on GND means the LCD never drives 5 V into the ESP32.

## Functions

| Function | Job |
|----------|-----|
| `lcd_init()` | Sets up the pins and puts the LCD into 4-bit mode with a blank screen. Call once. |
| `lcd_clear()` | Blanks the screen and moves the cursor to the top-left. |
| `lcd_set_cursor(col, row)` | Moves the cursor (`col` 0–15, `row` 0–1). |
| `lcd_print(text)` | Writes from the cursor. Text past the end of the row is dropped. |

All return `esp_err_t`: `ESP_ERR_INVALID_STATE` before `lcd_init()`, `ESP_ERR_INVALID_ARG` for bad arguments.

**Only `display_task` may call these after start-up.** The module has no lock, so two tasks writing at once would mix their characters. Other tasks send to `display_q` instead. A critical section can't be used because an LCD clear busy-waits 2 ms, and a mutex would make higher-priority tasks wait on the LCD.

## How it works

- **Sending:** the ESP32 sets D4–D7 and pulses E; the LCD reads the pins when E falls. A byte goes as two nibbles, high first. RS low means a command, RS high means a character.
- **Start-up:** after a 50 ms power-up wait, the LCD is sent `0x3` three times then `0x2`. This datasheet sequence reaches 4-bit mode from any state, even after an ESP32-only reset. Then the settings: 2 lines, display on, cursor moves right, clear.
- **Delays:** most waits are microseconds, under one 10 ms tick, so they use `esp_rom_delay_us()` (busy-wait) instead of `vTaskDelay()`.
- **Cursor:** row 1 starts at memory address `0x40`, not 16. The module tracks the column so `lcd_print()` stops at the edge of the screen.
