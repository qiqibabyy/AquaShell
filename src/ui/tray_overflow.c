#include "tray_overflow.h"
#include "../render/render.h"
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
static const wchar_t k_pill_class[] = L"AquaShellTrayDragPill";
static const wchar_t k_pop_class[] = L"AquaShellTrayOverflow";

enum {
    k_pop_cols_max = 6,
    k_pop_timer_close = 1,
    k_pop_timer_drag_poll = 2
};

static HINSTANCE g_inst;
static BOOL g_dark = TRUE;
static UINT g_dpi = USER_DEFAULT_SCREEN_DPI;
static AsTrayOverflowCallbacks g_cbs;

static HWND g_tip;
static wchar_t g_tip_text[260];
static HFONT g_tip_font;
static UINT g_tip_font_dpi;

static HWND g_pill;
static wchar_t g_pill_text[64];
static BOOL g_pill_emphasize;

static HWND g_pop;
static int g_pop_squeezed;
static int g_pop_count;
static int g_pop_cols;
static int g_pop_hover = -1;
static RECT g_pop_anchor;
static BOOL g_pop_tracking;

/* External drag-target state (dragging from menu bar into popover) */
static BOOL g_pop_drag_host_mode;
static BOOL g_pop_opened_for_drag;
static BOOL g_pop_ext_drag_over;
static int g_pop_ext_insert_idx = -1;

/* Internal drag state (dragging from popover cell to reorder or move back to bar) */
static AsTrayDragState g_pop_drag;
static AsTrayDragGeom g_pop_drag_base_geom;
static BOOL g_pop_alt_rdown;
static AsTrayZone g_pop_alt_rdown_zone;
static int g_pop_alt_rdown_idx = -1;

static int px(int v)
{
    return as_dpi_scale(v, g_dpi);
}

void as_tray_ui_set_theme(BOOL dark, UINT dpi)
{
    g_dark = dark;
    g_dpi = dpi ? dpi : USER_DEFAULT_SCREEN_DPI;
}

void as_tray_overflow_set_callbacks(const AsTrayOverflowCallbacks *cbs)
{
    if (cbs) g_cbs = *cbs;
    else memset(&g_cbs, 0, sizeof(g_cbs));
}

static COLORREF bg_color(void) { return g_dark ? RGB(44, 44, 46) : RGB(246, 246, 248); }
static COLORREF fg_color(void) { return g_dark ? RGB(240, 240, 242) : RGB(28, 28, 30); }
static COLORREF hover_color(void) { return g_dark ? RGB(70, 70, 74) : RGB(222, 222, 226); }
static COLORREF accent_color(void) { return g_dark ? RGB(10, 132, 255) : RGB(0, 122, 255); }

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

/* ------------------------------------------------------------ drag pill */

static LRESULT CALLBACK pill_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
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
        COLORREF bgc = g_pill_emphasize
            ? (g_dark ? RGB(58, 58, 62) : RGB(42, 42, 46))
            : (g_dark ? RGB(44, 44, 48) : RGB(242, 242, 246));
        COLORREF fgc = g_pill_emphasize
            ? RGB(255, 255, 255)
            : fg_color();
        HBRUSH bg = CreateSolidBrush(bgc);
        FillRect(dc, &rc, bg);
        DeleteObject(bg);
        HFONT old = (HFONT)SelectObject(dc, tip_font());
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, fgc);
        DrawTextW(dc, g_pill_text, -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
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
    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    if (!GetClassInfoExW(inst, k_pill_class, &wc)) {
        memset(&wc, 0, sizeof(wc));
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = pill_proc;
        wc.hInstance = inst;
        wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
        wc.lpszClassName = k_pill_class;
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

void as_tray_drag_pill_show(const wchar_t *text, POINT anchor_screen, BOOL emphasize_hide)
{
    if (!text || !text[0]) {
        as_tray_drag_pill_hide();
        return;
    }
    if (!ensure_classes(g_inst)) return;
    BOOL text_changed = (wcscmp(g_pill_text, text) != 0) || (g_pill_emphasize != emphasize_hide);
    lstrcpynW(g_pill_text, text, ARRAYSIZE(g_pill_text));
    g_pill_emphasize = emphasize_hide;

    if (!g_pill) {
        g_pill = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT,
            k_pill_class, L"", WS_POPUP, 0, 0, 10, 10, NULL, NULL, g_inst, NULL);
        if (!g_pill) return;
    }
    apply_dwm_style(g_pill);

    HDC dc = GetDC(g_pill);
    HFONT old = (HFONT)SelectObject(dc, tip_font());
    RECT calc = { 0, 0, px(240), 0 };
    DrawTextW(dc, g_pill_text, -1, &calc, DT_LEFT | DT_TOP | DT_SINGLELINE | DT_NOPREFIX | DT_CALCRECT);
    SelectObject(dc, old);
    ReleaseDC(g_pill, dc);

    int w = (calc.right - calc.left) + px(20);
    int h = (calc.bottom - calc.top) + px(10);
    if (h < px(24)) h = px(24);
    RECT anchor = { anchor_screen.x, anchor_screen.y, anchor_screen.x + 1, anchor_screen.y + 1 };
    RECT mon = monitor_work_for(anchor);
    int x = anchor_screen.x - w / 2;
    int y = anchor_screen.y + px(14);
    if (x + w > mon.right - px(6)) x = mon.right - px(6) - w;
    if (x < mon.left + px(6)) x = mon.left + px(6);
    if (y + h > mon.bottom - px(6)) y = anchor_screen.y - h - px(10);

    SetWindowPos(g_pill, HWND_TOPMOST, x, y, w, h, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    if (text_changed) InvalidateRect(g_pill, NULL, FALSE);
}

void as_tray_drag_pill_hide(void)
{
    if (g_pill && IsWindowVisible(g_pill)) ShowWindow(g_pill, SW_HIDE);
}

/* -------------------------------------------------------------- popover */

static int pop_cell(void) { return px(34); }
static int pop_pad(void) { return px(8); }
static int pop_icon(void) { return px(18); }

static RECT pop_cell_rect(int k)
{
    int cell = pop_cell(), pad = pop_pad();
    int cols = g_pop_cols > 0 ? g_pop_cols : 1;
    int col = k % cols, row = k / cols;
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

static BOOL pop_layout(BOOL allow_empty_drop)
{
    int bar_n = as_tray_host_bar_count();
    if (g_pop_squeezed > bar_n) g_pop_squeezed = bar_n;
    if (g_pop_squeezed < 0) g_pop_squeezed = 0;
    int hidden_n = as_tray_host_hidden_count();
    g_pop_count = g_pop_squeezed + hidden_n;
    if (g_pop_count <= 0 && !allow_empty_drop) return FALSE;

    int visual_cells = g_pop_count > 0 ? g_pop_count : 1;
    g_pop_cols = visual_cells < k_pop_cols_max ? visual_cells : k_pop_cols_max;
    int rows = (visual_cells + g_pop_cols - 1) / g_pop_cols;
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

static void draw_insert_bar(HDC mem, int insert_idx, int total_cells)
{
    if (total_cells <= 0) {
        /* Empty drop target cell highlight */
        RECT cell = pop_cell_rect(0);
        HPEN pen = CreatePen(PS_SOLID, px(2), accent_color());
        HBRUSH br = CreateSolidBrush(hover_color());
        HGDIOBJ op = SelectObject(mem, pen);
        HGDIOBJ ob = SelectObject(mem, br);
        RoundRect(mem, cell.left + 2, cell.top + 2, cell.right - 2, cell.bottom - 2, px(8), px(8));
        SelectObject(mem, ob);
        SelectObject(mem, op);
        DeleteObject(br);
        DeleteObject(pen);
        return;
    }

    int idx = insert_idx;
    if (idx < 0) idx = 0;
    if (idx > total_cells) idx = total_cells;

    RECT bar;
    int bar_w = px(3);
    if (bar_w < 2) bar_w = 2;
    if (idx < total_cells) {
        RECT cell = pop_cell_rect(idx);
        bar.left = cell.left - bar_w / 2;
        bar.top = cell.top + px(4);
        bar.right = bar.left + bar_w;
        bar.bottom = cell.bottom - px(4);
    } else {
        RECT cell = pop_cell_rect(total_cells - 1);
        bar.left = cell.right - bar_w / 2;
        bar.top = cell.top + px(4);
        bar.right = bar.left + bar_w;
        bar.bottom = cell.bottom - px(4);
    }
    HBRUSH ab = CreateSolidBrush(accent_color());
    FillRect(mem, &bar, ab);
    DeleteObject(ab);
}

static void draw_attention_dot(HDC dc, int center_x, int center_y)
{
    int size = px(6);
    int x = center_x - size / 2;
    int y = center_y - size / 2;
    HPEN border = CreatePen(PS_SOLID, px(1), bg_color());
    HBRUSH fill = CreateSolidBrush(RGB(255, 59, 48));
    if (border && fill) {
        HGDIOBJ old_pen = SelectObject(dc, border);
        HGDIOBJ old_brush = SelectObject(dc, fill);
        Ellipse(dc, x, y, x + size, y + size);
        SelectObject(dc, old_pen);
        SelectObject(dc, old_brush);
    }
    if (fill) DeleteObject(fill);
    if (border) DeleteObject(border);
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
    BOOL internal_dragging = (g_pop_drag.phase == AS_TRAY_DRAG_ACTIVE);
    for (int k = 0; k < g_pop_count; k++) {
        RECT cell = pop_cell_rect(k);
        BOOL is_drag_src = internal_dragging && (k == g_pop_drag.source_overflow_cell);
        if (!internal_dragging && !g_pop_ext_drag_over && k == g_pop_hover) {
            HBRUSH hb = CreateSolidBrush(hover_color());
            HPEN np = (HPEN)GetStockObject(NULL_PEN);
            HGDIOBJ op = SelectObject(mem, np);
            HGDIOBJ ob = SelectObject(mem, hb);
            RoundRect(mem, cell.left + 2, cell.top + 2, cell.right - 1, cell.bottom - 1, px(8), px(8));
            SelectObject(mem, ob);
            SelectObject(mem, op);
            DeleteObject(hb);
        } else if (is_drag_src) {
            /* Subtle dashed/tinted slot where the dragged icon came from */
            HBRUSH hb = CreateSolidBrush(hover_color());
            HPEN np = (HPEN)GetStockObject(NULL_PEN);
            HGDIOBJ op = SelectObject(mem, np);
            HGDIOBJ ob = SelectObject(mem, hb);
            RoundRect(mem, cell.left + 3, cell.top + 3, cell.right - 2, cell.bottom - 2, px(8), px(8));
            SelectObject(mem, ob);
            SelectObject(mem, op);
            DeleteObject(hb);
            continue;
        }
        AsTrayZone zone;
        int idx;
        const AsTrayIcon *e = pop_cell_target(k, &zone, &idx)
            ? as_tray_host_zone_icon(zone, idx)
            : NULL;
        if (e) {
            HICON displayed = as_tray_host_display_icon(e);
            int x = cell.left + (cell.right - cell.left - icon) / 2;
            int y = cell.top + (cell.bottom - cell.top - icon) / 2;
            /* GDI stretching of small tray icons is nearest-neighbour; use the WIC-scaled copy */
            if (displayed && !as_bitmap_draw_gdi(mem, as_tray_host_zone_bitmap(zone, idx, icon), x, y)) {
                DrawIconEx(mem, x, y, displayed, icon, icon, 0, NULL, DI_NORMAL);
            }
            if (as_tray_host_has_attention(e)) draw_attention_dot(mem, x + icon, y);
        }
    }

    if (g_pop_ext_drag_over) {
        draw_insert_bar(mem, g_pop_ext_insert_idx, g_pop_count);
    } else if (internal_dragging && g_pop_drag.drop_target == AS_TRAY_DROP_OVERFLOW) {
        /* Map remaining-cell insert index back to visual cell boundary */
        int vis_ins = g_pop_drag.overflow_insert_idx;
        if (g_pop_drag.source_overflow_cell >= 0 && vis_ins >= g_pop_drag.source_overflow_cell) {
            vis_ins++;
        }
        draw_insert_bar(mem, vis_ins, g_pop_count);
    }

    /* Draw dragged icon following pointer inside popover */
    if (internal_dragging && g_pop_drag.drop_target == AS_TRAY_DROP_OVERFLOW) {
        const AsTrayIcon *de = as_tray_host_icon_by_key(g_pop_drag.drag_key);
        HICON displayed = as_tray_host_display_icon(de);
        if (displayed) {
            POINT cpt = g_pop_drag.cur_pt;
            ScreenToClient(hwnd, &cpt);
            if (!as_bitmap_draw_gdi(mem, as_tray_host_bitmap_by_key(g_pop_drag.drag_key, icon),
                    cpt.x - icon / 2, cpt.y - icon / 2)) {
                DrawIconEx(mem, cpt.x - icon / 2, cpt.y - icon / 2, displayed, icon, icon, 0, NULL, DI_NORMAL);
            }
            if (as_tray_host_has_attention(de)) draw_attention_dot(mem, cpt.x - icon / 2 + icon, cpt.y - icon / 2);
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

static void pop_build_combined_geom(AsTrayDragGeom *out_geom)
{
    memset(out_geom, 0, sizeof(*out_geom));
    if (g_cbs.get_bar_geom) {
        g_cbs.get_bar_geom(out_geom, g_cbs.ctx);
    }
    if (!out_geom->dpi) out_geom->dpi = g_dpi ? g_dpi : USER_DEFAULT_SCREEN_DPI;
    out_geom->overflow_open = as_tray_overflow_get_geom(
        &out_geom->overflow_rect,
        out_geom->overflow_cell_rects, AS_TRAY_DRAG_MAX_OVERFLOW_CELLS,
        &out_geom->overflow_cell_count, &out_geom->overflow_cols);
}

static void pop_cancel_internal_drag(void)
{
    if (g_pop_drag.phase == AS_TRAY_DRAG_IDLE) return;
    BOOL was_active = (g_pop_drag.phase == AS_TRAY_DRAG_ACTIVE);
    AsTrayDragResult res;
    as_tray_drag_cancel(&g_pop_drag, &res);
    as_tray_host_cancel_pending_click();
    if (g_pop) {
        KillTimer(g_pop, k_pop_timer_drag_poll);
        if (GetCapture() == g_pop) ReleaseCapture();
    }
    as_tray_drag_pill_hide();
    if (was_active && g_cbs.on_drag_finish) {
        g_cbs.on_drag_finish(&res, g_cbs.ctx);
    }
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
        POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        ClientToScreen(hwnd, &pt);

        if (g_pop_drag.phase != AS_TRAY_DRAG_IDLE) {
            if ((GetAsyncKeyState(VK_ESCAPE) & 0x8000) != 0) {
                pop_cancel_internal_drag();
                return 0;
            }
            AsTrayDragStep step;
            as_tray_drag_move(&g_pop_drag, pt, GetTickCount64(), &g_pop_drag_base_geom, &step);
            if (step.started_drag) {
                KillTimer(hwnd, k_pop_timer_close);
                as_tray_host_cancel_hover();
                as_tray_host_cancel_pending_click();
                SetTimer(hwnd, k_pop_timer_drag_poll, 50, NULL);
            }
            if (g_pop_drag.phase == AS_TRAY_DRAG_ACTIVE) {
                if (g_cbs.on_drag_update) {
                    g_cbs.on_drag_update(&g_pop_drag, g_cbs.ctx);
                }
                InvalidateRect(hwnd, NULL, FALSE);
                return 0;
            }
        }

        if (!g_pop_tracking) {
            TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, hwnd, 0 };
            TrackMouseEvent(&tme);
            g_pop_tracking = TRUE;
        }
        int k = pop_hit(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        pop_set_hover(k);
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
    case WM_LBUTTONDOWN: {
        int k = pop_hit(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        AsTrayZone zone = AS_TRAY_ZONE_HIDDEN;
        int idx = -1;
        if (!pop_cell_target(k, &zone, &idx)) return 0;
        const AsTrayIcon *e = as_tray_host_zone_icon(zone, idx);
        if (!e) return 0;

        KillTimer(hwnd, k_pop_timer_close);
        POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        ClientToScreen(hwnd, &pt);
        BOOL alt_down = (GetKeyState(VK_MENU) & 0x8000) != 0;
        pop_sync_icon_rects();
        pop_build_combined_geom(&g_pop_drag_base_geom);
        as_tray_drag_press(&g_pop_drag, AS_TRAY_DRAG_SRC_OVERFLOW, e->serial, e->key,
            -1, k, alt_down, pt, GetTickCount64());
        as_tray_host_zone_mouse_ex(zone, idx, WM_LBUTTONDOWN, pt, alt_down);
        SetCapture(hwnd);
        return 0;
    }
    case WM_LBUTTONUP: {
        POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        ClientToScreen(hwnd, &pt);
        if (g_pop_drag.phase == AS_TRAY_DRAG_ACTIVE) {
            KillTimer(hwnd, k_pop_timer_drag_poll);
            AsTrayDragResult res;
            as_tray_drag_release(&g_pop_drag, &res);
            if (GetCapture() == hwnd) ReleaseCapture();
            as_tray_drag_pill_hide();
            InvalidateRect(hwnd, NULL, FALSE);
            if (g_cbs.on_drag_finish) {
                g_cbs.on_drag_finish(&res, g_cbs.ctx);
            }
            return 0;
        }
        if (g_pop_drag.phase == AS_TRAY_DRAG_PRESSED) {
            BOOL alt_down = g_pop_drag.alt_down;
            int src_k = g_pop_drag.source_overflow_cell;
            as_tray_drag_reset(&g_pop_drag);
            if (GetCapture() == hwnd) ReleaseCapture();

            AsTrayZone zone = AS_TRAY_ZONE_HIDDEN;
            int idx = -1;
            if (pop_cell_target(src_k, &zone, &idx)) {
                pop_sync_icon_rects();
                as_tray_host_zone_mouse_ex(zone, idx, WM_LBUTTONUP, pt, alt_down);
                if (!alt_down) {
                    KillTimer(hwnd, k_pop_timer_close);
                    SetTimer(hwnd, k_pop_timer_close, GetDoubleClickTime() + 60, NULL);
                }
            }
            return 0;
        }
        return 0;
    }
    case WM_RBUTTONDOWN: {
        if (g_pop_drag.phase == AS_TRAY_DRAG_ACTIVE) {
            pop_cancel_internal_drag();
            return 0;
        }
        int k = pop_hit(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        AsTrayZone zone = AS_TRAY_ZONE_HIDDEN;
        int idx = -1;
        if (!pop_cell_target(k, &zone, &idx)) return 0;
        if ((GetKeyState(VK_MENU) & 0x8000) != 0) {
            g_pop_alt_rdown = TRUE;
            g_pop_alt_rdown_zone = zone;
            g_pop_alt_rdown_idx = idx;
            return 0;
        }
        g_pop_alt_rdown = FALSE;
        POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        ClientToScreen(hwnd, &pt);
        pop_sync_icon_rects();
        as_tray_host_zone_mouse_ex(zone, idx, WM_RBUTTONDOWN, pt, FALSE);
        return 0;
    }
    case WM_RBUTTONUP: {
        POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        ClientToScreen(hwnd, &pt);
        if (g_pop_alt_rdown || (GetKeyState(VK_MENU) & 0x8000) != 0) {
            AsTrayZone zone = g_pop_alt_rdown_zone;
            int idx = g_pop_alt_rdown_idx;
            if (!g_pop_alt_rdown) {
                int k = pop_hit(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
                if (!pop_cell_target(k, &zone, &idx)) return 0;
            }
            g_pop_alt_rdown = FALSE;
            g_pop_alt_rdown_idx = -1;
            if (g_cbs.on_alt_rclick) {
                g_cbs.on_alt_rclick(zone, idx, pt, g_cbs.ctx);
            }
            return 0;
        }
        int k = pop_hit(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        AsTrayZone zone = AS_TRAY_ZONE_HIDDEN;
        int idx = -1;
        if (!pop_cell_target(k, &zone, &idx)) return 0;
        pop_sync_icon_rects();
        as_tray_host_zone_mouse_ex(zone, idx, WM_RBUTTONUP, pt, FALSE);
        /* The owner's context menu is coming up; get out of its way. */
        as_tray_overflow_close();
        return 0;
    }
    case WM_CAPTURECHANGED:
        if ((HWND)lp != hwnd && g_pop_drag.phase != AS_TRAY_DRAG_IDLE) {
            pop_cancel_internal_drag();
        }
        return 0;
    case WM_TIMER:
        if (wp == k_pop_timer_close) {
            KillTimer(hwnd, k_pop_timer_close);
            as_tray_overflow_close();
        } else if (wp == k_pop_timer_drag_poll) {
            if (g_pop_drag.phase == AS_TRAY_DRAG_ACTIVE &&
                (GetAsyncKeyState(VK_ESCAPE) & 0x8000) != 0) {
                pop_cancel_internal_drag();
            }
        }
        return 0;
    case WM_ACTIVATE:
        if (LOWORD(wp) == WA_INACTIVE && !g_pop_drag_host_mode && g_pop_drag.phase != AS_TRAY_DRAG_ACTIVE) {
            KillTimer(hwnd, k_pop_timer_close);
            as_tray_overflow_close();
        }
        return 0;
    case WM_KEYDOWN:
        if (wp == VK_ESCAPE) {
            if (g_pop_drag.phase != AS_TRAY_DRAG_IDLE) {
                pop_cancel_internal_drag();
            } else {
                as_tray_overflow_close();
            }
        }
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
    g_pop_drag_host_mode = FALSE;
    g_pop_opened_for_drag = FALSE;
    g_pop_ext_drag_over = FALSE;
    g_pop_ext_insert_idx = -1;
    apply_dwm_style(g_pop);
    if (!pop_layout(FALSE)) return;
    ShowWindow(g_pop, SW_SHOW);
    SetForegroundWindow(g_pop);
    InvalidateRect(g_pop, NULL, FALSE);
}

void as_tray_overflow_open_for_drag(HINSTANCE instance, RECT anchor, int squeezed_count)
{
    if (!ensure_pop(instance)) return;
    g_pop_anchor = anchor;
    g_pop_squeezed = squeezed_count < 0 ? 0 : squeezed_count;
    g_pop_hover = -1;
    g_pop_drag_host_mode = TRUE;
    if (!as_tray_overflow_is_open()) {
        g_pop_opened_for_drag = TRUE;
    }
    apply_dwm_style(g_pop);
    if (!pop_layout(TRUE)) return;
    ShowWindow(g_pop, SW_SHOWNOACTIVATE);
    InvalidateRect(g_pop, NULL, FALSE);
}

void as_tray_overflow_refresh(int squeezed_count)
{
    if (!as_tray_overflow_is_open()) return;
    g_pop_squeezed = squeezed_count < 0 ? 0 : squeezed_count;
    if (!pop_layout(g_pop_drag_host_mode)) {
        as_tray_overflow_close();
        return;
    }
    InvalidateRect(g_pop, NULL, FALSE);
}

void as_tray_overflow_close(void)
{
    pop_cancel_internal_drag();
    g_pop_drag_host_mode = FALSE;
    g_pop_opened_for_drag = FALSE;
    g_pop_ext_drag_over = FALSE;
    g_pop_ext_insert_idx = -1;
    g_pop_alt_rdown = FALSE;
    g_pop_alt_rdown_idx = -1;
    if (g_pop && IsWindowVisible(g_pop)) {
        KillTimer(g_pop, k_pop_timer_close);
        KillTimer(g_pop, k_pop_timer_drag_poll);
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

BOOL as_tray_overflow_is_dragging(void)
{
    return g_pop_drag.phase == AS_TRAY_DRAG_ACTIVE;
}

const wchar_t *as_tray_overflow_drag_key(void)
{
    return g_pop_drag.phase != AS_TRAY_DRAG_IDLE ? g_pop_drag.drag_key : NULL;
}

void as_tray_overflow_cancel_drag(void)
{
    pop_cancel_internal_drag();
}

BOOL as_tray_overflow_get_geom(RECT *out_rect, RECT *out_cells, int max_cells,
    int *out_cell_count, int *out_cols)
{
    if (out_rect) memset(out_rect, 0, sizeof(*out_rect));
    if (out_cell_count) *out_cell_count = 0;
    if (out_cols) *out_cols = 1;
    if (!as_tray_overflow_is_open()) return FALSE;

    RECT wr = {0};
    GetWindowRect(g_pop, &wr);
    if (out_rect) *out_rect = wr;
    if (out_cols) *out_cols = g_pop_cols > 0 ? g_pop_cols : 1;

    int n = g_pop_count;
    if (n > max_cells) n = max_cells;
    if (out_cells) {
        for (int k = 0; k < n; k++) {
            RECT r = pop_cell_rect(k);
            MapWindowPoints(g_pop, NULL, (POINT *)&r, 2);
            out_cells[k] = r;
        }
    }
    if (out_cell_count) *out_cell_count = n;
    return TRUE;
}

void as_tray_overflow_drag_over(POINT screen_pt, const wchar_t *drag_key, int insert_idx)
{
    (void)screen_pt;
    (void)drag_key;
    if (!as_tray_overflow_is_open()) return;
    if (!g_pop_ext_drag_over || g_pop_ext_insert_idx != insert_idx) {
        g_pop_ext_drag_over = TRUE;
        g_pop_ext_insert_idx = insert_idx;
        InvalidateRect(g_pop, NULL, FALSE);
    }
}

void as_tray_overflow_drag_leave(void)
{
    if (!g_pop_ext_drag_over) return;
    g_pop_ext_drag_over = FALSE;
    g_pop_ext_insert_idx = -1;
    if (as_tray_overflow_is_open()) InvalidateRect(g_pop, NULL, FALSE);
}

void as_tray_overflow_end_drag_host(BOOL close_if_opened_for_drag)
{
    BOOL was_opened_for_drag = g_pop_opened_for_drag;
    g_pop_drag_host_mode = FALSE;
    g_pop_opened_for_drag = FALSE;
    g_pop_ext_drag_over = FALSE;
    g_pop_ext_insert_idx = -1;
    if (as_tray_overflow_is_open()) {
        if ((close_if_opened_for_drag && was_opened_for_drag) || g_pop_count <= 0) {
            as_tray_overflow_close();
        } else {
            InvalidateRect(g_pop, NULL, FALSE);
        }
    }
}
