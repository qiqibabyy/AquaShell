#ifndef AQUASHELL_SHELL_DESKTOP_ICONS_H
#define AQUASHELL_SHELL_DESKTOP_ICONS_H

#include "../native/win32_common.h"

#ifdef __cplusplus
extern "C" {
#endif

enum { AS_MAX_DESKTOP_ICONS = 256 };

typedef enum {
    AS_DESKTOP_ICONS_OK = 0,
    AS_DESKTOP_ICONS_NO_CHANGE,
    AS_DESKTOP_ICONS_DEFERRED,
    AS_DESKTOP_ICONS_AUTO_ARRANGE,
    AS_DESKTOP_ICONS_NO_BACKUP,
    AS_DESKTOP_ICONS_UNAVAILABLE
} AsDesktopIconsStatus;

typedef struct {
    wchar_t id[260];
    int x;
    int y;
} AsDesktopIconPos;

typedef struct {
    wchar_t id[260];
    int orig_x;
    int orig_y;
    int moved_x;
    int moved_y;
} AsDesktopIconShift;

/* Pure layout planners & backup codec (covered by headless unit tests) */
int as_desktop_icons_plan_left_avoidance(const AsDesktopIconPos *items, int count,
    RECT mon_bounds, int safe_left, int cell_w, int cell_h,
    AsDesktopIconPos *out_new_pos, BOOL *out_moved);

int as_desktop_icons_plan_arrange_right(const AsDesktopIconPos *items, int count,
    RECT mon_bounds, RECT work_bounds, BOOL include_all,
    int cell_w, int cell_h, int top_margin, int right_margin,
    AsDesktopIconPos *out_new_pos, BOOL *out_moved);

int as_desktop_icons_plan_place_new_right(const AsDesktopIconPos *items, int count,
    const BOOL *is_new, RECT work_bounds, int cell_w, int cell_h,
    int top_margin, int right_margin,
    AsDesktopIconPos *out_new_pos, BOOL *out_moved);

int as_desktop_icons_plan_restore(const AsDesktopIconPos *current, int cur_count,
    const AsDesktopIconShift *records, int rec_count, int tol_x, int tol_y, BOOL force,
    AsDesktopIconPos *out_new_pos, BOOL *out_moved);

size_t as_desktop_icons_serialize_shifts(const AsDesktopIconShift *records, int count,
    char *out_utf8, size_t out_cap);

int as_desktop_icons_parse_shifts(const char *json_utf8, size_t len,
    AsDesktopIconShift *out_records, int max_records);

/* Live Windows Desktop IFolderView2 operations */
AsDesktopIconsStatus as_desktop_icons_apply_left_avoidance(RECT mon_bounds, int safe_left,
    UINT dpi, int *out_moved);
AsDesktopIconsStatus as_desktop_icons_restore_left_avoidance(int *out_restored);

AsDesktopIconsStatus as_desktop_icons_arrange_right(RECT mon_bounds, RECT work_bounds, UINT dpi, int *out_moved);
AsDesktopIconsStatus as_desktop_icons_sync_right_layout(RECT mon_bounds, RECT work_bounds, UINT dpi, int *out_moved);
AsDesktopIconsStatus as_desktop_icons_restore_macos_backup(int *out_restored);
BOOL as_desktop_icons_has_macos_backup(void);
BOOL as_desktop_icons_display_sig_matches(const char *sig_utf8);
BOOL as_desktop_icons_save_display_sig(const char *sig_utf8);
void as_desktop_icons_clear_display_sig(void);

/* Real-time desktop icon watcher & automatic right-side placement for newly created files */
BOOL as_desktop_icons_watch_start(HWND notify_hwnd, UINT notify_msg);
void as_desktop_icons_watch_stop(void);
BOOL as_desktop_icons_watch_is_active(void);
BOOL as_desktop_icons_watch_on_notify(WPARAM wParam, LPARAM lParam);
BOOL as_desktop_icons_watch_resync_known(void);
AsDesktopIconsStatus as_desktop_icons_place_new_right(RECT work_bounds, UINT dpi, int *out_moved);

#ifdef __cplusplus
}
#endif

#endif
