#pragma once

// PI controller. No D term: the derivative would amplify the noisy LM35/ADC
// reading and make the radiator output jitter.

// Starting gains; tune here.
#define PI_DEFAULT_KP 0.5f   // Output per °C of error.
#define PI_DEFAULT_KI 0.02f  // Output per °C·s of accumulated error.

#define PI_OUT_MIN 0.0f      // Radiator fully off.
#define PI_OUT_MAX 1.0f      // Radiator fully on.

typedef struct {
    float kp;
    float ki;
    float integral;  // Accumulated error, °C·s.
    float out_min;
    float out_max;
} pi_ctrl_t;

void pi_init(pi_ctrl_t *c, float kp, float ki, float out_min, float out_max);

// Returns the output, clamped to [out_min, out_max]. dt is in seconds.
float pi_update(pi_ctrl_t *c, float setpoint, float measured, float dt);

// Clears the integral; call on mode changes and large setpoint steps.
void pi_reset(pi_ctrl_t *c);
