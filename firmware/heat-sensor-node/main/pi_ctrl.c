#include "pi_ctrl.h"

#include <math.h>

void pi_ctrl_init(pi_ctrl_t *ctrl, float kp, float ki, float out_min, float out_max)
{
    ctrl->kp = kp;
    ctrl->ki = ki;
    ctrl->integral = 0.0f;
    ctrl->out_min = out_min;
    ctrl->out_max = out_max;
}

float pi_ctrl_update(pi_ctrl_t *ctrl, float setpoint, float measured, float dt)
{
    float error = setpoint - measured;
    float new_integral = ctrl->integral + error * dt;
    float out = ctrl->kp * error + ctrl->ki * new_integral;

    if (!isfinite(out)) {
        ctrl->integral = 0.0f;
        return ctrl->out_min;
    }

    if (out > ctrl->out_max) {
        return ctrl->out_max;
    }
    if (out < ctrl->out_min) {
        return ctrl->out_min;
    }
    ctrl->integral = new_integral;
    return out;
}

void pi_ctrl_reset(pi_ctrl_t *ctrl)
{
    ctrl->integral = 0.0f;
}
