#include "panel_launcher.h"
#include "control_center.h"
#include "calendar_panel.h"
#include "launchpad_panel.h"
#include "spotlight_panel.h"
#include "settings_panel.h"
#include "../core/log.h"
#include "../core/paths.h"
#include <shellapi.h>
#include <stdio.h>
#include <wchar.h>

static BOOL launch_self_panel(const wchar_t *flag, POINT anchor_phys, HWND prev_fg)
{
    wchar_t exe_path[AS_PATH_CAP];
    DWORD len = GetModuleFileNameW(NULL, exe_path, ARRAYSIZE(exe_path));
    if (len == 0 || len >= ARRAYSIZE(exe_path)) return FALSE;

    wchar_t cmd[AS_PATH_CAP + 128];
    if (prev_fg) {
        swprintf(cmd, ARRAYSIZE(cmd), L"\"%ls\" %ls %ld %ld %llX",
            exe_path, flag, (long)anchor_phys.x, (long)anchor_phys.y,
            (unsigned long long)(uintptr_t)prev_fg);
    } else {
        swprintf(cmd, ARRAYSIZE(cmd), L"\"%ls\" %ls %ld %ld",
            exe_path, flag, (long)anchor_phys.x, (long)anchor_phys.y);
    }

    STARTUPINFOW si = {0};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi = {0};
    if (!CreateProcessW(exe_path, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) {
        return FALSE;
    }
    AllowSetForegroundWindow(pi.dwProcessId);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return TRUE;
}

void as_panel_close_spotlight(BOOL restore_focus)
{
    HWND sp = FindWindowW(AS_SPOTLIGHT_PANEL_CLASS, NULL);
    if (sp) {
        PostMessageW(sp, restore_focus ? AS_MSG_SP_CLOSE_RESTORE : AS_MSG_SP_CLOSE_SILENT, 0, 0);
    }
}

void as_panel_close_launchpad(BOOL restore_focus)
{
    HWND lp = FindWindowW(AS_LAUNCHPAD_PANEL_CLASS, NULL);
    if (lp) {
        PostMessageW(lp, restore_focus ? AS_MSG_LP_CLOSE_RESTORE : AS_MSG_LP_CLOSE_SILENT, 0, 0);
    }
}

BOOL as_panel_toggle_control_center(POINT anchor_phys)
{
    as_panel_close_launchpad(FALSE);
    as_panel_close_spotlight(FALSE);
    HWND cal = FindWindowW(AS_CALENDAR_PANEL_CLASS, NULL);
    if (cal) PostMessageW(cal, WM_CLOSE, 0, 0);

    HWND existing = FindWindowW(AS_CONTROL_CENTER_CLASS, NULL);
    if (existing) {
        PostMessageW(existing, WM_CLOSE, 0, 0);
        return TRUE;
    }
    return launch_self_panel(L"--panel-control-center", anchor_phys, NULL);
}

BOOL as_panel_toggle_calendar(POINT anchor_phys)
{
    as_panel_close_launchpad(FALSE);
    as_panel_close_spotlight(FALSE);
    HWND cc = FindWindowW(AS_CONTROL_CENTER_CLASS, NULL);
    if (cc) PostMessageW(cc, WM_CLOSE, 0, 0);

    HWND existing = FindWindowW(AS_CALENDAR_PANEL_CLASS, NULL);
    if (existing) {
        PostMessageW(existing, WM_CLOSE, 0, 0);
        return TRUE;
    }
    return launch_self_panel(L"--panel-calendar", anchor_phys, NULL);
}

BOOL as_panel_toggle_launchpad(POINT cursor_phys, HWND prev_fg)
{
    HWND cc = FindWindowW(AS_CONTROL_CENTER_CLASS, NULL);
    if (cc) PostMessageW(cc, WM_CLOSE, 0, 0);
    HWND cal = FindWindowW(AS_CALENDAR_PANEL_CLASS, NULL);
    if (cal) PostMessageW(cal, WM_CLOSE, 0, 0);
    as_panel_close_spotlight(FALSE);

    HWND existing = FindWindowW(AS_LAUNCHPAD_PANEL_CLASS, NULL);
    if (existing) {
        PostMessageW(existing, AS_MSG_LP_CLOSE_RESTORE, 0, 0);
        return TRUE;
    }
    return launch_self_panel(L"--panel-launchpad", cursor_phys, prev_fg);
}

BOOL as_panel_toggle_spotlight(POINT cursor_phys, HWND prev_fg)
{
    HWND cc = FindWindowW(AS_CONTROL_CENTER_CLASS, NULL);
    if (cc) PostMessageW(cc, WM_CLOSE, 0, 0);
    HWND cal = FindWindowW(AS_CALENDAR_PANEL_CLASS, NULL);
    if (cal) PostMessageW(cal, WM_CLOSE, 0, 0);
    as_panel_close_launchpad(FALSE);

    HWND existing = FindWindowW(AS_SPOTLIGHT_PANEL_CLASS, NULL);
    if (existing) {
        PostMessageW(existing, AS_MSG_SP_CLOSE_RESTORE, 0, 0);
        return TRUE;
    }
    return launch_self_panel(L"--panel-spotlight", cursor_phys, prev_fg);
}

void as_panel_close_all_native(void)
{
    HWND cc = FindWindowW(AS_CONTROL_CENTER_CLASS, NULL);
    if (cc) PostMessageW(cc, WM_CLOSE, 0, 0);
    HWND cal = FindWindowW(AS_CALENDAR_PANEL_CLASS, NULL);
    if (cal) PostMessageW(cal, WM_CLOSE, 0, 0);
    as_panel_close_launchpad(FALSE);
    as_panel_close_spotlight(FALSE);
}

BOOL as_panel_open_settings(HWND owner, const char *page)
{
    (void)owner;
    as_panel_close_launchpad(FALSE);
    as_panel_close_spotlight(FALSE);

    /* Single Settings instance: focus the existing window and switch page */
    HWND existing = FindWindowW(AS_SETTINGS_PANEL_CLASS, NULL);
    if (existing) {
        DWORD pid = 0;
        GetWindowThreadProcessId(existing, &pid);
        if (pid) AllowSetForegroundWindow(pid);
        int page_idx = (page && page[0]) ? (int)as_settings_parse_page(page) : -1;
        PostMessageW(existing, AS_MSG_SETTINGS_SHOW_PAGE, (WPARAM)(INT_PTR)page_idx, 0);
        return TRUE;
    }

    wchar_t exe_path[AS_PATH_CAP];
    DWORD len = GetModuleFileNameW(NULL, exe_path, ARRAYSIZE(exe_path));
    if (len == 0 || len >= ARRAYSIZE(exe_path)) return FALSE;

    wchar_t cmd[AS_PATH_CAP + 64];
    const char *name = (page && page[0]) ? as_settings_page_name(as_settings_parse_page(page)) : "general";
    swprintf(cmd, ARRAYSIZE(cmd), L"\"%ls\" --panel-settings %hs", exe_path, name);

    STARTUPINFOW si = {0};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi = {0};
    if (!CreateProcessW(exe_path, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) {
        return FALSE;
    }
    AllowSetForegroundWindow(pi.dwProcessId);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return TRUE;
}

void as_panel_open(HWND owner, const wchar_t *panel_arg)
{
    if (!panel_arg || !panel_arg[0]) return;
    /* Every panel is native now (Milestone 8): no transitional panels\AquaShell.exe / .NET fallback. */
    if (_wcsnicmp(panel_arg, L"--native-settings", 17) == 0 || _wcsnicmp(panel_arg, L"--panel-settings", 16) == 0) {
        const wchar_t *sp = wcschr(panel_arg, L' ');
        char page[24] = {0};
        if (sp) WideCharToMultiByte(CP_UTF8, 0, sp + 1, -1, page, (int)sizeof(page), NULL, NULL);
        as_panel_open_settings(owner, page[0] ? page : NULL);
        return;
    }
    as_log_warn("Unknown panel request ignored (no transitional WPF panels in native mainline)");
}