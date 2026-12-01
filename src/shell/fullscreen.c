#include "fullscreen.h"
#include <dwmapi.h>
#include <shellapi.h>
#include <wchar.h>

#ifndef QUNS_RUNNING_D3D_FULL_SCREEN
#define QUNS_RUNNING_D3D_FULL_SCREEN 3
#endif
#ifndef QUNS_PRESENTATION_MODE
#define QUNS_PRESENTATION_MODE 4
#endif

BOOL as_fullscreen_rect_covers_monitor(RECT window_rc, RECT monitor_rc)
{
    const LONG tol = 1;
    return window_rc.left <= monitor_rc.left + tol &&
           window_rc.top <= monitor_rc.top + tol &&
           window_rc.right >= monitor_rc.right - tol &&
           window_rc.bottom >= monitor_rc.bottom - tol;
}

static BOOL is_shell_or_ignored_class(const wchar_t *cls)
{
    static const wchar_t *const k_ignored[] = {
        L"Progman",
        L"WorkerW",
        L"Shell_TrayWnd",
        L"Shell_SecondaryTrayWnd",
        L"XamlExplorerHostIslandWindow",
        L"ForegroundStaging",
        L"MultitaskingViewFrame",
        L"TaskListThumbnailWnd",
    };
    for (unsigned i = 0; i < ARRAYSIZE(k_ignored); i++) {
        if (!_wcsicmp(cls, k_ignored[i])) return TRUE;
    }
    return FALSE;
}

static BOOL is_ignored_process(DWORD pid)
{
    if (!pid || pid == GetCurrentProcessId()) return TRUE;

    HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!proc) return FALSE;

    wchar_t exe[MAX_PATH];
    DWORD len = ARRAYSIZE(exe);
    BOOL ok = QueryFullProcessImageNameW(proc, 0, exe, &len);
    CloseHandle(proc);
    if (!ok) return FALSE;

    const wchar_t *base = wcsrchr(exe, L'\\');
    base = base ? base + 1 : exe;

    static const wchar_t *const k_ignored_exes[] = {
        L"AquaShell.exe",
        L"AquaShell-NativePreview.exe",
        L"SearchHost.exe",
        L"StartMenuExperienceHost.exe",
        L"ShellExperienceHost.exe",
        L"TextInputHost.exe",
        L"LockApp.exe",
    };
    for (unsigned i = 0; i < ARRAYSIZE(k_ignored_exes); i++) {
        if (!_wcsicmp(base, k_ignored_exes[i])) return TRUE;
    }
    return FALSE;
}

BOOL as_fullscreen_classify_window(BOOL is_zoomed, DWORD style, DWORD ex_style,
    BOOL covers_monitor, BOOL is_quns_fullscreen, DWORD cloaked)
{
    if (cloaked != 0) {
        return FALSE;
    }
    if (is_quns_fullscreen) {
        return TRUE;
    }
    if (!covers_monitor) {
        return FALSE;
    }
    /* Ignore transient floating tool-window overlays (e.g. screenshot bars) unless D3D QUNS */
    if ((ex_style & WS_EX_TOOLWINDOW) != 0) {
        return FALSE;
    }
    BOOL has_caption = (style & WS_CAPTION) == WS_CAPTION;
    if (is_zoomed && has_caption) {
        return FALSE;
    }
    return TRUE;
}

BOOL as_fullscreen_is_window_fullscreen(HWND window, HMONITOR target_monitor, BOOL check_quns)
{
    if (!window || !IsWindow(window) || !IsWindowVisible(window) || IsIconic(window)) {
        return FALSE;
    }
    if (window == GetShellWindow() || window == GetDesktopWindow()) {
        return FALSE;
    }

    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked != 0) {
        return FALSE;
    }

    wchar_t cls[96] = {0};
    if (GetClassNameW(window, cls, ARRAYSIZE(cls)) > 0 && is_shell_or_ignored_class(cls)) {
        return FALSE;
    }

    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    if (is_ignored_process(pid)) {
        return FALSE;
    }

    HMONITOR win_mon = MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST);
    if (target_monitor && win_mon != target_monitor) {
        return FALSE;
    }

    MONITORINFO mi = {0};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(win_mon, &mi)) {
        return FALSE;
    }

    BOOL is_quns_fs = FALSE;
    if (check_quns) {
        QUERY_USER_NOTIFICATION_STATE quns = QUNS_ACCEPTS_NOTIFICATIONS;
        if (SUCCEEDED(SHQueryUserNotificationState(&quns)) &&
            ((int)quns == QUNS_RUNNING_D3D_FULL_SCREEN || (int)quns == QUNS_PRESENTATION_MODE)) {
            is_quns_fs = TRUE;
        }
    }

    BOOL covers = FALSE;
    if (!is_quns_fs) {
        RECT frame_rc = {0};
        if (SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_EXTENDED_FRAME_BOUNDS, &frame_rc, sizeof(frame_rc))) &&
            as_fullscreen_rect_covers_monitor(frame_rc, mi.rcMonitor)) {
            covers = TRUE;
        } else {
            RECT win_rc = {0};
            if (GetWindowRect(window, &win_rc) && as_fullscreen_rect_covers_monitor(win_rc, mi.rcMonitor)) {
                covers = TRUE;
            } else {
                RECT client_rc = {0};
                if (GetClientRect(window, &client_rc) && client_rc.right > 0 && client_rc.bottom > 0) {
                    MapWindowPoints(window, NULL, (POINT *)&client_rc, 2);
                    if (as_fullscreen_rect_covers_monitor(client_rc, mi.rcMonitor)) {
                        covers = TRUE;
                    }
                }
            }
        }
    }

    DWORD style = (DWORD)GetWindowLongPtrW(window, GWL_STYLE);
    DWORD ex_style = (DWORD)GetWindowLongPtrW(window, GWL_EXSTYLE);
    return as_fullscreen_classify_window(IsZoomed(window), style, ex_style, covers, is_quns_fs, cloaked);
}

BOOL as_fullscreen_detect_foreground(HMONITOR target_monitor)
{
    HWND fg = GetForegroundWindow();
    if (!fg) return FALSE;
    return as_fullscreen_is_window_fullscreen(fg, target_monitor, TRUE);
}
