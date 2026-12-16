# Temperature sensor task

Runs the LM35 temperature sensor as its own FreeRTOS task, so it reads the temperature on a fixed schedule without blocking anything else on the ESP32.

Code: [`temp_sensor_task.c`](../../firmware/heat-sensor-node/main/sensing/temp_sensor_task.c), [`temp_sensor_task.h`](../../firmware/heat-sensor-node/main/sensing/temp_sensor_task.h) and [`task_config.h`](../../firmware/heat-sensor-node/main/task_config.h).

For the sensor driver this task uses, see [LM35 temperature sensor](temp_sensor.md).

## How the files fit together

| File | Role |
|------|------|
| `sensing/temp_sensor.c/.h` | Driver. Talks to the LM35 through the ADC and returns a temperature in °C. Knows nothing about timing or tasks. |
| `sensing/temp_sensor_task.c/.h` | Task. Decides **when** to read the sensor, updates heat control, and exposes the latest reading. |
| `control/heat_control.c/.h`, `control/pi_ctrl.c/.h` | Turns the radiator on and off from each reading. See [Heat control](heat_control.md). |
| `comms/telemetry_buffer.c/.h` | Input queue from the sensor task, plus a bounded FIFO of valid readings waiting to be published, owned by the MQTT publish task; when full, it replaces the oldest reading. See [Telemetry](telemetry.md). |
| `comms/telemetry_publish.c/.h` | MQTT publish task: sends buffered readings with QoS 1 and removes each only after its acknowledgement. |
| `comms/sensor_mqtt.c/.h` | MQTT event handler and `set_threshold`/`set_mode` handling; starts MQTT. See [Sensor MQTT](sensor_mqtt.md). |
| `comms/ack_sender.c/.h` | Ack queue and task: publishes acks and retries them while MQTT is down. |
| `task_config.h` | Task priorities, stack sizes, periods, telemetry input-queue length and buffer capacity. |
| `app_main.c` | Starts the modules, logs sensor errors when they change, and logs changed counters every 30 s. |

## Using the module

`temp_sensor_task.h` exposes a reading type and two functions:

```c
typedef struct {
    esp_err_t err;
    float celsius;
    TickType_t tick;
    bool heating_on;
} temp_reading_t;

esp_err_t temp_sensor_task_start(void);
bool temp_sensor_task_get_latest(temp_reading_t *out);
uint32_t temp_sensor_task_stack_free_min(void);
void temp_sensor_task_get_timing(temp_sensor_timing_t *out);
```

| Field | Meaning |
|-------|---------|
| `err` | `ESP_OK` if `celsius` is valid **and** the task watchdog is running. Otherwise the read, conversion or watchdog error. |
| `celsius` | The temperature in °C. Only meaningful when `err == ESP_OK`. |
| `tick` | When the reading was taken, in FreeRTOS ticks. |
| `heating_on` | The radiator state `heat_control_update()` set from this reading. |

`temp_sensor_task_start()`: call it once at startup. It initialises the sensor and starts the task. It returns:

| Return value | Meaning |
|--------------|---------|
| `ESP_OK` | Sensor initialised and task running. |
| An ADC error code | `temp_sensor_init()` failed, for example because ADC1 is already in use. The task is not started. |
| `ESP_ERR_NO_MEM` | Not enough memory to create the latest-reading queue or task. |
| `ESP_ERR_INVALID_STATE` | Already started. |

`temp_sensor_task_get_latest()`: copies the most recent reading into `out` and returns `true`, or returns `false` if there is no reading yet. It never waits, so any task can call it, including later the MQTT task. Check `out->err` before using `out->celsius`; `out->tick` tells you how old the reading is.

## Constants

These are in `task_config.h`, so all task timings can be compared in one file (a team review rule).

| Line | Meaning |
|------|---------|
| `TEMP_SENSOR_TASK_PRIORITY 5` | How important the task is compared with other tasks. Higher numbers run first when two tasks are ready at the same time. 5 is a middle value; `app_main` runs at priority 1. |
| `TEMP_SENSOR_TASK_STACK_SIZE 2048` | Memory (in bytes) set aside for the task's own stack. The task doesn't log, so it needs less than a task that prints floats. If it crashes with a "stack overflow" message, raise this. |
| `TEMP_SENSOR_TASK_PERIOD_MS 1000` | How often the sensor is read, in milliseconds. |
| `APP_MAIN_LOG_PERIOD_MS 1000` | How often `app_main` checks for a new sensor error or a new low in stack headroom. Good readings are not logged: they already go out as telemetry. |
| `STATS_LOG_PERIOD_MS 30000` | How often `app_main` logs the counters (read errors, dropped samples, MQTT, acks, commands), and only those that changed. |
| `TEMP_SENSOR_LATE_MARGIN_MS 100` | A loop that starts more than this much after its 1000 ms period is counted as late. |

## How the task is set up

### `temp_sensor_task_start()` (call once)

1. Call `heat_control_init()` so the radiator starts off. See [Heat control](heat_control.md).
2. Initialise the sensor. If the ADC can't be set up, there's no point starting a task that would only report errors, so the error is passed straight back to `app_main`.
3. Create the `latest_reading_queue` with `xQueueCreate(LATEST_READING_QUEUE_LEN, sizeof(temp_reading_t))`. It always holds the most recent reading. `LATEST_READING_QUEUE_LEN` must stay 1, because `xQueueOverwrite` only works on length-1 queues.
4. `xTaskCreate(...)` creates the task:

| Argument | Value | Meaning |
|----------|-------|---------|
| Task function | `temp_sensor_task` | The function the new task runs. |
| Name | `"temp_sensor"` | A label for debugging. |
| Stack size | `TEMP_SENSOR_TASK_STACK_SIZE` | See [Constants](#constants). |
| Parameter | `NULL` | Not needed here. |
| Priority | `TEMP_SENSOR_TASK_PRIORITY` | See [Constants](#constants). |
| Handle | `&sensor_task_handle` | Saved so `temp_sensor_task_stack_free_min()` can ask about this task. |

`xTaskCreate` returns `pdPASS` on success. The only way it fails is running out of memory, so any other value becomes `ESP_ERR_NO_MEM`.

### `temp_sensor_task()` (the task itself)

Before the loop, the task subscribes itself to the task watchdog with `esp_task_wdt_add(NULL)`. If the task then stalls, the watchdog reboots the board, which turns the radiator off. See [Heat control](heat_control.md#if-the-sensor-task-stops).

Each loop:

1. `timing_probe_begin()` starts the timing test's measurement; it does nothing unless `CONFIG_TIMING_TEST` is on (see [evidence](../evidence/README.md)).
2. `record_loop_start()` measures the time since the previous loop started (`esp_timer_get_time()`, in µs), and updates two atomic counters: the worst period since boot, and how many periods were more than `TEMP_SENSOR_LATE_MARGIN_MS` late. It doesn't log.
3. If the watchdog subscription worked, reset the watchdog with `esp_task_wdt_reset()`.
4. `read_temperature()` reads the averaged raw ADC value with `temp_sensor_read()`, converts it with `temp_sensor_raw_to_celsius()`, and stamps it with `xTaskGetTickCount()`. Any error is kept in `reading.err`.
5. If the reading is good but the watchdog add or reset failed, the watchdog error goes in `reading.err`. This forces the radiator off: it never heats without the watchdog.
6. `heat_control_update(&reading)` turns the radiator on or off and saves the result in `reading.heating_on`.
7. `xQueueOverwrite()` updates the latest-reading queue. For a valid reading (`heat_control_reading_is_valid()`: no error and within 2–100 °C), `telemetry_buffer_submit()` also sends it to the telemetry input queue with a 0 timeout, but only if `telemetry_due()` says so: its value (in hundredths of a °C) differs from the last one sent, or nothing has been sent for `TELEMETRY_HEARTBEAT_MS` (5 s, so the display's 15 s stale timer never expires for a steady room). If the queue is full, the reading is counted as dropped and isn't remembered as sent, so the next reading tries again. An implausible reading, for example 0 °C from an unplugged LM35, turns the radiator off and is never published. The sensor task takes no lock, makes no network call and doesn't log.
8. `vTaskDelayUntil(&last_wake, pdMS_TO_TICKS(TEMP_SENSOR_TASK_PERIOD_MS))` sleeps until the next period.

A failed read doesn't stop the task. It tries again on the next period.

### Why `vTaskDelete(NULL)` comes after a loop that never ends

The task's loop is `while (1)` with no `break` or `return`, so the `vTaskDelete(NULL)` after it can never run.

It's a safety net, and a team review rule ("Task functions never return; end with `vTaskDelete(NULL)`"). A FreeRTOS task function must never return: on ESP-IDF, a task that returns aborts and the board reboots. If someone later adds a `break` to the loop, for example to stop on a fatal error, the task then deletes itself cleanly instead of returning.

## Why the task doesn't log

Sensing is time-critical, and `ESP_LOG*` can block on the UART. So the task only stores readings, and `app_main` (priority 1) does the logging at low priority instead.

`app_main` also logs the sensor task's stack headroom from `temp_sensor_task_stack_free_min()`, but only when it shrinks, so the log isn't flooded with the same number every second. It reports telemetry-buffer overflow counts every 30 s, with the other counters. A slow or disconnected MQTT link cannot delay the sensor task.

The same goes for the timing counters from `temp_sensor_task_get_timing()`: `app_main` reports them every 30 s with the other counters, and only when the worst period grew by a whole millisecond or a new late loop was counted. During an OTA download the worst period shows how close the task came to its 5 s watchdog. At boot `app_main` also reports the reset reason and counts watchdog resets since power-on in RTC memory (`RTC_NOINIT_ATTR`), which survives every reset except power loss. After an OTA update the reason must be a software restart, never a watchdog.

## Why a length-1 latest-reading queue

The latest reading is a struct shared between tasks, and the ESP32 runs two cores, so it needs protection. A length-1 queue with `xQueueOverwrite` (writer) and `xQueuePeek` with a 0 timeout (readers) does that without a mutex. Readers always get the newest complete reading, and several readers can peek at the same value. Telemetry history is kept separately in the bounded ring buffer, not this latest-value queue.

## Offline telemetry

The telemetry buffer holds up to `TELEMETRY_BUFFER_CAPACITY` valid readings
(currently 300, about five minutes at the 1-second sampling period). If it fills,
it drops the oldest entry to keep the newest data. Only the MQTT publish task
(priority 4) touches the ring: on every loop it drains the input queue
(`TELEMETRY_INPUT_QUEUE_LENGTH`, 16) into the ring, and when it sees MQTT go
from connected to disconnected it marks every stored entry as buffered. The
sensor task (priority 5) never shares a lock with it; the input queue is the
only hand-off. The queue holds 16 readings so that a publish call blocked on
the network for up to about 10 s doesn't lose data. The MQTT publisher sends
entries oldest first using QoS 1 and removes an entry only after the matching
publish acknowledgement. If that acknowledgement does not arrive, it retries
after `MQTT_PUBLISH_ACK_TIMEOUT_MS`. Replayed samples carry the buffered flag
so the display does not treat old data as a fresh room reading. The buffer is
in RAM and is cleared by a reboot.

## Why `vTaskDelayUntil` and not `vTaskDelay`

Each loop takes some time to read 16 samples. Suppose that takes 5 ms:

| | `vTaskDelay(1000 ms)` | `vTaskDelayUntil(&last_wake, 1000 ms)` |
|---|---|---|
| What it waits for | 1000 ms **after the work finishes** | Until 1000 ms **after the last wake-up** |
| Real period | 1005 ms | 1000 ms |
| After 1 hour | About 18 s behind schedule | On schedule |

`vTaskDelayUntil` gives a fixed, predictable period. That matters for showing the system meets its real-time deadlines (requirement 7): each reading starts at 0 ms, 1000 ms, 2000 ms, and so on, and `reading.tick` can be used to check it.
