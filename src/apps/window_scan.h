#ifndef AQUASHELL_APPS_WINDOW_SCAN_H
#define AQUASHELL_APPS_WINDOW_SCAN_H

#include "../native/win32_common.h"
#include "../core/config.h"
#include "attention.h"
#include "dock_folder.h"

#define AS_DOCK_NOTES_PANEL L"internal:notes"

enum {
    AS_MAX_DOCK_ITEMS = 64,
    AS_MAX_TRACKED_WINDOWS = 256,
    AS_MAX_ITEM_WINDOWS = 16
};

typedef struct {
    const wchar_t *key;
    const wchar_t *pin_id;
    const wchar_t *pin_kind;
    const wchar_t *label;
    const wchar_t *target;
    const wchar_t *args;
    const wchar_t *working_dir;
    const wchar_t *exe_path;
    const wchar_t *aumid;
    const wchar_t *shortcut_path;
    const wchar_t *panel;
    const wchar_t *asset;
    const wchar_t *cache_key;
    const wchar_t *icon_file;
    int icon_index;
    HWND window;
    HWND windows[AS_MAX_ITEM_WINDOWS];
    BOOL window_other_desktop[AS_MAX_ITEM_WINDOWS];
    int window_count;
    BOOL on_other_desktop;
    BOOL is_pinned;
    BOOL is_internal;
    BOOL is_broken;
    BOOL is_trash;
    BOOL trash_full;
    BOOL is_file_zone;     /* pinned document, folder or web address (right-hand Dock zone) */
    BOOL is_folder;        /* pinned real filesystem directory (supports drop-in, Stack & macOS folder icon) */
    const wchar_t *folder_path;
    AsDockFolderDisplay folder_display;
    AsDockFolderSort folder_sort;
    AsDockFolderColor folder_color;
    AsDockFolderClick folder_click;
    ULONGLONG folder_stamp;
    BOOL separator_before;
    int badge_count;       /* > 0: number to show; 0: none */
    BOOL badge_dot;        /* attention without a number */
    UINT badge_gen;        /* attention generation the badge was computed from */
} AsDockItem;

typedef enum {
    AS_DOCK_UNCHANGED = 0,
    AS_DOCK_INDICATORS_CHANGED,
    AS_DOCK_LAYOUT_CHANGED
} AsDockChange;

/* Pure unit-testable Virtual Desktop / DWMWA_CLOAKED visibility rule (PRD F4 & 14 #2) */
BOOL as_apps_should_keep_cloaked_window(DWORD cloaked_flags, BOOL has_desktop_id,
    BOOL is_empty_guid, BOOL on_current_desktop);

/* Explorer detection, window title lookup, pin creation & reveal path helpers (PRD A1, A7, A8) */
BOOL as_apps_is_explorer_path(const wchar_t *path);
BOOL as_apps_item_is_explorer(const AsDockItem *item);
BOOL as_apps_get_window_title(HWND hwnd, wchar_t *out_title, size_t cap);
BOOL as_apps_target_exists(const AsPinnedApp *pin);
const wchar_t *as_apps_pin_file_kind(const wchar_t *path);
BOOL as_apps_build_pin_from_file(const wchar_t *path, AsPinnedApp *out_pin);
BOOL as_apps_build_pin_from_aumid(const wchar_t *aumid, const wchar_t *name, AsPinnedApp *out_pin);
int as_apps_find_existing_pin(const AsConfig *cfg, const AsPinnedApp *pin);
BOOL as_apps_build_pin_from_dock_item(const AsDockItem *item, AsPinnedApp *out_pin);
BOOL as_apps_find_reveal_path(const AsDockItem *item, wchar_t *out_path, size_t cap);
void as_apps_invalidate_pin_cache(void);
/* Exact AUMIDs outrank executable fallback for a classic desktop program. */
int as_apps_pin_window_match_rank(const wchar_t *pin_exe, const wchar_t *pin_aumid,
    BOOL requires_aumid, const wchar_t *window_exe, const wchar_t *window_aumid);

/* Event-driven window tracker lifecycle (SetWinEventHook + 80 ms debounce) */
BOOL as_apps_tracker_init(HWND notify_hwnd, UINT msg_windows_dirty, UINT msg_foreground_dirty);
void as_apps_tracker_shutdown(void);
int as_apps_tracker_window_count(void);

typedef struct {
    HWND hwnd;
    wchar_t name[128];
    BOOL is_desktop;
    BOOL is_explorer;
    HWND sibling_windows[AS_MAX_ITEM_WINDOWS];
    int sibling_count;
} AsFrontAppInfo;

AsDockChange as_apps_refresh_dock_items(const AsDockItem **out_items, int *out_count);
/* Recompute only the attention badges of the current items (no window scan) */
AsDockChange as_apps_refresh_badges(const AsDockItem **out_items, int *out_count);
void as_apps_dock_item_identity(const AsDockItem *item, AsAppIdentity *out);

/* App identity for attention signals */
BOOL as_apps_identity_for_window(HWND hwnd, AsAppIdentity *out);
/* AUMID of a tray icon owner (window property, then packaged process); uncached */
void as_apps_tray_owner_aumid(HWND owner, DWORD pid, wchar_t *out, size_t cap);
/* TRUE for a visible, user-facing top-level window (not a hidden tray owner / menu host) */
BOOL as_apps_is_user_window(HWND hwnd);
BOOL as_apps_refresh_active_name(wchar_t *buf, size_t cap);
void as_apps_get_front_app_info(AsFrontAppInfo *out);
void as_apps_minimize_all_tracked(void);

#endif
