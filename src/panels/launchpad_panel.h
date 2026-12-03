#ifndef AQUASHELL_PANELS_LAUNCHPAD_PANEL_H
#define AQUASHELL_PANELS_LAUNCHPAD_PANEL_H

#include "../native/win32_common.h"
#include "launchpad_store.h"

#ifdef __cplusplus
extern "C" {
#endif

#define AS_LAUNCHPAD_PANEL_CLASS L"AquaShell.Launchpad"
#define AS_LP_DOCK_COPYDATA 0x41534C50u

typedef enum {
    AS_LP_DOCK_QUERY = 0,
    AS_LP_DOCK_ADD,
    AS_LP_DOCK_REMOVE,
    AS_LP_DOCK_PREVIEW,
    AS_LP_DOCK_DROP,
    AS_LP_DOCK_CANCEL,
    AS_LP_DOCK_LAUNCH      /* shell host launches the item (it outlives the Launchpad process) */
} AsLaunchpadDockAction;

enum { AS_LP_DOCK_FAILED = 0, AS_LP_DOCK_AVAILABLE, AS_LP_DOCK_PINNED };

typedef struct {
    AsLaunchpadDockAction action;
    POINT screen;
    AsLaunchpadItem item;
} AsLaunchpadDockRequest;

enum {
    AS_MSG_LP_CLOSE_RESTORE  = WM_APP + 40,
    AS_MSG_LP_CLOSE_SILENT   = WM_APP + 41,
    AS_MSG_LP_RELOAD_CATALOG = WM_APP + 42
};

/* Unit-testable pure responsive grid & pagination helpers (PRD 5.3 / C-AC2) */
void as_launchpad_compute_grid(int viewport_w_px, int viewport_h_px, UINT dpi,
    int cfg_cols, int cfg_rows, int *out_cols, int *out_rows);
int as_launchpad_page_count(int app_count, int cols, int rows);

/* Entry point for the on-demand Launchpad process (--panel-launchpad) */
int as_panel_launchpad_run(HINSTANCE instance, POINT cursor_phys, HWND prev_foreground);

/* In-process headless/DComp self-test (verifies C-AC1..C-AC4 & zero resource leaks) */
BOOL as_panel_launchpad_selftest(HINSTANCE instance, UINT dpi, BOOL dark);

#ifdef __cplusplus
}
#endif

#endif
