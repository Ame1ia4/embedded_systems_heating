#pragma once

#define PI_CTRL_DEFAULT_KP 0.5f
#define PI_CTRL_DEFAULT_KI 0.02f

#define PI_CTRL_OUT_MIN 0.0f
#define PI_CTRL_OUT_MAX 1.0f

typedef struct {
    float kp;
    float ki;
    float integral;
    float out_min;
    float out_max;
} pi_ctrl_t;

void pi_ctrl_init(pi_ctrl_t *c, float kp, float ki, float out_min, float out_max);

// Returns the output, clamped to [out_min, out_max]; out_min (off) on NaN/inf. dt is in seconds.
float pi_ctrl_update(pi_ctrl_t *c, float setpoint, float measured, float dt);

// Clears the integral; call on mode changes and large setpoint steps.
void pi_ctrl_reset(pi_ctrl_t *c);
