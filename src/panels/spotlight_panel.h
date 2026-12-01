#ifndef AQUASHELL_PANELS_SPOTLIGHT_PANEL_H
#define AQUASHELL_PANELS_SPOTLIGHT_PANEL_H

#include "../native/win32_common.h"

#ifdef __cplusplus
extern "C" {
#endif

#define AS_SPOTLIGHT_PANEL_CLASS L"AquaShell.Spotlight"

enum {
    AS_MSG_SP_CLOSE_RESTORE = WM_APP + 60,
    AS_MSG_SP_CLOSE_SILENT  = WM_APP + 61,
    AS_MSG_SHELL_EXEC_CMD   = WM_APP + 10
};

/* Entry point for the on-demand Spotlight process (--panel-spotlight) */
int as_panel_spotlight_run(HINSTANCE instance, POINT cursor_phys, HWND prev_foreground);

/* In-process headless/DComp self-test (verifies PRD D-AC2..D-AC5 & zero resource leaks) */
BOOL as_panel_spotlight_selftest(HINSTANCE instance, UINT dpi, BOOL dark);

#ifdef __cplusplus
}
#endif

#endif
