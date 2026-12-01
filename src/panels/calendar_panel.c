#include "calendar_panel.h"
#include "../core/config.h"
#include "../render/render.h"
#include "../status/menu_status.h"
#include "../status/system_controls.h"
#include <windowsx.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

enum {
    CAL_HIT_PREV   = 1,
    CAL_HIT_NEXT   = 2,
    CAL_HIT_TODAY  = 3,
    CAL_HIT_FOOTER = 4
};

typedef struct {
    HWND hwnd;
    AsWindow *win;
    UINT dpi;
    BOOL dark;
    POINT anchor_phys;
    int win_w;
    int win_h;

    int view_year;
    int view_month;
    SYSTEMTIME today;
    int hovered_hit;
    BOOL selftest_mode;

    AsVisual *v_bg;
    AsVisual *v_today;
    AsVisual *v_month;
    AsVisual *v_prev;
    AsVisual *v_next;
    AsVisual *v_grid;
    AsVisual *v_sep;
    AsVisual *v_footer;
} CalState;

static CalState *g_cal;

static int cal_px(const CalState *st, int logical)
{
    return as_dpi_scale(logical, st->dpi);
}

static void cal_compute_position(CalState *st, int w, int h, int *out_x, int *out_y)
{
    HMONITOR mon = MonitorFromPoint(st->anchor_phys, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi = {0};
    mi.cbSize = sizeof(mi);
    RECT b = { 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
    if (mon && GetMonitorInfoW(mon, &mi)) {
        b = mi.rcMonitor;
    }
    int margin = cal_px(st, 8);
    int left = st->anchor_phys.x - w / 2;
    int top = st->anchor_phys.y + cal_px(st, 6);
    if (left + w > b.right - margin) left = b.right - margin - w;
    if (left < b.left + margin) left = b.left + margin;
    if (top + h > b.bottom - margin) top = b.bottom - margin - h;
    if (top < b.top + margin) top = b.top + margin;
    *out_x = left;
    *out_y = top;
}

static const wchar_t *weekday_zh(WORD wday)
{
    static const wchar_t *k_days[7] = {
        L"\x661F\x671F\x65E5", L"\x661F\x671F\x4E00", L"\x661F\x671F\x4E8C",
        L"\x661F\x671F\x4E09", L"\x661F\x671F\x56DB", L"\x661F\x671F\x4E94",
        L"\x661F\x671F\x516D"
    };
    return (wday < 7) ? k_days[wday] : L"";
}

static void cal_render_all(CalState *st)
{
    if (!st || !st->win) return;

    int pad = cal_px(st, 14);
    int win_w = st->win_w;
    int win_h = st->win_h;
    int inner_w = win_w - 2 * pad;

    AsColor acrylic_tint = st->dark ? as_rgba(30, 30, 34, 208) : as_rgba(246, 246, 248, 214);
    as_window_set_acrylic(st->win, acrylic_tint, st->dark, AS_CORNER_ROUND);

    AsColor bg_fill = as_window_has_acrylic(st->win)
        ? as_rgba(0, 0, 0, 0)
        : (st->dark ? as_rgba(32, 32, 36, 248) : as_rgba(248, 248, 250, 248));
    AsColor bg_bd = st->dark ? as_rgba(255, 255, 255, 44) : as_rgba(0, 0, 0, 28);
    as_visual_render_round_rect_in_canvas(
        st->v_bg, win_w, win_h, 0.0f, 0.0f, (float)win_w, (float)win_h,
        (float)cal_px(st, 12), bg_fill, bg_bd, 1.0f);
    as_visual_set_transform(st->v_bg, 0.0f, 0.0f, 1.0f, 1.0f);

    AsColor ink = st->dark ? as_rgba(245, 245, 247, 255) : as_rgba(20, 20, 24, 255);
    AsColor sub = st->dark ? as_rgba(255, 255, 255, 165) : as_rgba(20, 20, 24, 155);

    int y = pad;
    int today_h = cal_px(st, 20);
    wchar_t today_buf[64];
    swprintf(today_buf, ARRAYSIZE(today_buf), L"%u\x5E74%u\x6708%u\x65E5 %ls",
        st->today.wYear, st->today.wMonth, st->today.wDay, weekday_zh(st->today.wDayOfWeek));
    AsTextStyle tstyle = { L"Microsoft YaHei UI", (float)cal_px(st, 12), 400, sub, AS_TEXT_ALIGN_LEFT, FALSE };
    as_visual_render_text(st->v_today, inner_w, today_h, today_buf, tstyle);
    as_visual_set_transform(st->v_today, (float)pad, (float)y, 1.0f, 1.0f);
    as_visual_set_hit_box(st->v_today, CAL_HIT_TODAY, (RECT){ pad, y, pad + inner_w, y + today_h });
    y += today_h + cal_px(st, 6);

    int nav_h = cal_px(st, 28);
    int btn_w = cal_px(st, 28);
    int btn_gap = cal_px(st, 4);
    wchar_t month_buf[32];
    swprintf(month_buf, ARRAYSIZE(month_buf), L"%d\x5E74 %d\x6708", st->view_year, st->view_month);
    AsTextStyle mstyle = { L"Microsoft YaHei UI", (float)cal_px(st, 15), 600, ink, AS_TEXT_ALIGN_LEFT, FALSE };
    as_visual_render_text(st->v_month, inner_w - 2 * btn_w - btn_gap - cal_px(st, 6), nav_h, month_buf, mstyle);
    as_visual_set_transform(st->v_month, (float)pad, (float)y, 1.0f, 1.0f);

    AsTextStyle bstyle = { L"Segoe Fluent Icons", (float)cal_px(st, 11), 400, ink, AS_TEXT_ALIGN_CENTER, FALSE };
    wchar_t prev_g[2] = { 0xE76B, 0 };
    wchar_t next_g[2] = { 0xE76C, 0 };
    int x_next = pad + inner_w - btn_w;
    int x_prev = x_next - btn_gap - btn_w;
    AsColor prev_bg = (st->hovered_hit == CAL_HIT_PREV)
        ? (st->dark ? as_rgba(255, 255, 255, 36) : as_rgba(0, 0, 0, 22))
        : as_rgba(0, 0, 0, 0);
    AsColor next_bg = (st->hovered_hit == CAL_HIT_NEXT)
        ? (st->dark ? as_rgba(255, 255, 255, 36) : as_rgba(0, 0, 0, 22))
        : as_rgba(0, 0, 0, 0);
    as_visual_render_round_button(st->v_prev, btn_w, nav_h, prev_g, bstyle, (float)cal_px(st, 7), prev_bg, as_rgba(0, 0, 0, 0));
    as_visual_set_transform(st->v_prev, (float)x_prev, (float)y, 1.0f, 1.0f);
    as_visual_set_hit_box(st->v_prev, CAL_HIT_PREV, (RECT){ x_prev, y, x_prev + btn_w, y + nav_h });

    as_visual_render_round_button(st->v_next, btn_w, nav_h, next_g, bstyle, (float)cal_px(st, 7), next_bg, as_rgba(0, 0, 0, 0));
    as_visual_set_transform(st->v_next, (float)x_next, (float)y, 1.0f, 1.0f);
    as_visual_set_hit_box(st->v_next, CAL_HIT_NEXT, (RECT){ x_next, y, x_next + btn_w, y + nav_h });
    y += nav_h + cal_px(st, 8);

    int grid_h = cal_px(st, 210);
    int days[42];
    BOOL in_month[42];
    BOOL is_today[42];
    as_calendar_build_month_grid(
        st->view_year, st->view_month,
        st->today.wYear, st->today.wMonth, st->today.wDay,
        days, in_month, is_today);
    as_visual_render_calendar_grid(st->v_grid, inner_w, grid_h, days, in_month, is_today, st->dark, st->dpi);
    as_visual_set_transform(st->v_grid, (float)pad, (float)y, 1.0f, 1.0f);
    y += grid_h + cal_px(st, 10);

    AsColor sep_col = st->dark ? as_rgba(255, 255, 255, 28) : as_rgba(0, 0, 0, 22);
    as_visual_render_solid_bar(st->v_sep, inner_w, 1, sep_col, as_rgba(0, 0, 0, 0));
    as_visual_set_transform(st->v_sep, (float)pad, (float)y, 1.0f, 1.0f);
    y += cal_px(st, 10);

    int foot_h = cal_px(st, 30);
    AsColor foot_bg = (st->hovered_hit == CAL_HIT_FOOTER)
        ? (st->dark ? as_rgba(255, 255, 255, 38) : as_rgba(0, 0, 0, 24))
        : (st->dark ? as_rgba(255, 255, 255, 16) : as_rgba(0, 0, 0, 10));
    AsTextStyle fstyle = { L"Microsoft YaHei UI", (float)cal_px(st, 12), 400, ink, AS_TEXT_ALIGN_CENTER, FALSE };
    as_visual_render_round_button(st->v_footer, inner_w, foot_h,
        L"\x65E5\x671F\x548C\x65F6\x95F4\x8BBE\x7F6E\x2026", fstyle, (float)cal_px(st, 8), foot_bg, as_rgba(0, 0, 0, 0));
    as_visual_set_transform(st->v_footer, (float)pad, (float)y, 1.0f, 1.0f);
    as_visual_set_hit_box(st->v_footer, CAL_HIT_FOOTER, (RECT){ pad, y, pad + inner_w, y + foot_h });

    as_window_commit(st->win);
}

static void cal_step_month(CalState *st, int delta)
{
    st->view_month += delta;
    while (st->view_month < 1) { st->view_month += 12; st->view_year--; }
    while (st->view_month > 12) { st->view_month -= 12; st->view_year++; }
    cal_render_all(st);
}

static LRESULT CALLBACK cal_wnd_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    CalState *st = g_cal;
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(hwnd, &ps);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_MOUSEMOVE:
        if (st && st->win) {
            TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, hwnd, 0 };
            TrackMouseEvent(&tme);
            POINT pt = { GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam) };
            int hit = as_window_hit_test(st->win, pt, NULL);
            if (hit != st->hovered_hit) {
                st->hovered_hit = hit;
                cal_render_all(st);
            }
        }
        return 0;
    case WM_MOUSELEAVE:
        if (st && st->hovered_hit != -1) {
            st->hovered_hit = -1;
            cal_render_all(st);
        }
        return 0;
    case WM_LBUTTONUP:
        if (st && st->win) {
            POINT pt = { GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam) };
            int hit = as_window_hit_test(st->win, pt, NULL);
            if (hit == CAL_HIT_PREV) cal_step_month(st, -1);
            else if (hit == CAL_HIT_NEXT) cal_step_month(st, 1);
            else if (hit == CAL_HIT_TODAY) {
                st->view_year = st->today.wYear;
                st->view_month = st->today.wMonth;
                cal_render_all(st);
            } else if (hit == CAL_HIT_FOOTER) {
                as_ctrl_open_settings_uri(L"ms-settings:dateandtime");
                DestroyWindow(hwnd);
            }
        }
        return 0;
    case WM_KEYDOWN:
        if (wparam == VK_ESCAPE) {
            DestroyWindow(hwnd);
            return 0;
        }
        if (wparam == VK_LEFT && st) { cal_step_month(st, -1); return 0; }
        if (wparam == VK_RIGHT && st) { cal_step_month(st, 1); return 0; }
        return 0;
    case WM_ACTIVATE:
        if (LOWORD(wparam) == WA_INACTIVE && st && !st->selftest_mode) {
            DestroyWindow(hwnd);
        }
        return 0;
    case WM_DESTROY:
        if (st && !st->selftest_mode) {
            PostQuitMessage(0);
        }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

static BOOL cal_create_window(CalState *st, HINSTANCE instance)
{
    WNDCLASSW wc = {0};
    wc.hInstance = instance;
    wc.lpszClassName = AS_CALENDAR_PANEL_CLASS;
    wc.lpfnWndProc = cal_wnd_proc;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return FALSE;
    }

    st->win_w = cal_px(st, 286);
    st->win_h = cal_px(st, 344);
    int wx = 0, wy = 0;
    cal_compute_position(st, st->win_w, st->win_h, &wx, &wy);

    st->hwnd = CreateWindowExW(
        WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOREDIRECTIONBITMAP,
        AS_CALENDAR_PANEL_CLASS,
        L"AquaShell \x65E5\x5386",
        WS_POPUP,
        wx, wy, st->win_w, st->win_h,
        NULL, NULL, instance, NULL);
    if (!st->hwnd) return FALSE;

    st->win = as_window_attach(st->hwnd);
    if (!st->win) {
        DestroyWindow(st->hwnd);
        st->hwnd = NULL;
        return FALSE;
    }

    st->v_bg = as_visual_create(st->win);
    st->v_today = as_visual_create(st->win);
    st->v_month = as_visual_create(st->win);
    st->v_prev = as_visual_create(st->win);
    st->v_next = as_visual_create(st->win);
    st->v_grid = as_visual_create(st->win);
    st->v_sep = as_visual_create(st->win);
    st->v_footer = as_visual_create(st->win);
    if (!st->v_bg || !st->v_footer) {
        as_window_destroy(st->win);
        st->win = NULL;
        DestroyWindow(st->hwnd);
        st->hwnd = NULL;
        return FALSE;
    }

    cal_render_all(st);
    return TRUE;
}

static void cal_destroy_state(CalState *st)
{
    if (!st) return;
    if (st->win) {
        as_window_destroy(st->win);
        st->win = NULL;
    }
    if (st->hwnd && IsWindow(st->hwnd)) {
        DestroyWindow(st->hwnd);
    }
    st->hwnd = NULL;
}

int as_panel_calendar_run(HINSTANCE instance, POINT anchor_phys)
{
    HWND existing = FindWindowW(AS_CALENDAR_PANEL_CLASS, NULL);
    if (existing) {
        PostMessageW(existing, WM_CLOSE, 0, 0);
        return 0;
    }

    if (!as_render_init()) return 1;

    CalState st;
    memset(&st, 0, sizeof(st));
    AsConfig cfg;
    as_config_load(NULL, &cfg);
    st.dark = as_theme_is_dark(cfg.general.theme);
    st.anchor_phys = anchor_phys;
    st.dpi = GetDpiForSystem();
    if (!st.dpi) st.dpi = USER_DEFAULT_SCREEN_DPI;
    GetLocalTime(&st.today);
    st.view_year = st.today.wYear;
    st.view_month = st.today.wMonth;
    st.hovered_hit = -1;

    g_cal = &st;
    if (!cal_create_window(&st, instance)) {
        g_cal = NULL;
        as_render_shutdown();
        return 1;
    }

    ShowWindow(st.hwnd, SW_SHOW);
    SetForegroundWindow(st.hwnd);

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    cal_destroy_state(&st);
    g_cal = NULL;
    as_render_shutdown();
    return 0;
}

BOOL as_panel_calendar_selftest(HINSTANCE instance, UINT dpi, BOOL dark)
{
    AsRenderStats before = as_render_get_stats();
    CalState st;
    memset(&st, 0, sizeof(st));
    st.dpi = dpi ? dpi : USER_DEFAULT_SCREEN_DPI;
    st.dark = dark;
    st.anchor_phys = (POINT){ 900, 40 };
    GetLocalTime(&st.today);
    st.view_year = st.today.wYear;
    st.view_month = st.today.wMonth;
    st.hovered_hit = -1;
    st.selftest_mode = TRUE;

    g_cal = &st;
    BOOL ok = cal_create_window(&st, instance);
    if (ok) {
        cal_step_month(&st, 1);
        cal_step_month(&st, -2);
    }
    cal_destroy_state(&st);
    g_cal = NULL;

    AsRenderStats after = as_render_get_stats();
    return ok && after.live_windows == before.live_windows && after.live_visuals == before.live_visuals;
}
