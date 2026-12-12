# LCD1602 display

Drives the 16x2 character LCD (LCD1602, HD44780 controller) from the Elegoo starter kit on the display-node.

Code: [`firmware/display-node/main/lcd.c`](../firmware/display-node/main/lcd.c) and [`lcd.h`](../firmware/display-node/main/lcd.h). Pins: [`pins.h`](../firmware/display-node/main/pins.h).

## Wiring

The LCD runs in **4-bit mode**: only D4–D7 carry data, so it needs 6 GPIOs instead of 10.

| LCD pin | Name | Connect to |
|---------|------|------------|
| 1  | VSS | **GND** |
| 2  | VDD | **VCC** (5 V when the board is on USB) |
| 3  | V0  | **GND** (full contrast; see below) |
| 4  | RS  | **GPIO 25** |
| 5  | RW  | **GND**. Never connect it to a GPIO. |
| 6  | E   | **GPIO 26** |
| 7–10 | D0–D3 | Not connected |
| 11 | D4  | **GPIO 27** |
| 12 | D5  | **GPIO 18** |
| 13 | D6  | **GPIO 19** |
| 14 | D7  | **GPIO 23** |
| 15 | A (backlight +) | 5 V through a **220 Ω** resistor |
| 16 | K (backlight −) | **GND** |

- **Why these pins:** all are normal output pins. They avoid the input-only pins (34–39), the pins the chip checks at boot (0, 2, 5, 12, 15), the flash pins (6–11) and the USB serial pins (1, 3). GPIO 21 and 22 stay free for I2C. GPIO 25–27 are ADC2 pins, but the Wi-Fi limit only affects analog reads, not digital outputs.
- **3.3 V and 5 V:** the LCD runs on 5 V, but it counts anything above 2.2 V as a high signal, so the ESP32's 3.3 V outputs are enough. RW on GND keeps the LCD in write-only mode, so it never sends 5 V back into an ESP32 pin.
- Check the GPIO numbers against the FireBeetle pinout when wiring: the board's labels (D2, D3, …) are not the GPIO numbers.

## Contrast

Pin V0 sets how dark the characters are compared with the background. We wire it straight to GND, which gives full contrast and looks right on this 5 V LCD with no adjustment.

- If grey boxes show behind the text, put a **1 kΩ** resistor between V0 and GND instead of the wire (try 2 kΩ if it's still too dark).
- For adjustable contrast, use a 10k potentiometer instead: outer legs to 5 V and GND, middle leg to V0.

## Testing and troubleshooting

1. **Power test, before connecting the signal wires:** power the board. The backlight comes on and the top row shows 16 solid rectangles. That proves power and contrast are fine.
2. **Flash the code.** The rectangles disappear and the text appears.

| What you see | Likely cause |
|---|---|
| Rectangles stay after flashing | The LCD isn't receiving commands. Check the RS and E wires. |
| Rectangles disappear but no text, backlight stays on | D4–D7 are swapped or loose, so commands arrive scrambled. |
| Screen and **backlight** go dark when the code starts | A signal wire is in a row used by the power or backlight wiring (often one row off, for example D7 in the backlight pin's row). Unplug USB at once: the GPIO is pulling that row to 0 V. Signal wires must only touch RS, E and D4–D7. |
| Garbled characters | D4–D7 are in the wrong order. |

The backlight is wired straight to the supply and isn't controlled by the code, so if it changes when the code starts, a signal wire is touching the power side.

## Using the module

```c
#include "esp_log.h"
#include "lcd.h"

static const char *TAG = "app";

ESP_ERROR_CHECK(lcd_init());   // once, at startup

esp_err_t err = lcd_set_cursor(0, 1);   // column 0, bottom row
if (err == ESP_OK) {
    err = lcd_print("21.5 C");
}
if (err != ESP_OK) {
    ESP_LOGE(TAG, "LCD write failed: %s", esp_err_to_name(err));
}
```

| Function | Job |
|----------|-----|
| `lcd_init()` | Sets up the 6 GPIOs and puts the LCD into 4-bit mode with a blank screen. Call once. A second call returns `ESP_ERR_INVALID_STATE`. |
| `lcd_clear()` | Blanks the screen and moves the cursor to the top-left. |
| `lcd_set_cursor(col, row)` | Moves the cursor. `col` is 0–15, `row` is 0–1; anything else returns `ESP_ERR_INVALID_ARG`. |
| `lcd_print(text)` | Writes `text` from the cursor onwards. Characters past the end of the row are dropped, not wrapped. |

All functions return `esp_err_t`. Calls before `lcd_init()` succeeds return `ESP_ERR_INVALID_STATE`.

> **One task only: `display_task` owns the LCD.** The module keeps the cursor position in a static variable and has no lock. If two tasks wrote at once, their characters would mix. So only `display_task` ([`display.c`](../firmware/display-node/main/display.c)) calls `lcd_*` after start-up. Any other task that wants to change the screen sends a message on `display_q` instead.
>
> This is used instead of a lock around the LCD:
>
> - A **critical section** blocks interrupts on that core, so it must be very short. An LCD clear alone busy-waits for 2 ms, which is far too long.
> - A **mutex** would work, but a high-priority task waiting for it is held up by whichever task has it. CLAUDE.md asks us not to share mutexes with lower-priority tasks. With a queue, senders never wait on the LCD.

The LCD's character set is ASCII for letters, digits and punctuation. The degree sign is character `0xDF`, written as `"\xDF"` in C. Put it in its own string literal, as in `"21.5 " "\xDF" "C"`; otherwise `\xDFC` is read as one hex value.

## How the code works

### Sending data

The ESP32 never reads from the LCD. It sets the data pins and then pulses **E** (enable): the LCD reads D4–D7 when E goes from high to low.

- `write_nibble()` sends 4 bits: it sets D4–D7, then pulses E for 1 µs.
- `write_byte()` sends 8 bits as two nibbles, high half first. **RS** says what the byte is: low for a command (clear, move cursor, …), high for a character to show. It then waits 50 µs, the longest a normal command takes.

### Start-up (`lcd_init()`)

1. Configures the 6 pins as outputs and sets E and RS low.
2. Waits 50 ms for the LCD's supply to settle.
3. `enter_4bit_mode()`: the LCD starts up expecting 8-bit data, and after an ESP32 reset it may be in any mode. Sending `0x3` three times and then `0x2` puts it into 4-bit mode from any starting state. This is the sequence from the HD44780 datasheet.
4. Sends the settings: 2 lines and 5x8 font, display on with no cursor, cursor moves right after each character, then clears the screen.

### Delays

Most LCD waits are microseconds, shorter than one FreeRTOS tick (10 ms), so `pdMS_TO_TICKS()` would round them to 0. They use `esp_rom_delay_us()` instead, which busy-waits. The longest is the 2 ms after a clear. Only the 50 ms power-up wait uses `vTaskDelay()`.

### Cursor tracking

The LCD has 80 bytes of character memory, and row 1 starts at address `0x40`, not 16. `lcd_set_cursor()` converts (column, row) into that address. The module also counts the current column, so `lcd_print()` can stop at the end of the row instead of writing into memory that isn't shown.
