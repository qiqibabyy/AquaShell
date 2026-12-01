#include "autostart.h"
#include "paths.h"
#include "log.h"
#include <stdio.h>
#include <wchar.h>

static const wchar_t k_run_subkey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
static const wchar_t k_run_value[] = L"AquaShell";

BOOL as_autostart_build_command(const wchar_t *exe_path, wchar_t *out_cmd, size_t cap)
{
    if (!exe_path || !exe_path[0] || !out_cmd || cap < 24) return FALSE;
    int n = swprintf(out_cmd, cap, L"\"%ls\" --autostart", exe_path);
    return n > 0 && (size_t)n < cap;
}

BOOL as_autostart_is_enabled(void)
{
    HKEY hkey = NULL;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, k_run_subkey, 0, KEY_QUERY_VALUE, &hkey) != ERROR_SUCCESS) {
        return FALSE;
    }
    DWORD type = 0;
    wchar_t current[AS_PATH_CAP + 64] = {0};
    DWORD cb = sizeof(current);
    LSTATUS st = RegQueryValueExW(hkey, k_run_value, NULL, &type, (LPBYTE)current, &cb);
    RegCloseKey(hkey);
    return st == ERROR_SUCCESS && (type == REG_SZ || type == REG_EXPAND_SZ) && current[0] != 0;
}

BOOL as_autostart_sync(BOOL enable, BOOL skip_registry_write)
{
    if (skip_registry_write || as_paths_has_data_override()) return TRUE;

    wchar_t exe_path[AS_PATH_CAP];
    wchar_t desired[AS_PATH_CAP + 32];
    if (!as_paths_exe_file(exe_path, ARRAYSIZE(exe_path)) ||
        !as_autostart_build_command(exe_path, desired, ARRAYSIZE(desired))) {
        return FALSE;
    }

    HKEY hkey = NULL;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, k_run_subkey, 0, KEY_QUERY_VALUE | KEY_SET_VALUE, &hkey) != ERROR_SUCCESS) {
        return FALSE;
    }

    DWORD type = 0;
    wchar_t existing[AS_PATH_CAP + 64] = {0};
    DWORD cb = sizeof(existing);
    LSTATUS qst = RegQueryValueExW(hkey, k_run_value, NULL, &type, (LPBYTE)existing, &cb);
    BOOL has_existing = (qst == ERROR_SUCCESS && (type == REG_SZ || type == REG_EXPAND_SZ));

    BOOL ok = TRUE;
    if (enable) {
        if (!has_existing || _wcsicmp(existing, desired) != 0) {
            DWORD bytes = (DWORD)((wcslen(desired) + 1) * sizeof(wchar_t));
            LSTATUS wst = RegSetValueExW(hkey, k_run_value, 0, REG_SZ, (const BYTE *)desired, bytes);
            ok = (wst == ERROR_SUCCESS);
            if (ok) as_log_info("Enabled HKCU Run autostart");
            else as_log_warn("Failed to set HKCU Run autostart (status=%ld)", (long)wst);
        }
    } else {
        if (has_existing) {
            LSTATUS dst = RegDeleteValueW(hkey, k_run_value);
            ok = (dst == ERROR_SUCCESS || dst == ERROR_FILE_NOT_FOUND);
            if (ok) as_log_info("Removed HKCU Run autostart");
        }
    }

    RegCloseKey(hkey);
    return ok;
}
