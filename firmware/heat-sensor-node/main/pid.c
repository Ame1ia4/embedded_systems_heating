#include "pid.h"

void pi_init(pi_ctrl_t *c, float kp, float ki, float out_min, float out_max)
{
    c->kp = kp;
    c->ki = ki;
    c->integral = 0.0f;
    c->out_min = out_min;
    c->out_max = out_max;
}

float pi_update(pi_ctrl_t *c, float setpoint, float measured, float dt)
{
    float error = setpoint - measured;
    float candidate = c->integral + error * dt;
    float out = c->kp * error + c->ki * candidate;

    // Anti-windup (conditional integration): keep the new integral only when
    // the output isn't saturated, so it can't grow while the radiator is pinned.
    if (out > c->out_max) {
        return c->out_max;
    }
    if (out < c->out_min) {
        return c->out_min;
    }
    c->integral = candidate;
    return out;
}

void pi_reset(pi_ctrl_t *c)
{
    c->integral = 0.0f;
}
