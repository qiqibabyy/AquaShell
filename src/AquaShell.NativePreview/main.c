#define WIN32_LEAN_AND_MEAN
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif

#include <windows.h>
#include <windowsx.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <stdlib.h>
#include <wchar.h>
#include "dock_view.h"
#include "desktop.h"
#include "menu_status.h"

static const wchar_t menu_class[] = L"AquaShell.NativePreview.Menu";
static const wchar_t dock_class[] = L"AquaShell.NativePreview.Dock";
static const wchar_t instance_name[] = L"Local\\AquaShell.NativePreview";
static const wchar_t quit_event_name[] = L"Local\\AquaShell.NativePreview.Quit";

enum {
    ui_tick = 1,
    fullscreen_exit_timer = 3,
    foreground_changed = WM_APP + 1,
    bars_changed = WM_APP + 2,
    fullscreen_check = WM_APP + 3
};
enum { bar_logo, bar_app, bar_focus, bar_volume, bar_network, bar_battery, bar_control, bar_clock, bar_count };

static const DockItem pinned[] = {
    {L"启动台", NULL, L"--native-launchpad", L"launchpad.png", NULL, NULL, 0, NULL, FALSE},
    {L"文件资源管理器", L"explorer.exe", NULL, NULL, L"%SystemRoot%\\explorer.exe",
        L"%SystemRoot%\\explorer.exe", 0, NULL, FALSE},
    {L"Microsoft Edge", L"microsoft-edge:", NULL, NULL, L"shell:AppsFolder\\MSEdge",
        L"%ProgramFiles(x86)%\\Microsoft\\Edge\\Application\\msedge.exe", 0, NULL, FALSE},
    {L"记事本", L"notepad.exe", NULL, NULL,
        L"shell:AppsFolder\\Microsoft.WindowsNotepad_8wekyb3d8bbwe!App",
        L"%SystemRoot%\\System32\\notepad.exe", 0, NULL, FALSE},
    {L"AquaShell 设置", NULL, L"--native-settings", L"settings.png", NULL, NULL, 0, NULL, FALSE},
};
static const DockItem trash = {L"回收站", L"shell:RecycleBinFolder", NULL, L"trash-empty.png", NULL,
    L"%SystemRoot%\\System32\\imageres.dll", -54, NULL, TRUE};
enum { max_running = 8 };
typedef enum { dock_unchanged, dock_indicators_changed, dock_layout_changed } DockChange;
typedef struct {
    HWND window;
    wchar_t exe[MAX_PATH];
    wchar_t label[128];
} AppWindow;
typedef struct {
    AppWindow apps[max_running];
    HWND pinned_windows[ARRAYSIZE(pinned)];
    int count;
} WindowScan;
static AppWindow running_apps[max_running];
static int running_count;
static DockItem items[ARRAYSIZE(pinned) + max_running + 1];
static int item_count;

static HWND menu;
static HWND dock;
static HWINEVENTHOOK foreground_hook;
static HWINEVENTHOOK minimize_hook;
static HWINEVENTHOOK location_hook;
static HFONT label_font;
static HFONT brand_font;
static HFONT glyph_font;
static HICON menu_logo;
static HICON control_icon;
static RECT buttons[bar_count];
static UINT bar_notification;
static BOOL reserve_bars;
static BOOL is_fullscreen;
static BOOL fullscreen_check_queued;
static BOOL self_test_mode;
static UINT dpi = USER_DEFAULT_SCREEN_DPI;
static BOOL dark;
static wchar_t active_app[128] = L"桌面";
static wchar_t clock_text[80];
static int battery_percent = -1;
static BOOL charging;
static unsigned scan_ticks;
static wchar_t volume_icon = 0xE74F;
static wchar_t network_icon = 0xEB5E;
static wchar_t network_name[34];

static BOOL CALLBACK inspect_window(HWND window, LPARAM state)
{
    WindowScan *scan = (WindowScan *)state;
    if (window == GetShellWindow() || !IsWindowVisible(window) || !GetWindowTextLengthW(window)) return TRUE;
    LONG_PTR styles = GetWindowLongPtrW(window, GWL_EXSTYLE);
    if (!(styles & WS_EX_APPWINDOW) &&
        ((styles & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE)) || GetWindow(window, GW_OWNER))) return TRUE;
    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked) return TRUE;

    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    if (!pid || pid == GetCurrentProcessId()) return TRUE;
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return TRUE;
    wchar_t exe[MAX_PATH];
    DWORD len = ARRAYSIZE(exe);
    BOOL found = QueryFullProcessImageNameW(process, 0, exe, &len);
    CloseHandle(process);
    if (!found) return TRUE;

    wchar_t *base = wcsrchr(exe, L'\\');
    base = base ? base + 1 : exe;
    int pinned_index = -1;
    if (!_wcsicmp(base, L"explorer.exe")) pinned_index = 1;
    else if (!_wcsicmp(base, L"msedge.exe")) pinned_index = 2;
    else if (!_wcsicmp(base, L"notepad.exe")) pinned_index = 3;
    else if (!_wcsicmp(base, L"AquaShell.exe")) {
        wchar_t title[48];
        GetWindowTextW(window, title, ARRAYSIZE(title));
        if (wcscmp(title, L"AquaShell 设置")) return TRUE;
        pinned_index = 4;
    }
    if (pinned_index >= 0) {
        if (!scan->pinned_windows[pinned_index]) scan->pinned_windows[pinned_index] = window;
        return TRUE;
    }
    for (int i = 0; i < scan->count; i++)
        if (!_wcsicmp(exe, scan->apps[i].exe)) return TRUE;
    if (scan->count == max_running) return TRUE;
    AppWindow *app = &scan->apps[scan->count++];
    app->window = window;
    lstrcpynW(app->exe, exe, ARRAYSIZE(app->exe));
    lstrcpynW(app->label, base, ARRAYSIZE(app->label));
    wchar_t *extension = wcsrchr(app->label, L'.');
    if (extension) *extension = 0;
    return TRUE;
}

static int by_executable(const void *first, const void *second)
{
    return _wcsicmp(((const AppWindow *)first)->exe, ((const AppWindow *)second)->exe);
}

static DockChange refresh_dock_items(void)
{
    WindowScan scan = {0};
    EnumWindows(inspect_window, (LPARAM)&scan);
    qsort(scan.apps, scan.count, sizeof(scan.apps[0]), by_executable);
    BOOL layout_changed = !item_count || running_count != scan.count;
    for (int i = 0; !layout_changed && i < scan.count; i++)
        layout_changed = _wcsicmp(running_apps[i].exe, scan.apps[i].exe) != 0;
    BOOL indicator_changed = FALSE;
    for (unsigned i = 0; i < ARRAYSIZE(pinned); i++)
        if ((items[i].window != NULL) != (scan.pinned_windows[i] != NULL)) indicator_changed = TRUE;
    running_count = scan.count;
    item_count = 0;
    for (unsigned i = 0; i < ARRAYSIZE(pinned); i++) {
        items[item_count] = pinned[i];
        items[item_count++].window = scan.pinned_windows[i];
    }
    for (int i = 0; i < running_count; i++) {
        running_apps[i] = scan.apps[i];
        AppWindow *app = &running_apps[i];
        items[item_count++] = (DockItem){app->label, app->exe, NULL, NULL, app->exe, app->exe,
            0, app->window, i == 0};
    }
    items[item_count++] = trash;
    return layout_changed ? dock_layout_changed : indicator_changed ? dock_indicators_changed : dock_unchanged;
}

static int px(int logical)
{
    return MulDiv(logical, (int)dpi, USER_DEFAULT_SCREEN_DPI);
}

static COLORREF text_color(void)
{
    return dark ? RGB(238, 238, 240) : RGB(20, 20, 22);
}

static COLORREF surface_color(void)
{
    return dark ? RGB(29, 29, 31) : RGB(245, 245, 247);
}

static void fill(HDC dc, RECT rect, COLORREF color)
{
    HBRUSH brush = CreateSolidBrush(color);
    if (brush) {
        FillRect(dc, &rect, brush);
        DeleteObject(brush);
    }
}

static void label(HDC dc, RECT rect, const wchar_t *text, HFONT font, COLORREF color, UINT flags)
{
    HGDIOBJ original = SelectObject(dc, font);
    SetTextColor(dc, color);
    SetBkMode(dc, TRANSPARENT);
    DrawTextW(dc, text, -1, &rect, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | flags);
    SelectObject(dc, original);
}

static int text_width(HDC dc, const wchar_t *text, HFONT font)
{
    HGDIOBJ old = SelectObject(dc, font);
    SIZE size = {0};
    GetTextExtentPoint32W(dc, text, lstrlenW(text), &size);
    SelectObject(dc, old);
    return size.cx;
}

static RECT right_button(int item, int *right, int height, int width)
{
    const int size = width + 2 * px(8);
    RECT hit = {*right - size, 0, *right, height};
    buttons[item] = hit;
    *right -= size;
    InflateRect(&hit, -px(8), 0);
    return hit;
}

static void draw_glyph(HDC dc, RECT rect, wchar_t glyph)
{
    wchar_t value[2] = {glyph, 0};
    label(dc, rect, value, glyph_font, text_color(), DT_CENTER);
}

static void draw_menu(HDC dc, RECT rect)
{
    fill(dc, rect, surface_color());
    fill(dc, (RECT){0, rect.bottom - 1, rect.right, rect.bottom}, dark ? RGB(59, 59, 61) : RGB(214, 214, 217));
    buttons[bar_logo] = (RECT){px(8), 0, px(41), rect.bottom};
    if (menu_logo)
        DrawIconEx(dc, px(17), (rect.bottom - px(15)) / 2, menu_logo, px(15), px(15), 0, NULL, DI_NORMAL);
    else draw_glyph(dc, buttons[bar_logo], 0xEA90);

    int right = rect.right - px(8);
    RECT slot = right_button(bar_clock, &right, rect.bottom, text_width(dc, clock_text, label_font));
    label(dc, slot, clock_text, label_font, text_color(), DT_LEFT);

    slot = right_button(bar_control, &right, rect.bottom, px(15));
    if (control_icon)
        DrawIconEx(dc, slot.left, (rect.bottom - px(15)) / 2, control_icon, px(15), px(15), 0, NULL, DI_NORMAL);
    else draw_glyph(dc, slot, 0xE9E9);

    buttons[bar_battery] = (RECT){0};
    if (battery_percent >= 0) {
        wchar_t battery[16];
        swprintf(battery, ARRAYSIZE(battery), L"%d%%", battery_percent);
        int width = text_width(dc, battery, label_font);
        slot = right_button(bar_battery, &right, rect.bottom, width + px(22));
        label(dc, slot, battery, label_font, text_color(), DT_LEFT);
        slot.left += width + px(5);
        int step = max(0, min(10, (battery_percent + 5) / 10));
        draw_glyph(dc, slot, (wchar_t)((charging ? 0xEBAB : 0xEBA0) + step));
    }

    int network_width = network_name[0] ? min(px(140), text_width(dc, network_name, label_font)) + px(6) : 0;
    slot = right_button(bar_network, &right, rect.bottom, px(16) + network_width);
    draw_glyph(dc, (RECT){slot.left, 0, slot.left + px(16), slot.bottom}, network_icon);
    if (network_width) {
        slot.left += px(22);
        label(dc, slot, network_name, label_font, text_color(), DT_LEFT | DT_END_ELLIPSIS);
    }
    draw_glyph(dc, right_button(bar_volume, &right, rect.bottom, px(16)), volume_icon);
    draw_glyph(dc, right_button(bar_focus, &right, rect.bottom, px(16)), 0xE708);
    int app_right = min(right, px(57) + min(px(360), text_width(dc, active_app, brand_font)));
    buttons[bar_app] = (RECT){px(41), 0, max(px(41), app_right), rect.bottom};
    label(dc, (RECT){px(49), 0, max(px(49), app_right), rect.bottom},
        active_app, brand_font, text_color(), DT_LEFT | DT_END_ELLIPSIS);
}

static void paint(HWND window)
{
    PAINTSTRUCT info;
    HDC dc = BeginPaint(window, &info);
    if (window == dock) {
        EndPaint(window, &info);
        dock_view_paint(window);
        return;
    }
    RECT rc;
    GetClientRect(window, &rc);
    if (rc.right > 0 && rc.bottom > 0) {
        HDC buffer = CreateCompatibleDC(dc);
        HBITMAP bitmap = buffer ? CreateCompatibleBitmap(dc, rc.right, rc.bottom) : NULL;
        HGDIOBJ old = bitmap ? SelectObject(buffer, bitmap) : NULL;
        HDC target = old ? buffer : dc;
        draw_menu(target, rc);
        if (old) {
            BitBlt(dc, 0, 0, rc.right, rc.bottom, buffer, 0, 0, SRCCOPY);
            SelectObject(buffer, old);
        }
        if (bitmap) DeleteObject(bitmap);
        if (buffer) DeleteDC(buffer);
    }
    EndPaint(window, &info);
}

static void refresh_clock(void)
{
    SYSTEMTIME local;
    GetLocalTime(&local);
    static const wchar_t *days[] = {L"日", L"一", L"二", L"三", L"四", L"五", L"六"};
    wchar_t next[ARRAYSIZE(clock_text)];
    swprintf(next, ARRAYSIZE(next), L"周%ls %u月%u日 %02u:%02u", days[local.wDayOfWeek],
        (unsigned)local.wMonth, (unsigned)local.wDay, (unsigned)local.wHour, (unsigned)local.wMinute);
    SYSTEM_POWER_STATUS power;
    BOOL has_battery = GetSystemPowerStatus(&power) &&
        power.BatteryFlag != 255 && !(power.BatteryFlag & 128) && power.BatteryLifePercent != 255;
    int percent = has_battery ? power.BatteryLifePercent : -1;
    BOOL is_charging = has_battery && power.ACLineStatus == 1;
    if (wcscmp(clock_text, next) || percent != battery_percent || is_charging != charging) {
        wcscpy(clock_text, next);
        battery_percent = percent;
        charging = is_charging;
        InvalidateRect(menu, NULL, FALSE);
    }
}

static void refresh_status(BOOL network)
{
    wchar_t volume = menu_volume_glyph();
    BOOL changed = volume != volume_icon;
    volume_icon = volume;
    if (network) {
        wchar_t value[ARRAYSIZE(network_name)];
        wchar_t icon = menu_network_glyph(value, ARRAYSIZE(value));
        if (icon != network_icon || wcscmp(value, network_name)) changed = TRUE;
        network_icon = icon;
        wcscpy(network_name, value);
    }
    if (changed) InvalidateRect(menu, NULL, FALSE);
}

static void refresh_active_app(void)
{
    HWND active = GetForegroundWindow();
    DWORD pid = 0;
    if (active) GetWindowThreadProcessId(active, &pid);
    if (pid == GetCurrentProcessId()) return;

    wchar_t executable[MAX_PATH];
    DWORD size = ARRAYSIZE(executable);
    const wchar_t *name = L"桌面";
    HANDLE process = pid ? OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid) : NULL;
    if (process) {
        if (QueryFullProcessImageNameW(process, 0, executable, &size)) {
            wchar_t *base = wcsrchr(executable, L'\\');
            base = base ? base + 1 : executable;
            wchar_t *suffix = wcsrchr(base, L'.');
            if (suffix) *suffix = 0;
            name = !_wcsicmp(base, L"explorer") ? L"文件资源管理器" : base;
        }
        CloseHandle(process);
    }
    if (wcscmp(name, active_app)) {
        lstrcpynW(active_app, name, ARRAYSIZE(active_app));
        InvalidateRect(menu, NULL, FALSE);
    }
}

static void queue_fullscreen_check(void)
{
    if (!menu || fullscreen_check_queued) return;
    fullscreen_check_queued = TRUE;
    PostMessageW(menu, fullscreen_check, 0, 0);
}

static void CALLBACK on_foreground(HWINEVENTHOOK hook, DWORD event, HWND window,
    LONG object, LONG child, DWORD thread, DWORD time)
{
    (void)hook; (void)event; (void)window; (void)object; (void)child; (void)thread; (void)time;
    PostMessageW(menu, foreground_changed, 0, 0);
    queue_fullscreen_check();
}

static void CALLBACK on_location(HWINEVENTHOOK hook, DWORD event, HWND window,
    LONG object, LONG child, DWORD thread, DWORD time)
{
    (void)hook; (void)event; (void)thread; (void)time;
    if (object != OBJID_WINDOW || child != CHILDID_SELF || !window) return;
    if (window == menu || window == dock) return;
    if (window == GetForegroundWindow()) queue_fullscreen_check();
}

static int item_at(LPARAM point)
{
    return dock_view_hit(GET_X_LPARAM(point), GET_Y_LPARAM(point));
}

static void open_panel(HWND window, const wchar_t *panel)
{
    wchar_t path[MAX_PATH];
    const wchar_t relative[] = L"\\panels\\AquaShell.exe";
    DWORD len = GetModuleFileNameW(NULL, path, ARRAYSIZE(path));
    wchar_t *base = len > 0 && len < ARRAYSIZE(path) ? wcsrchr(path, L'\\') : NULL;
    if (base && (size_t)(base - path) + ARRAYSIZE(relative) <= ARRAYSIZE(path)) {
        wcscpy(base, relative);
        if ((INT_PTR)ShellExecuteW(window, L"open", path, panel, NULL, SW_SHOWNORMAL) > 32) return;
    }
    MessageBoxW(window, L"面板组件未找到。请完整解压 AquaShell 原生预览包。", L"AquaShell", MB_OK | MB_ICONINFORMATION);
}

static void open_item(HWND window, int index)
{
    HWND existing = items[index].window;
    if (existing && IsWindow(existing)) {
        if (IsIconic(existing)) ShowWindowAsync(existing, SW_RESTORE);
        SetForegroundWindow(existing);
        return;
    }
    const wchar_t *target = items[index].target;
    if (target) ShellExecuteW(window, L"open", target, NULL, NULL, SW_SHOWNORMAL);
    else open_panel(window, items[index].panel);
}

static void right_menu(HWND window, int index, POINT screen)
{
    HMENU popup = CreatePopupMenu();
    if (!popup) return;
    if (index >= 0) {
        AppendMenuW(popup, MF_STRING, 1, items[index].label);
        AppendMenuW(popup, MF_SEPARATOR, 0, NULL);
    }
    if (window == menu) {
        AppendMenuW(popup, MF_STRING, 3, L"系统设置…");
        AppendMenuW(popup, MF_STRING, 4, L"AquaShell 设置…");
        AppendMenuW(popup, MF_STRING, 5, L"启动台");
        AppendMenuW(popup, MF_SEPARATOR, 0, NULL);
    }
    AppendMenuW(popup, MF_STRING, 2, L"退出 AquaShell");
    int command = (int)TrackPopupMenuEx(popup, TPM_RETURNCMD | TPM_RIGHTBUTTON,
        screen.x, screen.y, window, NULL);
    DestroyMenu(popup);
    if (command == 1 && index >= 0) open_item(window, index);
    if (command == 2) PostMessageW(menu, WM_CLOSE, 0, 0);
    if (command == 3) ShellExecuteW(window, L"open", L"ms-settings:", NULL, NULL, SW_SHOWNORMAL);
    if (command == 4) open_panel(window, L"--native-settings");
    if (command == 5) open_panel(window, L"--native-launchpad");
}

static void menu_click(HWND window, LPARAM point)
{
    POINT pointer = {GET_X_LPARAM(point), GET_Y_LPARAM(point)};
    for (int i = 0; i < bar_count; i++) {
        if (!PtInRect(&buttons[i], pointer)) continue;
        switch (i) {
        case bar_logo:
        case bar_app: {
            POINT anchor = {buttons[i].left, buttons[i].bottom};
            ClientToScreen(window, &anchor);
            right_menu(window, -1, anchor);
            break;
        }
        case bar_focus: ShellExecuteW(window, L"open", L"ms-settings:notifications", NULL, NULL, SW_SHOWNORMAL); break;
        case bar_battery: ShellExecuteW(window, L"open", L"ms-settings:batterysaver", NULL, NULL, SW_SHOWNORMAL); break;
        case bar_clock: open_panel(window, L"--native-calendar"); break;
        default: open_panel(window, L"--native-control-center"); break;
        }
        return;
    }
}

static void position_bars(void)
{
    if (!menu || !dock || is_fullscreen) return;
    HMONITOR monitor = MonitorFromPoint((POINT){0, 0}, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO info = { sizeof(info), {0}, {0}, 0 };
    if (!GetMonitorInfoW(monitor, &info)) return;
    dpi = GetDpiForWindow(menu);
    if (!dpi) dpi = USER_DEFAULT_SCREEN_DPI;
    DWORD light_theme = 1;
    DWORD bytes = sizeof(light_theme);
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
        L"AppsUseLightTheme", RRF_RT_REG_DWORD, NULL, &light_theme, &bytes);
    if (!menu_logo || dark != !light_theme) {
        if (menu_logo) DestroyIcon(menu_logo);
        if (control_icon) DestroyIcon(control_icon);
        menu_logo = dock_view_art_icon(light_theme ? L"menu-logo-light.png" : L"menu-logo-dark.png");
        control_icon = dock_view_art_icon(light_theme ? L"menu-controls-light.png" : L"menu-controls-dark.png");
    }
    dark = !light_theme;
    if (label_font) DeleteObject(label_font);
    if (brand_font) DeleteObject(brand_font);
    if (glyph_font) DeleteObject(glyph_font);
    label_font = CreateFontW(-px(13), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    brand_font = CreateFontW(-px(13), 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    glyph_font = CreateFontW(-px(15), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, L"Segoe Fluent Icons");

    RECT menu_rect = info.rcWork;
    RECT dock_rect = desktop_taskbar_is_hidden() ? info.rcMonitor : info.rcWork;
    if (reserve_bars) {
        menu_rect = desktop_reserve(menu, bar_notification, ABE_TOP, info.rcMonitor, px(28));
        dock_rect = desktop_reserve(dock, bar_notification, ABE_BOTTOM, info.rcMonitor, px(72));
    }
    SetLayeredWindowAttributes(menu, 0, dark ? 221 : 236, LWA_ALPHA);
    SetWindowPos(menu, HWND_TOPMOST, menu_rect.left, menu_rect.top, menu_rect.right - menu_rect.left,
        px(28), SWP_NOACTIVATE);
    BOOL animate = TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animate, 0);
    dock_view_layout(dock, &dock_rect, dpi, dark, animate);
    InvalidateRect(menu, NULL, FALSE);
    InvalidateRect(dock, NULL, FALSE);
}

static void set_fullscreen(BOOL active)
{
    if (is_fullscreen == active) return;
    is_fullscreen = active;
    if (active) {
        if (menu) {
            KillTimer(menu, fullscreen_exit_timer);
            SetWindowPos(menu, HWND_NOTOPMOST, 0, 0, 0, 0,
                SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_HIDEWINDOW);
        }
        if (dock) {
            KillTimer(dock, dock_animation_timer);
            SetWindowPos(dock, HWND_NOTOPMOST, 0, 0, 0, 0,
                SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_HIDEWINDOW);
        }
        desktop_unreserve_bars();
    } else {
        position_bars();
        if (!self_test_mode) {
            if (menu) ShowWindow(menu, SW_SHOWNOACTIVATE);
            if (dock) ShowWindow(dock, SW_SHOWNOACTIVATE);
        }
    }
}

static void check_fullscreen(void)
{
    if (self_test_mode) return;
    HMONITOR primary = MonitorFromPoint((POINT){0, 0}, MONITOR_DEFAULTTOPRIMARY);
    if (desktop_is_fullscreen(primary)) {
        if (menu) KillTimer(menu, fullscreen_exit_timer);
        set_fullscreen(TRUE);
    } else if (is_fullscreen && menu) {
        SetTimer(menu, fullscreen_exit_timer, 300, NULL);
    }
}

static LRESULT CALLBACK handle_window(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
    if (bar_notification && message == bar_notification) {
        if (wparam == ABN_FULLSCREENAPP) check_fullscreen();
        else if (wparam == ABN_POSCHANGED && reserve_bars && !is_fullscreen) PostMessageW(menu, bars_changed, 0, 0);
        return 0;
    }
    switch (message) {
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        paint(window);
        return 0;
    case WM_DISPLAYCHANGE:
    case WM_DPICHANGED:
    case WM_SETTINGCHANGE:
    case bars_changed:
        if (window == menu) {
            check_fullscreen();
            if (!is_fullscreen) position_bars();
        }
        return 0;
    case WM_TIMECHANGE:
    case WM_POWERBROADCAST:
        if (window == menu) refresh_clock();
        return 0;
    case WM_TIMER:
        if (window == menu && wparam == fullscreen_exit_timer) {
            KillTimer(menu, fullscreen_exit_timer);
            HMONITOR primary = MonitorFromPoint((POINT){0, 0}, MONITOR_DEFAULTTOPRIMARY);
            if (!desktop_is_fullscreen(primary)) set_fullscreen(FALSE);
            return 0;
        }
        if (window == menu) {
            check_fullscreen();
            if (is_fullscreen) return 0;
            refresh_clock();
            if (++scan_ticks % 2 == 0) {
                refresh_status(scan_ticks % 6 == 0);
                DockChange change = refresh_dock_items();
                if (change == dock_layout_changed) {
                    dock_view_set_items(items, item_count);
                    position_bars();
                } else if (change == dock_indicators_changed) dock_view_paint(dock);
            }
        }
        else if (wparam == dock_animation_timer) {
            if (!is_fullscreen) dock_view_tick(window);
            else KillTimer(window, dock_animation_timer);
        }
        return 0;
    case foreground_changed:
        refresh_active_app();
        return 0;
    case fullscreen_check:
        fullscreen_check_queued = FALSE;
        check_fullscreen();
        return 0;
    case WM_MOUSEMOVE:
        if (window == dock) {
            TRACKMOUSEEVENT tracking = { sizeof(tracking), TME_LEAVE, window, 0 };
            TrackMouseEvent(&tracking);
            dock_view_move(window, GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam));
        }
        return 0;
    case WM_MOUSELEAVE:
        if (window == dock) dock_view_leave(window);
        return 0;
    case WM_LBUTTONUP:
        if (window == dock) {
            int index = item_at(lparam);
            if (index >= 0) open_item(window, index);
        } else menu_click(window, lparam);
        return 0;
    case WM_RBUTTONUP: {
        POINT anchor = { GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam) };
        ClientToScreen(window, &anchor);
        right_menu(window, window == dock ? item_at(lparam) : -1, anchor);
        return 0;
    }
    case WM_CLOSE:
        if (window == menu) {
            reserve_bars = FALSE;
            desktop_remove_bars();
            DestroyWindow(window);
        }
        else PostMessageW(menu, WM_CLOSE, 0, 0);
        return 0;
    case WM_DESTROY:
        if (window == menu) PostQuitMessage(0);
        return 0;
    case WM_ENDSESSION:
        if (wparam && window == menu) {
            reserve_bars = FALSE;
            desktop_remove_bars();
        }
        return 0;
    }
    return DefWindowProcW(window, message, wparam, lparam);
}

static HWND create_bar(HINSTANCE instance, const wchar_t *class_name, const wchar_t *title, DWORD extra_style)
{
    WNDCLASSW wc = {0};
    wc.hInstance = instance;
    wc.lpszClassName = class_name;
    wc.lpfnWndProc = handle_window;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    if (!RegisterClassW(&wc)) return NULL;
    return CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST | extra_style, class_name, title,
        WS_POPUP, 0, 0, 1, 1, NULL, NULL, instance, NULL);
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE previous, PWSTR command, int show)
{
    (void)previous; (void)command; (void)show;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    int count = 0;
    wchar_t **args = CommandLineToArgvW(GetCommandLineW(), &count);
    BOOL wants_quit = args && count == 2 && !wcscmp(args[1], L"--quit");
    BOOL self_test = args && count == 2 && !wcscmp(args[1], L"--selftest");
    BOOL recover = args && count == 2 && !wcscmp(args[1], L"--recover");
    if (args) LocalFree(args);
    if (wants_quit) {
        HANDLE event = OpenEventW(EVENT_MODIFY_STATE, FALSE, quit_event_name);
        if (!event) return GetLastError() == ERROR_FILE_NOT_FOUND ? 0 : 1;
        BOOL posted = SetEvent(event);
        CloseHandle(event);
        return posted ? 0 : 1;
    }

    HANDLE single = CreateMutexW(NULL, FALSE, instance_name);
    if (!single || GetLastError() == ERROR_ALREADY_EXISTS) {
        if (single) CloseHandle(single);
        return single && !self_test && !recover ? 0 : 1;
    }
    if (recover) {
        BOOL restored = desktop_restore();
        CloseHandle(single);
        return restored ? 0 : 1;
    }
    HANDLE quit_event = CreateEventW(NULL, FALSE, FALSE, quit_event_name);
    if (!quit_event) {
        CloseHandle(single);
        return 1;
    }
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    menu = create_bar(instance, menu_class, L"AquaShell Native Preview Menu Bar", WS_EX_LAYERED);
    dock = create_bar(instance, dock_class, L"AquaShell Native Preview Dock", WS_EX_LAYERED);
    refresh_dock_items();
    if (!menu || !dock || !dock_view_init(items, item_count)) {
        if (menu) DestroyWindow(menu);
        if (dock) DestroyWindow(dock);
        CloseHandle(quit_event);
        CloseHandle(single);
        return 1;
    }
    self_test_mode = self_test;
    bar_notification = RegisterWindowMessageW(L"AquaShell.NativePreview.AppBar");
    if (!self_test) reserve_bars = desktop_start() && bar_notification != 0;
    HMONITOR primary = MonitorFromPoint((POINT){0, 0}, MONITOR_DEFAULTTOPRIMARY);
    if (!self_test && desktop_is_fullscreen(primary)) set_fullscreen(TRUE);
    else position_bars();
    refresh_clock();
    if (!self_test) refresh_status(TRUE);
    refresh_active_app();
    foreground_hook = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND,
        NULL, on_foreground, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    minimize_hook = SetWinEventHook(EVENT_SYSTEM_MINIMIZESTART, EVENT_SYSTEM_MINIMIZEEND,
        NULL, on_foreground, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    location_hook = SetWinEventHook(EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_LOCATIONCHANGE,
        NULL, on_location, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    SetTimer(menu, ui_tick, 1000, NULL);
    int exit_code = 0;
    if (self_test) exit_code = dock_view_check_hover(dock) ? 0 : 2;
    else if (!is_fullscreen) {
        ShowWindow(menu, SW_SHOWNOACTIVATE);
        ShowWindow(dock, SW_SHOWNOACTIVATE);
    }
    BOOL running = !self_test;
    while (running) {
        DWORD result = MsgWaitForMultipleObjects(1, &quit_event, FALSE, INFINITE, QS_ALLINPUT);
        if (result == WAIT_OBJECT_0) break;
        if (result != WAIT_OBJECT_0 + 1) {
            exit_code = 1;
            break;
        }
        MSG message;
        while (PeekMessageW(&message, NULL, 0, 0, PM_REMOVE)) {
            if (message.message == WM_QUIT) {
                running = FALSE;
                break;
            }
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }
    reserve_bars = FALSE;
    desktop_remove_bars();
    if (location_hook) UnhookWinEvent(location_hook);
    if (minimize_hook) UnhookWinEvent(minimize_hook);
    if (foreground_hook) UnhookWinEvent(foreground_hook);
    if (IsWindow(dock)) DestroyWindow(dock);
    if (IsWindow(menu)) DestroyWindow(menu);
    if (label_font) DeleteObject(label_font);
    if (brand_font) DeleteObject(brand_font);
    if (glyph_font) DeleteObject(glyph_font);
    if (menu_logo) DestroyIcon(menu_logo);
    if (control_icon) DestroyIcon(control_icon);
    dock_view_shutdown();
    CloseHandle(quit_event);
    CloseHandle(single);
    return exit_code;
}
