# LM35 temperature sensor

Reads an LM35 analogue temperature sensor on a FireBeetle ESP32 and converts the reading to °C.

Code: [`firmware/main/temp_sensor.c`](../firmware/main/temp_sensor.c) and [`temp_sensor.h`](../firmware/main/temp_sensor.h).

## Wiring

Hold the sensor with the flat face toward you and the legs pointing down:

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

float temp_c;
if (temp_sensor_read_celsius(&temp_c) == ESP_OK) {
    printf("%.1f °C\n", temp_c);
}
```

`temp_sensor_init()` must be called once before the first call to `temp_sensor_read_celsius()`. Both functions return an `esp_err_t`, so the caller can check whether the ADC call succeeded.

## How the code works

### Constants

| Line | Meaning |
|------|---------|
| `#define SENSOR_CHANNEL ADC_CHANNEL_0` | ADC1 channel 0 is GPIO 36 (A0). To move the sensor to another ADC1 pin, change this. For example, `ADC_CHANNEL_6` is GPIO 34. |
| `#define SAMPLES 16` | How many readings are averaged for each value returned. The ESP32's ADC is noisy, so a single reading can jump by a degree or two. |

### `temp_sensor_init()` (call once)

1. `adc_oneshot_new_unit(...)` starts ADC unit 1, the ESP32's analog-to-digital converter.
2. `adc_oneshot_config_channel(...)` configures the pin:
   - `ADC_ATTEN_DB_0` sets 0 dB attenuation, which measures 0 to about 1.1 V. That covers the LM35 from 0 °C to about 110 °C, and a smaller range gives finer steps.
   - `ADC_BITWIDTH_12` makes readings 12-bit numbers from 0 to 4095.

### `temp_sensor_read_celsius()` (call each time you need a reading)

1. Take 16 readings and average them.
2. Convert the reading to millivolts: `raw × 1100 / 4095`. A reading of 4095 means about 1100 mV.
3. Convert millivolts to °C: `mV / 10`. The LM35 outputs 10 mV per °C, so 250 mV is 25 °C.

## Analog vs digital sensors

### Analog: a voltage

An **analog** sensor outputs a voltage that changes smoothly with what it measures. The LM35 is analog. Its middle leg outputs 10 mV for every °C:

| Temperature | LM35 output |
|-------------|-------------|
| 0 °C        | 0 mV        |
| 20 °C       | 200 mV      |
| 25 °C       | 250 mV      |
| 100 °C      | 1000 mV     |

The ESP32 can't use a voltage directly, so it measures it with its **ADC** (analog-to-digital converter), which turns the voltage into a number from 0 to 4095. The code then works backwards from that number to a temperature.

### Digital: a message

A **digital** sensor measures the temperature itself, converts it to a number inside its own chip, and sends that number as a message of 1s and 0s. The **DS18B20** works this way, using a protocol called **1-Wire**: the ESP32 sends commands such as "start a measurement" and "send me the result", and the sensor replies with the temperature.

### What this means for our sensor

The LM35 and DS18B20 look identical: same small black three-legged package, often sold side by side. This code was first written for a DS18B20. The 1-Wire code kept reporting "no sensor found" because the LM35 can't understand or answer 1-Wire messages; it only outputs a voltage. Reading the small print on the flat face of the sensor showed it was an LM35.

|                     | LM35 (analog, what we have)                          | DS18B20 (digital)                       |
|---------------------|------------------------------------------------------|-----------------------------------------|
| Output              | Voltage, 10 mV per °C                                | Number sent over 1-Wire                 |
| ESP32 reads it with | ADC (analog pin)                                     | Any GPIO, using the 1-Wire protocol     |
| Pull-up resistor    | Not needed                                           | 4.7 kΩ from data to 3.3 V               |
| Power               | 4 V to 30 V (use VCC)                                | 3.0 V to 5.5 V                          |
| Pin order           | +Vs, Vout, GND                                       | GND, DATA, VDD (power legs swapped)     |
| Accuracy            | LM35 itself ±0.5 °C, but limited by the ESP32's ADC  | ±0.5 °C, unaffected by the ESP32        |
| Several on one pin  | No, one analog pin each                              | Yes, each has a unique address          |
| Long wires          | Picks up noise and voltage drop                      | Fine; the number can't be distorted     |

### Accuracy

With an analog sensor, the final reading is only as good as the ADC that measures it, and the ESP32's ADC isn't very precise:

- **Every chip is slightly different.** The internal reference voltage varies from about 1000 to 1200 mV. The code assumes 1100 mV, so readings can be a few degrees off.
- **Readings are noisy,** which is why the code averages 16 of them.
- **Readings below about 100 mV (10 °C) are unreliable** on the ESP32.

ESP-IDF has a calibration feature that uses correction values stored in each chip at the factory to fix most of this. It was left out to keep the code simple. If the readings are off by a constant amount compared with a thermometer, adjust the `1100.0f` in `temp_sensor.c`: a bigger number reads higher, a smaller one lower.

A digital sensor like the DS18B20 avoids all of this, because the measuring happens inside the sensor and the ESP32 just receives the finished number.
