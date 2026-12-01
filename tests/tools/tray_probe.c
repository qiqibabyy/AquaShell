#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>

#ifndef NIN_SELECT
#define NIN_SELECT (WM_USER + 0)
#endif
#ifndef NIN_POPUPOPEN
#define NIN_POPUPOPEN (WM_USER + 6)
#endif
#ifndef NIN_POPUPCLOSE
#define NIN_POPUPCLOSE (WM_USER + 7)
#endif

enum {
    k_msg_tray = WM_APP + 101,
    k_timer_quit = 1,
    k_uid_v4 = 1,
    k_uid_v0 = 2
};

static FILE *g_log;
static HWND g_hwnd;
static UINT g_wm_taskbar_created;
static LARGE_INTEGER g_qpc_freq;

static const char *event_name(UINT ev)
{
    switch (ev) {
    case WM_MOUSEMOVE:      return "WM_MOUSEMOVE";
    case WM_LBUTTONDOWN:    return "WM_LBUTTONDOWN";
    case WM_LBUTTONUP:      return "WM_LBUTTONUP";
    case WM_LBUTTONDBLCLK:  return "WM_LBUTTONDBLCLK";
    case WM_RBUTTONDOWN:    return "WM_RBUTTONDOWN";
    case WM_RBUTTONUP:      return "WM_RBUTTONUP";
    case WM_MBUTTONDOWN:    return "WM_MBUTTONDOWN";
    case WM_MBUTTONUP:      return "WM_MBUTTONUP";
    case WM_CONTEXTMENU:    return "WM_CONTEXTMENU";
    case NIN_SELECT:        return "NIN_SELECT";
    case NIN_POPUPOPEN:     return "NIN_POPUPOPEN";
    case NIN_POPUPCLOSE:    return "NIN_POPUPCLOSE";
    default:                return "OTHER";
    }
}

static void log_line(const char *fmt, ...)
{
    if (!g_log) return;
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    double ms = g_qpc_freq.QuadPart > 0
        ? ((double)now.QuadPart * 1000.0 / (double)g_qpc_freq.QuadPart)
        : (double)GetTickCount64();
    fprintf(g_log, "[tick=%llu qpc_ms=%.2f] ", (unsigned long long)GetTickCount64(), ms);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(g_log, fmt, ap);
    va_end(ap);
    fprintf(g_log, "\n");
    fflush(g_log);
}

static void register_icons(HWND hwnd)
{
    NOTIFYICONDATAW nid;
    memset(&nid, 0, sizeof(nid));
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd;
    nid.uID = k_uid_v4;
    nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
    nid.uCallbackMessage = k_msg_tray;
    nid.hIcon = LoadIconW(NULL, IDI_INFORMATION);
    lstrcpynW(nid.szTip, L"TrayProbe v4", ARRAYSIZE(nid.szTip));
    BOOL ok4 = Shell_NotifyIconW(NIM_ADD, &nid);
    nid.uVersion = NOTIFYICON_VERSION_4;
    BOOL ver4 = Shell_NotifyIconW(NIM_SETVERSION, &nid);

    NOTIFYICONDATAW nid0;
    memset(&nid0, 0, sizeof(nid0));
    nid0.cbSize = sizeof(nid0);
    nid0.hWnd = hwnd;
    nid0.uID = k_uid_v0;
    nid0.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    nid0.uCallbackMessage = k_msg_tray;
    nid0.hIcon = LoadIconW(NULL, IDI_APPLICATION);
    lstrcpynW(nid0.szTip, L"TrayProbe v0", ARRAYSIZE(nid0.szTip));
    BOOL ok0 = Shell_NotifyIconW(NIM_ADD, &nid0);

    log_line("register_icons v4=%d(setver=%d) v0=%d pid=%lu hwnd=%p",
        ok4 ? 1 : 0, ver4 ? 1 : 0, ok0 ? 1 : 0, (unsigned long)GetCurrentProcessId(), (void *)hwnd);
}

static void remove_icons(HWND hwnd)
{
    NOTIFYICONDATAW nid;
    memset(&nid, 0, sizeof(nid));
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd;
    nid.uID = k_uid_v4;
    Shell_NotifyIconW(NIM_DELETE, &nid);
    nid.uID = k_uid_v0;
    Shell_NotifyIconW(NIM_DELETE, &nid);
    log_line("remove_icons done");
}

static LRESULT CALLBACK probe_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (g_wm_taskbar_created && msg == g_wm_taskbar_created) {
        log_line("TaskbarCreated received; re-registering icons");
        register_icons(hwnd);
        return 0;
    }
    if (msg == k_msg_tray) {
        UINT uid = 0;
        UINT ev = 0;
        int x = 0, y = 0;
        if (LOWORD(lp) >= WM_MOUSEMOVE || LOWORD(lp) == WM_CONTEXTMENU ||
            LOWORD(lp) == NIN_SELECT || LOWORD(lp) == NIN_POPUPOPEN || LOWORD(lp) == NIN_POPUPCLOSE) {
            if (HIWORD(lp) == k_uid_v4) {
                uid = HIWORD(lp);
                ev = LOWORD(lp);
                x = (short)LOWORD(wp);
                y = (short)HIWORD(wp);
            } else {
                uid = (UINT)wp;
                ev = (UINT)lp;
            }
        } else {
            uid = (UINT)wp;
            ev = (UINT)lp;
        }
        if (ev != WM_MOUSEMOVE) {
            log_line("callback uid=%u event=%s(0x%X) x=%d y=%d wp=0x%llX lp=0x%llX",
                uid, event_name(ev), ev, x, y,
                (unsigned long long)wp, (unsigned long long)lp);
        }
        return 0;
    }
    if (msg == WM_TIMER && wp == k_timer_quit) {
        DestroyWindow(hwnd);
        return 0;
    }
    if (msg == WM_CLOSE) {
        DestroyWindow(hwnd);
        return 0;
    }
    if (msg == WM_DESTROY) {
        remove_icons(hwnd);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE prev, LPWSTR cmdline, int show)
{
    (void)prev;
    (void)cmdline;
    (void)show;
    QueryPerformanceFrequency(&g_qpc_freq);

    wchar_t log_path[MAX_PATH] = {0};
    int duration_sec = 60;
    int argc = 0;
    LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    for (int i = 1; i < argc; i++) {
        if (wcscmp(argv[i], L"--log") == 0 && i + 1 < argc) {
            lstrcpynW(log_path, argv[++i], ARRAYSIZE(log_path));
        } else if (wcscmp(argv[i], L"--duration") == 0 && i + 1 < argc) {
            duration_sec = _wtoi(argv[++i]);
            if (duration_sec < 1) duration_sec = 1;
        } else if (wcscmp(argv[i], L"--quit") == 0) {
            HWND existing = FindWindowW(L"AquaShellTrayProbe", NULL);
            if (existing) PostMessageW(existing, WM_CLOSE, 0, 0);
            if (argv) LocalFree(argv);
            return 0;
        }
    }
    if (argv) LocalFree(argv);

    if (!log_path[0]) {
        GetTempPathW(ARRAYSIZE(log_path), log_path);
        wcscat_s(log_path, ARRAYSIZE(log_path), L"tray_probe.log");
    }
    g_log = _wfopen(log_path, L"a");

    g_wm_taskbar_created = RegisterWindowMessageW(L"TaskbarCreated");

    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = probe_proc;
    wc.hInstance = inst;
    wc.lpszClassName = L"AquaShellTrayProbe";
    RegisterClassExW(&wc);

    g_hwnd = CreateWindowExW(0, L"AquaShellTrayProbe", L"TrayProbe",
        WS_OVERLAPPEDWINDOW, 0, 0, 120, 80, NULL, NULL, inst, NULL);
    if (!g_hwnd) return 1;

    register_icons(g_hwnd);
    SetTimer(g_hwnd, k_timer_quit, (UINT)(duration_sec * 1000), NULL);

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (g_log) fclose(g_log);
    return 0;
}
