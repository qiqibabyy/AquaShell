#ifndef AQUASHELL_UI_DOCK_VIEW_H
#define AQUASHELL_UI_DOCK_VIEW_H

#include "../native/win32_common.h"
#include "../apps/window_scan.h"
#include "../core/config.h"

enum { AS_DOCK_HIT_TRAY = 1000 };

typedef enum {
    AS_DOCK_ACTION_NONE = 0,
    AS_DOCK_ACTION_CLICK,
    AS_DOCK_ACTION_REORDER,
    AS_DOCK_ACTION_UNPIN,
    AS_DOCK_ACTION_PIN
} AsDockMouseActionKind;

typedef struct {
    AsDockMouseActionKind kind;
    int clicked_index;
    int pin_index;
    wchar_t unpin_id[260];
    wchar_t reordered_ids[AS_MAX_PINNED_APPS][260];
    int reordered_count;
} AsDockMouseResult;

BOOL as_dock_view_init(HWND hwnd, const AsDockItem *items, int count);
void as_dock_view_configure(int icon_size, BOOL mag_enabled, double mag_max_scale, int mag_range,
    AsDockPadding padding, BOOL show_dots, BOOL auto_hide, BOOL badges, AsBadgeStyle badge_style,
    AsBadgeBounce badge_bounce);
void as_dock_view_set_position(AsDockPosition position);
AsDockPosition as_dock_view_get_position(void);
/* Material for the plate and its backdrop window (A3); returns TRUE when anything changed */
BOOL as_dock_view_set_surface(const AsSurfaceStyle *style, const AsSurfaceEnv *env);
void as_dock_view_get_surface(AsSurfaceResolved *out_resolved, int *out_backdrop_state);
/* Re-applies material and backdrop placement after the Dock window was shown or restyled */
void as_dock_view_commit_surface(void);
/* A3 SelfTest; returns 0 on success, otherwise a 180..199 failure code */
int as_dock_view_surface_selftest(HWND window, const RECT *work);
void as_dock_view_set_items(const AsDockItem *items, int count);
void as_dock_view_layout(HWND window, const RECT *work, UINT dpi, BOOL dark, BOOL animations);
void as_dock_view_refresh_indicators(const AsDockItem *items, int count);
void as_dock_view_refresh_badges(const AsDockItem *items, int count);
void as_dock_view_acknowledge_badge(const AsAppIdentity *app);

/* Pointer, drag-reorder, drag-out-to-remove, and file drop helpers (PRD A5, A8) */
void as_dock_view_lbutton_down(HWND window, int x, int y);
void as_dock_view_move(HWND window, int x, int y);
void as_dock_view_lbutton_up(HWND window, int x, int y, AsDockMouseResult *out_result);
void as_dock_view_cancel_drag(HWND window);
void as_dock_view_leave(HWND window);
BOOL as_dock_view_is_dragging(void);
BOOL as_dock_view_is_hovering(void);
int  as_dock_view_pin_index_at(int client_x);
int as_dock_view_pin_drop_index(POINT pt, BOOL fixed_only);
void as_dock_view_set_pin_drop_hint(int index);
void as_dock_view_set_pin_limit_notice(BOOL show);

typedef enum {
    AS_DOCK_HL_BLUE = 0,  /* Open-with app or Move into folder */
    AS_DOCK_HL_GREEN = 1, /* Copy into folder */
    AS_DOCK_HL_TRASH = 2  /* Move to Recycle Bin */
} AsDockDropHighlight;

/* External (OLE) drags: zone_index counts pinned items of one zone; -1 closes the gap */
void as_dock_view_set_external_drag(BOOL active);
BOOL as_dock_view_is_external_drag(void);
BOOL as_dock_view_external_drag_hit(POINT pt);
int  as_dock_view_zone_drop_index(POINT pt, BOOL files_zone, BOOL *out_outside);
void as_dock_view_set_drop_gap(BOOL files_zone, int zone_index);
int  as_dock_view_open_with_target(POINT pt);
int  as_dock_view_trash_drop_target(POINT pt);
int  as_dock_view_folder_drop_target(POINT pt);
void as_dock_view_set_open_with_hint(int index);
void as_dock_view_set_drop_highlight(int index, AsDockDropHighlight style);
void as_dock_view_set_drop_notice(const wchar_t *text);
void as_dock_view_bounce_once(const wchar_t *key);

/* Launch bounce & failure shake animations (PRD A6) */
void as_dock_view_start_bounce(const wchar_t *key);
void as_dock_view_stop_bounce(const wchar_t *key);
void as_dock_view_shake(const wchar_t *key);
BOOL as_dock_view_is_bouncing(void);
BOOL as_dock_view_is_key_bouncing(const wchar_t *key);

/* Auto-hide & context menu cooperation (PRD A7, A9) */
void as_dock_view_set_menu_open(BOOL open);
void as_dock_view_set_hidden(BOOL hidden);
void as_dock_view_reveal(void);
BOOL as_dock_view_is_hidden(void);
BOOL as_dock_view_can_autohide(void);
BOOL as_dock_view_item_screen_rect(HWND window, int item_index, RECT *out_rect);
BOOL as_dock_view_item_menu_anchor(HWND window, int item_index, POINT *out_screen_pt);

/* Compositor-clock animation tick & hit-testing */
BOOL as_dock_view_step(double dt_sec);
BOOL as_dock_view_is_animating(void);
int  as_dock_view_hit(int x, int y);
BOOL as_dock_view_nchit(int client_x, int client_y);
void as_dock_view_set_topmost(BOOL topmost, BOOL hide_when_not_topmost);
BOOL as_dock_view_selftest(HWND window, const RECT *work);
void as_dock_view_shutdown(void);

#endif
