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
    wchar_t desktop_shortcut[AS_PATH_CAP]; /* Owned copy of a shortcut moved from the desktop. */
} AsLaunchpadItem;

/* Default persistence file: %APPDATA%\AquaShell\launchpad.json */
BOOL as_launchpad_store_default_path(wchar_t *out_path, size_t cap);

/* Loads items from JSON. Missing file yields count=0 and returns TRUE. Caller frees *out_items. */
BOOL as_launchpad_store_load(const wchar_t *path, AsLaunchpadItem **out_items, int *out_count);

/* Atomic write to JSON (.tmp + MoveFileExW). */
BOOL as_launchpad_store_save(const wchar_t *path, const AsLaunchpadItem *items, int count);

/* Resolves a folder or .lnk / .exe / .url / .bat / .cmd path into an AsLaunchpadItem (STA COM recommended for .lnk). */
BOOL as_launchpad_store_resolve_path(const wchar_t *file_path, AsLaunchpadItem *out_item);

/* Appends item if target+args is not already present (case-insensitive). Returns TRUE if added. */
BOOL as_launchpad_store_add_unique(AsLaunchpadItem **items, int *count, const AsLaunchpadItem *item);

/* Removes item at index in-place. */
BOOL as_launchpad_store_remove_at(AsLaunchpadItem *items, int *count, int index);

/* Moves item from from_idx to to_idx in-place. */
BOOL as_launchpad_store_move(AsLaunchpadItem *items, int count, int from_idx, int to_idx);

/* Desktop moves cover shortcuts and folders on the personal Desktop path. Mutate the list only after a safe transfer. */
BOOL as_launchpad_is_desktop_shortcut(const wchar_t *desktop, const wchar_t *file);
/* storage is the user's chosen root; NULL or empty means launchpad-shortcuts next to the store. */
BOOL as_launchpad_store_import_desktop_shortcut(const wchar_t *store, const wchar_t *storage,
    const wchar_t *desktop, const wchar_t *source, AsLaunchpadItem **items, int *count);
BOOL as_launchpad_store_export_to_desktop(const wchar_t *store, const wchar_t *desktop,
    AsLaunchpadItem *items, int *count, int index);

BOOL as_launchpad_storage_root(const wchar_t *store, const wchar_t *custom, wchar_t *out);
/* A root on or under the Desktop would put moved items straight back on the Desktop. */
BOOL as_launchpad_storage_root_allowed(const wchar_t *desktop, const wchar_t *root);
/* Moves owned items straight into new_root under their own names and saves the store after each one;
   items that fail stay put. legacy_only limits it to items still inside an old {GUID} holder folder. */
BOOL as_launchpad_store_relocate(const wchar_t *store, const wchar_t *new_root, BOOL legacy_only,
    int *out_moved, int *out_failed);
/* Sends an owned shortcut to the Recycle Bin; folders are never deleted. */
BOOL as_launchpad_store_discard_owned(const AsLaunchpadItem *item);

#endif
