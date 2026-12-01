#ifndef AQUASHELL_UI_MENUBAR_VIEW_H
#define AQUASHELL_UI_MENUBAR_VIEW_H

#include "../native/win32_common.h"
#include "../core/config.h"

typedef enum {
    AS_BAR_LOGO = 0,
    AS_BAR_APP,
    AS_BAR_FOCUS,
    AS_BAR_VOLUME,
    AS_BAR_NETWORK,
    AS_BAR_BATTERY,
    AS_BAR_CONTROL,
    AS_BAR_CLOCK,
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
void as_menubar_layout(RECT physical_rc, UINT dpi, BOOL dark, BOOL topmost);
void as_menubar_set_topmost(BOOL topmost, BOOL hide_when_not_topmost);
void as_menubar_set_active_app(const wchar_t *name);
const wchar_t *as_menubar_active_app(void);
void as_menubar_set_hovered(int slot_id);
BOOL as_menubar_refresh_clock_and_battery(void);
BOOL as_menubar_refresh_status(BOOL include_network);
void as_menubar_commit_updates(void);
int as_menubar_hit(POINT client_pt, RECT *out_slot_rect);
/* Number of leftmost bar icons squeezed into the overflow popover by width */
int as_menubar_tray_squeezed_count(void);
/* Map AS_BAR_TRAY_BASE+slot hit id to AS_TRAY_ZONE_BAR index (-1 if invalid) */
int as_menubar_tray_bar_index(int hit_id);
BOOL as_menubar_tray_has_overflow(void);
BOOL as_menubar_verify_contrast(void);
void as_menubar_shutdown(void);

#endif
