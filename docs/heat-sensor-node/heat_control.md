# Heat control

Turns the room's radiator on and off to hold the room at `setpoint`, using a [PI controller](pi_ctrl.md) and time-proportioning. On this node the radiator is simulated by an LED on GPIO 13.

Code: [`heat_control.c`](../../firmware/heat-sensor-node/main/control/heat_control.c) and [`heat_control.h`](../../firmware/heat-sensor-node/main/control/heat_control.h). The pin is `RADIATOR_LED_GPIO` in [`pins.h`](../../firmware/heat-sensor-node/main/pins.h).

For where the readings come from, see [Temperature sensor task](temp_sensor_task.md).

## Rule

Every 10 readings (a 10 s *window*), the PI controller turns the error `setpoint - celsius` into a duty from 0.0 to 1.0. The radiator is then on for the first `duty × 10` readings of the window and off for the rest. For example, a duty of 0.3 gives 3 s on, 7 s off.

| Reading | Radiator |
|---------|----------|
| Valid, but heat control is off | Off; integral and window reset |
| Valid, but no target received since boot | Off; integral and window reset |
| Valid, heat control on, target received | On or off, as the current window's duty says |
| Read or watchdog error (`reading->err != ESP_OK`) | Off; integral and window reset |
| Implausible: below 2 °C or above 100 °C | Off; integral and window reset |
| `reading` is `NULL` | Off; integral and window reset |
| Setting the GPIO fails | Off (the code tries to drive the pin low again) |

After an error, the next valid reading starts a fresh window, so the duty is recomputed straight away.

**Off is the safe state.** If anything is wrong or unknown, the radiator is off.

## Using the module

```c
esp_err_t heat_control_init(void);
bool heat_control_update(const temp_reading_t *reading);
void heat_control_set_setpoint_centi_c(int32_t setpoint_centi_c);
bool heat_control_has_setpoint(void);
void heat_control_set_enabled(bool enabled);
bool heat_control_is_enabled(void);
bool heat_control_reading_is_valid(const temp_reading_t *reading);
```

| Function | Returns | Job |
|----------|---------|-----|
| `heat_control_init()` | `esp_err_t` | Sets GPIO 13 up as an output, with the radiator **off**. Call once at startup, before any reading is acted on. |
| `heat_control_update(reading)` | `bool` | Applies the [rule](#rule) to one reading (call once per sensor period) and sets GPIO 13 to match. Returns `true` if the radiator is now on. It never blocks and never logs. |
| `heat_control_set_setpoint_centi_c(c)` | — | Sets the target in hundredths of °C. Called by `sensor_mqtt.c` after a valid `set_threshold`. The first call allows heating. |
| `heat_control_has_setpoint()` | `bool` | `true` once a target has arrived since boot. `app_main` uses it to log `radiator off (no target yet)`. |
| `heat_control_set_enabled(on)` | — | Switches heat control on or off. Called by `sensor_mqtt.c` after a valid `set_mode`. Off is the boot default. |
| `heat_control_is_enabled()` | `bool` | `true` while heat control is on. `app_main` uses it to log `radiator off (control off)`. |
| `heat_control_reading_is_valid(reading)` | `bool` | `true` if the reading has no error and is within 2–100 °C. The sensor task also uses it to decide which readings become telemetry, so control and telemetry agree on what "valid" means. |

Both are called from the sensor task, not from `app_main`:

1. `temp_sensor_task_start()` calls `heat_control_init()` **first**, before the sensor is set up. If it fails, the error is returned and the sensor task never starts, so nothing can turn the radiator on.
2. After each reading, the sensor task calls `heat_control_update(&reading)` and saves the result in `reading.heating_on`. `app_main` logs it, for example `21.3 C, radiator off`.

## Constants

| Line | Meaning |
|------|---------|
| `HEAT_CONTROL_MIN_VALID_C 2.0f` | Readings below this count as a sensor fault. An unplugged LM35 reads about 0 °C, which would otherwise turn the radiator on. |
| `HEAT_CONTROL_MAX_VALID_C 100.0f` | Readings above this count as a sensor fault. |
| `HEAT_CONTROL_KP 0.5f` / `HEAT_CONTROL_KI 0.02f` | PI gains (untuned). See [PI controller](pi_ctrl.md#gains). |
| `HEAT_CONTROL_DUTY_MIN 0.0f` / `HEAT_CONTROL_DUTY_MAX 1.0f` | PI output limits: radiator fully off / fully on. |
| `HEAT_CONTROL_WINDOW_STEPS 10` | Readings per time-proportioning window. |
| `HEAT_CONTROL_WINDOW_S` | The window length in seconds, passed to the PI controller as `dt`. |
| `RADIATOR_OFF 0` / `RADIATOR_ON 1` | GPIO levels: the LED is on when the pin is high. |

### `setpoint`

There is **no default target** (a team decision). Until the first valid MQTT `set_threshold` arrives, the radiator stays off. The sensor's threshold task then calls `heat_control_set_setpoint_centi_c()`, which stores the target and sets the `setpoint_received` flag. Both are atomics. The flag is written last with `memory_order_release` and read with `memory_order_acquire`, so a task that sees the flag also sees the target. When the target changes, the integral and window reset.

Targets are limited to 10.00–35.00 °C (`SETPOINT_MIN_CENTI_C` and `SETPOINT_MAX_CENTI_C` in `firmware/common/heating_config.h`). `sensor_mqtt.c` rejects anything outside that range with a failure ack.

See the [MQTT protocol](../protocol.md) for message details.

### Heat control mode

Heat control is either **on** (the rule above) or **off** (radiator off, integral and window reset). It starts **off** at boot (a team decision) and is switched by the host's retained `set_mode` message. The flag is an atomic `bool`, written by the control task in `sensor_mqtt.c` and read by the sensor task. The sensor keeps reading and publishing telemetry in both modes; only the radiator is affected. Because off resets the integral every period, switching on starts from a clean controller.

## How the code works

### `heat_control_init()`: starting in a safe state

1. `pi_ctrl_init()` sets up the controller, and `enter_safe_state()` zeroes the integral, duty and window.
2. `gpio_set_level(RADIATOR_LED_GPIO, RADIATOR_OFF)` runs **before** the pin becomes an output. It sets the level the pin will drive, so when the output is switched on it drives low straight away and never pulses high, even for a moment.
3. `gpio_config(...)` makes the pin an output:
   - `.mode = GPIO_MODE_OUTPUT`
   - `.pull_down_en = GPIO_PULLDOWN_ENABLE`: if the output driver is ever disabled, the internal pull-down still holds the pin low (off).
   - Pull-up and interrupts are disabled.

### `heat_control_update()`

It uses three small `static` helpers:

| Helper | Job |
|--------|-----|
| `heat_control_reading_is_valid()` (public) | True only if the reading exists, has no error and is within 2–100 °C. |
| `enter_safe_state()` | Resets the PI integral, the duty and the window step. |
| `next_window_step(celsius)` | At the start of a window, asks the PI controller for a new duty. Returns whether the radiator is on for this step, then moves to the next step. |
| `radiator_set(on)` | Sets GPIO 13. If `gpio_set_level` fails, it tries once more to drive the pin low and returns `false`. |

1. If the reading isn't valid: count it if it was implausible, then `enter_safe_state()` and `radiator_set(false)`.
2. If heat control is off, or no target has arrived yet: `enter_safe_state()` and `radiator_set(false)`.
3. If the target changed since the last reading: reset the integral and window.
4. Otherwise: `radiator_set(next_window_step(reading->celsius))`.

It can't log, because the sensor task never logs (a team review rule). The returned state still shows up in `app_main`'s log.

## If the sensor task stops

The radiator only changes when the sensor task runs. If the task hung while the radiator was on, the radiator would stay on. To prevent this:

- The sensor task subscribes itself to the ESP-IDF **task watchdog** and resets it every loop. `sdkconfig.defaults` sets `CONFIG_ESP_TASK_WDT_PANIC=y`, so if the task stops for 5 s (`CONFIG_ESP_TASK_WDT_TIMEOUT_S`), the board reboots and the radiator comes back off (see below).
- If subscribing to or resetting the watchdog fails, that error is put in `reading.err`. So the radiator is never on unless the watchdog is watching.

## Power cuts and reboots

- After a power cut, or any reset, the board reboots and `heat_control_init()` runs again, so the radiator always comes back **off**.
- The target and mode aren't stored in flash (NVS), so after a reboot there is no target, heat control is off, and the radiator **stays off**. The host publishes `set_threshold` and `set_mode` as retained messages, so the broker sends them again as soon as the node reconnects, and heating resumes.
- **If Wi-Fi or MQTT is down after a reboot, the radiator stays off until the network comes back.** This is a deliberate team decision: we prefer a cold room to heating toward a target nobody chose. Once a target has arrived, the node keeps controlling to it if the network drops later.
- **Software can't cover the time before `app_main` runs.** From power-on until `heat_control_init()`, GPIO 13 is an unconfigured input, floating, and the internal pull-down isn't on yet. To be fully safe here, fit an external **10 kΩ resistor from GPIO 13 to GND**. For the LED this hardly matters, but for a real radiator relay it does.
