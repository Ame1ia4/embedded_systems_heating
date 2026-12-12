# Display-node: button, input_task and display_task

Pressing the button switches the LCD between the two rooms. Code in [`firmware/display-node/main/`](../firmware/display-node/main/): `button.c`, `input.c`, `display.c`.

## The flow

```
button_isr ──button_q──► input_task ──display_q──► display_task ──► LCD
(ISR)        timestamp   priority 8     room        priority 6
```

| Step | Job | Why there |
|------|-----|-----------|
| `button_isr` | On a falling edge (GPIO 13), sends `esp_timer_get_time()` to `button_q`. | ISRs must be short: no waiting or logging. |
| `input_task` | Debounces, picks the next room, sends it to `display_q`. | Debouncing needs a wait, which an ISR can't do. |
| `display_task` | Redraws the selected room. | It's the LCD's only user (see [lcd.md](lcd.md)). |

The tasks share no variables; everything goes through the queues.

## Debouncing

One press makes several quick edges as the contacts bounce. For each edge, `input_task`:

1. Waits 50 ms for the contacts to settle.
2. Ignores it if the button is no longer held.
3. Empties `button_q` to drop the rest of the bounce.
4. Sends the next room, and logs the press-to-display time as timing evidence.

Checking the button is still held after the wait also rejects the edges a release can make. A plain "ignore edges within 50 ms" would count those as a second press.

## Queues and priorities

| Queue | Length | Item | Notes |
|-------|--------|------|-------|
| `button_q` | 8 | `int64_t` µs | Holds the edges of one bouncy press. |
| `display_q` | 1 | `uint8_t` room | Only the latest room matters, so senders use `xQueueOverwrite()`, which never blocks. `xQueueSend()` would drop the new room while an old one was unread. |

`input_task` (8) outranks `display_task` (6), so presses are handled even mid-redraw. Both run on core 1 with 3 KB stacks. Values are in `task_config.h` and are provisional.
