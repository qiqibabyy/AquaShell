#ifndef AQUASHELL_SHELL_TRAY_LAYOUT_H
#define AQUASHELL_SHELL_TRAY_LAYOUT_H

#include "../native/win32_common.h"
#include "../core/config.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Minimal metadata for a currently active tray icon (UI-independent) */
typedef struct {
    wchar_t key[160];
    wchar_t name[96];
    wchar_t path[260];
} AsTrayRunningInfo;

/* Returns basename pointer inside path (after last '\\' or '/'). */
const wchar_t *as_tray_exe_basename(const wchar_t *exe_path_or_name);

/* Build base stable key:
 *   lower(exe_basename) + "|" + (has_guid ? "g:{GUID_UPPER}" : "u:<uid>")
 * Falls back to "unknown" if exe_path_or_name is NULL or empty. */
void as_tray_make_base_key(const wchar_t *exe_path_or_name, BOOL has_guid,
    const GUID *guid, UINT uid, wchar_t *out, size_t cap);

/* If base_key already appears in existing_keys (case-insensitive), append
 * "#2", "#3", ... until unique. */
void as_tray_disambiguate_key(const wchar_t *base_key,
    const wchar_t *const *existing_keys, int existing_count,
    wchar_t *out, size_t cap);

/* Extract a human-readable display name from tooltip's first non-empty line,
 * falling back to exe basename. */
void as_tray_display_name(const wchar_t *tip, const wchar_t *exe_path_or_name,
    wchar_t *out, size_t cap);

/* Format today's local date as "YYYY-MM-DD". */
void as_tray_today_ymd(char *out, size_t cap);

/* Merge currently running tray icons into persisted trayLayout (visual order:
 * left-to-right).
 * - Preserves existing order and non-running entries.
 * - Inserts newly seen icons at index 0 ("visibleLeft", hidden=FALSE) or
 *   appends at end ("hidden", hidden=TRUE).
 * - Updates name/path/last_seen for running entries.
 * - Prunes oldest lastSeen non-running entries when exceeding max_items.
 * Returns TRUE if layout changed in a way worth persisting. */
BOOL as_tray_layout_merge(AsTrayLayoutItem *layout, int *layout_count, int max_items,
    const char *new_icon_placement,
    const AsTrayRunningInfo *running, int running_count,
    const char *today_ymd);

/* Partition running_keys[0..running_count-1] into visual left-to-right order
 * for the menu bar (visible) and hidden overflow zone.
 * Returns total placed (bar + hidden). */
int as_tray_layout_order_zones(const AsTrayLayoutItem *layout, int layout_count,
    const char *new_icon_placement,
    const wchar_t *const *running_keys, int running_count,
    int *out_bar_indices, int *out_bar_count,
    int *out_hidden_indices, int *out_hidden_count);

/* Settings & drag-drop layout helpers */
int  as_tray_layout_move(AsMenuBarConfig *mb, int index, int delta);
BOOL as_tray_layout_set_hidden(AsMenuBarConfig *mb, int index, BOOL hidden);
BOOL as_tray_layout_is_key_in_list(const wchar_t *tab_separated_keys, const wchar_t *key);

/* Apply a drag-drop reorder / hide / unhide directly on trayLayout while
 * preserving non-running entries.
 * - insert_before_key: if non-NULL/non-empty, place drag_key directly before it.
 * - insert_after_key: if insert_before_key is NULL/not found, place directly after it.
 * - if both are NULL/not found, append to end of layout.
 * Returns TRUE if order or hidden flag changed. */
BOOL as_tray_layout_apply_drop(AsTrayLayoutItem *layout, int *layout_count, int max_items,
    const wchar_t *drag_key, BOOL target_hidden,
    const wchar_t *insert_before_key, const wchar_t *insert_after_key);

/* Toggle hidden state for a key (used by Alt+Right-click mini-menu). */
BOOL as_tray_layout_toggle_hidden_by_key(AsTrayLayoutItem *layout, int layout_count,
    const wchar_t *key, BOOL *out_new_hidden);

#ifdef __cplusplus
}
#endif

#endif
