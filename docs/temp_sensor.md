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

float raw;
if (read_temp_sensor(&raw) == ESP_OK) {
    float temp_c = adc_reading_to_celsius(raw);
    printf("%.1f °C\n", temp_c);
}
```

| Function | Returns | Job |
|----------|---------|-----|
| `temp_sensor_init()` | `esp_err_t` | Sets up the ADC. Call once, before the first read. |
| `read_temp_sensor(float *out_raw)` | `esp_err_t` | Reads the sensor and writes the averaged raw ADC value (0 to 4095, with decimals) to `*out_raw`. |
| `adc_reading_to_celsius(float raw)` | `float` | Converts a raw value to °C. Plain maths that can't fail, so it returns the temperature directly. |

The functions that touch the ADC return an `esp_err_t`, so the caller can check whether the ADC call succeeded. If `read_temp_sensor()` fails, `*out_raw` is left unchanged, so don't use it.

Reading and converting are separate functions so that each one does one job. The conversion doesn't touch the hardware, so it can be tested on its own with known raw values.

> **Warning: read-modify-write on `out_raw`.** `read_temp_sensor()` is safe to call from any task: `sum` and `raw` are local variables, so each call has its own copy, and `adc_oneshot_read()` is thread-safe. The risk is in **where `out_raw` points**. If it points to a global that another task also uses, for example a display or Wi-Fi task:
>
> - A single write of an aligned `float` happens in one instruction on the ESP32, so a reader never sees half a value.
> - A **read-modify-write** on that shared global is **not** safe. Examples are a running average (`g_avg = (g_avg + new_raw) / 2`) or updating two related values together, such as a temperature and its timestamp. Another task can run between the read and the write, and either see a mix of old and new values or have its own update overwritten.
>
> Pass the reading to other tasks through a FreeRTOS **queue** (`xQueueSend` / `xQueueReceive`), so nothing is shared. Otherwise, protect the shared variable with a **mutex** for the whole read-modify-write.
>
> Also, `read_temp_sensor()` must be called from a task, never from inside an ISR. An ISR can signal the task, and the task then does the read and the `float` maths.

## How the code works

### Constants

| Line | Meaning |
|------|---------|
| `#define SENSOR_CHANNEL ADC_CHANNEL_0` | ADC1 channel 0 is GPIO 36 (A0). To move the sensor to another ADC1 pin, change this. For example, `ADC_CHANNEL_6` is GPIO 34. |
| `#define SAMPLES 16` | How many readings are averaged for each value returned. The ESP32's ADC is noisy, so a single reading can jump by a degree or two. |

### Oneshot mode

The `adc_oneshot_...` functions come from ESP-IDF's **oneshot** ADC driver (`esp_adc/adc_oneshot.h`). Oneshot means the ADC takes **one reading each time you ask for one** and then sits idle until the next request.

Temperature changes slowly, so taking a reading only when we need one is enough. Continuous mode would add complexity without any benefit.

### `temp_sensor_init()` (call once)

1. `adc_oneshot_new_unit(...)` starts ADC unit 1, the ESP32's analog-to-digital converter.
2. `adc_oneshot_config_channel(...)` configures the pin:
   - `ADC_ATTEN_DB_0` sets 0 dB attenuation, which measures 0 to about 1.1 V. That covers the LM35 from 0 °C to about 110 °C, and a smaller range gives finer steps.
   - `ADC_BITWIDTH_12` makes readings 12-bit numbers from 0 to 4095.

### `read_temp_sensor()` (call each time you need a reading)

1. Takes 16 readings with `adc_oneshot_read(...)` and adds them into the local `int sum`. If any reading fails, it returns that error straight away.
2. Writes the average to `*out_raw` as `(float)sum / SAMPLES`. Turning `sum` into a `float` before dividing keeps the decimal part: a sum of 14,690 gives `918.125`. Without the cast, `int / int` would cut that to `918`.

A `float` stores this average exactly. The average is always a whole number plus a multiple of 1/16, and sixteenths are exact binary fractions, so no rounding happens. The largest possible sum is 4095 × 16 = 65,520, which fits easily in an `int`.

### `adc_reading_to_celsius()`

1. Convert the raw value to millivolts: `raw × 1100 / 4095`. A reading of 4095 means about 1100 mV.
2. Convert millivolts to °C: `mV / 10`. The LM35 outputs 10 mV per °C, so 250 mV is 25 °C.

## Analog vs digital sensors

### Analog: a voltage

An **analog** sensor outputs a voltage that changes smoothly with what it measures. The LM35 middle leg outputs 10 mV for every °C:

The ESP32 can't use a voltage directly, so it measures it with its **ADC** (analog-to-digital converter), which turns the voltage into a number from 0 to 4095. The code then works backwards from that number to a temperature.

### Accuracy

With an analog sensor, the final reading is only as good as the ADC that measures it; the ESP32's ADC isn't very precise:

- **Every chip is slightly different.** The internal reference voltage varies from about 1000 to 1200 mV. The code assumes 1100 mV, so readings can be a few degrees off.
- **Readings are noisy,** which is why the code averages 16 of them.
- **Readings below about 100 mV (10 °C) are unreliable** on the ESP32.

ESP-IDF has a calibration feature that uses correction values stored in each chip at the factory to fix most of this. It was left out to keep the code simple. If the readings are off by a constant amount compared with a thermometer, adjust the `1100.0f` in `temp_sensor.c`: a bigger number reads higher, a smaller one lower.
