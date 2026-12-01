#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <string.h>
#include <wchar.h>

#include "desktop.h"

#ifndef QUNS_RUNNING_D3D_FULL_SCREEN
#define QUNS_RUNNING_D3D_FULL_SCREEN 3
#endif
#ifndef QUNS_PRESENTATION_MODE
#define QUNS_PRESENTATION_MODE 4
#endif

typedef struct {
    HWND window;
    RECT rect;
    BOOL reserved;
} Reservation;
static Reservation bars[2];
static wchar_t journal[MAX_PATH];
static BOOL owns_taskbar;

static BOOL state_path(void)
{
    if (journal[0]) return TRUE;
    wchar_t folder[MAX_PATH];
    DWORD size = GetEnvironmentVariableW(L"LOCALAPPDATA", folder, ARRAYSIZE(folder));
    if (!size || size >= ARRAYSIZE(folder) - 36) return FALSE;
    lstrcatW(folder, L"\\AquaShell");
    if (!CreateDirectoryW(folder, NULL) && GetLastError() != ERROR_ALREADY_EXISTS) return FALSE;
    return swprintf(journal, ARRAYSIZE(journal), L"%ls\\native-taskbar.state", folder) > 0;
}

static DWORD taskbar_state(HWND taskbar)
{
    APPBARDATA data = {0};
    data.cbSize = sizeof(data);
    data.hWnd = taskbar;
    return (DWORD)SHAppBarMessage(ABM_GETSTATE, &data);
}

static BOOL set_taskbar_state(DWORD state)
{
    APPBARDATA data = {0};
    data.cbSize = sizeof(data);
    data.hWnd = FindWindowW(L"Shell_TrayWnd", NULL);
    if (!data.hWnd) return FALSE;
    data.lParam = state;
    SHAppBarMessage(ABM_SETSTATE, &data);
    return ((taskbar_state(data.hWnd) ^ state) & ABS_AUTOHIDE) == 0;
}

BOOL desktop_taskbar_is_hidden(void)
{
    HWND taskbar = FindWindowW(L"Shell_TrayWnd", NULL);
    return taskbar && (taskbar_state(taskbar) & ABS_AUTOHIDE) != 0;
}

static BOOL taskbar_preference(void)
{
    wchar_t path[MAX_PATH];
    DWORD len = GetEnvironmentVariableW(L"APPDATA", path, ARRAYSIZE(path));
    if (!len || len >= ARRAYSIZE(path) - 28) return TRUE;
    lstrcatW(path, L"\\AquaShell\\config.json");
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) return TRUE;
    char first[4096];
    DWORD used = 0;
    BOOL read = ReadFile(file, first, sizeof(first) - 1, &used, NULL);
    CloseHandle(file);
    if (!read) return TRUE;
    first[used] = 0;
    const char *property = strstr(first, "\"hideSystemTaskbar\"");
    if (!property) return TRUE;
    const char *value = strchr(property, ':');
    if (!value) return TRUE;
    value += 1;
    value += strspn(value, " \t\r\n");
    return strncmp(value, "false", 5) != 0;
}

static BOOL other_taskbar(void)
{
    HKEY patcher;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\ExplorerPatcher", 0, KEY_QUERY_VALUE, &patcher) == ERROR_SUCCESS) {
        RegCloseKey(patcher);
        return TRUE;
    }
    wchar_t path[MAX_PATH];
    DWORD len = ExpandEnvironmentStringsW(L"%ProgramFiles%\\StartAllBack", path, ARRAYSIZE(path));
    return len && len <= ARRAYSIZE(path) && GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES;
}

BOOL desktop_restore(void)
{
    if (!state_path()) return FALSE;
    HANDLE file = CreateFileW(journal, GENERIC_READ, FILE_SHARE_READ, NULL,
        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) return GetLastError() == ERROR_FILE_NOT_FOUND;
    DWORD data[2] = {0}, size = 0;
    BOOL valid = ReadFile(file, data, sizeof(data), &size, NULL) && size == sizeof(data) &&
        data[0] == 0x41515348 && (data[1] & ~(ABS_AUTOHIDE | ABS_ALWAYSONTOP)) == 0;
    CloseHandle(file);
    if (!valid || !set_taskbar_state(data[1])) return FALSE;
    owns_taskbar = FALSE;
    return DeleteFileW(journal);
}

BOOL desktop_start(void)
{
    HANDLE mainline = OpenMutexW(SYNCHRONIZE, FALSE, L"Local\\AquaShell");
    if (mainline) {
        CloseHandle(mainline);
        return FALSE;
    }
    HANDLE standard = OpenEventW(SYNCHRONIZE, FALSE, L"Local\\AquaShell.Quit");
    if (standard) {
        CloseHandle(standard);
        return FALSE;
    }
    if (!desktop_restore()) return FALSE;
    if (!taskbar_preference() || other_taskbar()) return FALSE;
    HWND taskbar = FindWindowW(L"Shell_TrayWnd", NULL);
    if (!taskbar || !state_path()) return FALSE;
    DWORD before = taskbar_state(taskbar);
    if (before & ABS_AUTOHIDE) return TRUE;

    HANDLE file = CreateFileW(journal, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) return FALSE;
    DWORD data[2] = {0x41515348, before}, size = 0;
    BOOL saved = WriteFile(file, data, sizeof(data), &size, NULL) &&
        size == sizeof(data) && FlushFileBuffers(file);
    CloseHandle(file);
    if (!saved) {
        DeleteFileW(journal);
        return FALSE;
    }
    owns_taskbar = TRUE;
    if (set_taskbar_state(before | ABS_AUTOHIDE)) return TRUE;
    desktop_restore();
    return FALSE;
}

RECT desktop_reserve(HWND window, UINT notification, UINT edge, RECT rect, int thickness)
{
    Reservation *bar = &bars[edge == ABE_TOP ? 0 : 1];
    APPBARDATA data = {0};
    data.cbSize = sizeof(data);
    data.hWnd = window;
    data.uCallbackMessage = notification;
    if (!bar->window && SHAppBarMessage(ABM_NEW, &data)) bar->window = window;
    if (edge == ABE_TOP) rect.bottom = rect.top + thickness;
    else rect.top = rect.bottom - thickness;
    if (!bar->window) return rect;

    data.uEdge = edge;
    data.rc = rect;
    SHAppBarMessage(ABM_QUERYPOS, &data);
    if (edge == ABE_TOP) data.rc.bottom = data.rc.top + thickness;
    else data.rc.top = data.rc.bottom - thickness;
    if (!bar->reserved || !EqualRect(&bar->rect, &data.rc)) {
        SHAppBarMessage(ABM_SETPOS, &data);
        bar->rect = data.rc;
        bar->reserved = TRUE;
    }
    return bar->rect;
}

void desktop_unreserve_bars(void)
{
    for (unsigned i = 0; i < ARRAYSIZE(bars); i++) {
        if (!bars[i].window) continue;
        if (IsWindow(bars[i].window)) {
            APPBARDATA data = {0};
            data.cbSize = sizeof(data);
            data.hWnd = bars[i].window;
            SHAppBarMessage(ABM_REMOVE, &data);
        }
        bars[i] = (Reservation){0};
    }
}

void desktop_remove_bars(void)
{
    desktop_unreserve_bars();
    if (owns_taskbar) desktop_restore();
}

static BOOL rect_covers_monitor(RECT window_rc, RECT monitor_rc)
{
    const LONG tol = 1;
    return window_rc.left <= monitor_rc.left + tol &&
           window_rc.top <= monitor_rc.top + tol &&
           window_rc.right >= monitor_rc.right - tol &&
           window_rc.bottom >= monitor_rc.bottom - tol;
}

BOOL desktop_is_fullscreen(HMONITOR target_monitor)
{
    HWND window = GetForegroundWindow();
    if (!window || !IsWindow(window) || !IsWindowVisible(window) || IsIconic(window)) return FALSE;
    if (window == GetShellWindow() || window == GetDesktopWindow()) return FALSE;

    wchar_t cls[96] = {0};
    if (GetClassNameW(window, cls, ARRAYSIZE(cls)) > 0) {
        static const wchar_t *const ignored_classes[] = {
            L"Progman", L"WorkerW", L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd",
            L"XamlExplorerHostIslandWindow", L"ForegroundStaging",
            L"MultitaskingViewFrame", L"TaskListThumbnailWnd",
        };
        for (unsigned i = 0; i < ARRAYSIZE(ignored_classes); i++) {
            if (!_wcsicmp(cls, ignored_classes[i])) return FALSE;
        }
    }

    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    if (!pid || pid == GetCurrentProcessId()) return FALSE;

    HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (proc) {
        wchar_t exe[MAX_PATH];
        DWORD len = ARRAYSIZE(exe);
        BOOL ok = QueryFullProcessImageNameW(proc, 0, exe, &len);
        CloseHandle(proc);
        if (ok) {
            const wchar_t *base = wcsrchr(exe, L'\\');
            base = base ? base + 1 : exe;
            static const wchar_t *const ignored_exes[] = {
                L"AquaShell.exe", L"AquaShell-NativePreview.exe",
                L"SearchHost.exe", L"StartMenuExperienceHost.exe",
                L"ShellExperienceHost.exe", L"TextInputHost.exe", L"LockApp.exe",
            };
            for (unsigned i = 0; i < ARRAYSIZE(ignored_exes); i++) {
                if (!_wcsicmp(base, ignored_exes[i])) return FALSE;
            }
        }
    }

    HMONITOR win_mon = MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST);
    if (target_monitor && win_mon != target_monitor) return FALSE;

    MONITORINFO mi = { sizeof(mi), {0}, {0}, 0 };
    if (!GetMonitorInfoW(win_mon, &mi)) return FALSE;

    QUERY_USER_NOTIFICATION_STATE quns = QUNS_ACCEPTS_NOTIFICATIONS;
    if (SUCCEEDED(SHQueryUserNotificationState(&quns)) &&
        ((int)quns == QUNS_RUNNING_D3D_FULL_SCREEN || (int)quns == QUNS_PRESENTATION_MODE)) {
        return TRUE;
    }

    LONG_PTR style = GetWindowLongPtrW(window, GWL_STYLE);
    BOOL has_caption = (style & WS_CAPTION) == WS_CAPTION;
    if (IsZoomed(window) && has_caption) return FALSE;

    RECT frame_rc = {0};
    if (SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_EXTENDED_FRAME_BOUNDS, &frame_rc, sizeof(frame_rc))) &&
        rect_covers_monitor(frame_rc, mi.rcMonitor)) {
        return TRUE;
    }

    RECT win_rc = {0};
    if (GetWindowRect(window, &win_rc) && rect_covers_monitor(win_rc, mi.rcMonitor)) {
        return TRUE;
    }

    RECT client_rc = {0};
    if (GetClientRect(window, &client_rc) && client_rc.right > 0 && client_rc.bottom > 0) {
        MapWindowPoints(window, NULL, (POINT *)&client_rc, 2);
        if (rect_covers_monitor(client_rc, mi.rcMonitor)) return TRUE;
    }

    return FALSE;
}
