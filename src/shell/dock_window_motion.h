#ifndef AQUASHELL_SHELL_DOCK_WINDOW_MOTION_H
#define AQUASHELL_SHELL_DOCK_WINDOW_MOTION_H

#include "../core/config.h"
#include "../render/anim.h"
#include <math.h>

enum { AS_DOCK_GENIE_BANDS = 8 };

typedef struct {
    RECT band[AS_DOCK_GENIE_BANDS];
    int count;
    BYTE opacity;
} AsDockMotionFrame;

static inline LONG as_dock_motion_lerp(LONG from, LONG to, float amount)
{
    return (LONG)lround((double)from + ((double)to - from) * amount);
}

static inline AsDockMotionFrame as_dock_motion_frame(RECT window, RECT icon,
    AsDockWindowAnimation style, BOOL minimizing, BOOL cold_open, float progress)
{
    AsDockMotionFrame frame = {0};
    if (style == AS_DOCK_WINDOW_ANIMATION_OFF) return frame;

    float time = fminf(1.0f, fmaxf(0.0f, progress));
    float eased = minimizing
        ? as_anim_cubic_bezier(time, 0.38f, 0.06f, 0.55f, 0.96f)
        : as_anim_cubic_bezier(time, 0.22f, 0.72f, 0.36f, 1.0f);
    float toward_icon = minimizing ? eased : 1.0f - eased;

    if (style == AS_DOCK_WINDOW_ANIMATION_FADE) {
        frame.band[0] = window;
        frame.count = 1;
        float opacity = cold_open ? 0.45f * (1.0f - eased) : 1.0f - toward_icon;
        frame.opacity = (BYTE)lroundf(opacity * 255.0f);
        return frame;
    }

    float opacity = 1.0f;
    if (cold_open) {
        opacity = 0.75f * (1.0f - time);
    } else if (minimizing) {
        opacity = fminf(1.0f, (1.0f - time) / 0.22f);
    }
    frame.opacity = (BYTE)lroundf(opacity * 255.0f);

    LONG top = as_dock_motion_lerp(window.top, icon.top, toward_icon);
    LONG bottom = as_dock_motion_lerp(window.bottom, icon.bottom, toward_icon);
    frame.count = style == AS_DOCK_WINDOW_ANIMATION_GENIE ? AS_DOCK_GENIE_BANDS : 1;
    for (int i = 0; i < frame.count; i++) {
        float lateral = toward_icon;
        if (frame.count > 1) {
            /* The bands near the Dock lead the pinch. It vanishes at both endpoints. */
            float height_position = ((float)i + 0.5f) / (float)frame.count;
            lateral += (2.0f * height_position - 1.0f) * 0.95f * toward_icon * (1.0f - toward_icon);
        }
        frame.band[i] = (RECT){
            as_dock_motion_lerp(window.left, icon.left, lateral),
            top + (LONG)(((LONGLONG)bottom - top) * i / frame.count),
            as_dock_motion_lerp(window.right, icon.right, lateral),
            top + (LONG)(((LONGLONG)bottom - top) * (i + 1) / frame.count)
        };
    }
    return frame;
}

#endif
