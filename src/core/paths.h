#ifndef AQUASHELL_CORE_PATHS_H
#define AQUASHELL_CORE_PATHS_H

#include "../native/win32_common.h"

#ifdef __cplusplus
extern "C" {
#endif

BOOL as_paths_has_data_override(void);
BOOL as_paths_roaming_dir(wchar_t *buf, size_t cap, BOOL ensure_dir);
BOOL as_paths_local_dir(wchar_t *buf, size_t cap, BOOL ensure_dir);
BOOL as_paths_config_file(wchar_t *buf, size_t cap);
BOOL as_paths_config_file_ensure(wchar_t *buf, size_t cap, BOOL ensure_dir);
BOOL as_paths_taskbar_state_file(wchar_t *buf, size_t cap, BOOL ensure_dir);
BOOL as_paths_desktop_icon_shift_file(wchar_t *buf, size_t cap, BOOL ensure_dir);
BOOL as_paths_desktop_icon_backup_file(wchar_t *buf, size_t cap, BOOL ensure_dir);
BOOL as_paths_desktop_icon_display_file(wchar_t *buf, size_t cap, BOOL ensure_dir);
BOOL as_paths_native_taskbar_journal(wchar_t *buf, size_t cap, BOOL ensure_dir);
BOOL as_paths_wpf_taskbar_journal(wchar_t *buf, size_t cap);
BOOL as_paths_log_dir(wchar_t *buf, size_t cap, BOOL ensure_dir);
BOOL as_paths_icon_cache_dir(wchar_t *buf, size_t cap, BOOL ensure_dir);
BOOL as_paths_pin_shortcuts_dir(wchar_t *buf, size_t cap, BOOL ensure_dir);
BOOL as_paths_notes_dir(wchar_t *buf, size_t cap, BOOL ensure_dir);
BOOL as_paths_app_catalog_cache(wchar_t *buf, size_t cap, BOOL ensure_dir);
BOOL as_paths_file_index_cache(wchar_t *buf, size_t cap, BOOL ensure_dir);
BOOL as_paths_runtime_status_file(wchar_t *buf, size_t cap, BOOL ensure_dir);
BOOL as_paths_asset_file(const wchar_t *name, wchar_t *buf, size_t cap);
BOOL as_paths_exe_dir(wchar_t *buf, size_t cap);
BOOL as_paths_exe_file(wchar_t *buf, size_t cap);

#ifdef __cplusplus
}
#endif

#endif
