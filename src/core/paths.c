#include "paths.h"
#include <stdio.h>
#include <wchar.h>

static BOOL ensure_directory_tree(const wchar_t *dir)
{
    if (!dir || !dir[0]) return FALSE;
    DWORD attrs = GetFileAttributesW(dir);
    if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY)) return TRUE;

    wchar_t temp[AS_PATH_CAP];
    if (wcslen(dir) >= ARRAYSIZE(temp)) return FALSE;
    wcscpy(temp, dir);

    for (wchar_t *p = temp + 3; *p; p++) {
        if (*p == L'\\' || *p == L'/') {
            wchar_t saved = *p;
            *p = 0;
            CreateDirectoryW(temp, NULL);
            *p = saved;
        }
    }
    if (CreateDirectoryW(temp, NULL) || GetLastError() == ERROR_ALREADY_EXISTS) return TRUE;
    return FALSE;
}

BOOL as_paths_has_data_override(void)
{
    wchar_t override_root[AS_PATH_CAP];
    DWORD len = GetEnvironmentVariableW(L"AQUASHELL_DATA_DIR", override_root, ARRAYSIZE(override_root));
    return len > 0 && len < ARRAYSIZE(override_root);
}

static BOOL resolve_profile_subdir(const wchar_t *env_name, const wchar_t *override_leaf,
    wchar_t *buf, size_t cap, BOOL ensure_dir)
{
    if (!buf || cap < 16) return FALSE;
    wchar_t base[AS_PATH_CAP];
    DWORD override_len = GetEnvironmentVariableW(L"AQUASHELL_DATA_DIR", base, ARRAYSIZE(base));
    int written = -1;
    if (override_len > 0 && override_len < ARRAYSIZE(base)) {
        written = swprintf(buf, cap, L"%ls\\%ls", base, override_leaf);
    } else {
        DWORD env_len = GetEnvironmentVariableW(env_name, base, ARRAYSIZE(base));
        if (!env_len || env_len >= ARRAYSIZE(base)) return FALSE;
        written = swprintf(buf, cap, L"%ls\\AquaShell", base);
    }
    if (written <= 0 || (size_t)written >= cap) return FALSE;
    return ensure_dir ? ensure_directory_tree(buf) : TRUE;
}

BOOL as_paths_roaming_dir(wchar_t *buf, size_t cap, BOOL ensure_dir)
{
    return resolve_profile_subdir(L"APPDATA", L"roaming", buf, cap, ensure_dir);
}

BOOL as_paths_local_dir(wchar_t *buf, size_t cap, BOOL ensure_dir)
{
    return resolve_profile_subdir(L"LOCALAPPDATA", L"local", buf, cap, ensure_dir);
}

BOOL as_paths_config_file_ensure(wchar_t *buf, size_t cap, BOOL ensure_dir)
{
    wchar_t dir[AS_PATH_CAP];
    if (!as_paths_roaming_dir(dir, ARRAYSIZE(dir), ensure_dir)) return FALSE;
    int written = swprintf(buf, cap, L"%ls\\config.json", dir);
    return written > 0 && (size_t)written < cap;
}

BOOL as_paths_config_file(wchar_t *buf, size_t cap)
{
    return as_paths_config_file_ensure(buf, cap, FALSE);
}

BOOL as_paths_taskbar_state_file(wchar_t *buf, size_t cap, BOOL ensure_dir)
{
    wchar_t dir[AS_PATH_CAP];
    if (!as_paths_local_dir(dir, ARRAYSIZE(dir), ensure_dir)) return FALSE;
    int written = swprintf(buf, cap, L"%ls\\taskbar-state.json", dir);
    return written > 0 && (size_t)written < cap;
}

BOOL as_paths_desktop_icon_shift_file(wchar_t *buf, size_t cap, BOOL ensure_dir)
{
    wchar_t dir[AS_PATH_CAP];
    if (!as_paths_local_dir(dir, ARRAYSIZE(dir), ensure_dir)) return FALSE;
    int written = swprintf(buf, cap, L"%ls\\desktop-icon-shift.json", dir);
    return written > 0 && (size_t)written < cap;
}

BOOL as_paths_desktop_icon_backup_file(wchar_t *buf, size_t cap, BOOL ensure_dir)
{
    wchar_t dir[AS_PATH_CAP];
    if (!as_paths_local_dir(dir, ARRAYSIZE(dir), ensure_dir)) return FALSE;
    int written = swprintf(buf, cap, L"%ls\\desktop-icon-macos-backup.json", dir);
    return written > 0 && (size_t)written < cap;
}

BOOL as_paths_desktop_icon_display_file(wchar_t *buf, size_t cap, BOOL ensure_dir)
{
    wchar_t dir[AS_PATH_CAP];
    if (!as_paths_local_dir(dir, ARRAYSIZE(dir), ensure_dir)) return FALSE;
    int written = swprintf(buf, cap, L"%ls\\desktop-icon-display.txt", dir);
    return written > 0 && (size_t)written < cap;
}

BOOL as_paths_native_taskbar_journal(wchar_t *buf, size_t cap, BOOL ensure_dir)
{
    wchar_t dir[AS_PATH_CAP];
    if (!as_paths_local_dir(dir, ARRAYSIZE(dir), ensure_dir)) return FALSE;
    int written = swprintf(buf, cap, L"%ls\\native-taskbar.state", dir);
    return written > 0 && (size_t)written < cap;
}

BOOL as_paths_wpf_taskbar_journal(wchar_t *buf, size_t cap)
{
    return as_paths_taskbar_state_file(buf, cap, FALSE);
}

BOOL as_paths_log_dir(wchar_t *buf, size_t cap, BOOL ensure_dir)
{
    wchar_t local[AS_PATH_CAP];
    if (!as_paths_local_dir(local, ARRAYSIZE(local), ensure_dir)) return FALSE;
    int written = swprintf(buf, cap, L"%ls\\logs", local);
    if (written <= 0 || (size_t)written >= cap) return FALSE;
    return ensure_dir ? ensure_directory_tree(buf) : TRUE;
}

BOOL as_paths_icon_cache_dir(wchar_t *buf, size_t cap, BOOL ensure_dir)
{
    wchar_t local[AS_PATH_CAP];
    if (!as_paths_local_dir(local, ARRAYSIZE(local), ensure_dir)) return FALSE;
    int written = swprintf(buf, cap, L"%ls\\icon-cache", local);
    if (written <= 0 || (size_t)written >= cap) return FALSE;
    return ensure_dir ? ensure_directory_tree(buf) : TRUE;
}

BOOL as_paths_pin_shortcuts_dir(wchar_t *buf, size_t cap, BOOL ensure_dir)
{
    wchar_t roaming[AS_PATH_CAP];
    if (!as_paths_roaming_dir(roaming, ARRAYSIZE(roaming), FALSE)) return FALSE;
    int written = swprintf(buf, cap, L"%ls\\pin-shortcuts", roaming);
    if (written <= 0 || (size_t)written >= cap) return FALSE;
    return ensure_dir ? ensure_directory_tree(buf) : TRUE;
}

BOOL as_paths_notes_dir(wchar_t *buf, size_t cap, BOOL ensure_dir)
{
    wchar_t roaming[AS_PATH_CAP];
    if (!as_paths_roaming_dir(roaming, ARRAYSIZE(roaming), ensure_dir)) return FALSE;
    int written = swprintf(buf, cap, L"%ls\\notes", roaming);
    if (written <= 0 || (size_t)written >= cap) return FALSE;
    return ensure_dir ? ensure_directory_tree(buf) : TRUE;
}

BOOL as_paths_app_catalog_cache(wchar_t *buf, size_t cap, BOOL ensure_dir)
{
    wchar_t local[AS_PATH_CAP];
    if (!as_paths_local_dir(local, ARRAYSIZE(local), ensure_dir)) return FALSE;
    int written = swprintf(buf, cap, L"%ls\\app-catalog.cache", local);
    return written > 0 && (size_t)written < cap;
}

BOOL as_paths_file_index_cache(wchar_t *buf, size_t cap, BOOL ensure_dir)
{
    wchar_t local[AS_PATH_CAP];
    if (!as_paths_local_dir(local, ARRAYSIZE(local), ensure_dir)) return FALSE;
    int written = swprintf(buf, cap, L"%ls\\file-index.cache", local);
    return written > 0 && (size_t)written < cap;
}

BOOL as_paths_runtime_status_file(wchar_t *buf, size_t cap, BOOL ensure_dir)
{
    wchar_t local[AS_PATH_CAP];
    if (!as_paths_local_dir(local, ARRAYSIZE(local), ensure_dir)) return FALSE;
    int written = swprintf(buf, cap, L"%ls\\runtime-status.txt", local);
    return written > 0 && (size_t)written < cap;
}

BOOL as_paths_exe_file(wchar_t *buf, size_t cap)
{
    if (!buf || cap < 4) return FALSE;
    DWORD len = GetModuleFileNameW(NULL, buf, (DWORD)cap);
    return len > 0 && len < (DWORD)cap;
}

BOOL as_paths_exe_dir(wchar_t *buf, size_t cap)
{
    if (!as_paths_exe_file(buf, cap)) return FALSE;
    wchar_t *sep = wcsrchr(buf, L'\\');
    if (!sep) return FALSE;
    *sep = 0;
    return TRUE;
}

BOOL as_paths_asset_file(const wchar_t *name, wchar_t *buf, size_t cap)
{
    if (!name || !name[0] || !buf || cap < 16) return FALSE;
    wchar_t exe_dir[AS_PATH_CAP];
    if (!as_paths_exe_dir(exe_dir, ARRAYSIZE(exe_dir))) return FALSE;

    int written = swprintf(buf, cap, L"%ls\\assets\\%ls", exe_dir, name);
    if (written > 0 && (size_t)written < cap && GetFileAttributesW(buf) != INVALID_FILE_ATTRIBUTES) {
        return TRUE;
    }

    written = swprintf(buf, cap, L"%ls\\..\\..\\assets\\%ls", exe_dir, name);
    if (written > 0 && (size_t)written < cap && GetFileAttributesW(buf) != INVALID_FILE_ATTRIBUTES) {
        return TRUE;
    }
    return FALSE;
}
