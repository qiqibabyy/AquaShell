#ifndef AQUASHELL_SHELL_MONITORS_H
#define AQUASHELL_SHELL_MONITORS_H

#include "../native/win32_common.h"
#include "../core/config.h"

typedef struct {
    HMONITOR handle;
    RECT bounds;
    RECT work;
    UINT dpi;
    BOOL is_primary;
    BOOL valid;
} AsMonitorDesc;

/* Per-Monitor DPI V2 helper (uses GetDpiForMonitor without requiring the window to move first) */
UINT as_monitor_get_dpi(HMONITOR mon);

/* Live Win32 monitor discovery & hot-plug validation (PRD F1, F2, F-AC1, F-AC3) */
HMONITOR as_monitor_primary(void);
BOOL as_monitor_is_valid(HMONITOR mon);
BOOL as_monitor_get_desc(HMONITOR mon, AsMonitorDesc *out_desc);
BOOL as_monitor_resolve(AsMonitorMode mode, POINT cursor_pt, HMONITOR previous_mon, AsMonitorDesc *out_desc);

/* Pure unit-testable multi-monitor selection, unplug fallback & off-screen clamp */
int  as_monitor_pick_index(const AsMonitorDesc *mons, int count, AsMonitorMode mode, POINT cursor_pt, int prev_index);
RECT as_monitor_clamp_rect(RECT rc, RECT monitor_bounds);

#endif
