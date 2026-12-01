#include "recovery.h"
#include "paths.h"
#include "config.h"
#include "log.h"
#include <ctype.h>
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <tlhelp32.h>
#include <wchar.h>

static BOOL g_owns_taskbar = FALSE;
static BOOL g_suppress_trays = FALSE;
static HWINEVENTHOOK g_tray_show_hook = NULL;

void as_recovery_encode_journal(DWORD taskbar_state, DWORD out_words[2])
{
    out_words[0] = AS_TASKBAR_JOURNAL_MAGIC;
    out_words[1] = taskbar_state & (ABS_AUTOHIDE | ABS_ALWAYSONTOP);
}

BOOL as_recovery_decode_journal(const void *bytes, size_t len, DWORD *out_state)
{
    if (!bytes || len != sizeof(DWORD) * 2 || !out_state) return FALSE;
    DWORD words[2] = {0};
    memcpy(words, bytes, sizeof(words));
    if (words[0] != AS_TASKBAR_JOURNAL_MAGIC) return FALSE;
    if ((words[1] & ~(DWORD)(ABS_AUTOHIDE | ABS_ALWAYSONTOP)) != 0) return FALSE;
    *out_state = words[1];
    return TRUE;
}

size_t as_recovery_format_state_json(DWORD original_state, char *out_utf8, size_t out_cap)
{
    DWORD masked = original_state & (ABS_AUTOHIDE | ABS_ALWAYSONTOP);
    BOOL orig_autohide = (masked & ABS_AUTOHIDE) != 0;

    SYSTEMTIME utc = {0};
    GetSystemTime(&utc);

    char tmp[256];
    int n = snprintf(
        tmp, sizeof(tmp),
        "{\"OriginalAutoHide\":%s,\"OriginalState\":%lu,\"SavedAt\":\"%04u-%02u-%02uT%02u:%02u:%02uZ\"}",
        orig_autohide ? "true" : "false",
        (unsigned long)masked,
        (unsigned)utc.wYear, (unsigned)utc.wMonth, (unsigned)utc.wDay,
        (unsigned)utc.wHour, (unsigned)utc.wMinute, (unsigned)utc.wSecond);
    if (n <= 0) return 0;
    size_t len = (size_t)n < sizeof(tmp) ? (size_t)n : sizeof(tmp) - 1;
    if (out_utf8 && out_cap > 0) {
        size_t copy = len < out_cap - 1 ? len : out_cap - 1;
        memcpy(out_utf8, tmp, copy);
        out_utf8[copy] = 0;
    }
    return len;
}

static const char *find_key_ci(const char *haystack, const char *needle)
{
    size_t nlen = strlen(needle);
    for (const char *p = haystack; *p; p++) {
        size_t i = 0;
        while (i < nlen && p[i] && tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) {
            i++;
        }
        if (i == nlen) return p;
    }
    return NULL;
}

BOOL as_recovery_parse_wpf_json(const char *json, size_t len, DWORD *out_state)
{
    if (!json || !len || !out_state) return FALSE;
    char buf[1024];
    size_t copy_len = len < sizeof(buf) - 1 ? len : sizeof(buf) - 1;
    memcpy(buf, json, copy_len);
    buf[copy_len] = 0;

    const char *auto_key = find_key_ci(buf, "\"OriginalAutoHide\"");
    if (!auto_key) return FALSE;
    const char *colon = strchr(auto_key, ':');
    if (!colon) return FALSE;
    colon += 1;
    colon += strspn(colon, " \t\r\n");

    BOOL orig_autohide = FALSE;
    if (!strncmp(colon, "true", 4)) orig_autohide = TRUE;
    else if (!strncmp(colon, "false", 5)) orig_autohide = FALSE;
    else return FALSE;

    DWORD base_state = ABS_ALWAYSONTOP;
    const char *state_key = find_key_ci(buf, "\"OriginalState\"");
    if (state_key) {
        const char *sc = strchr(state_key, ':');
        if (sc) {
            sc += 1;
            sc += strspn(sc, " \t\r\n");
            char *endp = NULL;
            unsigned long parsed = strtoul(sc, &endp, 10);
            if (endp != sc) base_state = (DWORD)parsed & (ABS_AUTOHIDE | ABS_ALWAYSONTOP);
        }
    }

    *out_state = orig_autohide ? (base_state | ABS_AUTOHIDE) : (base_state & ~(DWORD)ABS_AUTOHIDE);
    return TRUE;
}

BOOL as_recovery_parse_hide_taskbar_config(const char *json, size_t len)
{
    if (!json || !len) return TRUE;
    AsConfig *cfg = (AsConfig *)calloc(1, sizeof(AsConfig));
    if (cfg) {
        BOOL ok = as_config_parse_json(json, len, cfg);
        BOOL hide = cfg->general.hide_system_taskbar;
        free(cfg);
        if (ok) return hide;
    }

    char buf[4096];
    size_t copy_len = len < sizeof(buf) - 1 ? len : sizeof(buf) - 1;
    memcpy(buf, json, copy_len);
    buf[copy_len] = 0;

    const char *prop = find_key_ci(buf, "\"hideSystemTaskbar\"");
    if (!prop) return TRUE;
    const char *val = strchr(prop, ':');
    if (!val) return TRUE;
    val += 1;
    val += strspn(val, " \t\r\n");
    return strncmp(val, "false", 5) != 0;
}

/* AquaShell may own a "Shell_TrayWnd" of its own (menu-bar tray host), so
 * never trust FindWindow(): pick the first Shell_TrayWnd from another process. */
static HWND find_explorer_tray(void)
{
    DWORD self = GetCurrentProcessId();
    HWND h = NULL;
    while ((h = FindWindowExW(NULL, h, L"Shell_TrayWnd", NULL)) != NULL) {
        DWORD pid = 0;
        GetWindowThreadProcessId(h, &pid);
        if (pid != self && !GetPropW(h, L"AquaShell.TrayHost")) return h;
    }
    return NULL;
}

static DWORD query_taskbar_state(HWND taskbar)
{
    APPBARDATA data = {0};
    data.cbSize = sizeof(data);
    data.hWnd = taskbar;
    return (DWORD)SHAppBarMessage(ABM_GETSTATE, &data);
}

static BOOL apply_taskbar_state(DWORD desired_state)
{
    HWND taskbar = find_explorer_tray();
    if (!taskbar) return FALSE;
    APPBARDATA data = {0};
    data.cbSize = sizeof(data);
    data.hWnd = taskbar;
    data.lParam = (LPARAM)desired_state;
    SHAppBarMessage(ABM_SETSTATE, &data);
    return ((query_taskbar_state(taskbar) ^ desired_state) & ABS_AUTOHIDE) == 0;
}


static BOOL is_explorer_tray_window(HWND hwnd)
{
    wchar_t cls[64];
    if (!hwnd || !IsWindow(hwnd)) return FALSE;
    DWORD owner_pid = 0;
    GetWindowThreadProcessId(hwnd, &owner_pid);
    if (owner_pid == GetCurrentProcessId() || GetPropW(hwnd, L"AquaShell.TrayHost")) return FALSE;
    if (!GetClassNameW(hwnd, cls, ARRAYSIZE(cls))) return FALSE;
    return _wcsicmp(cls, L"Shell_TrayWnd") == 0 ||
           _wcsicmp(cls, L"Shell_SecondaryTrayWnd") == 0;
}

static void for_each_explorer_tray(void (*fn)(HWND))
{
    HWND tray = find_explorer_tray();
    if (tray) fn(tray);
    HWND sec = NULL;
    while ((sec = FindWindowExW(NULL, sec, L"Shell_SecondaryTrayWnd", NULL)) != NULL) {
        fn(sec);
    }
}

static void hide_tray_hwnd(HWND hwnd)
{
    if (IsWindowVisible(hwnd)) ShowWindow(hwnd, SW_HIDE);
}

static void show_tray_hwnd(HWND hwnd)
{
    ShowWindow(hwnd, SW_SHOWNOACTIVATE);
}

static void hide_all_explorer_trays(void)
{
    for_each_explorer_tray(hide_tray_hwnd);
}

static void show_all_explorer_trays(void)
{
    for_each_explorer_tray(show_tray_hwnd);
}

static void CALLBACK on_explorer_tray_show(
    HWINEVENTHOOK hook, DWORD event, HWND hwnd,
    LONG object, LONG child, DWORD thread, DWORD time)
{
    (void)hook; (void)event; (void)child; (void)thread; (void)time;
    if (!g_suppress_trays || !hwnd) return;
    if (object != OBJID_WINDOW && object != OBJID_CLIENT) return;
    HWND root = GetAncestor(hwnd, GA_ROOT);
    if (is_explorer_tray_window(hwnd) || is_explorer_tray_window(root)) {
        hide_all_explorer_trays();
    }
}

static void stop_tray_suppression(BOOL show_again)
{
    g_suppress_trays = FALSE;
    if (g_tray_show_hook) {
        UnhookWinEvent(g_tray_show_hook);
        g_tray_show_hook = NULL;
    }
    if (show_again) show_all_explorer_trays();
}

static void start_tray_suppression(void)
{
    g_suppress_trays = TRUE;
    hide_all_explorer_trays();
    if (!g_tray_show_hook) {
        g_tray_show_hook = SetWinEventHook(
            EVENT_OBJECT_SHOW, EVENT_OBJECT_SHOW,
            NULL, on_explorer_tray_show, 0, 0, WINEVENT_OUTOFCONTEXT);
        if (!g_tray_show_hook) {
            as_log_warn("SetWinEventHook(EVENT_OBJECT_SHOW) failed; falling back to timer re-hide");
        }
    }
}

void as_taskbar_suppress_tick(void)
{
    if (!g_suppress_trays) return;
    hide_all_explorer_trays();
}

void as_taskbar_on_taskbar_created(void)
{
    if (!g_owns_taskbar || !as_taskbar_hide_preference()) return;
    HWND taskbar = find_explorer_tray();
    if (taskbar) {
        DWORD current = query_taskbar_state(taskbar);
        if ((current & ABS_AUTOHIDE) == 0) {
            apply_taskbar_state(current | ABS_AUTOHIDE);
        }
    }
    start_tray_suppression();
}

static void broadcast_workarea_refresh(void)
{
    DWORD_PTR result = 0;
    SendMessageTimeoutW(
        HWND_BROADCAST,
        WM_SETTINGCHANGE,
        SPI_SETWORKAREA,
        0,
        SMTO_ABORTIFHUNG | SMTO_NORMAL,
        300,
        &result);
}

BOOL as_taskbar_is_hidden(void)
{
    HWND taskbar = find_explorer_tray();
    return taskbar && (query_taskbar_state(taskbar) & ABS_AUTOHIDE) != 0;
}

BOOL as_taskbar_hide_preference(void)
{
    return as_config_store_get()->general.hide_system_taskbar;
}

static BOOL reg_key_exists_hkcu(const wchar_t *subkey)
{
    HKEY h = NULL;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, subkey, 0, KEY_QUERY_VALUE, &h) == ERROR_SUCCESS) {
        RegCloseKey(h);
        return TRUE;
    }
    return FALSE;
}

static void copy_name(wchar_t *out_name, size_t cap, const wchar_t *src)
{
    if (out_name && cap > 0) lstrcpynW(out_name, src, (int)cap);
}

BOOL as_taskbar_third_party_detected(wchar_t *out_name, size_t cap)
{
    if (out_name && cap > 0) out_name[0] = 0;

    if (reg_key_exists_hkcu(L"Software\\ExplorerPatcher")) {
        copy_name(out_name, cap, L"ExplorerPatcher");
        return TRUE;
    }

    wchar_t path[AS_PATH_CAP];
    DWORD len = ExpandEnvironmentStringsW(L"%ProgramFiles%\\StartAllBack", path, ARRAYSIZE(path));
    if ((len && len <= ARRAYSIZE(path) && GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES) ||
        reg_key_exists_hkcu(L"Software\\StartIsBack")) {
        copy_name(out_name, cap, L"StartAllBack");
        return TRUE;
    }

    if (FindWindowW(L"RetroBarTaskbar", NULL)) {
        copy_name(out_name, cap, L"RetroBar");
        return TRUE;
    }

    /* Single process snapshot scan for all known taskbar/dock replacement processes */
    static const struct {
        const wchar_t *exe;
        const wchar_t *label;
    } k_known[] = {
        { L"ep_dwm.exe",          L"ExplorerPatcher" },
        { L"StartAllBackCfg.exe", L"StartAllBack" },
        { L"seelen-ui.exe",       L"Seelen UI" },
        { L"SeelenUI.exe",        L"Seelen UI" },
        { L"Dock_64.exe",         L"MyDockFinder" },
        { L"MyDockFinder.exe",    L"MyDockFinder" },
        { L"RetroBar.exe",        L"RetroBar" },
        { L"CairoDesktop.exe",    L"Cairo Shell" },
        { L"RoundedTB.exe",       L"RoundedTB" },
        { L"TaskbarX.exe",        L"TaskbarX" },
    };

    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap != INVALID_HANDLE_VALUE) {
        PROCESSENTRY32W pe = {0};
        pe.dwSize = sizeof(pe);
        if (Process32FirstW(snap, &pe)) {
            do {
                for (unsigned i = 0; i < ARRAYSIZE(k_known); i++) {
                    if (!_wcsicmp(pe.szExeFile, k_known[i].exe)) {
                        copy_name(out_name, cap, k_known[i].label);
                        CloseHandle(snap);
                        return TRUE;
                    }
                }
            } while (Process32NextW(snap, &pe));
        }
        CloseHandle(snap);
    }

    return FALSE;
}

BOOL as_recovery_has_pending(void)
{
    wchar_t path[AS_PATH_CAP];
    if (as_paths_taskbar_state_file(path, ARRAYSIZE(path), FALSE) &&
        GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES) {
        return TRUE;
    }
    if (as_paths_native_taskbar_journal(path, ARRAYSIZE(path), FALSE) &&
        GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES) {
        return TRUE;
    }
    return FALSE;
}

static BOOL read_saved_unified_state(DWORD *out_state)
{
    wchar_t journal[AS_PATH_CAP];
    if (!as_paths_taskbar_state_file(journal, ARRAYSIZE(journal), FALSE)) return FALSE;
    HANDLE file = CreateFileW(journal, GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) return FALSE;

    char json[1024];
    DWORD bytes_read = 0;
    BOOL ok_read = ReadFile(file, json, sizeof(json) - 1, &bytes_read, NULL);
    CloseHandle(file);
    if (!ok_read || bytes_read == 0) return FALSE;
    return as_recovery_parse_wpf_json(json, bytes_read, out_state);
}

static BOOL write_saved_unified_state_atomic(DWORD original_state)
{
    wchar_t dst[AS_PATH_CAP], tmp[AS_PATH_CAP];
    if (!as_paths_taskbar_state_file(dst, ARRAYSIZE(dst), TRUE)) return FALSE;
    if (swprintf(tmp, ARRAYSIZE(tmp), L"%ls.tmp", dst) <= 0) return FALSE;

    char json[256];
    size_t len = as_recovery_format_state_json(original_state, json, sizeof(json));
    if (len == 0) return FALSE;

    HANDLE h = CreateFileW(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return FALSE;

    DWORD written = 0;
    BOOL ok = WriteFile(h, json, (DWORD)len, &written, NULL) &&
              written == (DWORD)len &&
              FlushFileBuffers(h);
    CloseHandle(h);
    if (!ok) {
        DeleteFileW(tmp);
        return FALSE;
    }

    if (!MoveFileExW(tmp, dst, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(tmp);
        return FALSE;
    }
    return TRUE;
}

static BOOL restore_unified_state(void)
{
    wchar_t journal[AS_PATH_CAP];
    if (!as_paths_taskbar_state_file(journal, ARRAYSIZE(journal), FALSE)) return FALSE;
    if (GetFileAttributesW(journal) == INVALID_FILE_ATTRIBUTES) return TRUE;

    DWORD target_state = 0;
    if (!read_saved_unified_state(&target_state)) {
        as_log_warn("Corrupt taskbar-state.json removed");
        DeleteFileW(journal);
        return TRUE;
    }

    if (!apply_taskbar_state(target_state)) {
        as_log_warn("Failed to restore taskbar state; keeping taskbar-state.json for retry");
        return FALSE;
    }

    DeleteFileW(journal);
    as_log_info("System taskbar restored from taskbar-state.json (autoHide=%d)",
        (target_state & ABS_AUTOHIDE) != 0 ? 1 : 0);
    return TRUE;
}

static BOOL restore_legacy_native_journal(void)
{
    wchar_t journal[AS_PATH_CAP];
    if (!as_paths_native_taskbar_journal(journal, ARRAYSIZE(journal), FALSE)) return FALSE;
    HANDLE file = CreateFileW(journal, GENERIC_READ, FILE_SHARE_READ, NULL,
        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) {
        return GetLastError() == ERROR_FILE_NOT_FOUND;
    }
    DWORD raw[2] = {0};
    DWORD bytes_read = 0;
    BOOL ok_read = ReadFile(file, raw, sizeof(raw), &bytes_read, NULL);
    CloseHandle(file);

    DWORD target_state = 0;
    if (!ok_read || !as_recovery_decode_journal(raw, bytes_read, &target_state)) {
        DeleteFileW(journal);
        return TRUE;
    }
    if (!apply_taskbar_state(target_state)) {
        return FALSE;
    }
    DeleteFileW(journal);
    as_log_info("Migrated and restored legacy native-taskbar.state");
    return TRUE;
}

BOOL as_recovery_restore(void)
{
    /* Stop re-hiding first so ShowWindow below is not immediately undone. */
    stop_tray_suppression(FALSE);
    BOOL ok_legacy = restore_legacy_native_journal();
    BOOL ok_unified = restore_unified_state();
    show_all_explorer_trays();
    if (ok_legacy && ok_unified) {
        g_owns_taskbar = FALSE;
        return TRUE;
    }
    return FALSE;
}

static BOOL process_exists_by_name(const wchar_t *exe_name)
{
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return FALSE;
    PROCESSENTRY32W pe = {0};
    pe.dwSize = sizeof(pe);
    BOOL found = FALSE;
    if (Process32FirstW(snap, &pe)) {
        do {
            if (!_wcsicmp(pe.szExeFile, exe_name)) {
                found = TRUE;
                break;
            }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return found;
}

static void restart_explorer_shell(void)
{
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap != INVALID_HANDLE_VALUE) {
        PROCESSENTRY32W pe = {0};
        pe.dwSize = sizeof(pe);
        if (Process32FirstW(snap, &pe)) {
            do {
                if (!_wcsicmp(pe.szExeFile, L"explorer.exe")) {
                    HANDLE proc = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, pe.th32ProcessID);
                    if (proc) {
                        TerminateProcess(proc, 0);
                        WaitForSingleObject(proc, 5000);
                        CloseHandle(proc);
                    }
                }
            } while (Process32NextW(snap, &pe));
        }
        CloseHandle(snap);
    }
    Sleep(800);
    if (!process_exists_by_name(L"explorer.exe")) {
        ShellExecuteW(NULL, L"open", L"explorer.exe", NULL, NULL, SW_SHOWNORMAL);
    }
    as_log_info("explorer.exe restarted by recovery");
}

BOOL as_recovery_run_cli(BOOL restart_explorer)
{
    as_log_info("Running recovery (restartExplorer=%d)", restart_explorer ? 1 : 0);
    BOOL ok = TRUE;
    if (as_recovery_has_pending()) {
        ok = as_recovery_restore();
    } else {
        HWND taskbar = find_explorer_tray();
        if (taskbar) {
            DWORD current = query_taskbar_state(taskbar);
            if (current & ABS_AUTOHIDE) {
                ok = apply_taskbar_state(current & ~(DWORD)ABS_AUTOHIDE);
            }
        }
    }
    show_all_explorer_trays();
    broadcast_workarea_refresh();
    if (restart_explorer) {
        restart_explorer_shell();
    }
    return ok;
}

BOOL as_taskbar_acquire_autohide(void)
{
    /* Migrate any legacy binary file first */
    restore_legacy_native_journal();

    if (!as_taskbar_hide_preference()) {
        as_recovery_restore();
        return FALSE;
    }

    wchar_t third_party[64] = {0};
    if (as_taskbar_third_party_detected(third_party, ARRAYSIZE(third_party))) {
        char tp_utf8[128] = {0};
        WideCharToMultiByte(CP_UTF8, 0, third_party, -1, tp_utf8, sizeof(tp_utf8), NULL, NULL);
        as_log_warn("Third-party taskbar detected (%s); leaving Windows taskbar unmodified", tp_utf8);
        return FALSE;
    }

    HWND taskbar = find_explorer_tray();
    if (!taskbar) {
        as_log_warn("Shell_TrayWnd not found; skipping taskbar auto-hide");
        return FALSE;
    }

    DWORD current = query_taskbar_state(taskbar);

    /* If an earlier crashed run left taskbar-state.json, keep its OriginalState as the true baseline */
    DWORD saved_state = 0;
    if (!read_saved_unified_state(&saved_state)) {
        if (!write_saved_unified_state_atomic(current)) {
            as_log_error("Failed to write taskbar-state.json before modifying taskbar");
            return FALSE;
        }
    } else {
        as_log_info("Preserved existing taskbar-state.json from unfinished previous session");
    }

    g_owns_taskbar = TRUE;
    if ((current & ABS_AUTOHIDE) != 0 || apply_taskbar_state(current | ABS_AUTOHIDE)) {
        start_tray_suppression();
        as_log_info("System taskbar set to auto-hide and Explorer trays suppressed");
        return TRUE;
    }

    as_log_warn("Could not switch system taskbar to auto-hide; rolling back state file");
    as_recovery_restore();
    return FALSE;
}

void as_taskbar_release_with_policy(BOOL restore_on_exit)
{
    if (!g_owns_taskbar) {
        stop_tray_suppression(TRUE);
        return;
    }
    if (restore_on_exit) {
        as_recovery_restore();
    } else {
        /* Keep current ABM state but always unhide Explorer trays so the user is not stuck. */
        stop_tray_suppression(TRUE);
        wchar_t journal[AS_PATH_CAP];
        if (as_paths_taskbar_state_file(journal, ARRAYSIZE(journal), FALSE)) {
            DeleteFileW(journal);
        }
        g_owns_taskbar = FALSE;
    }
}

void as_taskbar_release_on_exit(void)
{
    as_taskbar_release_with_policy(as_config_store_get()->general.restore_taskbar_on_exit);
}
