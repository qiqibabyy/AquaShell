#ifndef AQUASHELL_PANELS_SETTINGS_PANEL_H
#define AQUASHELL_PANELS_SETTINGS_PANEL_H

#include "../native/win32_common.h"
#include "../core/config.h"

#ifdef __cplusplus
extern "C" {
#endif

#define AS_SETTINGS_PANEL_CLASS L"AquaShell.Settings"

typedef enum {
    AS_SETTINGS_PAGE_GENERAL = 0,
    AS_SETTINGS_PAGE_DOCK = 1,
    AS_SETTINGS_PAGE_MENUBAR = 2,
    AS_SETTINGS_PAGE_LAUNCHPAD = 3,
    AS_SETTINGS_PAGE_SEARCH = 4,
    AS_SETTINGS_PAGE_ABOUT = 5,
    AS_SETTINGS_PAGE_COUNT = 6
} AsSettingsPage;

enum {
    /* Messages posted to AquaShell.Settings */
    AS_MSG_SETTINGS_SHOW_PAGE = WM_APP + 80,

    /* Messages posted to AquaShell.MenuBar (Core) from Settings */
    AS_MSG_SHELL_RELOAD_CONFIG  = WM_APP + 13,
    AS_MSG_SHELL_RESCAN_CATALOG = WM_APP + 14,
    AS_MSG_SHELL_REBUILD_INDEX  = WM_APP + 15,
    AS_MSG_SHELL_REPAIR_TASKBAR = WM_APP + 16, /* wParam: 0=repair, 1=repair+explorer, 2=restore&exit */
    AS_MSG_SHELL_SUSPEND_HOTKEYS = WM_APP + 17 /* wParam: 1=suspend while Settings captures a combo, 0=resume */
};

typedef struct {
    char active_spotlight_hotkey[32];
    char active_launchpad_hotkey[32];
    wchar_t taskbar_problem[256];
    wchar_t corrupt_backup[AS_PATH_CAP];
    int catalog_count;
    int file_index_count;
    BOOL file_index_truncated;
    wchar_t running_tray_keys[4096]; /* tab-separated active tray keys */
} AsRuntimeStatus;

/* Pure unit-testable Settings domain helpers (src/panels/settings_logic.c) */
AsSettingsPage as_settings_parse_page(const char *name);
const char *as_settings_page_name(AsSettingsPage page);

BOOL as_settings_menubar_has_item(const AsMenuBarConfig *mb, const char *id);
BOOL as_settings_toggle_menubar_item(AsMenuBarConfig *mb, const char *id, BOOL enable);

int as_settings_move_pin(AsConfig *cfg, int index, int delta);
BOOL as_settings_add_spotlight_path(AsSpotlightConfig *sp, const wchar_t *path);
BOOL as_settings_remove_spotlight_path(AsSpotlightConfig *sp, int index);

BOOL as_settings_write_runtime_status(const wchar_t *path_or_null, const AsRuntimeStatus *st);
BOOL as_settings_read_runtime_status(const wchar_t *path_or_null, AsRuntimeStatus *out_st);

/* Verbatim PRD 8.1 & 15 non-affiliation notice */
const wchar_t *as_settings_about_notice_text(void);

/* Entry point for the on-demand Settings process (--panel-settings [page]) */
int as_panel_settings_run(HINSTANCE instance, const char *initial_page);

/* In-process Direct2D/WIC zero-leak & 6-page layout self-test */
BOOL as_panel_settings_selftest(HINSTANCE instance, UINT dpi, BOOL dark);

#ifdef __cplusplus
}
#endif

#endif
