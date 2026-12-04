#ifndef AQUASHELL_APPS_DOCK_ACTIONS_H
#define AQUASHELL_APPS_DOCK_ACTIONS_H

#include "../native/win32_common.h"
#include "../core/config.h"

enum {
    AS_DOCK_CYCLE_WINDOW_MS = 400
};

typedef struct {
    wchar_t last_key[AS_PATH_CAP];
    ULONGLONG last_click_ms;
    int cycle_index;
} AsDockClickState;

/* Window operations matching reference WindowActions.cs (PRD A4, A7) */
BOOL as_window_activate(HWND hwnd);
void as_window_minimize(HWND hwnd);
void as_window_close_polite(HWND hwnd);
BOOL as_window_is_foreground(HWND hwnd);

/* Pure unit-testable multi-window click cycle logic (PRD A4: 300-400 ms repeat cycles) */
int as_dock_click_select_window(AsDockClickState *state, const wchar_t *key, int window_count, ULONGLONG now_ms);

/* Async STA ShellExecuteEx launcher (never blocks UI; posts (WPARAM)ok, (LPARAM)wchar_t* key to free) */
BOOL as_launcher_open_async(HWND notify_hwnd, UINT msg_result, const wchar_t *dock_key,
    const wchar_t *file, const wchar_t *args, const wchar_t *working_dir);
/* Open a concrete filesystem selection without interpreting environment-variable syntax. */
BOOL as_launcher_open_file_async(HWND notify_hwnd, UINT msg_result, const wchar_t *path);
/* Opens files with one app: ShellExecute of app with quoted files, or packaged-app activation by AUMID */
BOOL as_launcher_open_with_async(HWND notify_hwnd, UINT msg_result, const wchar_t *dock_key,
    const wchar_t *app, const wchar_t *app_args, const wchar_t *aumid,
    const wchar_t *const *files, int file_count);
void as_launcher_reveal_in_explorer(const wchar_t *path);
void as_recycle_bin_open(void);
BOOL as_recycle_bin_empty_async(HWND notify_hwnd, UINT msg_done);
/* Async STA IFileOperation helpers for dragging files onto Trash or pinned Dock folders */
BOOL as_dock_recycle_files_async(HWND notify_hwnd, UINT msg_done,
    const wchar_t *const *files, int file_count);
BOOL as_dock_transfer_files_async(HWND notify_hwnd, UINT msg_done, const wchar_t *dock_key,
    const wchar_t *dest_dir, const wchar_t *const *files, int file_count, BOOL is_copy);

/* Dock pin config mutations. Insert snapshots shortcut files before publishing the pin. */
BOOL as_pins_reorder(AsConfig *cfg, const wchar_t *const *ordered_ids, int id_count);
BOOL as_pins_remove_by_id(AsConfig *cfg, const wchar_t *pin_id);
BOOL as_pins_insert(AsConfig *cfg, const AsPinnedApp *pin, int insert_index);

#endif
