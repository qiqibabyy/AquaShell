#ifndef AQUASHELL_SHELL_SELFTEST_H
#define AQUASHELL_SHELL_SELFTEST_H

#include "../native/win32_common.h"
#include "../core/config.h"
#include "../ui/dock_view.h"
#include "../ui/dock_drop.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Host interface supplied by shell_host.c to isolate --selftest assertions
 * from the resident shell implementation without exposing static globals.
 */
typedef struct {
    HWND menu_hwnd;
    HWND dock_hwnd;
    const UINT *menu_dpi;
    const UINT *dock_dpi;
    const BOOL *dark;
    const RECT *menu_surface_rect;
    const AsDockItem *const *items;
    const int *item_count;
    const BOOL *dock_refresh_deferred;
    const BOOL *window_debounce_armed;
    UINT_PTR timer_window_debounce;
    UINT_PTR timer_appearance_preview;

    HMONITOR (*primary_shell_monitor)(void);
    void (*schedule_deferred_dock_refresh)(void);
    AsDockDropCallback on_dock_files_dropped;
    AsDockDragOverCallback on_dock_drag_over;
    void (*unpin_by_id)(const wchar_t *pin_id);
    void (*refresh_menubar_surface)(BOOL force_luma);
    void (*refresh_dock_surface)(BOOL force_luma);
    int (*effective_dock_size)(const AsConfig *cfg);
    int (*effective_menu_height)(const AsConfig *cfg);
    BOOL (*has_preview)(unsigned flag);
    int (*menu_px)(int logical);
    void (*position_bars)(void);
    void (*apply_menu_fullscreen)(BOOL fullscreen);
    void (*apply_dock_fullscreen)(BOOL fullscreen);
    void (*apply_fullscreen_state)(BOOL fullscreen);
    void (*restore_surface_positions_after_explorer)(void);
} AsShellSelftestHost;

int as_shell_run_selftest(HINSTANCE instance, const AsShellSelftestHost *host);

#ifdef __cplusplus
}
#endif

#endif
