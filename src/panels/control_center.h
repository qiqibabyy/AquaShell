#ifndef AQUASHELL_PANELS_CONTROL_CENTER_H
#define AQUASHELL_PANELS_CONTROL_CENTER_H

#include "../native/win32_common.h"

#define AS_CONTROL_CENTER_CLASS L"AquaShell.ControlCenter"
#define AS_MSG_CC_SYNC_AUDIO    (WM_APP + 12)
#define AS_MSG_SHELL_AUDIO_SYNC (WM_APP + 7)
/* Control Center -> menu bar: show the settings menu; wParam/lParam = fallback screen x/y */
#define AS_MSG_SHELL_SETTINGS_MENU (WM_APP + 25)

int as_panel_control_center_run(HINSTANCE instance, POINT anchor_phys);
BOOL as_panel_control_center_selftest(HINSTANCE instance, UINT dpi, BOOL dark);

#endif
