#pragma once

typedef struct {
    float kp;
    float ki;
    float integral;
    float out_min;
    float out_max;
} pi_ctrl_t;

void pi_ctrl_init(pi_ctrl_t *ctrl, float kp, float ki, float out_min, float out_max);

// Returns the output, clamped to [out_min, out_max]; out_min (off) on NaN/inf. dt is in seconds.
float pi_ctrl_update(pi_ctrl_t *ctrl, float setpoint, float measured, float dt);

// Clears the integral.
void pi_ctrl_reset(pi_ctrl_t *ctrl);
