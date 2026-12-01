#include "monitors.h"
#include <string.h>

typedef HRESULT (WINAPI *PFN_GetDpiForMonitor)(HMONITOR hmonitor, int dpiType, UINT *dpiX, UINT *dpiY);

static PFN_GetDpiForMonitor g_get_dpi_for_monitor = NULL;
static BOOL g_shcore_checked = FALSE;

UINT as_monitor_get_dpi(HMONITOR mon)
{
    if (!g_shcore_checked) {
        g_shcore_checked = TRUE;
        HMODULE shcore = GetModuleHandleW(L"shcore.dll");
        if (!shcore) shcore = LoadLibraryW(L"shcore.dll");
        if (shcore) {
            g_get_dpi_for_monitor = (PFN_GetDpiForMonitor)(void *)GetProcAddress(shcore, "GetDpiForMonitor");
        }
    }

    if (mon && g_get_dpi_for_monitor) {
        UINT dx = 0, dy = 0;
        /* MDT_EFFECTIVE_DPI = 0 */
        if (SUCCEEDED(g_get_dpi_for_monitor(mon, 0, &dx, &dy)) && dx >= 72 && dx <= 576) {
            return dx;
        }
    }

    UINT sys_dpi = GetDpiForSystem();
    return sys_dpi ? sys_dpi : USER_DEFAULT_SCREEN_DPI;
}

HMONITOR as_monitor_primary(void)
{
    return MonitorFromPoint((POINT){0, 0}, MONITOR_DEFAULTTOPRIMARY);
}

BOOL as_monitor_is_valid(HMONITOR mon)
{
    if (!mon) return FALSE;
    MONITORINFO mi = {0};
    mi.cbSize = sizeof(mi);
    return GetMonitorInfoW(mon, &mi) != FALSE;
}

BOOL as_monitor_get_desc(HMONITOR mon, AsMonitorDesc *out_desc)
{
    if (!out_desc) return FALSE;
    memset(out_desc, 0, sizeof(*out_desc));
    if (!mon) return FALSE;

    MONITORINFO mi = {0};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(mon, &mi)) {
        return FALSE;
    }

    out_desc->handle = mon;
    out_desc->bounds = mi.rcMonitor;
    out_desc->work = mi.rcWork;
    out_desc->dpi = as_monitor_get_dpi(mon);
    out_desc->is_primary = (mi.dwFlags & MONITORINFOF_PRIMARY) != 0;
    out_desc->valid = TRUE;
    return TRUE;
}

BOOL as_monitor_resolve(AsMonitorMode mode, POINT cursor_pt, HMONITOR previous_mon, AsMonitorDesc *out_desc)
{
    if (!out_desc) return FALSE;
    memset(out_desc, 0, sizeof(*out_desc));

    HMONITOR chosen = NULL;
    if (mode == AS_MONITOR_CURSOR) {
        chosen = MonitorFromPoint(cursor_pt, MONITOR_DEFAULTTONULL);
        if (!chosen && previous_mon && as_monitor_is_valid(previous_mon)) {
            chosen = previous_mon;
        }
    }

    if (!chosen) {
        chosen = as_monitor_primary();
    }

    if (as_monitor_get_desc(chosen, out_desc)) {
        return TRUE;
    }

    /* Hot-unplug fallback: always land back on the primary monitor (PRD F-AC3) */
    HMONITOR primary = as_monitor_primary();
    return as_monitor_get_desc(primary, out_desc);
}

static BOOL point_in_rect_inclusive(RECT r, POINT pt)
{
    return pt.x >= r.left && pt.x < r.right && pt.y >= r.top && pt.y < r.bottom;
}

int as_monitor_pick_index(const AsMonitorDesc *mons, int count, AsMonitorMode mode, POINT cursor_pt, int prev_index)
{
    if (!mons || count <= 0) return -1;

    int primary_idx = -1;
    int first_valid = -1;
    for (int i = 0; i < count; i++) {
        if (!mons[i].valid) continue;
        if (first_valid < 0) first_valid = i;
        if (mons[i].is_primary && primary_idx < 0) primary_idx = i;
    }
    int fallback = (primary_idx >= 0) ? primary_idx : first_valid;
    if (fallback < 0) return -1;

    if (mode == AS_MONITOR_CURSOR) {
        for (int i = 0; i < count; i++) {
            if (mons[i].valid && point_in_rect_inclusive(mons[i].bounds, cursor_pt)) {
                return i;
            }
        }
        /* Cursor outside all valid rects (e.g. just unplugged): keep prev only if still valid, else primary */
        if (prev_index >= 0 && prev_index < count && mons[prev_index].valid) {
            return prev_index;
        }
    }

    return fallback;
}

RECT as_monitor_clamp_rect(RECT rc, RECT monitor_bounds)
{
    LONG mon_w = monitor_bounds.right - monitor_bounds.left;
    LONG mon_h = monitor_bounds.bottom - monitor_bounds.top;
    if (mon_w <= 0 || mon_h <= 0) return rc;

    LONG w = rc.right - rc.left;
    LONG h = rc.bottom - rc.top;
    if (w > mon_w) w = mon_w;
    if (h > mon_h) h = mon_h;
    if (w < 1) w = 1;
    if (h < 1) h = 1;

    LONG x = rc.left;
    LONG y = rc.top;
    if (x < monitor_bounds.left) x = monitor_bounds.left;
    if (x + w > monitor_bounds.right) x = monitor_bounds.right - w;
    if (y < monitor_bounds.top) y = monitor_bounds.top;
    if (y + h > monitor_bounds.bottom) y = monitor_bounds.bottom - h;

    return (RECT){ x, y, x + w, y + h };
}
