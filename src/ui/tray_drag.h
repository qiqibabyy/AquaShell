#ifndef AQUASHELL_UI_TRAY_DRAG_H
#define AQUASHELL_UI_TRAY_DRAG_H

#include "../native/win32_common.h"

#ifdef __cplusplus
extern "C" {
#endif

#ifndef NIN_SELECT
#define NIN_SELECT (WM_USER + 0)
#endif

enum {
    AS_TRAY_CLICK_MAX_EVENTS = 4,
    AS_TRAY_DRAG_MAX_BAR_SLOTS = 24,
    AS_TRAY_DRAG_MAX_OVERFLOW_CELLS = 64,
    AS_TRAY_DRAG_THRESH_DIRECT_DP = 6,
    AS_TRAY_DRAG_THRESH_HOLD_DP = 3,
    AS_TRAY_DRAG_HOLD_MS = 350,
    AS_TRAY_DRAG_THRESH_ALT_DP = 2,
    AS_TRAY_DRAG_HIDE_BELOW_DP = 24,
    AS_TRAY_DRAG_SPRING_LOAD_MS = 400
};

/* ---- Delayed-down click synthesizer (pure logic) ---- */

typedef struct {
    UINT events[AS_TRAY_CLICK_MAX_EVENTS];
    int count;
    BOOL is_double_click;
} AsTrayClickSeq;

typedef struct {
    BOOL pending;
    DWORD pending_serial;
    UINT pending_version;
    BOOL pending_alt;
    ULONGLONG pending_down_ms;
    POINT pending_down_pt;

    DWORD last_click_serial;
    ULONGLONG last_click_ms;
    POINT last_click_pt;
} AsTrayClickSynth;

void as_tray_click_reset(AsTrayClickSynth *s);
void as_tray_click_lbutton_down(AsTrayClickSynth *s, DWORD serial, UINT version,
    BOOL alt_down, POINT screen_pt, ULONGLONG now_ms);
/* Suppress pending click and reset double-click chain (call on drag start / cancel) */
void as_tray_click_suppress(AsTrayClickSynth *s);
void as_tray_click_clear_serial(AsTrayClickSynth *s, DWORD serial);
/* Synthesize click sequence on WM_LBUTTONUP when no drag occurred */
void as_tray_click_lbutton_up(AsTrayClickSynth *s, DWORD serial, UINT version,
    POINT screen_pt, ULONGLONG now_ms,
    DWORD dblclk_time_ms, int dblclk_cx, int dblclk_cy,
    AsTrayClickSeq *out_seq);

/* ---- Tray drag state machine (pure logic) ---- */

typedef enum {
    AS_TRAY_DRAG_IDLE = 0,
    AS_TRAY_DRAG_PRESSED = 1,
    AS_TRAY_DRAG_ACTIVE = 2
} AsTrayDragPhase;

typedef enum {
    AS_TRAY_DRAG_SRC_BAR = 0,
    AS_TRAY_DRAG_SRC_OVERFLOW = 1
} AsTrayDragSource;

typedef enum {
    AS_TRAY_DROP_NONE = 0,
    AS_TRAY_DROP_BAR = 1,
    AS_TRAY_DROP_CHEVRON = 2,
    AS_TRAY_DROP_HIDE_BELOW = 3,
    AS_TRAY_DROP_OVERFLOW = 4
} AsTrayDropTarget;

typedef struct {
    RECT bar_rect;
    RECT tray_band_rect;
    BOOL has_chevron;
    RECT chevron_rect;
    int bar_slot_count;
    RECT bar_slot_rects[AS_TRAY_DRAG_MAX_BAR_SLOTS]; /* visual left-to-right physical rects */
    BOOL overflow_open;
    RECT overflow_rect;
    int overflow_cell_count;
    RECT overflow_cell_rects[AS_TRAY_DRAG_MAX_OVERFLOW_CELLS];
    int overflow_cols;
    UINT dpi;
} AsTrayDragGeom;

typedef struct {
    AsTrayDragPhase phase;
    AsTrayDragSource source;
    DWORD drag_serial;
    wchar_t drag_key[160];
    int source_bar_slot;      /* L->R index in bar_slot_rects when source==BAR, else -1 */
    int source_overflow_cell; /* cell index in overflow_cell_rects when source==OVERFLOW, else -1 */
    BOOL alt_down;
    POINT press_pt;
    ULONGLONG press_ms;
    POINT cur_pt;
    AsTrayDropTarget drop_target;
    int bar_insert_idx;       /* 0..remaining_bar_count */
    int overflow_insert_idx;  /* 0..remaining_overflow_count */
    BOOL chevron_hovering;
    ULONGLONG chevron_hover_since_ms;
    BOOL spring_load_fired;
} AsTrayDragState;

typedef struct {
    BOOL started_drag;
    BOOL should_spring_load;
    BOOL target_changed;
} AsTrayDragStep;

typedef struct {
    BOOL committed;
    BOOL canceled;
    AsTrayDropTarget target;
    AsTrayDragSource source;
    wchar_t drag_key[160];
    int bar_insert_idx;
    int overflow_insert_idx;
} AsTrayDragResult;

void as_tray_drag_reset(AsTrayDragState *s);

void as_tray_drag_press(AsTrayDragState *s, AsTrayDragSource source,
    DWORD serial, const wchar_t *key,
    int source_bar_slot, int source_overflow_cell,
    BOOL alt_down, POINT screen_pt, ULONGLONG now_ms);

void as_tray_drag_move(AsTrayDragState *s, POINT screen_pt, ULONGLONG now_ms,
    const AsTrayDragGeom *geom, AsTrayDragStep *out_step);

/* Poll for 400ms chevron spring-loaded open while pointer rests on chevron */
BOOL as_tray_drag_poll_spring_load(AsTrayDragState *s, ULONGLONG now_ms,
    const AsTrayDragGeom *geom);

void as_tray_drag_release(AsTrayDragState *s, AsTrayDragResult *out_result);
void as_tray_drag_cancel(AsTrayDragState *s, AsTrayDragResult *out_result);

#ifdef __cplusplus
}
#endif

#endif
