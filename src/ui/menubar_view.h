#ifndef AQUASHELL_UI_MENUBAR_VIEW_H
#define AQUASHELL_UI_MENUBAR_VIEW_H

#include "../native/win32_common.h"
#include "../core/config.h"
#include "tray_drag.h"

typedef enum {
    AS_BAR_LOGO = 0,
    AS_BAR_APP,
    AS_BAR_FOCUS,
    AS_BAR_VOLUME,
    AS_BAR_NETWORK,
    AS_BAR_BATTERY,
    AS_BAR_CONTROL,
    AS_BAR_CLOCK,
    AS_BAR_INPUT,
    AS_BAR_BLUETOOTH,
    AS_BAR_SETTINGS,
    AS_BAR_COUNT
} AsMenuBarSlot;

/* Hit tags for system-tray icons hosted in the menu bar (see shell/tray_host.h) */
enum {
    AS_BAR_TRAY_CHEVRON = 99,
    AS_BAR_TRAY_BASE = 100,
    AS_BAR_TRAY_MAX_SHOWN = 24
};

BOOL as_menubar_init(HWND hwnd);
void as_menubar_configure(BOOL show_seconds);
void as_menubar_configure_from_config(const AsMenuBarConfig *cfg);
void as_menubar_set_floating(BOOL floating);
void as_menubar_hide_backdrop(void);
BOOL as_menubar_backdrop_rect(RECT *out_screen_rect);
void as_menubar_layout(RECT physical_rc, UINT dpi, BOOL dark, BOOL topmost);
void as_menubar_set_topmost(BOOL topmost, BOOL hide_when_not_topmost);
/* Keep the Menu Bar group immediately below an overlapping input window. */
void as_menubar_yield_to(HWND window);
void as_menubar_set_active_app(const wchar_t *name);
const wchar_t *as_menubar_active_app(void);
void as_menubar_set_hovered(int slot_id);
BOOL as_menubar_refresh_clock_and_battery(void);
BOOL as_menubar_refresh_status(BOOL include_network);
/* Quick-toggle state shown by the bar (AsRadioState values); each returns TRUE when the item must redraw. */
BOOL as_menubar_set_focus_state(int radio_state);
BOOL as_menubar_set_bluetooth_state(int radio_state);
BOOL as_menubar_set_input_label(const wchar_t *label);
BOOL as_menubar_shows(AsMenuBarSlot slot);
/* Client rect of a laid-out slot; FALSE when the slot is not on the bar. */
BOOL as_menubar_slot_rect(AsMenuBarSlot slot, RECT *out_rc);
void as_menubar_commit_updates(void);
int as_menubar_hit(POINT client_pt, RECT *out_slot_rect);
typedef struct {
    BOOL active;
    BOOL from_bar;
    wchar_t drag_key[160];
    AsTrayDropTarget drop_target;
    int bar_insert_idx;
    int pointer_client_x;
    BOOL show_drag_visual;
} AsMenubarTrayDragVisual;

void as_menubar_set_animations_enabled(BOOL enabled);
BOOL as_menubar_is_animating(void);
void as_menubar_step(double dt_sec);
void as_menubar_set_tray_drag(const AsMenubarTrayDragVisual *drag);
void as_menubar_get_tray_drag_geom(AsTrayDragGeom *out_geom);
void as_menubar_get_chevron_screen_rect(RECT *out_rc);
int  as_menubar_tray_shown_count(void);
/* Number of leftmost bar icons squeezed into the overflow popover by width */
int as_menubar_tray_squeezed_count(void);
/* Map AS_BAR_TRAY_BASE+slot hit id to AS_TRAY_ZONE_BAR index (-1 if invalid) */
int as_menubar_tray_bar_index(int hit_id);
/* Map AS_BAR_TRAY_BASE+slot hit id to visual left-to-right slot index [0..shown-1] */
int as_menubar_tray_ltr_slot(int hit_id);
BOOL as_menubar_tray_has_overflow(void);
BOOL as_menubar_verify_contrast(void);
/* Stores the appearance; applied on the next layout / commit. Returns TRUE if anything changed. */
BOOL as_menubar_set_surface(const AsSurfaceStyle *style, const AsSurfaceEnv *env);
void as_menubar_get_surface(AsSurfaceResolved *out_resolved, int *out_backdrop_state);
void as_menubar_shutdown(void);

#endif
