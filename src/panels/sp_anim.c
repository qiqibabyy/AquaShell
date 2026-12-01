#include "sp_anim.h"
#include <math.h>
#include <string.h>

void sp_anim_reset(SpAnimTable *t)
{
    if (!t) return;
    double now = t->now;
    BOOL enabled = t->enabled;
    memset(t, 0, sizeof(*t));
    t->now = now;
    t->enabled = enabled;
}

void sp_anim_frame(SpAnimTable *t, double now_sec, BOOL enabled)
{
    if (!t) return;
    t->now = now_sec;
    t->enabled = enabled;
    t->active = FALSE;
}

float sp_anim_ease(SpEase ease, float p)
{
    if (p <= 0.0f) return 0.0f;
    if (p >= 1.0f) return 1.0f;
    switch (ease) {
    case SP_EASE_SPRING: return as_anim_cubic_bezier(p, 0.34f, 1.56f, 0.64f, 1.0f);
    case SP_EASE_LINEAR: return p;
    default:             return as_anim_cubic_bezier(p, 0.2f, 0.0f, 0.0f, 1.0f);
    }
}

static float slot_value(const SpAnimSlot *s, double now, BOOL *running)
{
    if (s->dur <= 0.0f || s->from == s->to) return s->to;
    float p = (float)((now - s->t0) / (double)s->dur);
    if (p >= 1.0f) return s->to;
    if (p < 0.0f) p = 0.0f;
    if (running) *running = TRUE;
    return s->from + (s->to - s->from) * sp_anim_ease((SpEase)s->ease, p);
}

float sp_anim_track(SpAnimTable *t, int key, float target, float duration_sec, SpEase ease)
{
    if (!t) return target;
    SpAnimSlot *s = NULL;
    for (int i = 0; i < t->count; i++) {
        if (t->slots[i].key == key) { s = &t->slots[i]; break; }
    }
    if (!s) {
        if (t->count >= SP_ANIM_SLOTS) return target;
        s = &t->slots[t->count++];
        s->key = key;
        s->from = s->to = target;
        s->t0 = t->now;
        s->dur = 0.0f;
        s->ease = (int)ease;
        return target;
    }
    if (fabsf(s->to - target) > 1e-4f) {
        float cur = slot_value(s, t->now, NULL);
        s->from = t->enabled ? cur : target;
        s->to = target;
        s->t0 = t->now;
        s->dur = t->enabled ? duration_sec : 0.0f;
        s->ease = (int)ease;
    } else if (!t->enabled) {
        s->from = s->to;
    }
    BOOL running = FALSE;
    float v = slot_value(s, t->now, &running);
    if (running) t->active = TRUE;
    return v;
}

void sp_anim_forget(SpAnimTable *t, int key)
{
    if (!t) return;
    for (int i = 0; i < t->count; i++) {
        if (t->slots[i].key == key) {
            t->slots[i] = t->slots[t->count - 1];
            t->count--;
            return;
        }
    }
}
