#include "anim.h"
#include <math.h>

static float sample_curve(float a, float b, float c, float u)
{
    return ((a * u + b) * u + c) * u;
}

static float sample_curve_derivative(float a, float b, float c, float u)
{
    return (3.0f * a * u + 2.0f * b) * u + c;
}

float as_anim_cubic_bezier(float t, float x1, float y1, float x2, float y2)
{
    if (t <= 0.0f) return 0.0f;
    if (t >= 1.0f) return 1.0f;

    float cx = 3.0f * x1;
    float bx = 3.0f * (x2 - x1) - cx;
    float ax = 1.0f - cx - bx;

    float cy = 3.0f * y1;
    float by = 3.0f * (y2 - y1) - cy;
    float ay = 1.0f - cy - by;

    float u = t;
    for (int i = 0; i < 6; i++) {
        float x_est = sample_curve(ax, bx, cx, u) - t;
        if (fabsf(x_est) < 1e-6f) break;
        float dx = sample_curve_derivative(ax, bx, cx, u);
        if (fabsf(dx) < 1e-6f) break;
        u -= x_est / dx;
        if (u < 0.0f || u > 1.0f) break;
    }

    if (u < 0.0f || u > 1.0f || fabsf(sample_curve(ax, bx, cx, u) - t) > 1e-4f) {
        float lo = 0.0f, hi = 1.0f;
        u = t;
        for (int i = 0; i < 12; i++) {
            float x_est = sample_curve(ax, bx, cx, u);
            if (fabsf(x_est - t) < 1e-6f) break;
            if (t > x_est) lo = u;
            else hi = u;
            u = 0.5f * (lo + hi);
        }
    }

    return sample_curve(ay, by, cy, u);
}

float as_anim_shell_ease(float t)
{
    /* PRD-native 4.1: cubic-bezier(0.22, 1, 0.36, 1) */
    return as_anim_cubic_bezier(t, 0.22f, 1.0f, 0.36f, 1.0f);
}

float as_anim_exp_follow(float current, float target, float dt_sec, float tau_sec,
    BOOL animations_enabled, BOOL *inout_moving)
{
    float diff = target - current;
    if (!animations_enabled || tau_sec <= 0.0001f || fabsf(diff) < 0.002f) {
        return target;
    }
    float clamped_dt = dt_sec < 0.0005f ? 0.0005f : (dt_sec > 0.1f ? 0.1f : dt_sec);
    float alpha = 1.0f - expf(-clamped_dt / tau_sec);
    float next = current + diff * alpha;
    if (fabsf(target - next) < 0.002f) {
        return target;
    }
    if (inout_moving) *inout_moving = TRUE;
    return next;
}

void as_anim_spring_step(float *inout_pos, float *inout_vel, float target,
    float dt_sec, float omega, BOOL animations_enabled, BOOL *inout_moving)
{
    if (!inout_pos || !inout_vel) return;
    if (!animations_enabled || omega <= 0.0f) {
        *inout_pos = target;
        *inout_vel = 0.0f;
        return;
    }

    float x = *inout_pos - target;
    float v = *inout_vel;
    if (fabsf(x) < 0.0015f && fabsf(v) < 0.01f) {
        *inout_pos = target;
        *inout_vel = 0.0f;
        return;
    }

    float dt = dt_sec < 0.0005f ? 0.0005f : (dt_sec > 0.05f ? 0.05f : dt_sec);
    float exp_term = expf(-omega * dt);
    float next_x = (x + (v + omega * x) * dt) * exp_term;
    float next_v = (v - (v + omega * x) * omega * dt) * exp_term;

    if (fabsf(next_x) < 0.0015f && fabsf(next_v) < 0.01f) {
        *inout_pos = target;
        *inout_vel = 0.0f;
        return;
    }

    *inout_pos = target + next_x;
    *inout_vel = next_v;
    if (inout_moving) *inout_moving = TRUE;
}

static float srgb_to_linear(uint8_t channel)
{
    float c = (float)channel / 255.0f;
    return c <= 0.04045f ? (c / 12.92f) : powf((c + 0.055f) / 1.055f, 2.4f);
}

static float relative_luminance(AsColor c)
{
    return 0.2126f * srgb_to_linear(c.r) +
           0.7152f * srgb_to_linear(c.g) +
           0.0722f * srgb_to_linear(c.b);
}

float as_color_contrast_ratio(AsColor fg, AsColor bg)
{
    float l1 = relative_luminance(fg);
    float l2 = relative_luminance(bg);
    float lighter = l1 > l2 ? l1 : l2;
    float darker  = l1 > l2 ? l2 : l1;
    return (lighter + 0.05f) / (darker + 0.05f);
}
