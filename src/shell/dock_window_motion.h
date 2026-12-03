#ifndef AQUASHELL_SHELL_DOCK_WINDOW_MOTION_H
#define AQUASHELL_SHELL_DOCK_WINDOW_MOTION_H

#include "../core/config.h"
#include "../render/anim.h"
#include "../render/transition_gpu.h"
#include <math.h>

enum { AS_DOCK_GENIE_BANDS = 8, AS_DOCK_GENIE_MESH_ROWS = 40 };

typedef struct {
    RECT band[AS_DOCK_GENIE_BANDS];
    int count;
    BYTE opacity;
} AsDockMotionFrame;

static inline LONG as_dock_motion_lerp(LONG from, LONG to, float amount)
{
    return (LONG)lround((double)from + ((double)to - from) * amount);
}

static inline float as_dock_motion_lerpf(float from, float to, float amount)
{
    return from + (to - from) * amount;
}

static inline float as_dock_motion_clamp01(float value)
{
    return value < 0.0f ? 0.0f : (value > 1.0f ? 1.0f : value);
}

static inline BOOL as_dock_motion_is_horizontal(float wl, float wt, float wr, float wb,
    float il, float it, float ir, float ib)
{
    float wcx = (wl + wr) * 0.5f, wcy = (wt + wb) * 0.5f;
    float icx = (il + ir) * 0.5f, icy = (it + ib) * 0.5f;
    BOOL icon_on_side = (ir <= wl + (wr - wl) * 0.25f) || (il >= wr - (wr - wl) * 0.25f);
    return icon_on_side && (fabsf(icx - wcx) >= fabsf(icy - wcy) * 0.5f || (icy >= wt && icy <= wb));
}

static inline AsDockMotionFrame as_dock_motion_frame(RECT window, RECT icon,
    AsDockWindowAnimation style, BOOL minimizing, BOOL cold_open, float progress)
{
    AsDockMotionFrame frame = {0};
    if (style == AS_DOCK_WINDOW_ANIMATION_OFF) return frame;

    float time = as_dock_motion_clamp01(progress);
    float eased = minimizing
        ? as_anim_cubic_bezier(time, 0.32f, 0.0f, 0.20f, 1.0f)
        : as_anim_cubic_bezier(time, 0.16f, 1.0f, 0.30f, 1.0f);
    float toward_icon = minimizing ? eased : 1.0f - eased;

    if (style == AS_DOCK_WINDOW_ANIMATION_FADE) {
        frame.band[0] = window;
        frame.count = 1;
        float opacity = cold_open ? 0.55f * (1.0f - eased) : 1.0f - toward_icon;
        frame.opacity = (BYTE)lroundf(as_dock_motion_clamp01(opacity) * 255.0f);
        return frame;
    }

    float opacity = 1.0f;
    if (cold_open) {
        opacity = 0.75f * (1.0f - time);
    } else if (minimizing) {
        opacity = fminf(1.0f, (1.0f - time) / 0.22f);
    }
    frame.opacity = (BYTE)lroundf(as_dock_motion_clamp01(opacity) * 255.0f);

    LONG top = as_dock_motion_lerp(window.top, icon.top, toward_icon);
    LONG bottom = as_dock_motion_lerp(window.bottom, icon.bottom, toward_icon);
    frame.count = style == AS_DOCK_WINDOW_ANIMATION_GENIE ? AS_DOCK_GENIE_BANDS : 1;
    for (int i = 0; i < frame.count; i++) {
        float lateral = toward_icon;
        if (frame.count > 1) {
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

/* Build a sub-pixel floating-point GPU mesh in overlay-local physical coordinates. */
static inline AsTransitionMesh as_dock_motion_mesh(RECT window, RECT icon, RECT overlay_origin,
    AsDockWindowAnimation style, BOOL minimizing, BOOL cold_open, float progress)
{
    AsTransitionMesh mesh = {0};
    if (style == AS_DOCK_WINDOW_ANIMATION_OFF) return mesh;

    float time = as_dock_motion_clamp01(progress);
    float wl = (float)(window.left - overlay_origin.left);
    float wt = (float)(window.top - overlay_origin.top);
    float wr = (float)(window.right - overlay_origin.left);
    float wb = (float)(window.bottom - overlay_origin.top);
    float il = (float)(icon.left - overlay_origin.left);
    float it = (float)(icon.top - overlay_origin.top);
    float ir = (float)(icon.right - overlay_origin.left);
    float ib = (float)(icon.bottom - overlay_origin.top);

    BOOL horizontal = as_dock_motion_is_horizontal(wl, wt, wr, wb, il, it, ir, ib);
    mesh.border_alpha = 0.14f;

    if (style == AS_DOCK_WINDOW_ANIMATION_FADE) {
        float eased = minimizing
            ? as_anim_cubic_bezier(time, 0.32f, 0.0f, 0.25f, 1.0f)
            : as_anim_cubic_bezier(time, 0.16f, 1.0f, 0.30f, 1.0f);
        float away = minimizing ? eased : (1.0f - eased);
        float scale = 1.0f - 0.055f * away;
        float cx = (wl + wr) * 0.5f;
        float cy = (wt + wb) * 0.5f;
        float half_w = (wr - wl) * 0.5f * scale;
        float half_h = (wb - wt) * 0.5f * scale;
        float drift_x = 0.0f, drift_y = 0.0f;
        if (horizontal) {
            float dir = ((il + ir) >= (wl + wr)) ? 1.0f : -1.0f;
            drift_x = dir * 14.0f * away;
        } else {
            float dir = ((it + ib) >= (wt + wb)) ? 1.0f : -1.0f;
            drift_y = dir * 14.0f * away;
        }

        mesh.row_count = 2;
        mesh.rows[0] = (AsTransitionRow){ cx - half_w + drift_x, cx + half_w + drift_x, cy - half_h + drift_y, 0.0f };
        mesh.rows[1] = (AsTransitionRow){ cx - half_w + drift_x, cx + half_w + drift_x, cy + half_h + drift_y, 1.0f };
        mesh.corner_radius = 10.0f;
        if (cold_open) {
            /* Gentle bloom-out over the newly shown window. */
            float fade_in = as_dock_motion_clamp01(time / 0.25f);
            float fade_out = 1.0f - as_anim_cubic_bezier(time, 0.35f, 0.0f, 0.65f, 1.0f);
            mesh.opacity = 0.72f * fade_in * fade_out;
        } else {
            mesh.opacity = 1.0f - away;
        }
        return mesh;
    }

    if (style == AS_DOCK_WINDOW_ANIMATION_SCALE) {
        float eased = minimizing
            ? as_anim_cubic_bezier(time, 0.32f, 0.0f, 0.20f, 1.0f)
            : as_anim_cubic_bezier(time, 0.16f, 1.0f, 0.30f, 1.0f);
        float toward_icon = minimizing ? eased : (1.0f - eased);

        float l = as_dock_motion_lerpf(wl, il, toward_icon);
        float t = as_dock_motion_lerpf(wt, it, toward_icon);
        float r = as_dock_motion_lerpf(wr, ir, toward_icon);
        float b = as_dock_motion_lerpf(wb, ib, toward_icon);

        mesh.row_count = 2;
        mesh.rows[0] = (AsTransitionRow){ l, r, t, 0.0f };
        mesh.rows[1] = (AsTransitionRow){ l, r, b, 1.0f };
        mesh.corner_radius = as_dock_motion_lerpf(10.0f, 14.0f, toward_icon);

        if (cold_open) {
            float appear = as_dock_motion_clamp01(time / 0.18f);
            float vanish = as_dock_motion_clamp01((1.0f - time) / 0.32f);
            mesh.opacity = 0.88f * appear * vanish;
        } else if (minimizing) {
            mesh.opacity = as_dock_motion_clamp01((1.0f - time) / 0.24f);
        } else {
            mesh.opacity = as_dock_motion_clamp01(time / 0.16f);
        }
        return mesh;
    }

    /* macOS Quartz-inspired Genie effect: overlapping S-curve funnel pinch + smooth slide. */
    float u = minimizing
        ? time
        : (1.0f - as_anim_cubic_bezier(time, 0.20f, 0.84f, 0.32f, 1.0f));
    u = as_dock_motion_clamp01(u);

    float pinch = as_anim_cubic_bezier(as_dock_motion_clamp01(u / 0.52f), 0.34f, 0.0f, 0.22f, 1.0f);
    float slide_lead = as_anim_cubic_bezier(as_dock_motion_clamp01(u / 0.72f), 0.26f, 0.08f, 0.24f, 1.0f);
    float slide_trail = as_anim_cubic_bezier(as_dock_motion_clamp01((u - 0.16f) / 0.84f), 0.42f, 0.0f, 0.20f, 1.0f);
    float tail = as_dock_motion_clamp01((u - 0.78f) / 0.22f);
    float tail_blend = tail * tail * (3.0f - 2.0f * tail);

    mesh.row_count = AS_DOCK_GENIE_MESH_ROWS + 1;
    const float k_pi = 3.14159265358979f;
    if (horizontal) {
        mesh.horizontal = TRUE;
        BOOL icon_right = ((il + ir) >= (wl + wr));
        float cur_left = icon_right
            ? as_dock_motion_lerpf(wl, il, slide_trail)
            : as_dock_motion_lerpf(wl, il, slide_lead);
        float cur_right = icon_right
            ? as_dock_motion_lerpf(wr, ir, slide_lead)
            : as_dock_motion_lerpf(wr, ir, slide_trail);
        float channel_span = icon_right
            ? fmaxf(1.0f, ir - wl)
            : fmaxf(1.0f, wr - il);
        for (int i = 0; i < mesh.row_count; i++) {
            float u_tex = (float)i / (float)AS_DOCK_GENIE_MESH_ROWS;
            float x = as_dock_motion_lerpf(cur_left, cur_right, u_tex);
            float s = icon_right
                ? as_dock_motion_clamp01((x - wl) / channel_span)
                : as_dock_motion_clamp01((wr - x) / channel_span);
            float s_curve = 0.5f * (1.0f - cosf(k_pi * s));
            float w = as_dock_motion_lerpf(s_curve * pinch, 1.0f, tail_blend);
            mesh.rows[i] = (AsTransitionRow){
                as_dock_motion_lerpf(wt, it, w),
                as_dock_motion_lerpf(wb, ib, w),
                x,
                u_tex
            };
        }
    } else {
        BOOL icon_below = ((it + ib) >= (wt + wb));
        float cur_top = icon_below
            ? as_dock_motion_lerpf(wt, it, slide_trail)
            : as_dock_motion_lerpf(wt, it, slide_lead);
        float cur_bot = icon_below
            ? as_dock_motion_lerpf(wb, ib, slide_lead)
            : as_dock_motion_lerpf(wb, ib, slide_trail);

        float channel_span = icon_below
            ? fmaxf(1.0f, ib - wt)
            : fmaxf(1.0f, wb - it);

        for (int i = 0; i < mesh.row_count; i++) {
            float v = (float)i / (float)AS_DOCK_GENIE_MESH_ROWS;
            float y = as_dock_motion_lerpf(cur_top, cur_bot, v);
            float s = icon_below
                ? as_dock_motion_clamp01((y - wt) / channel_span)
                : as_dock_motion_clamp01((wb - y) / channel_span);
            float s_curve = 0.5f * (1.0f - cosf(k_pi * s));
            float w = as_dock_motion_lerpf(s_curve * pinch, 1.0f, tail_blend);
            mesh.rows[i] = (AsTransitionRow){
                as_dock_motion_lerpf(wl, il, w),
                as_dock_motion_lerpf(wr, ir, w),
                y,
                v
            };
        }
    }

    mesh.corner_radius = as_dock_motion_lerpf(10.0f, 14.0f, u);
    if (cold_open) {
        float appear = as_dock_motion_clamp01(time / 0.16f);
        float vanish = as_dock_motion_clamp01((1.0f - time) / 0.30f);
        mesh.opacity = 0.88f * appear * vanish;
    } else if (minimizing) {
        mesh.opacity = as_dock_motion_clamp01((1.0f - time) / 0.18f);
    } else {
        mesh.opacity = as_dock_motion_clamp01(time / 0.14f);
    }
    return mesh;
}

#endif
