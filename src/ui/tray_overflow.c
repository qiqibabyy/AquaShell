#include "tray_overflow.h"
#include "../shell/tray_host.h"
#include <windowsx.h>
#include <dwmapi.h>
#include <string.h>
#include <wchar.h>

#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE 33
#endif
#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif

static const wchar_t k_tip_class[] = L"AquaShellTrayTip";
static const wchar_t k_pop_class[] = L"AquaShellTrayOverflow";

enum {
    k_pop_cols_max = 6,
    k_pop_timer_close = 1
};

static HINSTANCE g_inst;
static BOOL g_dark = TRUE;
static UINT g_dpi = USER_DEFAULT_SCREEN_DPI;

static HWND g_tip;
static wchar_t g_tip_text[260];
static HFONT g_tip_font;
static UINT g_tip_font_dpi;

static HWND g_pop;
static int g_pop_squeezed;
static int g_pop_count;
static int g_pop_cols;
static int g_pop_hover = -1;
static RECT g_pop_anchor;
static BOOL g_pop_tracking;

static int px(int v)
{
    return as_dpi_scale(v, g_dpi);
}

void as_tray_ui_set_theme(BOOL dark, UINT dpi)
{
    g_dark = dark;
    g_dpi = dpi ? dpi : USER_DEFAULT_SCREEN_DPI;
}

static COLORREF bg_color(void) { return g_dark ? RGB(44, 44, 46) : RGB(246, 246, 248); }
static COLORREF fg_color(void) { return g_dark ? RGB(240, 240, 242) : RGB(28, 28, 30); }
static COLORREF hover_color(void) { return g_dark ? RGB(70, 70, 74) : RGB(222, 222, 226); }

static void apply_dwm_style(HWND hwnd)
{
    DWORD corner = 2; /* DWMWCP_ROUND */
    DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof(corner));
    BOOL dark = g_dark;
    DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
}

static RECT monitor_work_for(RECT anchor)
{
    POINT c = { (anchor.left + anchor.right) / 2, anchor.bottom };
    HMONITOR mon = MonitorFromPoint(c, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi;
    memset(&mi, 0, sizeof(mi));
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(mon, &mi);
    return mi.rcMonitor;
}

static HFONT tip_font(void)
{
    if (g_tip_font && g_tip_font_dpi == g_dpi) return g_tip_font;
    if (g_tip_font) DeleteObject(g_tip_font);
    g_tip_font = CreateFontW(-px(12), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI");
    g_tip_font_dpi = g_dpi;
    return g_tip_font;
}

/* ------------------------------------------------------------------ tip */

static LRESULT CALLBACK tip_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_NCHITTEST:
        return HTTRANSPARENT;
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        RECT rc;
        GetClientRect(hwnd, &rc);
        HBRUSH bg = CreateSolidBrush(bg_color());
        FillRect(dc, &rc, bg);
        DeleteObject(bg);
        HFONT old = (HFONT)SelectObject(dc, tip_font());
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, fg_color());
        RECT text = rc;
        InflateRect(&text, -px(8), -px(4));
        DrawTextW(dc, g_tip_text, -1, &text, DT_LEFT | DT_TOP | DT_NOPREFIX | DT_WORDBREAK);
        SelectObject(dc, old);
        EndPaint(hwnd, &ps);
        return 0;
    }
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static BOOL ensure_classes(HINSTANCE inst)
{
    if (!inst) inst = GetModuleHandleW(NULL);
    g_inst = inst;
    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    if (!GetClassInfoExW(inst, k_tip_class, &wc)) {
        memset(&wc, 0, sizeof(wc));
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = tip_proc;
        wc.hInstance = inst;
        wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
        wc.lpszClassName = k_tip_class;
        if (!RegisterClassExW(&wc)) return FALSE;
    }
    return TRUE;
}

void as_tray_tip_show(const wchar_t *text, RECT anchor)
{
    if (!text || !text[0]) return;
    if (!ensure_classes(g_inst)) return;
    lstrcpynW(g_tip_text, text, ARRAYSIZE(g_tip_text));
    if (!g_tip) {
        g_tip = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT,
            k_tip_class, L"", WS_POPUP, 0, 0, 10, 10, NULL, NULL, g_inst, NULL);
        if (!g_tip) return;
    }
    apply_dwm_style(g_tip);

    HDC dc = GetDC(g_tip);
    HFONT old = (HFONT)SelectObject(dc, tip_font());
    RECT calc = { 0, 0, px(320), 0 };
    DrawTextW(dc, g_tip_text, -1, &calc, DT_LEFT | DT_TOP | DT_NOPREFIX | DT_WORDBREAK | DT_CALCRECT);
    SelectObject(dc, old);
    ReleaseDC(g_tip, dc);

    int w = (calc.right - calc.left) + px(16) + 2;
    int h = (calc.bottom - calc.top) + px(8) + 2;
    RECT mon = monitor_work_for(anchor);
    int x = (anchor.left + anchor.right) / 2 - w / 2;
    int y = anchor.bottom + px(6);
    if (x + w > mon.right - px(4)) x = mon.right - px(4) - w;
    if (x < mon.left + px(4)) x = mon.left + px(4);
    if (y + h > mon.bottom) y = anchor.top - h - px(6);
    SetWindowPos(g_tip, HWND_TOPMOST, x, y, w, h, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    InvalidateRect(g_tip, NULL, FALSE);
}

void as_tray_tip_hide(void)
{
    if (g_tip && IsWindowVisible(g_tip)) ShowWindow(g_tip, SW_HIDE);
}

/* -------------------------------------------------------------- popover */

static int pop_cell(void) { return px(34); }
static int pop_pad(void) { return px(8); }
static int pop_icon(void) { return px(18); }

static RECT pop_cell_rect(int k)
{
    int cell = pop_cell(), pad = pop_pad();
    int col = k % g_pop_cols, row = k / g_pop_cols;
    RECT rc = { pad + col * cell, pad + row * cell, pad + (col + 1) * cell, pad + (row + 1) * cell };
    return rc;
}

static int pop_hit(int x, int y)
{
    for (int k = 0; k < g_pop_count; k++) {
        RECT rc = pop_cell_rect(k);
        POINT pt = { x, y };
        if (PtInRect(&rc, pt)) return k;
    }
    return -1;
}

static BOOL pop_cell_target(int k, AsTrayZone *out_zone, int *out_idx)
{
    if (k < 0 || k >= g_pop_count) return FALSE;
    if (k < g_pop_squeezed) {
        if (out_zone) *out_zone = AS_TRAY_ZONE_BAR;
        if (out_idx) *out_idx = k;
        return TRUE;
    }
    if (out_zone) *out_zone = AS_TRAY_ZONE_HIDDEN;
    if (out_idx) *out_idx = k - g_pop_squeezed;
    return TRUE;
}

static void pop_sync_icon_rects(void)
{
    if (!g_pop) return;
    for (int k = 0; k < g_pop_count; k++) {
        AsTrayZone zone;
        int idx;
        if (!pop_cell_target(k, &zone, &idx)) continue;
        RECT rc = pop_cell_rect(k);
        MapWindowPoints(g_pop, NULL, (POINT *)&rc, 2);
        as_tray_host_zone_set_rect(zone, idx, rc);
    }
}

static BOOL pop_layout(void)
{
    int bar_n = as_tray_host_bar_count();
    if (g_pop_squeezed > bar_n) g_pop_squeezed = bar_n;
    if (g_pop_squeezed < 0) g_pop_squeezed = 0;
    int hidden_n = as_tray_host_hidden_count();
    g_pop_count = g_pop_squeezed + hidden_n;
    if (g_pop_count <= 0) return FALSE;
    g_pop_cols = g_pop_count < k_pop_cols_max ? g_pop_count : k_pop_cols_max;
    int rows = (g_pop_count + g_pop_cols - 1) / g_pop_cols;
    int w = pop_pad() * 2 + g_pop_cols * pop_cell();
    int h = pop_pad() * 2 + rows * pop_cell();
    RECT mon = monitor_work_for(g_pop_anchor);
    int x = (g_pop_anchor.left + g_pop_anchor.right) / 2 - w / 2;
    int y = g_pop_anchor.bottom + px(4);
    if (x + w > mon.right - px(6)) x = mon.right - px(6) - w;
    if (x < mon.left + px(6)) x = mon.left + px(6);
    SetWindowPos(g_pop, HWND_TOPMOST, x, y, w, h, SWP_NOACTIVATE);
    pop_sync_icon_rects();
    return TRUE;
}

static void pop_paint(HWND hwnd)
{
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(hwnd, &ps);
    RECT rc;
    GetClientRect(hwnd, &rc);
    int w = rc.right, h = rc.bottom;
    HDC mem = CreateCompatibleDC(dc);
    HBITMAP bmp = CreateCompatibleBitmap(dc, w > 0 ? w : 1, h > 0 ? h : 1);
    HGDIOBJ old_bmp = SelectObject(mem, bmp);

    HBRUSH bg = CreateSolidBrush(bg_color());
    FillRect(mem, &rc, bg);
    DeleteObject(bg);

    int icon = pop_icon();
    for (int k = 0; k < g_pop_count; k++) {
        RECT cell = pop_cell_rect(k);
        if (k == g_pop_hover) {
            HBRUSH hb = CreateSolidBrush(hover_color());
            HPEN np = (HPEN)GetStockObject(NULL_PEN);
            HGDIOBJ op = SelectObject(mem, np);
            HGDIOBJ ob = SelectObject(mem, hb);
            RoundRect(mem, cell.left + 2, cell.top + 2, cell.right - 1, cell.bottom - 1, px(8), px(8));
            SelectObject(mem, ob);
            SelectObject(mem, op);
            DeleteObject(hb);
        }
        AsTrayZone zone;
        int idx;
        const AsTrayIcon *e = pop_cell_target(k, &zone, &idx)
            ? as_tray_host_zone_icon(zone, idx)
            : NULL;
        if (e && e->icon) {
            int x = cell.left + (cell.right - cell.left - icon) / 2;
            int y = cell.top + (cell.bottom - cell.top - icon) / 2;
            DrawIconEx(mem, x, y, e->icon, icon, icon, 0, NULL, DI_NORMAL);
        }
    }

    BitBlt(dc, 0, 0, w, h, mem, 0, 0, SRCCOPY);
    SelectObject(mem, old_bmp);
    DeleteObject(bmp);
    DeleteDC(mem);
    EndPaint(hwnd, &ps);
}

static void pop_set_hover(int k)
{
    if (k == g_pop_hover) return;
    g_pop_hover = k;
    if (g_pop) InvalidateRect(g_pop, NULL, FALSE);
}

static LRESULT CALLBACK pop_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        pop_paint(hwnd);
        return 0;
    case WM_MOUSEMOVE: {
        if (!g_pop_tracking) {
            TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, hwnd, 0 };
            TrackMouseEvent(&tme);
            g_pop_tracking = TRUE;
        }
        int k = pop_hit(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        pop_set_hover(k);
        POINT pt;
        GetCursorPos(&pt);
        AsTrayZone zone = AS_TRAY_ZONE_HIDDEN;
        int idx = -1;
        if (pop_cell_target(k, &zone, &idx)) {
            as_tray_host_zone_hover(zone, idx, pt);
        } else {
            as_tray_host_zone_hover(AS_TRAY_ZONE_HIDDEN, -1, pt);
        }
        return 0;
    }
    case WM_MOUSELEAVE: {
        g_pop_tracking = FALSE;
        pop_set_hover(-1);
        POINT pt = { 0, 0 };
        as_tray_host_zone_hover(AS_TRAY_ZONE_HIDDEN, -1, pt);
        return 0;
    }
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN:
    case WM_LBUTTONUP:
    case WM_RBUTTONUP: {
        int k = pop_hit(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        AsTrayZone zone = AS_TRAY_ZONE_HIDDEN;
        int idx = -1;
        if (!pop_cell_target(k, &zone, &idx)) return 0;
        POINT pt;
        GetCursorPos(&pt);
        pop_sync_icon_rects();
        as_tray_host_zone_mouse(zone, idx, msg, pt);
        if (msg == WM_RBUTTONUP) {
            /* The owner's context menu is coming up; get out of its way. */
            as_tray_overflow_close();
        } else if (msg == WM_LBUTTONUP) {
            KillTimer(hwnd, k_pop_timer_close);
            SetTimer(hwnd, k_pop_timer_close, GetDoubleClickTime() + 60, NULL);
        } else if (msg == WM_LBUTTONDOWN) {
            KillTimer(hwnd, k_pop_timer_close);
        }
        return 0;
    }
    case WM_TIMER:
        if (wp == k_pop_timer_close) {
            KillTimer(hwnd, k_pop_timer_close);
            as_tray_overflow_close();
        }
        return 0;
    case WM_ACTIVATE:
        if (LOWORD(wp) == WA_INACTIVE) {
            KillTimer(hwnd, k_pop_timer_close);
            as_tray_overflow_close();
        }
        return 0;
    case WM_KEYDOWN:
        if (wp == VK_ESCAPE) as_tray_overflow_close();
        return 0;
    case WM_CLOSE:
        as_tray_overflow_close();
        return 0;
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static BOOL ensure_pop(HINSTANCE inst)
{
    if (!ensure_classes(inst)) return FALSE;
    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    if (!GetClassInfoExW(g_inst, k_pop_class, &wc)) {
        memset(&wc, 0, sizeof(wc));
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = pop_proc;
        wc.hInstance = g_inst;
        wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
        wc.lpszClassName = k_pop_class;
        if (!RegisterClassExW(&wc)) return FALSE;
    }
    if (!g_pop) {
        g_pop = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, k_pop_class, L"AquaShell Tray Overflow",
            WS_POPUP, 0, 0, 10, 10, NULL, NULL, g_inst, NULL);
    }
    return g_pop != NULL;
}

void as_tray_overflow_toggle(HINSTANCE instance, RECT anchor, int squeezed_count)
{
    if (as_tray_overflow_is_open()) {
        as_tray_overflow_close();
        return;
    }
    if (!ensure_pop(instance)) return;
    g_pop_anchor = anchor;
    g_pop_squeezed = squeezed_count < 0 ? 0 : squeezed_count;
    g_pop_hover = -1;
    apply_dwm_style(g_pop);
    if (!pop_layout()) return;
    ShowWindow(g_pop, SW_SHOW);
    SetForegroundWindow(g_pop);
    InvalidateRect(g_pop, NULL, FALSE);
}

void as_tray_overflow_refresh(int squeezed_count)
{
    if (!as_tray_overflow_is_open()) return;
    g_pop_squeezed = squeezed_count < 0 ? 0 : squeezed_count;
    if (!pop_layout()) {
        as_tray_overflow_close();
        return;
    }
    InvalidateRect(g_pop, NULL, FALSE);
}

void as_tray_overflow_close(void)
{
    if (g_pop && IsWindowVisible(g_pop)) {
        ShowWindow(g_pop, SW_HIDE);
        g_pop_hover = -1;
        g_pop_tracking = FALSE;
        as_tray_tip_hide();
    }
}

BOOL as_tray_overflow_is_open(void)
{
    return g_pop && IsWindowVisible(g_pop);
}
