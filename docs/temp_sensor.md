# LM35 temperature sensor

Reads an LM35 analogue temperature sensor on a FireBeetle ESP32 and converts the reading to °C.

Code: [`firmware/heat-sensor-node/main/temp_sensor.c`](../firmware/heat-sensor-node/main/temp_sensor.c) and [`temp_sensor.h`](../firmware/heat-sensor-node/main/temp_sensor.h).

## Wiring

| Leg    | LM35         | FireBeetle pin               |
|--------|--------------|------------------------------|
| Left   | +Vs (power)  | **VCC** (about 5 V on USB)   |
| Middle | Vout         | **A0** (GPIO 36)             |
| Right  | GND          | **GND**                      |

- No resistor is needed.
- Use VCC, not 3V3. The LM35 is rated for 4 V to 30 V. It often works on 3.3 V, but that's out of spec.
- Use a pin on ADC1 (GPIO 32 to 39). ADC2 pins, such as GPIO 25, stop working when Wi-Fi is on.

## Using the module

```c
#include "temp_sensor.h"

ESP_ERROR_CHECK(temp_sensor_init());   // once, at startup

int raw;
float temp_c;
if (read_temp_sensor(&raw) == ESP_OK &&
    adc_reading_to_celsius(raw, &temp_c) == ESP_OK) {
    printf("%.1f °C\n", temp_c);
}
```

| Function | Returns | Job |
|----------|---------|-----|
| `temp_sensor_init()` | `esp_err_t` | Sets up the ADC and its calibration. Call once, before the first read. |
| `read_temp_sensor(int *out_raw)` | `esp_err_t` | Reads the sensor and writes the averaged raw ADC value (0 to 4095) to `*out_raw`. |
| `adc_reading_to_celsius(int raw, float *out_celsius)` | `esp_err_t` | Converts a raw value to °C using the chip's calibration and writes it to `*out_celsius`. |

Every function returns an `esp_err_t`, so the caller can check whether it succeeded. The result is passed back through the `out_` pointer instead. If a function fails, its `out_` value is left unchanged, so don't use it.

Reading and converting are separate functions so that each one does one job.

> **Warning: read-modify-write on `out_raw`.** `read_temp_sensor()` is safe to call from any task: `sum` and `raw` are local variables, so each call has its own copy, and `adc_oneshot_read()` is thread-safe. The risk is in **where `out_raw` points**. If it points to a global that another task also uses, for example a display or Wi-Fi task:
>
> - A single write of an aligned `int` or `float` happens in one instruction on the ESP32, so a reader never sees half a value.
> - A **read-modify-write** on that shared global is **not** safe. Examples are a running average (`g_avg = (g_avg + new_raw) / 2`) or updating two related values together, such as a temperature and its timestamp. Another task can run between the read and the write, and either see a mix of old and new values or have its own update overwritten.
>
> Pass the reading to other tasks through a FreeRTOS **queue** (`xQueueSend` / `xQueueReceive`), so nothing is shared. Otherwise, protect the shared variable with a **mutex** for the whole read-modify-write.
>
> Also, `read_temp_sensor()` must be called from a task, never from inside an ISR. An ISR can signal the task, and the task then does the read and the `float` maths.

## How the code works

### Constants

| Line | Meaning |
|------|---------|
| `#define SENSOR_UNIT ADC_UNIT_1` | The ADC unit. Must be ADC1, because ADC2 stops working when Wi-Fi is on. |
| `#define SENSOR_CHANNEL ADC_CHANNEL_0` | ADC1 channel 0 is GPIO 36 (A0). To move the sensor to another ADC1 pin, change this. For example, `ADC_CHANNEL_6` is GPIO 34. |
| `#define SENSOR_ATTEN ADC_ATTEN_DB_0` | Attenuation. See `temp_sensor_init()` below. |
| `#define SENSOR_BITS ADC_BITWIDTH_12` | Bit width. See `temp_sensor_init()` below. |
| `#define SAMPLES 16` | How many readings are averaged for each value returned. The ESP32's ADC is noisy, so a single reading can jump by a degree or two. |

### Oneshot mode

The `adc_oneshot_...` functions come from ESP-IDF's **oneshot** ADC driver (`esp_adc/adc_oneshot.h`). Oneshot means the ADC takes **one reading each time you ask for one** and then sits idle until the next request.

Temperature changes slowly, so taking a reading only when we need one is enough. Continuous mode would add complexity without any benefit.

### `temp_sensor_init()` (call once)

1. `adc_oneshot_new_unit(...)` starts ADC unit 1, the ESP32's analog-to-digital converter.
2. `adc_oneshot_config_channel(...)` configures the pin:
   - `ADC_ATTEN_DB_0` sets 0 dB attenuation, which measures 0 to about 1.1 V. That covers the LM35 from 0 °C to about 110 °C, and a smaller range gives finer steps.
   - `ADC_BITWIDTH_12` makes readings 12-bit numbers from 0 to 4095.
3. `adc_cali_create_scheme_line_fitting(...)` loads the chip's factory calibration. See [Calibration](#calibration) below.
   - It uses the same unit, attenuation and bit width as the channel, through the shared constants.
   - `.default_vref = 1100` is only used if a chip has no factory values. It then behaves like an uncalibrated reading.
   - If calibration can't be set up, `temp_sensor_init()` returns that error.

### `read_temp_sensor()` (call each time you need a reading)

1. Takes 16 readings with `adc_oneshot_read(...)` and adds them into the local `int sum`. If any reading fails, it returns that error straight away.
2. Writes the average to `*out_raw` as `(sum + SAMPLES / 2) / SAMPLES`. Whole-number division always rounds down, so adding half of `SAMPLES` first makes it round to the nearest value. A sum of 14,690 (918.125) gives `918`; a sum of 14,696 (918.5) gives `919`.

Rounding loses at most half a step, about 0.13 mV or 0.013 °C. That's far below the sensor's accuracy. The largest possible sum is 4095 × 16 = 65,520, which fits easily in an `int`.

### `adc_reading_to_celsius()`

1. `adc_cali_raw_to_voltage(...)` converts the raw value to millivolts using the chip's calibration. If it fails, the function returns that error.
2. Converts millivolts to °C: `mV / 10.0f`. The LM35 outputs 10 mV per °C, so 250 mV is 25 °C.

## Analog vs digital sensors

### Analog: a voltage

An **analog** sensor outputs a voltage that changes smoothly with what it measures. The LM35 middle leg outputs 10 mV for every °C:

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
