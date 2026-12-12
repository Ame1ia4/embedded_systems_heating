# PI controller

A small reusable PI controller. Its output is radiator power from 0.0 (off) to 1.0 (full).

Code: [`pi_ctrl.c`](../firmware/heat-sensor-node/main/pi_ctrl.c) and [`pi_ctrl.h`](../firmware/heat-sensor-node/main/pi_ctrl.h).

```c
typedef struct { float kp, ki, integral, out_min, out_max; } pi_ctrl_t;
void  pi_ctrl_init(pi_ctrl_t *c, float kp, float ki, float out_min, float out_max);
float pi_ctrl_update(pi_ctrl_t *c, float setpoint, float measured, float dt);
void  pi_ctrl_reset(pi_ctrl_t *c);
```

## How `pi_ctrl_update` works

```
error     = setpoint - measured
candidate = integral + error * dt
out       = kp * error + ki * candidate
```

If `out` is inside `[out_min, out_max]`, `integral = candidate` is kept. Otherwise `out` is clamped and the integral is **not** updated.

If `out` isn't a finite number (a NaN or infinite input, for example from a bad reading or `dt`), `pi_ctrl_update` resets the integral and returns `out_min`, which means off. Without this, NaN would pass both clamps, since every comparison with NaN is false, and stay in the integral forever.

## Why anti-windup

When the radiator is already at 100 % (for example, heating a cold room), the error stays large for minutes. Without anti-windup the integral keeps growing the whole time, and the room then overshoots badly once it reaches the setpoint while that integral unwinds. Conditional integration only adds to the integral while the output isn't saturated, so it never builds up.

## Why no D term

The derivative reacts to how fast the measurement changes. The LM35 reading through the ADC is noisy, and the derivative would amplify that noise into a jittering radiator output. Room temperature changes slowly, so PI is enough.

## Gains

These constants are in `pi_ctrl.h`. Change them there.

| Constant | Meaning |
|----------|---------|
| `PI_CTRL_DEFAULT_KP 0.5f` | Output per °C of error. |
| `PI_CTRL_DEFAULT_KI 0.02f` | Output per °C·s of accumulated error. |
| `PI_CTRL_OUT_MIN 0.0f` | Radiator fully off. |
| `PI_CTRL_OUT_MAX 1.0f` | Radiator fully on. |

`pi_ctrl_t.integral` is the accumulated error, in °C·s.

## When to reset

Call `pi_ctrl_reset()` when switching modes or after a large setpoint change, so an integral built up for the old situation doesn't carry over.
