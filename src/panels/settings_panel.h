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
    AS_SETTINGS_PAGE_APPEARANCE = 6,
    AS_SETTINGS_PAGE_COUNT = 7,
    AS_SETTINGS_PAGE_WIDGETS = 7 /* hidden control gallery, only reachable via --panel-settings widgets */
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

#define AS_APPEARANCE_COPYDATA 0x41535056u
#define AS_TRAY_ICON_COPYDATA 0x41535449u
typedef struct { wchar_t key[160]; } AsSettingsTrayIconRequest;
enum { AS_PREVIEW_MENU = 1, AS_PREVIEW_DOCK = 2, AS_PREVIEW_SIZE = 4 };
typedef struct {
    uint32_t version, flags;
    AsSurfaceStyle menu_bar, dock;
    int menu_height, dock_size;
    double dock_scale;
    int dock_padding;
} AsAppearancePreview;

BOOL as_settings_preview_decode(const void *data, size_t len, AsAppearancePreview *out);
void as_settings_preview_capture(const AsConfig *cfg, unsigned flags, AsAppearancePreview *out);
enum { AS_BUILTIN_PRESET_COUNT = 6 };
BOOL as_settings_builtin_preset(int index, AsAppearancePreset *out);
void as_settings_capture_preset(const AsConfig *cfg, AsAppearancePreset *out);
void as_settings_apply_preset(AsConfig *cfg, const AsAppearancePreset *preset);
BOOL as_settings_matches_preset(const AsConfig *cfg, const AsAppearancePreset *preset);

typedef struct {
    char active_spotlight_hotkey[32];
    char active_launchpad_hotkey[32];
    char active_notes_hotkey[32];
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
/* Every id a user can place, in default order. */
const char *const *as_settings_menubar_catalog(int *out_count);
const char *const *as_settings_cc_catalog(int *out_count);
/* Shown items in stored order, then the remaining catalog ids hidden; returns catalog_count. */
int as_settings_item_layout(char (*items)[24], int count, const char *const *catalog, int catalog_count,
    const char **out_ids, BOOL *out_visible);
void as_settings_item_move(const char **ids, BOOL *visible, int n, int from, int to);
/* Stores the visible ids in order. */
void as_settings_item_apply(char (*items)[24], int *count, int cap, const char *const *ids, const BOOL *visible, int n);

int as_settings_move_pin(AsConfig *cfg, int index, int delta);
BOOL as_settings_add_spotlight_path(AsSpotlightConfig *sp, const wchar_t *path);
BOOL as_settings_remove_spotlight_path(AsSpotlightConfig *sp, int index);

BOOL as_settings_write_runtime_status(const wchar_t *path_or_null, const AsRuntimeStatus *st);
BOOL as_settings_read_runtime_status(const wchar_t *path_or_null, AsRuntimeStatus *out_st);

/* Settings control math (pure) */
double as_sp_slider_snap(double value, double min, double max, double step);
float  as_sp_slider_fraction(double value, double min, double max);
double as_sp_slider_value_at(double min, double max, double step, float track_x, float track_w, float px);
/* dir -1/+1; big = Shift (ten steps, at least a tenth of the range) */
double as_sp_slider_key_step(double value, double min, double max, double step, int dir, BOOL big);
void   as_sp_hsv_to_rgb(float h, float s, float v, uint8_t *r, uint8_t *g, uint8_t *b);
void   as_sp_rgb_to_hsv(uint8_t r, uint8_t g, uint8_t b, float *h, float *s, float *v);
/* Strict "#RRGGBB" (or "RRGGBB"); anything else is rejected */
BOOL   as_sp_parse_hex_w(const wchar_t *text, uint8_t *r, uint8_t *g, uint8_t *b);
/* Moves/inserts hex ("#RRGGBB") at the front, de-duplicated (case-insensitive); returns new count */
int    as_sp_recent_colors_push(char (*list)[24], int count, int cap, const char *hex);
/* Row slot under the pointer for a reorder drag, clamped to [lo, hi] */
int    as_sp_list_drop_index(float list_top, float row_h, float pointer_y, int lo, int hi);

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
