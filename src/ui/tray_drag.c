#include "tray_drag.h"
#include <stdlib.h>
#include <string.h>

/* ---- Delayed-down click synthesizer ---- */

void as_tray_click_reset(AsTrayClickSynth *s)
{
    if (!s) return;
    memset(s, 0, sizeof(*s));
}

void as_tray_click_lbutton_down(AsTrayClickSynth *s, DWORD serial, UINT version,
    BOOL alt_down, POINT screen_pt, ULONGLONG now_ms)
{
    if (!s) return;
    s->pending = TRUE;
    s->pending_serial = serial;
    s->pending_version = version;
    s->pending_alt = alt_down ? TRUE : FALSE;
    s->pending_down_ms = now_ms;
    s->pending_down_pt = screen_pt;
    if (alt_down) {
        /* Alt+press never triggers an app click or chains a double click */
        s->last_click_serial = 0;
    }
}

void as_tray_click_suppress(AsTrayClickSynth *s)
{
    if (!s) return;
    s->pending = FALSE;
    s->pending_serial = 0;
    s->pending_alt = FALSE;
    s->last_click_serial = 0;
}

void as_tray_click_clear_serial(AsTrayClickSynth *s, DWORD serial)
{
    if (!s || !serial) return;
    if (s->pending && s->pending_serial == serial) {
        s->pending = FALSE;
        s->pending_serial = 0;
        s->pending_alt = FALSE;
    }
    if (s->last_click_serial == serial) {
        s->last_click_serial = 0;
    }
}

void as_tray_click_lbutton_up(AsTrayClickSynth *s, DWORD serial, UINT version,
    POINT screen_pt, ULONGLONG now_ms,
    DWORD dblclk_time_ms, int dblclk_cx, int dblclk_cy,
    AsTrayClickSeq *out_seq)
{
    if (out_seq) memset(out_seq, 0, sizeof(*out_seq));
    if (!s || !out_seq) return;

    BOOL was_pending = s->pending;
    DWORD p_serial = s->pending_serial;
    BOOL p_alt = s->pending_alt;
    s->pending = FALSE;
    s->pending_serial = 0;
    s->pending_alt = FALSE;

    if (!was_pending || p_alt || !serial || p_serial != serial) {
        return;
    }

    int dx = abs((int)(screen_pt.x - s->last_click_pt.x));
    int dy = abs((int)(screen_pt.y - s->last_click_pt.y));
    BOOL is_dbl = (s->last_click_serial == serial) &&
        (now_ms >= s->last_click_ms) &&
        ((now_ms - s->last_click_ms) <= (ULONGLONG)dblclk_time_ms) &&
        (dx <= dblclk_cx) && (dy <= dblclk_cy);

    if (is_dbl) {
        out_seq->events[0] = WM_LBUTTONDBLCLK;
        out_seq->events[1] = WM_LBUTTONUP;
        out_seq->count = 2;
        out_seq->is_double_click = TRUE;
        /* Consume the pair so a third rapid click begins a fresh single click */
        s->last_click_serial = 0;
    } else {
        out_seq->events[0] = WM_LBUTTONDOWN;
        out_seq->events[1] = WM_LBUTTONUP;
        out_seq->count = 2;
        if (version >= 3) {
            out_seq->events[2] = NIN_SELECT;
            out_seq->count = 3;
        }
        out_seq->is_double_click = FALSE;
        s->last_click_serial = serial;
        s->last_click_ms = now_ms;
        s->last_click_pt = screen_pt;
    }
}

/* ---- Tray drag state machine ---- */

void as_tray_drag_reset(AsTrayDragState *s)
{
    if (!s) return;
    memset(s, 0, sizeof(*s));
    s->source_bar_slot = -1;
    s->source_overflow_cell = -1;
}

void as_tray_drag_press(AsTrayDragState *s, AsTrayDragSource source,
    DWORD serial, const wchar_t *key,
    int source_bar_slot, int source_overflow_cell,
    BOOL alt_down, POINT screen_pt, ULONGLONG now_ms)
{
    if (!s) return;
    as_tray_drag_reset(s);
    s->phase = AS_TRAY_DRAG_PRESSED;
    s->source = source;
    s->drag_serial = serial;
    if (key) lstrcpynW(s->drag_key, key, ARRAYSIZE(s->drag_key));
    s->source_bar_slot = source_bar_slot;
    s->source_overflow_cell = source_overflow_cell;
    s->alt_down = alt_down ? TRUE : FALSE;
    s->press_pt = screen_pt;
    s->press_ms = now_ms;
    s->cur_pt = screen_pt;
    s->drop_target = AS_TRAY_DROP_NONE;
}

static int compute_bar_insert_idx(const AsTrayDragState *s, const AsTrayDragGeom *geom, int x)
{
    int count = geom ? geom->bar_slot_count : 0;
    if (count > AS_TRAY_DRAG_MAX_BAR_SLOTS) count = AS_TRAY_DRAG_MAX_BAR_SLOTS;
    int insert = 0;
    for (int i = 0; i < count; i++) {
        if (s->source == AS_TRAY_DRAG_SRC_BAR && i == s->source_bar_slot) continue;
        int cx = (geom->bar_slot_rects[i].left + geom->bar_slot_rects[i].right) / 2;
        if (x >= cx) insert++;
    }
    return insert;
}

static int compute_overflow_insert_idx(const AsTrayDragState *s, const AsTrayDragGeom *geom, POINT pt)
{
    int count = geom ? geom->overflow_cell_count : 0;
    if (count > AS_TRAY_DRAG_MAX_OVERFLOW_CELLS) count = AS_TRAY_DRAG_MAX_OVERFLOW_CELLS;
    if (count <= 0) return 0;

    /* Find the visual row closest to pt.y among all cells */
    int cols = (geom && geom->overflow_cols > 0) ? geom->overflow_cols : 6;
    int rows = (count + cols - 1) / cols;
    int target_row = 0;
    int best_dy = 0x7FFFFFFF;
    for (int r = 0; r < rows; r++) {
        int first = r * cols;
        int cy = (geom->overflow_cell_rects[first].top + geom->overflow_cell_rects[first].bottom) / 2;
        int dy = abs((int)(pt.y - cy));
        if (dy < best_dy) {
            best_dy = dy;
            target_row = r;
        }
    }

    int insert = 0;
    for (int i = 0; i < count; i++) {
        if (s->source == AS_TRAY_DRAG_SRC_OVERFLOW && i == s->source_overflow_cell) continue;
        int r = i / cols;
        if (r < target_row) {
            insert++;
        } else if (r == target_row) {
            int cx = (geom->overflow_cell_rects[i].left + geom->overflow_cell_rects[i].right) / 2;
            if (pt.x >= cx) insert++;
        }
    }
    return insert;
}

static void evaluate_drop_target(AsTrayDragState *s, POINT pt, ULONGLONG now_ms,
    const AsTrayDragGeom *geom, AsTrayDragStep *step)
{
    UINT dpi = (geom && geom->dpi) ? geom->dpi : USER_DEFAULT_SCREEN_DPI;
    AsTrayDropTarget prev_target = s->drop_target;
    int prev_bar = s->bar_insert_idx;
    int prev_ov = s->overflow_insert_idx;

    if (geom && geom->overflow_open && PtInRect(&geom->overflow_rect, pt)) {
        s->drop_target = AS_TRAY_DROP_OVERFLOW;
        s->overflow_insert_idx = compute_overflow_insert_idx(s, geom, pt);
        s->chevron_hovering = FALSE;
        s->spring_load_fired = FALSE;
    } else if (geom && geom->has_chevron && PtInRect(&geom->chevron_rect, pt)) {
        s->drop_target = AS_TRAY_DROP_CHEVRON;
        if (!s->chevron_hovering) {
            s->chevron_hovering = TRUE;
            s->chevron_hover_since_ms = now_ms;
            s->spring_load_fired = FALSE;
        } else if (!geom->overflow_open && !s->spring_load_fired &&
                   now_ms >= s->chevron_hover_since_ms &&
                   (now_ms - s->chevron_hover_since_ms) >= AS_TRAY_DRAG_SPRING_LOAD_MS) {
            s->spring_load_fired = TRUE;
            if (step) step->should_spring_load = TRUE;
        }
    } else {
        s->chevron_hovering = FALSE;
        s->spring_load_fired = FALSE;

        int hide_below_px = as_dpi_scale(AS_TRAY_DRAG_HIDE_BELOW_DP, dpi);
        if (s->source == AS_TRAY_DRAG_SRC_BAR) {
            if (geom && pt.y > geom->bar_rect.bottom + hide_below_px) {
                s->drop_target = AS_TRAY_DROP_HIDE_BELOW;
            } else {
                s->drop_target = AS_TRAY_DROP_BAR;
                s->bar_insert_idx = compute_bar_insert_idx(s, geom, pt.x);
            }
        } else {
            /* Dragging from overflow popover: entering bar band (with slight vertical grace) shows on bar */
            int grace_px = as_dpi_scale(14, dpi);
            if (geom && pt.y <= geom->bar_rect.bottom + grace_px &&
                pt.x >= geom->bar_rect.left && pt.x <= geom->bar_rect.right) {
                s->drop_target = AS_TRAY_DROP_BAR;
                s->bar_insert_idx = compute_bar_insert_idx(s, geom, pt.x);
            } else {
                s->drop_target = AS_TRAY_DROP_NONE;
            }
        }
    }

    if (step) {
        if (s->drop_target != prev_target ||
            (s->drop_target == AS_TRAY_DROP_BAR && s->bar_insert_idx != prev_bar) ||
            (s->drop_target == AS_TRAY_DROP_OVERFLOW && s->overflow_insert_idx != prev_ov)) {
            step->target_changed = TRUE;
        }
    }
}

void as_tray_drag_move(AsTrayDragState *s, POINT screen_pt, ULONGLONG now_ms,
    const AsTrayDragGeom *geom, AsTrayDragStep *out_step)
{
    if (out_step) memset(out_step, 0, sizeof(*out_step));
    if (!s || s->phase == AS_TRAY_DRAG_IDLE) return;

    s->cur_pt = screen_pt;
    UINT dpi = (geom && geom->dpi) ? geom->dpi : USER_DEFAULT_SCREEN_DPI;

    if (s->phase == AS_TRAY_DRAG_PRESSED) {
        int dx = screen_pt.x - s->press_pt.x;
        int dy = screen_pt.y - s->press_pt.y;
        int thresh_dp = AS_TRAY_DRAG_THRESH_DIRECT_DP;
        if (s->alt_down) {
            thresh_dp = AS_TRAY_DRAG_THRESH_ALT_DP;
        } else if (now_ms >= s->press_ms && (now_ms - s->press_ms) >= AS_TRAY_DRAG_HOLD_MS) {
            thresh_dp = AS_TRAY_DRAG_THRESH_HOLD_DP;
        }
        int thresh = as_dpi_scale(thresh_dp, dpi);
        if (thresh < 1) thresh = 1;
        if (dx * dx + dy * dy < thresh * thresh) {
            return;
        }
        s->phase = AS_TRAY_DRAG_ACTIVE;
        if (out_step) out_step->started_drag = TRUE;
    }

    evaluate_drop_target(s, screen_pt, now_ms, geom, out_step);
}

BOOL as_tray_drag_poll_spring_load(AsTrayDragState *s, ULONGLONG now_ms,
    const AsTrayDragGeom *geom)
{
    if (!s || s->phase != AS_TRAY_DRAG_ACTIVE) return FALSE;
    if (!s->chevron_hovering || s->spring_load_fired) return FALSE;
    if (geom && geom->overflow_open) return FALSE;
    if (now_ms >= s->chevron_hover_since_ms &&
        (now_ms - s->chevron_hover_since_ms) >= AS_TRAY_DRAG_SPRING_LOAD_MS) {
        s->spring_load_fired = TRUE;
        return TRUE;
    }
    return FALSE;
}

void as_tray_drag_release(AsTrayDragState *s, AsTrayDragResult *out_result)
{
    if (out_result) memset(out_result, 0, sizeof(*out_result));
    if (!s) return;

    if (s->phase == AS_TRAY_DRAG_ACTIVE && out_result) {
        out_result->committed = (s->drop_target != AS_TRAY_DROP_NONE);
        out_result->canceled = (s->drop_target == AS_TRAY_DROP_NONE);
        out_result->target = s->drop_target;
        out_result->source = s->source;
        lstrcpynW(out_result->drag_key, s->drag_key, ARRAYSIZE(out_result->drag_key));
        out_result->bar_insert_idx = s->bar_insert_idx;
        out_result->overflow_insert_idx = s->overflow_insert_idx;
    }
    as_tray_drag_reset(s);
}

void as_tray_drag_cancel(AsTrayDragState *s, AsTrayDragResult *out_result)
{
    if (out_result) memset(out_result, 0, sizeof(*out_result));
    if (!s) return;

    if (s->phase == AS_TRAY_DRAG_ACTIVE && out_result) {
        out_result->committed = FALSE;
        out_result->canceled = TRUE;
        out_result->source = s->source;
        lstrcpynW(out_result->drag_key, s->drag_key, ARRAYSIZE(out_result->drag_key));
    }
    as_tray_drag_reset(s);
}
