#ifndef AQUASHELL_PANELS_PANEL_LAUNCHER_H
#define AQUASHELL_PANELS_PANEL_LAUNCHER_H

#include "../native/win32_common.h"

void as_panel_open(HWND owner, const wchar_t *panel_arg);
/* Opens (or focuses the single existing) native Settings window on a page ("general", "dock", ... or NULL) */
BOOL as_panel_open_settings(HWND owner, const char *page);
BOOL as_panel_toggle_control_center(POINT anchor_phys);
BOOL as_panel_toggle_calendar(POINT anchor_phys);
BOOL as_panel_toggle_launchpad(POINT cursor_phys, HWND prev_fg);
BOOL as_panel_toggle_spotlight(POINT cursor_phys, HWND prev_fg);
void as_panel_close_launchpad(BOOL restore_focus);
void as_panel_close_spotlight(BOOL restore_focus);
void as_panel_close_all_native(void);

#endif
