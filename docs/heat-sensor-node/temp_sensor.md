# LM35 temperature sensor

Reads an LM35 analogue temperature sensor on a FireBeetle ESP32 and converts the reading to °C.

Code: [`firmware/heat-sensor-node/main/temp_sensor.c`](../../firmware/heat-sensor-node/main/sensing/temp_sensor.c) and [`temp_sensor.h`](../../firmware/heat-sensor-node/main/sensing/temp_sensor.h).

## Wiring

| Leg    | LM35         | FireBeetle pin               |
|--------|--------------|------------------------------|
| Left   | +Vs (power)  | **3V3**                      |
| Middle | Vout         | **A0** (GPIO 36)             |
| Right  | GND          | **GND**                      |

- No resistor is needed.
- The team wires the LM35 to **3V3**. The datasheet rates it for 4 V to 30 V, so this is out of spec: it usually works at room temperature, but if readings look wrong, try VCC (about 5 V on USB) to rule out the supply. Its output stays below 1.25 V up to 125 °C, so moving it to VCC is safe for the ADC pin.
- Use a pin on ADC1 (GPIO 32 to 39). ADC2 pins, such as GPIO 25, stop working when Wi-Fi is on.

## Using the module

```c
#include "esp_log.h"
#include "temp_sensor.h"

static const char *TAG = "app";

ESP_ERROR_CHECK(temp_sensor_init());   // once, at startup

int raw;
float temp_c;
if (temp_sensor_read(&raw) == ESP_OK &&
    temp_sensor_raw_to_celsius(raw, &temp_c) == ESP_OK) {
    ESP_LOGI(TAG, "%.1f C", temp_c);
}
```

| Function | Returns | Job |
|----------|---------|-----|
| `temp_sensor_init()` | `esp_err_t` | Sets up the ADC and its calibration. Call once, before the first read. A second call returns `ESP_ERR_INVALID_STATE`. |
| `temp_sensor_read(int *out_raw)` | `esp_err_t` | Reads the sensor and writes the averaged raw ADC value (0 to 4095) to `*out_raw`. |
| `temp_sensor_raw_to_celsius(int raw, float *out_celsius)` | `esp_err_t` | Converts a raw value to °C using the chip's calibration and writes it to `*out_celsius`. |

Every function returns an `esp_err_t`, so the caller can check whether it succeeded. The result is passed back through the `out_` pointer instead. If a function fails, its `out_` value is left unchanged, so don't use it.

Read and convert check their inputs before touching the ADC:

- `ESP_ERR_INVALID_STATE` if `temp_sensor_init()` hasn't succeeded yet. The handles are still `NULL`, so without this check an early call would crash.
- `ESP_ERR_INVALID_ARG` if the `out_` pointer is `NULL`.

Reading and converting are separate functions so that each one does one job.

> **Warning: read-modify-write on `out_raw`.** `temp_sensor_read()` is safe to call from any task: `sum` and `raw` are local variables, so each call has its own copy, and `adc_oneshot_read()` is thread-safe. The risk is in **where `out_raw` points**. If it points to a global that another task also uses, for example a display or Wi-Fi task:
>
> - A single write of an aligned `int` or `float` happens in one instruction on the ESP32, so a reader never sees half a value.
> - A **read-modify-write** on that shared global is **not** safe. Examples are a running average (`g_avg = (g_avg + new_raw) / 2`) or updating two related values together, such as a temperature and its timestamp. Another task can run between the read and the write, and either see a mix of old and new values or have its own update overwritten.
>
> Pass the reading to other tasks through a FreeRTOS **queue** (`xQueueSend` / `xQueueReceive`), so nothing is shared. Otherwise, protect the shared variable with a **mutex** for the whole read-modify-write.
>
> Also, `temp_sensor_read()` must be called from a task, never from inside an ISR. An ISR can signal the task, and the task then does the read and the `float` maths.
>
> `temp_sensor_read()` does 16 ADC reads back to back. That's fine in a sensing task, but don't call it while holding a mutex that a lower-priority task also uses: a higher-priority task waiting on that mutex would be held up for the whole read.

## How the code works

### Constants

| Line | Meaning |
|------|---------|
| `#define SENSOR_UNIT ADC_UNIT_1` | The ADC unit. Must be ADC1, because ADC2 stops working when Wi-Fi is on. |
| `#define TEMP_SENSOR_ADC_CHANNEL ADC_CHANNEL_0` | In [`pins.h`](../../firmware/heat-sensor-node/main/pins.h), with the project's other pins. ADC1 channel 0 is GPIO 36 (A0). To move the sensor to another ADC1 pin, change it there. For example, `ADC_CHANNEL_6` is GPIO 34. |
| `#define SENSOR_ATTEN ADC_ATTEN_DB_2_5` | Attenuation. See `temp_sensor_init()` below. |
| `#define SENSOR_BITS ADC_BITWIDTH_12` | Bit width. See `temp_sensor_init()` below. |
| `#define TEMP_SENSOR_SAMPLES 16` | How many readings are averaged for each value returned. The ESP32's ADC is noisy, so a single reading can jump by a degree or two. |
| `#define TEMP_SENSOR_DEFAULT_VREF_MV 1100` | Reference voltage the calibration falls back to if the chip has no factory values. See `temp_sensor_init()` below. |
| `#define LM35_MV_PER_C 10.0f` | The LM35's output: 10 mV per °C. |

### Oneshot mode

The `adc_oneshot_...` functions come from ESP-IDF's **oneshot** ADC driver (`esp_adc/adc_oneshot.h`). Oneshot means the ADC takes **one reading each time you ask for one** and then sits idle until the next request.

Temperature changes slowly, so taking a reading only when we need one is enough. Continuous mode would add complexity without any benefit.

### `temp_sensor_init()` (call once)

1. `adc_oneshot_new_unit(...)` starts ADC unit 1, the ESP32's analog-to-digital converter.
2. `adc_oneshot_config_channel(...)` configures the pin:
   - `ADC_ATTEN_DB_2_5` sets 2.5 dB attenuation, giving a full scale of about 1.5 V. ESP-IDF rates the accurate range as about 100 to 1250 mV, which is the LM35 from about 10 °C to 125 °C. Steps are about 0.37 mV (0.04 °C), finer than the sensor's accuracy.
   - `ADC_BITWIDTH_12` makes readings 12-bit numbers from 0 to 4095.
3. `adc_cali_create_scheme_line_fitting(...)` loads the chip's factory calibration. See [Calibration](#calibration) below.
   - It uses the same unit, attenuation and bit width as the channel, through the shared constants.
   - `.default_vref = TEMP_SENSOR_DEFAULT_VREF_MV` (1100 mV) is only used if a chip has no factory values. It then behaves like an uncalibrated reading.
4. If step 2 or 3 fails, it releases the ADC unit with `adc_oneshot_del_unit(...)` and returns the error. Without this, the unit would stay claimed and a retry of `temp_sensor_init()` would fail with "already in use".
5. The calibration handle is stored only once everything has succeeded. Read and convert use it to tell whether init has run.

### `temp_sensor_read()` (call each time you need a reading)

1. Returns `ESP_ERR_INVALID_ARG` or `ESP_ERR_INVALID_STATE` if `out_raw` is `NULL` or init hasn't succeeded.
2. Takes 16 readings with `adc_oneshot_read(...)` and adds them into the local `int sum`. If any reading fails, it returns that error straight away.
3. Writes the average to `*out_raw` as `(sum + TEMP_SENSOR_SAMPLES / 2) / TEMP_SENSOR_SAMPLES`. Whole-number division always rounds down, so adding half of `TEMP_SENSOR_SAMPLES` first makes it round to the nearest value. A sum of 14,690 (918.125) gives `918`; a sum of 14,696 (918.5) gives `919`.

Rounding loses at most half a step, about 0.18 mV or 0.018 °C. That's far below the sensor's accuracy. The largest possible sum is 4095 × 16 = 65,520, which fits easily in an `int`.

### `temp_sensor_raw_to_celsius()`

1. Returns `ESP_ERR_INVALID_ARG` or `ESP_ERR_INVALID_STATE` if `out_celsius` is `NULL` or init hasn't succeeded.
2. `adc_cali_raw_to_voltage(...)` converts the raw value to millivolts using the chip's calibration. If it fails, the function returns that error.
3. Converts millivolts to °C: `mV / LM35_MV_PER_C`. The LM35 outputs 10 mV per °C, so 250 mV is 25 °C.

## LM35: Analog Sensor

### Analog: a voltage

An **analog** sensor outputs a voltage that changes smoothly with what it measures. The LM35 middle leg outputs 10 mV for every °C:

```
Vout (mV) = 10 × T (°C)        so        T (°C) = Vout (mV) / 10
```

| Temperature | Vout   |
|-------------|--------|
| 0 °C        | 0 mV   |
| 20 °C       | 200 mV |
| 25 °C       | 250 mV |
| 100 °C      | 1000 mV |

The ESP32 can't use a voltage directly, so it measures it with its **ADC** (analog-to-digital converter), which turns the voltage into a number from 0 to 4095. The code then works backwards from that number to a temperature.

### Accuracy

With an analog sensor, the final reading is only as good as the ADC that measures it; the ESP32's ADC isn't very precise:

- **Every chip is slightly different.** The internal reference voltage varies from about 1000 to 1200 mV. Without calibration, readings can be a few degrees off.
- **Readings are noisy,** which is why the code averages 16 of them.
- **Readings below about 100 mV (10 °C) are unreliable** on the ESP32.

### Calibration

Each ESP32 has correction values stored in its eFuse at the factory. ESP-IDF's calibration driver (`esp_adc/adc_cali.h`) uses them to fix most of the chip-to-chip difference.

The ESP32 supports the **line fitting** scheme: it treats the raw-to-millivolt relationship as a straight line and uses the chip's own values for its slope and offset. Newer chips use curve fitting instead, but the code only targets the ESP32 FireBeetle, so it doesn't handle that.

Calibration is required. `temp_sensor_init()` fails if it can't be set up, so a problem shows up at startup rather than on every reading. Calibration doesn't fix noise or the poor readings below about 10 °C.
