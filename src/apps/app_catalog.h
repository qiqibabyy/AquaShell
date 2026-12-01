#ifndef AQUASHELL_APPS_APP_CATALOG_H
#define AQUASHELL_APPS_APP_CATALOG_H

#include "../native/win32_common.h"
#include "../core/config.h"

typedef struct {
    wchar_t id[AS_PATH_CAP + 8];
    wchar_t name[128];
    wchar_t kind[16]; /* "exe" | "lnk" | "uwp" */
    wchar_t launch_target[AS_PATH_CAP];
    wchar_t exe_path[AS_PATH_CAP];
    wchar_t aumid[160];
    wchar_t shortcut_path[AS_PATH_CAP];
    wchar_t args[256];
    wchar_t working_dir[AS_PATH_CAP];
    wchar_t icon_source[AS_PATH_CAP];
} AsAppEntry;

/* Unit-testable filtering & path-parsing helpers */
BOOL as_catalog_is_junk(const wchar_t *name, const wchar_t *target);
BOOL as_catalog_extract_exe_from_command(const wchar_t *cmd_line, wchar_t *out_exe, size_t cap);
BOOL as_catalog_resolve_known_folder_prefix(const wchar_t *raw_path, wchar_t *out_path, size_t cap);

/* Scans shell:AppsFolder + Start Menu .lnk files (must run on STA thread) */
BOOL as_catalog_refresh(BOOL show_all_shortcuts);
/* Thread-safe background STA scan: allocates snapshot array owned by caller (free() when done) */
BOOL as_catalog_scan_snapshot(BOOL show_all_shortcuts, AsAppEntry **out_entries, int *out_count);
/* Replaces global catalog on UI thread (takes ownership of heap array allocated by scan_snapshot) */
void as_catalog_replace_snapshot(AsAppEntry *entries, int count);
void as_catalog_shutdown(void);

int as_catalog_count(void);
const AsAppEntry *as_catalog_entries(void);

const AsAppEntry *as_catalog_find_by_aumid(const wchar_t *aumid);
const AsAppEntry *as_catalog_find_by_exe(const wchar_t *exe_path);
const AsAppEntry *as_catalog_find_by_name(const wchar_t *name1, const wchar_t *name2);

void as_catalog_pin_from_entry(const AsAppEntry *entry, AsPinnedApp *out_pin);

/* Dynamically resolves default browser + Notepad if installed, inserting after Explorer */
BOOL as_catalog_resolve_default_pins(AsConfig *cfg);

/* Fast binary snapshot cache (%LOCALAPPDATA%\AquaShell\app-catalog.cache) for <1 ms Spotlight startup */
BOOL as_catalog_save_cache(const wchar_t *cache_path, const AsAppEntry *entries, int count, BOOL show_all_shortcuts);
BOOL as_catalog_load_cache(const wchar_t *cache_path, BOOL expected_show_all, AsAppEntry **out_entries, int *out_count);

#endif
