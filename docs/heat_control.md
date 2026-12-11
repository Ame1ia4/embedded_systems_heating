# Heat control

Turns the room's radiator on or off by comparing each temperature reading with a threshold. On this node the radiator is simulated by an LED on GPIO 13.

Code: [`heat_control.c`](../firmware/heat-sensor-node/main/heat_control.c) and [`heat_control.h`](../firmware/heat-sensor-node/main/heat_control.h). The pin is `RADIATOR_LED_GPIO` in [`pins.h`](../firmware/heat-sensor-node/main/pins.h).

For where the readings come from, see [Temperature sensor task](temp_sensor_task.md).

## Rule

| Reading | Radiator |
|---------|----------|
| Below `threshold` | **On** (GPIO 13 high) |
| At or above `threshold` | Off |
| Read or watchdog error (`reading->err != ESP_OK`) | Off |
| Implausible: below 2 °C or above 100 °C | Off |
| `reading` is `NULL` | Off |
| Setting the GPIO fails | Off (the code tries to drive the pin low again) |

**Off is the safe state.** If anything is wrong or unknown, the radiator is off.

## Using the module

```c
esp_err_t heat_control_init(void);
bool heat_control_update(const temp_reading_t *reading);
```

| Function | Returns | Job |
|----------|---------|-----|
| `heat_control_init()` | `esp_err_t` | Sets GPIO 13 up as an output, with the radiator **off**. Call once at startup, before any reading is acted on. |
| `heat_control_update(reading)` | `bool` | Applies the [rule](#rule) to one reading and sets GPIO 13 to match. Returns `true` if the radiator is now on. It never blocks and never logs. |

Both are called from the sensor task, not from `app_main`:

1. `temp_sensor_task_start()` calls `heat_control_init()` **first**, before the sensor is set up. If it fails, the error is returned and the sensor task never starts, so nothing can turn the radiator on.
2. After each reading, the sensor task calls `heat_control_update(&reading)` and saves the result in `reading.heating_on`. `app_main` logs it, for example `21.3 C, radiator off`.

## Constants

| Line | Meaning |
|------|---------|
| `HEAT_CONTROL_DEFAULT_THRESHOLD_C 20.0f` | The desired room temperature in °C. `threshold` starts at this value. |
| `HEAT_CONTROL_MIN_VALID_C 2.0f` | Readings below this count as a sensor fault. An unplugged LM35 reads about 0 °C, which would otherwise turn the radiator on. |
| `HEAT_CONTROL_MAX_VALID_C 100.0f` | Readings above this count as a sensor fault. |
| `RADIATOR_OFF 0` / `RADIATOR_ON 1` | GPIO levels: the LED is on when the pin is high. |

### `threshold`

`static float threshold` holds the desired room temperature. Only the sensor task reads it, so it needs no mutex. There is no setter yet, because how the threshold will be set (for example over MQTT from the display node) hasn't been decided. To change it for now, edit `HEAT_CONTROL_DEFAULT_THRESHOLD_C`.

If another task later writes the threshold, it is then shared between tasks and needs protecting, with a queue, a mutex or `<stdatomic.h>`.

## How the code works

### `heat_control_init()`: starting in a safe state

1. `gpio_set_level(RADIATOR_LED_GPIO, RADIATOR_OFF)` runs **before** the pin becomes an output. It sets the level the pin will drive, so when the output is switched on it drives low straight away and never pulses high, even for a moment.
2. `gpio_config(...)` makes the pin an output:
   - `.mode = GPIO_MODE_OUTPUT`
   - `.pull_down_en = GPIO_PULLDOWN_ENABLE`: if the output driver is ever disabled, the internal pull-down still holds the pin low (off).
   - Pull-up and interrupts are disabled.

### `heat_control_update()`

1. Works out `on`: true only if the reading exists, has no error, is within 2–100 °C, **and** is below `threshold`. Anything else gives `false`, so every error case leads to off.
2. Sets GPIO 13 to match.
3. If `gpio_set_level` fails, it tries once more to drive the pin low and returns `false`. It can't log here, because the sensor task never logs (a team review rule). The returned state still shows up in `app_main`'s log.

## If the sensor task stops

The radiator only changes when the sensor task runs. If the task hung while the radiator was on, the radiator would stay on. To prevent this:

- The sensor task subscribes itself to the ESP-IDF **task watchdog** and resets it every loop. `sdkconfig.defaults` sets `CONFIG_ESP_TASK_WDT_PANIC=y`, so if the task stops for 5 s (`CONFIG_ESP_TASK_WDT_TIMEOUT_S`), the board reboots and the radiator comes back off (see below).
- If subscribing to or resetting the watchdog fails, that error is put in `reading.err`. So the radiator is never on unless the watchdog is watching.

## Power cuts and reboots

- After a power cut, or any reset, the board reboots and `heat_control_init()` runs again, so the radiator always comes back **off**. It turns on only after a valid reading below the threshold.
- `threshold` isn't stored in flash, so after a reboot it goes back to the 20 °C default.
- **Software can't cover the time before `app_main` runs.** From power-on until `heat_control_init()`, GPIO 13 is an unconfigured input, floating, and the internal pull-down isn't on yet. To be fully safe here, fit an external **10 kΩ resistor from GPIO 13 to GND**. For the LED this hardly matters, but for a real radiator relay it does.
