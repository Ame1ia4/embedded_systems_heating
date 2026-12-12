#include "pi_ctrl.h"

#include <math.h>

void pi_ctrl_init(pi_ctrl_t *c, float kp, float ki, float out_min, float out_max)
{
    c->kp = kp;
    c->ki = ki;
    c->integral = 0.0f;
    c->out_min = out_min;
    c->out_max = out_max;
}

float pi_ctrl_update(pi_ctrl_t *c, float setpoint, float measured, float dt)
{
    float error = setpoint - measured;
    float candidate = c->integral + error * dt;
    float out = c->kp * error + c->ki * candidate;

    if (!isfinite(out)) {
        c->integral = 0.0f;
        return c->out_min;
    }

    if (out > c->out_max) {
        return c->out_max;
    }
    if (out < c->out_min) {
        return c->out_min;
    }
    c->integral = candidate;
    return out;
}

void pi_ctrl_reset(pi_ctrl_t *c)
{
    c->integral = 0.0f;
}
