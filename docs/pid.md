# PI controller

A small reusable PI controller. Its output is radiator power from 0.0 (off) to 1.0 (full).

Code: [`pid.c`](../firmware/heat-sensor-node/main/pid.c) and [`pid.h`](../firmware/heat-sensor-node/main/pid.h).

```c
typedef struct { float kp, ki, integral, out_min, out_max; } pi_ctrl_t;
void  pi_init(pi_ctrl_t *c, float kp, float ki, float out_min, float out_max);
float pi_update(pi_ctrl_t *c, float setpoint, float measured, float dt);
void  pi_reset(pi_ctrl_t *c);
```

## How `pi_update` works

```
error     = setpoint - measured
candidate = integral + error * dt
out       = kp * error + ki * candidate
```

If `out` is inside `[out_min, out_max]`, `integral = candidate` is kept. Otherwise `out` is clamped and the integral is **not** updated.

## Why anti-windup

When the radiator is already at 100 % (for example, heating a cold room), the error stays large for minutes. Without anti-windup the integral keeps growing the whole time, and the room then overshoots badly once it reaches the setpoint while that integral unwinds. Conditional integration only adds to the integral while the output isn't saturated, so it never builds up.

## Why no D term

The derivative reacts to how fast the measurement changes. The LM35 reading through the ADC is noisy, and the derivative would amplify that noise into a jittering radiator output. Room temperature changes slowly, so PI is enough.

## Gains

`PI_DEFAULT_KP 0.5` (output per °C of error) and `PI_DEFAULT_KI 0.02` (output per °C·s) are in `pid.h`. Change them there.

## When to reset

Call `pi_reset()` when switching modes or after a large setpoint change, so an integral built up for the old situation doesn't carry over.
