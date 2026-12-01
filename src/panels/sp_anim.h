#ifndef AQUASHELL_PANELS_SP_ANIM_H
#define AQUASHELL_PANELS_SP_ANIM_H

#include "../render/anim.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Settings UI tween table. Values are keyed by a caller-chosen int; the first request for a key snaps
   to its target, later target changes tween from the current value. Time is supplied by the caller so
   every pass of one frame sees the same values. */

typedef enum {
    SP_EASE_OUT = 0,    /* cubic-bezier(0.2, 0, 0, 1): hover, fades, list make-way */
    SP_EASE_SPRING = 1, /* cubic-bezier(0.34, 1.56, 0.64, 1): toggles, segmented selection */
    SP_EASE_LINEAR = 2
} SpEase;

enum { SP_ANIM_SLOTS = 256 };

typedef struct {
    int key;
    float from;
    float to;
    double t0;
    float dur;
    int ease;
} SpAnimSlot;

typedef struct {
    SpAnimSlot slots[SP_ANIM_SLOTS];
    int count;
    double now;
    BOOL enabled;
    BOOL active; /* a tween requested this frame has not finished */
} SpAnimTable;

void  sp_anim_reset(SpAnimTable *t);
/* Starts a frame: fixes the clock and clears `active`. */
void  sp_anim_frame(SpAnimTable *t, double now_sec, BOOL enabled);
float sp_anim_track(SpAnimTable *t, int key, float target, float duration_sec, SpEase ease);
/* Drops the entry so the next request snaps (used when a list is rebuilt). */
void  sp_anim_forget(SpAnimTable *t, int key);
float sp_anim_ease(SpEase ease, float p);

#ifdef __cplusplus
}
#endif

#endif
