#include "menubar_overlap.h"
#include "fullscreen.h"
#include "../apps/window_scan.h"
#include <dwmapi.h>
#include <wchar.h>

typedef struct {
    RECT bar;
    RECT monitor;
    HWND foreground;
    HWND shell;
    HWND desktop;
    HWND app;
    HWND capture;
} AsMenuOverlap;

static BOOL overlap_bounds(HWND window, RECT bar, RECT *bounds)
{
    RECT window_rect, intersection;
    if (!GetWindowRect(window, &window_rect) || !IntersectRect(&intersection, &bar, &window_rect)) return FALSE;

    RECT visible;
    if (SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_EXTENDED_FRAME_BOUNDS, &visible, sizeof(visible))) &&
        !IsRectEmpty(&visible)) window_rect = visible;
    if (!IntersectRect(&intersection, &bar, &window_rect)) return FALSE;
    *bounds = window_rect;
    return TRUE;
}

static BOOL is_shell_class(const wchar_t *name)
{
    static const wchar_t *const classes[] = {
        L"Progman", L"WorkerW", L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd",
        L"ForegroundStaging", L"MultitaskingViewFrame", L"TaskListThumbnailWnd", L"#32768",
    };
    if (wcsncmp(name, L"AquaShell.", 10) == 0) return TRUE;
    for (size_t i = 0; i < ARRAYSIZE(classes); i++) {
        if (_wcsicmp(name, classes[i]) == 0) return TRUE;
    }
    return FALSE;
}

static BOOL is_capture_process(DWORD pid)
{
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return FALSE;
    wchar_t path[AS_PATH_CAP];
    DWORD length = ARRAYSIZE(path);
    BOOL ok = QueryFullProcessImageNameW(process, 0, path, &length);
    CloseHandle(process);
    if (!ok) return FALSE;
    const wchar_t *name = wcsrchr(path, L'\\');
    name = name ? name + 1 : path;
    return _wcsicmp(name, L"SnippingTool.exe") == 0 || _wcsicmp(name, L"ScreenClippingHost.exe") == 0 ||
        _wcsicmp(name, L"ScreenSketch.exe") == 0;
}

static BOOL CALLBACK find_overlap(HWND window, LPARAM context)
{
    AsMenuOverlap *scan = (AsMenuOverlap *)context;
    if (window == scan->shell || window == scan->desktop || !IsWindowVisible(window) || IsIconic(window)) return TRUE;

    RECT bounds;
    if (!overlap_bounds(window, scan->bar, &bounds)) return TRUE;

    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    if (!pid || pid == GetCurrentProcessId()) return TRUE;

    DWORD style = (DWORD)GetWindowLongPtrW(window, GWL_STYLE);
    DWORD ex = (DWORD)GetWindowLongPtrW(window, GWL_EXSTYLE);
    const DWORD pass_through = WS_EX_LAYERED | WS_EX_TRANSPARENT;
    if ((style & WS_CHILD) || (ex & pass_through) == pass_through) return TRUE;

    wchar_t name[96];
    if (!GetClassNameW(window, name, ARRAYSIZE(name)) || is_shell_class(name)) return TRUE;

    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked) return TRUE;

    BOOL caption = (style & WS_CAPTION) == WS_CAPTION;
    BOOL transient = (ex & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE)) != 0;
    if (!caption && (style & WS_POPUP) && as_fullscreen_rect_covers_monitor(bounds, scan->monitor) &&
        (((ex & WS_EX_TOPMOST) && transient) || is_capture_process(pid))) {
        scan->capture = window;
    } else if ((!transient || (ex & WS_EX_APPWINDOW)) &&
        (caption || (style & WS_THICKFRAME) || (ex & WS_EX_APPWINDOW) || window == scan->foreground) &&
        as_apps_is_user_window(window)) {
        scan->app = window;
    }
    return TRUE;
}

HWND as_menubar_overlap_target(RECT bar, RECT monitor)
{
    if (IsRectEmpty(&bar) || IsRectEmpty(&monitor)) return NULL;
    AsMenuOverlap scan = { .bar = bar, .monitor = monitor, .foreground = GetForegroundWindow(),
        .shell = GetShellWindow(), .desktop = GetDesktopWindow() };
    EnumWindows(find_overlap, (LPARAM)&scan);
    return scan.app ? scan.app : scan.capture;
}
