/*
 * attention_probe: drives every new-message signal AquaShell listens to,
 * using only this test process (never the user's apps).
 *
 *   attention_probe blink <seconds> [nowindow]  tray icon alternates normal/blank every 500 ms
 *   attention_probe flash                       FlashWindowEx while in the background, then activate
 *   attention_probe overlay                     ITaskbarList3::SetOverlayIcon 3 / 12 / 120 / clear + progress
 *   attention_probe title                       window title "Test" -> "(5) Test" -> "Test" -> "Tool v2.3 (2026)"
 *
 * Every step is appended with a timestamp to %TEMP%\attention_probe.log.
 * Build: zig cc -O2 -o attention_probe.exe attention_probe.c -luser32 -lshell32 -lole32 -lgdi32 -luuid
 */
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define WIN32_LEAN_AND_MEAN
#define COBJMACROS
#include <windows.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

enum {
    k_msg_tray = WM_APP + 77,
    k_timer_step = 1,
    k_uid = 1
};

typedef enum { MODE_BLINK, MODE_FLASH, MODE_OVERLAY, MODE_TITLE } ProbeMode;

static FILE *g_log;
static HWND g_hwnd;
static ProbeMode g_mode;
static int g_step;
static int g_blink_ticks_left;
static BOOL g_blink_frame;
static BOOL g_with_window = TRUE;
static HICON g_icon_normal;
static HICON g_icon_blank;
static HICON g_icon_badge;
static UINT g_wm_button_created;
static ITaskbarList3 *g_taskbar;

static void logf_(const char *fmt, ...)
{
    if (!g_log) return;
    SYSTEMTIME st;
    GetLocalTime(&st);
    fprintf(g_log, "%02d:%02d:%02d.%03d ", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(g_log, fmt, ap);
    va_end(ap);
    fputc('\n', g_log);
    fflush(g_log);
}

static HICON make_icon(BOOL blank, COLORREF fill)
{
    const int sz = 16;
    BITMAPV5HEADER bi;
    memset(&bi, 0, sizeof(bi));
    bi.bV5Size = sizeof(bi);
    bi.bV5Width = sz;
    bi.bV5Height = -sz;
    bi.bV5Planes = 1;
    bi.bV5BitCount = 32;
    bi.bV5Compression = BI_BITFIELDS;
    bi.bV5RedMask = 0x00FF0000;
    bi.bV5GreenMask = 0x0000FF00;
    bi.bV5BlueMask = 0x000000FF;
    bi.bV5AlphaMask = 0xFF000000;
    void *bits = NULL;
    HDC dc = GetDC(NULL);
    HBITMAP color = CreateDIBSection(dc, (BITMAPINFO *)&bi, DIB_RGB_COLORS, &bits, NULL, 0);
    ReleaseDC(NULL, dc);
    DWORD *px = (DWORD *)bits;
    for (int y = 0; y < sz; y++) {
        for (int x = 0; x < sz; x++) {
            BOOL inside = (x - 7.5) * (x - 7.5) + (y - 7.5) * (y - 7.5) <= 49.0;
            px[y * sz + x] = (!blank && inside)
                ? (0xFF000000u | ((DWORD)GetRValue(fill) << 16) | ((DWORD)GetGValue(fill) << 8) | GetBValue(fill))
                : 0;
        }
    }
    HBITMAP mask = CreateBitmap(sz, sz, 1, 1, NULL);
    ICONINFO ii;
    memset(&ii, 0, sizeof(ii));
    ii.fIcon = TRUE;
    ii.hbmColor = color;
    ii.hbmMask = mask;
    HICON icon = CreateIconIndirect(&ii);
    DeleteObject(color);
    DeleteObject(mask);
    return icon;
}

static void tray_set(DWORD msg, HICON icon)
{
    NOTIFYICONDATAW nid;
    memset(&nid, 0, sizeof(nid));
    nid.cbSize = sizeof(nid);
    nid.hWnd = g_hwnd;
    nid.uID = k_uid;
    nid.uFlags = NIF_ICON | NIF_TIP | NIF_MESSAGE;
    nid.uCallbackMessage = k_msg_tray;
    nid.hIcon = icon;
    lstrcpynW(nid.szTip, L"AttentionProbe", ARRAYSIZE(nid.szTip));
    BOOL ok = Shell_NotifyIconW(msg, &nid);
    if (msg == NIM_ADD) {
        nid.uVersion = NOTIFYICON_VERSION_4;
        Shell_NotifyIconW(NIM_SETVERSION, &nid);
    }
    if (msg != NIM_MODIFY) logf_("tray %s ok=%d", msg == NIM_ADD ? "add" : "delete", ok ? 1 : 0);
}

static void force_foreground(void)
{
    HWND fg = GetForegroundWindow();
    DWORD fg_thread = fg ? GetWindowThreadProcessId(fg, NULL) : 0;
    DWORD me = GetCurrentThreadId();
    if (fg_thread && fg_thread != me) AttachThreadInput(me, fg_thread, TRUE);
    ShowWindow(g_hwnd, SW_SHOWNORMAL);
    BOOL ok = SetForegroundWindow(g_hwnd);
    if (fg_thread && fg_thread != me) AttachThreadInput(me, fg_thread, FALSE);
    logf_("activate self ok=%d foreground_is_self=%d", ok ? 1 : 0, GetForegroundWindow() == g_hwnd ? 1 : 0);
}

static void overlay(const wchar_t *desc, BOOL with_icon)
{
    if (!g_taskbar) { logf_("overlay: no ITaskbarList3"); return; }
    HRESULT hr = ITaskbarList3_SetOverlayIcon(g_taskbar, g_hwnd, with_icon ? g_icon_badge : NULL, desc);
    char d8[64] = "(null)";
    if (desc) WideCharToMultiByte(CP_UTF8, 0, desc, -1, d8, sizeof(d8), NULL, NULL);
    logf_("SetOverlayIcon(icon=%d, \"%s\") hr=0x%08lX", with_icon ? 1 : 0, d8, (unsigned long)hr);
}

static void set_title(const wchar_t *t)
{
    SetWindowTextW(g_hwnd, t);
    char t8[64];
    WideCharToMultiByte(CP_UTF8, 0, t, -1, t8, sizeof(t8), NULL, NULL);
    logf_("title -> \"%s\"", t8);
}

static void finish(void)
{
    logf_("done");
    DestroyWindow(g_hwnd);
}

/* Each step runs on a fixed cadence so the AquaShell log lines up with it */
static void on_step(void)
{
    g_step++;
    switch (g_mode) {
    case MODE_BLINK:
        if (g_step <= 0) break;
        if (g_blink_ticks_left > 0) {
            g_blink_ticks_left--;
            g_blink_frame = !g_blink_frame;
            tray_set(NIM_MODIFY, g_blink_frame ? g_icon_blank : g_icon_normal);
            if (g_blink_ticks_left == 0) {
                tray_set(NIM_MODIFY, g_icon_normal);
                logf_("blink stopped on normal frame");
            }
        } else if (--g_blink_ticks_left < -12) {
            tray_set(NIM_DELETE, NULL);
            finish();
        }
        break;
    case MODE_FLASH:
        if (g_step == 2) {
            FLASHWINFO fi = { sizeof(fi), g_hwnd, FLASHW_ALL | FLASHW_TIMERNOFG, 0, 0 };
            FlashWindowEx(&fi);
            logf_("FlashWindowEx(FLASHW_ALL|FLASHW_TIMERNOFG) foreground_is_self=%d",
                GetForegroundWindow() == g_hwnd ? 1 : 0);
        } else if (g_step == 8) {
            force_foreground();
        } else if (g_step == 12) {
            finish();
        }
        break;
    case MODE_OVERLAY:
        if (g_step == 2) overlay(L"3 unread", TRUE);
        else if (g_step == 6) overlay(L"12 unread", TRUE);
        else if (g_step == 10) overlay(L"120 unread", TRUE);
        else if (g_step == 14) force_foreground();
        else if (g_step == 18) overlay(NULL, FALSE);
        else if (g_step == 20 && g_taskbar) {
            HRESULT a = ITaskbarList3_SetProgressState(g_taskbar, g_hwnd, TBPF_NORMAL);
            HRESULT b = ITaskbarList3_SetProgressValue(g_taskbar, g_hwnd, 40, 100);
            logf_("SetProgressState hr=0x%08lX SetProgressValue(40/100) hr=0x%08lX", (unsigned long)a, (unsigned long)b);
        } else if (g_step == 24) finish();
        break;
    case MODE_TITLE:
        if (g_step == 2) set_title(L"(5) Test");
        else if (g_step == 6) set_title(L"Test");
        else if (g_step == 10) set_title(L"Tool v2.3 (2026)");
        else if (g_step == 14) finish();
        break;
    }
}

static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (g_wm_button_created && msg == g_wm_button_created) {
        logf_("TaskbarButtonCreated");
        return 0;
    }
    switch (msg) {
    case WM_TIMER:
        if (wp == k_timer_step) on_step();
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int wmain(int argc, wchar_t **argv)
{
    if (argc < 2) {
        fwprintf(stderr, L"usage: attention_probe blink <seconds> [nowindow] | flash | overlay | title\n");
        return 2;
    }
    wchar_t log_path[MAX_PATH];
    GetTempPathW(MAX_PATH, log_path);
    wcscat(log_path, L"attention_probe.log");
    g_log = _wfopen(log_path, L"a");

    int step_ms = 500;
    if (_wcsicmp(argv[1], L"blink") == 0) {
        g_mode = MODE_BLINK;
        int secs = argc > 2 ? _wtoi(argv[2]) : 6;
        g_blink_ticks_left = secs * 2;
        if (argc > 3 && _wcsicmp(argv[3], L"nowindow") == 0) g_with_window = FALSE;
    } else if (_wcsicmp(argv[1], L"flash") == 0) {
        g_mode = MODE_FLASH;
    } else if (_wcsicmp(argv[1], L"overlay") == 0) {
        g_mode = MODE_OVERLAY;
    } else if (_wcsicmp(argv[1], L"title") == 0) {
        g_mode = MODE_TITLE;
    } else {
        return 2;
    }
    logf_("start mode=%ls pid=%lu", argv[1], (unsigned long)GetCurrentProcessId());

    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    g_icon_normal = make_icon(FALSE, RGB(40, 140, 255));
    g_icon_blank = make_icon(TRUE, 0);
    g_icon_badge = make_icon(FALSE, RGB(255, 59, 48));
    g_wm_button_created = RegisterWindowMessageW(L"TaskbarButtonCreated");

    HINSTANCE inst = GetModuleHandleW(NULL);
    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = inst;
    wc.hIcon = g_icon_normal;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpszClassName = L"AquaShell.AttentionProbe";
    RegisterClassExW(&wc);
    g_hwnd = CreateWindowExW(0, wc.lpszClassName, L"Test", WS_OVERLAPPEDWINDOW,
        80, 80, 360, 160, NULL, NULL, inst, NULL);
    if (g_with_window) ShowWindow(g_hwnd, SW_SHOWNOACTIVATE);
    if (g_wm_button_created) ChangeWindowMessageFilterEx(g_hwnd, g_wm_button_created, MSGFLT_ALLOW, NULL);

    if (g_mode == MODE_BLINK) tray_set(NIM_ADD, g_icon_normal);
    if (g_mode == MODE_OVERLAY) {
        HRESULT hr = CoCreateInstance(&CLSID_TaskbarList, NULL, CLSCTX_INPROC_SERVER, &IID_ITaskbarList3, (void **)&g_taskbar);
        HRESULT hr_init = g_taskbar ? ITaskbarList3_HrInit(g_taskbar) : E_FAIL;
        logf_("ITaskbarList3 create hr=0x%08lX HrInit hr=0x%08lX", (unsigned long)hr, (unsigned long)hr_init);
    }
    if (g_mode == MODE_BLINK) {
        /* Hold the normal frame long enough to become the "steady" frame first */
        g_step = -8;
    }
    SetTimer(g_hwnd, k_timer_step, (UINT)step_ms, NULL);

    MSG m;
    while (GetMessageW(&m, NULL, 0, 0) > 0) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    if (g_taskbar) ITaskbarList3_Release(g_taskbar);
    DestroyIcon(g_icon_normal);
    DestroyIcon(g_icon_blank);
    DestroyIcon(g_icon_badge);
    CoUninitialize();
    if (g_log) fclose(g_log);
    return 0;
}
