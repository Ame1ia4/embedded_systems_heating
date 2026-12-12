# Display-node: button, input_task and display_task

Pressing the button switches the LCD between the two rooms (1 → 2 → 1). This page explains how a press gets from the button to the screen.

Code (all in [`firmware/display-node/main/`](../firmware/display-node/main/)): `button.c`, `input.c`, `display.c`, `app_main.c`. Settings: `task_config.h`, `rooms.h`, `pins.h`.

## The flow

```
 button press
      │  falling edge on GPIO 13
      ▼
 button_isr  ──button_q (timestamp, int64_t µs)──►  input_task  ──display_q (room, uint8_t)──►  display_task ──► LCD
 (ISR)            length 8                          priority 8          length 1, overwrite             priority 6
```

Each step does one job:

| Step | Job | Why it's done there |
|------|-----|---------------------|
| `button_isr` | Records the time of the edge and sends it to `button_q`. Nothing else. | ISRs must be short: no waiting, no logging. |
| `input_task` | Debounces, picks the next room, sends it to `display_q`. | Debouncing needs a wait, which isn't allowed in an ISR. |
| `display_task` | Draws the selected room. The only code that touches the LCD after start-up. | The LCD driver isn't thread-safe (see [lcd.md](lcd.md)). |

The tasks never share variables: everything passes through the two queues.

## Wiring

A push button between **GPIO 13** and **GND**. No resistor: the ESP32's internal pull-up holds the pin high (1) until the button pulls it to GND (0). GPIO 34–39 couldn't be used, because they have no internal pull-up.

On a breadboard, the button's 4 legs are two pairs that are always connected inside. If the button sits on one half of the board, each row must hold one complete pair. If pressing does nothing, rotate the button 90°.

## button.c: the interrupt

- `button_init()` sets the pin as an input with the pull-up on, and asks for an interrupt on the **falling edge** (high → low, the moment of pressing).
- `button_isr()` gets the time with `esp_timer_get_time()` (µs since boot) and sends it with `xQueueSendFromISR()`.
  - If the queue is full, the edge is dropped: an ISR must never wait.
  - `portYIELD_FROM_ISR()` switches straight to `input_task` if it was waiting on the queue, instead of at the next tick.
  - `IRAM_ATTR` keeps the handler in RAM, so it runs fast.
- `button_is_pressed()` reads the pin: 0 means pressed.

## input.c: debouncing

A button's metal contacts **bounce**: one press makes several quick on/off edges over a few milliseconds. Without debouncing, one press could skip several rooms.

`input_task` waits for a timestamp on `button_q`, then:

1. **Waits 50 ms** (`DEBOUNCE_MS`) for the contacts to settle.
2. **Checks the button is still held.** If not, it was bounce or a release, so it's ignored.
3. **Empties `button_q`** with `xQueueReset()`, dropping the extra edges from that bounce.
4. Moves to the next room and sends it with `xQueueOverwrite()`.
5. Logs `room N, X us after the press`. This is the press-to-display time, useful as timing evidence. Logging is fine here because `input_task` isn't time-critical.

Why "wait, then check it's still held" rather than "ignore edges within 50 ms": letting go of a button can bounce too, which also makes falling edges. With a plain 50 ms lockout, a press held longer than 50 ms would see those release edges as a second press. Checking that the button is still down after 50 ms rejects them.

A tap shorter than 50 ms is ignored. That's fine for a person pressing a button.

## display.c: drawing

`display_task` draws room 1 at start-up, then waits on `display_q` and redraws whenever a room arrives:

```
Room 2 23C OFF
Set 22 Cloud
```

- Temperatures, heater state, setpoint and "Cloud" are **placeholders** until real readings arrive from the heat-sensor nodes.
- Each row is padded with spaces to 16 characters, so the old text is overwritten without clearing the screen (a clear makes it flicker).

## The queues

| Queue | Length | Item | Why |
|-------|--------|------|-----|
| `button_q` | 8 | `int64_t` timestamp | Room for all the edges from one bouncy press. |
| `display_q` | 1 | `uint8_t` room | Only the latest room matters. Senders must use `xQueueOverwrite()`, which replaces an unread room and never blocks. `xQueueSend()` would drop the new room if an older one were still unread. |

## Priorities

From `task_config.h` (provisional until the team agrees the task structure):

| Task | Priority | Core | Stack |
|------|----------|------|-------|
| `input_task` | 8 | 1 | 3 KB |
| `display_task` | 6 | 1 | 3 KB |

`input_task` is higher so a press is handled straight away, even while the display is drawing. Both run on core 1; core 0 is expected to run Wi-Fi once MQTT is added.

## Start-up order (`app_main.c`)

1. `lcd_init()`
2. Create `button_q` and `display_q`
3. Start `display_task`, then `input_task`
4. `button_init()` last, so presses only arrive once `input_task` is ready

Any failure here stops the board with an error message, because the node can't work without these.
