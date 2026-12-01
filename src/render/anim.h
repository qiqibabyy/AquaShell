#ifndef AQUASHELL_RENDER_ANIM_H
#define AQUASHELL_RENDER_ANIM_H

#include "../native/win32_common.h"
#include <stdint.h>

typedef struct {
    uint8_t r;
    uint8_t g;
    uint8_t b;
    uint8_t a;
} AsColor;

static inline AsColor as_rgba(uint8_t r, uint8_t g, uint8_t b, uint8_t a)
{
    AsColor c = { r, g, b, a };
    return c;
}

float as_anim_cubic_bezier(float t, float x1, float y1, float x2, float y2);
float as_anim_shell_ease(float t);
float as_anim_exp_follow(float current, float target, float dt_sec, float tau_sec,
    BOOL animations_enabled, BOOL *inout_moving);
void as_anim_spring_step(float *inout_pos, float *inout_vel, float target,
    float dt_sec, float omega, BOOL animations_enabled, BOOL *inout_moving);
float as_color_contrast_ratio(AsColor fg, AsColor bg);

#endif
