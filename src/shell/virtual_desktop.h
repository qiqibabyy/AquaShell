#ifndef AQUASHELL_SHELL_VIRTUAL_DESKTOP_H
#define AQUASHELL_SHELL_VIRTUAL_DESKTOP_H

#include "../native/win32_common.h"

#ifdef __cplusplus
extern "C" {
#endif

BOOL as_vdesk_guid_is_empty(const GUID *guid);

/* Uses documented IVirtualDesktopManager to check if hwnd lives on another virtual desktop */
BOOL as_vdesk_is_window_on_other_desktop(HWND hwnd, GUID *out_desktop_id);

/* Best-effort switch to the virtual desktop owning hwnd (versioned COM with safe degradation).
 * Returns TRUE if a desktop switch succeeded or hwnd is already on the current desktop;
 * returns FALSE on failure (logs warning, never crashes). */
BOOL as_vdesk_switch_to_window_desktop(HWND hwnd);

/* Read-only diagnostic: returns TRUE if an internal VirtualDesktopManager COM interface matched this OS build */
BOOL as_vdesk_probe_internal_api(int *out_desktop_count);

void as_vdesk_shutdown(void);

#ifdef __cplusplus
}
#endif

#endif
