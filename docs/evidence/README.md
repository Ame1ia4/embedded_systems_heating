# Timing evidence (requirement 7)

Measured on 16 December 2026 on our own boards. Every deadline was met in every
sample. These are the worst times we observed, not a guaranteed worst case.

| Test | Samples | Slowest | Deadline |
|---|---|---|---|
| Control cycle, normal | 372 | 2.68 ms | 1000 ms |
| Control cycle, both cores overloaded | 441 | 2.76 ms | 1000 ms |
| Control cycle, overloaded and Wi-Fi dropped twice | 196 | 3.27 ms | 1000 ms |
| Button press to LCD updated | 4 presses | about 53 ms | 100 ms |

No control cycle was missed. "Slowest" above is the run time of one cycle, so this
table adds how late each cycle woke up, against an exact 1 s schedule:

| Test | Latest wake-up | Latest finish after the scheduled start |
|---|---|---|
| Normal | 1.25 ms | 2.69 ms |
| Overloaded | 1.07 ms | 2.77 ms |
| Overloaded and Wi-Fi dropped | 2.05 ms | 3.40 ms |

The schedule is lined up with the earliest wake-up in each log, so a delay shared
by every cycle would not show.

## How it was measured

**Control cycle.** One cycle reads the LM35, runs the PI control, sets the
radiator and queues telemetry. It must finish before the next one starts, 1 s
later. `timing_probe.c` takes the time at the start and end with
`esp_timer_get_time()`. The sensor task only puts the result in a queue with a
0 timeout; `app_main` prints it, so logging does not slow the control task.

**Logic analyser check.** GPIO 26 is high while a cycle runs. An Ikalogic SQ200
at 1 MHz measured one cycle at 1.314 ms, and 1000.001 ms from its start to the
next, which agrees with the logs.

**Overload.** `load_test.c` runs one busy task per core at priority 1. They used
about 98% of one core and 94% of the other. Control (priority 5) pre-empts them.

**Wi-Fi drops.** With the overload still running, the hotspot was turned off
twice. Wi-Fi was down for about 45 s each time and reconnected by itself.

**Button to LCD.** This used the normal display-node firmware, with no test code.
Analyser on the button (GPIO 13) and the LCD enable
pin (GPIO 26) at 5 MHz, read from the analyser's time scale. Time runs
from the first falling edge to the end of the LCD update that follows. Nearly
all of it is the deliberate 50 ms debounce; the update takes about 2 ms.

## CPU load per task (heat-sensor-node)

Percent of one core, over 2 minutes during the overload test.

| Task | Priority | CPU |
|---|---|---|
| wifi | 23 | 2.6% |
| app_main (mostly printing the test log) | 1 | 0.67% |
| mqtt_task | 5 | 0.46% |
| temp_sensor (control) | 5 | 0.14% |
| mqtt_publish | 4 | 0.11% |
| heat_control_cmd, mqtt_ack | 4, 3 | about 0% (run only on a command) |

## Limits

- In the two overload tests the controller was running but the room was above
  its target, so the radiator stayed off. It was switching in the normal test.
- The overload log starts about 10 minutes after boot, 8 minutes into the overload.

## Running it again

The test is off by default and adds nothing to the normal firmware. In
`firmware/heat-sensor-node`, run `idf.py menuconfig`, turn on **Timing test**,
then build and flash. The overload starts 2 minutes after boot. Turn it off again
afterwards.
