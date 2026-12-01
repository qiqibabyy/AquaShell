#ifndef AQUASHELL_PANELS_LAUNCHPAD_STORE_H
#define AQUASHELL_PANELS_LAUNCHPAD_STORE_H

#include "../native/win32_common.h"

enum {
    AS_LAUNCHPAD_STORE_MAX_ITEMS = 280
};

typedef struct {
    wchar_t name[96];
    wchar_t target[AS_PATH_CAP];
    wchar_t args[256];
    wchar_t working_dir[AS_PATH_CAP];
    wchar_t icon_source[AS_PATH_CAP];
} AsLaunchpadItem;

/* Default persistence file: %LOCALAPPDATA%\AquaShell\launchpad.json */
BOOL as_launchpad_store_default_path(wchar_t *out_path, size_t cap);

/* Loads items from JSON. Missing file yields count=0 and returns TRUE. Caller frees *out_items. */
BOOL as_launchpad_store_load(const wchar_t *path, AsLaunchpadItem **out_items, int *out_count);

/* Atomic write to JSON (.tmp + MoveFileExW). */
BOOL as_launchpad_store_save(const wchar_t *path, const AsLaunchpadItem *items, int count);

/* Resolves a .lnk / .exe / .url / .bat / .cmd path into an AsLaunchpadItem (STA COM recommended for .lnk). */
BOOL as_launchpad_store_resolve_path(const wchar_t *file_path, AsLaunchpadItem *out_item);

/* Appends item if target+args is not already present (case-insensitive). Returns TRUE if added. */
BOOL as_launchpad_store_add_unique(AsLaunchpadItem **items, int *count, const AsLaunchpadItem *item);

/* Removes item at index in-place. */
BOOL as_launchpad_store_remove_at(AsLaunchpadItem *items, int *count, int index);

/* Moves item from from_idx to to_idx in-place. */
BOOL as_launchpad_store_move(AsLaunchpadItem *items, int count, int from_idx, int to_idx);

#endif
