#include "popup_menu.h"
#include "../render/render.h"
#include <windowsx.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

static const wchar_t k_popup_menu_class[] = L"AquaShell.PopupMenu";

typedef struct {
    AsMenuEntry entry;
    AsVisual *visual;
    RECT rc;
    BOOL is_rendered_hovered;
} MenuRow;

static HWND g_hwnd;
static AsWindow *g_win;
static AsVisual *g_bg_visual;
static MenuRow g_rows[AS_MAX_POPUP_MENU_ITEMS];
static int g_row_count;
static int g_hovered = -1;
static UINT g_dpi = USER_DEFAULT_SCREEN_DPI;
static BOOL g_dark = TRUE;
static BOOL g_closing;
static int g_win_w;
static int g_win_h;
static AsPopupSelectCallback g_on_select;
static AsPopupDismissCallback g_on_dismiss;
static void *g_ctx;

static BOOL g_has_checks;

static int px(int logical)
{
    return as_dpi_scale(logical, g_dpi);
}

static AsColor menu_text_color(BOOL dark, BOOL danger, BOOL hovered)
{
    if (hovered) return as_rgba(255, 255, 255, 255);
    if (danger) return dark ? as_rgba(255, 69, 58, 255) : as_rgba(215, 0, 21, 255);
    return dark ? as_rgba(242, 242, 244, 255) : as_rgba(20, 20, 22, 255);
}

static AsColor menu_hover_bg(BOOL dark, BOOL danger)
{
    if (danger) return dark ? as_rgba(255, 69, 58, 232) : as_rgba(220, 38, 38, 232);
    return as_rgba(10, 132, 255, dark ? 232 : 235);
}

static void paint_row(int idx)
{
    if (idx < 0 || idx >= g_row_count || !g_rows[idx].visual) return;
    MenuRow *r = &g_rows[idx];
    int rw = r->rc.right - r->rc.left;
    int rh = r->rc.bottom - r->rc.top;
    if (rw <= 0 || rh <= 0) return;

    if (r->entry.separator) {
        AsColor sep_col = g_dark ? as_rgba(255, 255, 255, 36) : as_rgba(0, 0, 0, 28);
        as_visual_render_solid_bar(r->visual, rw, 1, sep_col, as_rgba(0, 0, 0, 0));
        as_visual_set_transform(r->visual, (float)r->rc.left, (float)(r->rc.top + rh / 2), 1.0f, 1.0f);
        as_visual_set_hit_box(r->visual, -1, (RECT){0});
        return;
    }

    BOOL hov = (idx == g_hovered) && r->entry.enabled;
    r->is_rendered_hovered = hov;
    AsColor ink = menu_text_color(g_dark, r->entry.danger, hov);
    AsColor check_col = hov ? as_rgba(255, 255, 255, 255) : (g_dark ? as_rgba(242, 242, 244, 240) : as_rgba(20, 20, 22, 240));
    AsColor hint_col = hov
        ? as_rgba(255, 255, 255, 215)
        : (g_dark ? as_rgba(255, 255, 255, 130) : as_rgba(20, 20, 22, 128));
    AsTextStyle style = {
        L"Microsoft YaHei UI",
        (float)px(13),
        r->entry.bold ? 600 : 400,
        ink,
        AS_TEXT_ALIGN_LEFT,
        TRUE
    };

    as_visual_render_menu_row(
        r->visual, rw, rh,
        hov, r->entry.checked, r->entry.enabled,
        r->entry.text, r->entry.hint, style,
        menu_hover_bg(g_dark, r->entry.danger),
        check_col, hint_col,
        (float)px(6), px(8), g_has_checks ? px(18) : 0);

    as_visual_set_transform(r->visual, (float)r->rc.left, (float)r->rc.top, 1.0f, 1.0f);
    as_visual_set_hit_box(r->visual, r->entry.enabled ? idx : -1, r->rc);
}

static void set_hovered_row(int next)
{
    if (next == g_hovered) return;
    int prev = g_hovered;
    g_hovered = next;
    if (prev >= 0 && prev < g_row_count) paint_row(prev);
    if (g_hovered >= 0 && g_hovered < g_row_count) paint_row(g_hovered);
    if (g_win) as_window_commit(g_win);
}

static void destroy_menu_internal(BOOL fire_dismiss, int selected_command_id)
{
    if (g_closing) return;
    g_closing = TRUE;

    AsPopupSelectCallback sel_cb = g_on_select;
    AsPopupDismissCallback dis_cb = g_on_dismiss;
    void *ctx = g_ctx;

    g_on_select = NULL;
    g_on_dismiss = NULL;
    g_ctx = NULL;

    if (g_win) {
        as_window_destroy(g_win);
        g_win = NULL;
    }
    g_bg_visual = NULL;
    for (int i = 0; i < g_row_count; i++) {
        g_rows[i].visual = NULL;
    }
    g_row_count = 0;
    g_hovered = -1;

    HWND h = g_hwnd;
    g_hwnd = NULL;
    if (h && IsWindow(h)) {
        DestroyWindow(h);
    }

    g_closing = FALSE;

    if (fire_dismiss && dis_cb) {
        dis_cb(ctx);
    }
    if (selected_command_id > 0 && sel_cb) {
        sel_cb(selected_command_id, ctx);
    }
}

static void move_selection(int delta)
{
    if (g_row_count <= 0) return;
    int start = g_hovered;
    for (int step = 0; step < g_row_count; step++) {
        int cand;
        if (start < 0) {
            cand = (delta > 0) ? step : (g_row_count - 1 - step);
        } else {
            cand = (start + (step + 1) * delta) % g_row_count;
            if (cand < 0) cand += g_row_count;
        }
        if (!g_rows[cand].entry.separator && g_rows[cand].entry.enabled) {
            set_hovered_row(cand);
            return;
        }
    }
}

static LRESULT CALLBACK popup_menu_wnd_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(hwnd, &ps);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_MOUSEMOVE: {
        TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, hwnd, 0 };
        TrackMouseEvent(&tme);
        POINT pt = { GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam) };
        int hit = g_win ? as_window_hit_test(g_win, pt, NULL) : -1;
        set_hovered_row(hit);
        return 0;
    }
    case WM_MOUSELEAVE:
        set_hovered_row(-1);
        return 0;
    case WM_LBUTTONUP: {
        POINT pt = { GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam) };
        int hit = g_win ? as_window_hit_test(g_win, pt, NULL) : -1;
        if (hit >= 0 && hit < g_row_count && !g_rows[hit].entry.separator && g_rows[hit].entry.enabled) {
            int cmd = g_rows[hit].entry.command_id;
            destroy_menu_internal(TRUE, cmd);
        }
        return 0;
    }
    case WM_RBUTTONUP:
        destroy_menu_internal(TRUE, 0);
        return 0;
    case WM_KEYDOWN:
        if (wparam == VK_ESCAPE) {
            destroy_menu_internal(TRUE, 0);
            return 0;
        }
        if (wparam == VK_DOWN) {
            move_selection(1);
            return 0;
        }
        if (wparam == VK_UP) {
            move_selection(-1);
            return 0;
        }
        if (wparam == VK_RETURN) {
            if (g_hovered >= 0 && g_hovered < g_row_count &&
                !g_rows[g_hovered].entry.separator && g_rows[g_hovered].entry.enabled) {
                int cmd = g_rows[g_hovered].entry.command_id;
                destroy_menu_internal(TRUE, cmd);
            }
            return 0;
        }
        return 0;
    case WM_ACTIVATE:
        if (LOWORD(wparam) == WA_INACTIVE && !g_closing) {
            destroy_menu_internal(TRUE, 0);
        }
        return 0;
    case WM_KILLFOCUS:
        if (!g_closing) {
            destroy_menu_internal(TRUE, 0);
        }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

BOOL as_popup_menu_show(HINSTANCE instance, HWND owner,
    const AsMenuEntry *entries, int count,
    POINT anchor_phys, BOOL above, BOOL center_x,
    UINT dpi, BOOL dark,
    AsPopupSelectCallback on_select,
    AsPopupDismissCallback on_dismiss,
    void *ctx)
{
    as_popup_menu_close();
    if (!entries || count <= 0) return FALSE;
    if (!as_render_init()) return FALSE;

    g_dpi = dpi ? dpi : USER_DEFAULT_SCREEN_DPI;
    g_dark = dark;

    /* Sanitize separators: no leading, trailing, or consecutive separators */
    g_row_count = 0;
    for (int i = 0; i < count && g_row_count < AS_MAX_POPUP_MENU_ITEMS; i++) {
        if (entries[i].separator) {
            if (g_row_count == 0 || g_rows[g_row_count - 1].entry.separator) continue;
        }
        memset(&g_rows[g_row_count], 0, sizeof(MenuRow));
        g_rows[g_row_count].entry = entries[i];
        g_row_count++;
    }
    while (g_row_count > 0 && g_rows[g_row_count - 1].entry.separator) {
        g_row_count--;
    }
    if (g_row_count == 0) return FALSE;

    /* Measure ideal width and height */
    int pad_outer = px(6);
    int row_h = px(28);
    int sep_h = px(9);
    int pad_x = px(8);
    g_has_checks = FALSE;
    for (int i = 0; i < g_row_count; i++) {
        if (!g_rows[i].entry.separator && g_rows[i].entry.checked) {
            g_has_checks = TRUE;
            break;
        }
    }
    int check_w = g_has_checks ? px(18) : 0;
    int min_w = px(210);
    int max_w = px(380);

    int content_w = min_w - 2 * pad_outer;
    int total_h = 2 * pad_outer;

    for (int i = 0; i < g_row_count; i++) {
        if (g_rows[i].entry.separator) {
            total_h += sep_h;
            continue;
        }
        total_h += row_h;
        AsTextStyle measure_style = {
            L"Microsoft YaHei UI",
            (float)px(13),
            g_rows[i].entry.bold ? 600 : 400,
            as_rgba(255, 255, 255, 255),
            AS_TEXT_ALIGN_LEFT,
            FALSE
        };
        SIZE sz = {0, 0};
        as_visual_measure_text(g_rows[i].entry.text, measure_style, (float)max_w, (float)row_h, &sz);
        int hint_w = 0;
        if (g_rows[i].entry.hint[0]) {
            AsTextStyle hstyle = measure_style;
            hstyle.font_weight = 400;
            hstyle.font_size_px = (float)px(12);
            SIZE hsz = {0, 0};
            as_visual_measure_text(g_rows[i].entry.hint, hstyle, (float)max_w * 0.5f, (float)row_h, &hsz);
            hint_w = hsz.cx + px(24);
        }
        int needed = sz.cx + hint_w + check_w + 2 * pad_x + px(14);
        if (needed > content_w) content_w = needed;
    }

    int win_w = content_w + 2 * pad_outer;
    if (win_w < min_w) win_w = min_w;
    if (win_w > max_w) win_w = max_w;
    int win_h = total_h;
    g_win_w = win_w;
    g_win_h = win_h;

    /* Clamp position to the monitor containing anchor_phys */
    HMONITOR mon = MonitorFromPoint(anchor_phys, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi = {0};
    mi.cbSize = sizeof(mi);
    RECT bounds = { 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
    if (mon && GetMonitorInfoW(mon, &mi)) {
        bounds = mi.rcMonitor;
    }

    int left = center_x ? (anchor_phys.x - win_w / 2) : anchor_phys.x;
    int top = above ? (anchor_phys.y - win_h) : anchor_phys.y;
    int margin = px(6);
    if (left < bounds.left + margin) left = bounds.left + margin;
    if (left + win_w > bounds.right - margin) left = bounds.right - margin - win_w;
    if (top < bounds.top + margin) top = bounds.top + margin;
    if (top + win_h > bounds.bottom - margin) top = bounds.bottom - margin - win_h;

    WNDCLASSW wc = {0};
    wc.hInstance = instance;
    wc.lpszClassName = k_popup_menu_class;
    wc.lpfnWndProc = popup_menu_wnd_proc;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return FALSE;
    }

    DWORD ex_style = WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOREDIRECTIONBITMAP;
    g_hwnd = CreateWindowExW(ex_style, k_popup_menu_class, L"AquaShell \x83DC\x5355", WS_POPUP,
        left, top, win_w, win_h, owner, NULL, instance, NULL);
    if (!g_hwnd) return FALSE;

    g_win = as_window_attach(g_hwnd);
    if (!g_win) {
        DestroyWindow(g_hwnd);
        g_hwnd = NULL;
        return FALSE;
    }

    AsColor acrylic_tint = g_dark ? as_rgba(32, 32, 35, 206) : as_rgba(246, 246, 248, 212);
    as_window_set_acrylic(g_win, acrylic_tint, g_dark, AS_CORNER_ROUND);

    g_bg_visual = as_visual_create(g_win);
    if (!g_bg_visual) {
        destroy_menu_internal(FALSE, 0);
        return FALSE;
    }

    AsColor bg_fill = as_window_has_acrylic(g_win)
        ? as_rgba(0, 0, 0, 0)
        : (g_dark ? as_rgba(34, 34, 38, 246) : as_rgba(248, 248, 250, 248));
    AsColor bg_border = g_dark ? as_rgba(255, 255, 255, 42) : as_rgba(0, 0, 0, 28);
    as_visual_render_round_rect_in_canvas(
        g_bg_visual, win_w, win_h,
        0.0f, 0.0f, (float)win_w, (float)win_h,
        (float)px(10), bg_fill, bg_border, 1.0f);
    as_visual_set_transform(g_bg_visual, 0.0f, 0.0f, 1.0f, 1.0f);

    int y = pad_outer;
    int row_w = win_w - 2 * pad_outer;
    int sep_inset = px(10);
    for (int i = 0; i < g_row_count; i++) {
        g_rows[i].visual = as_visual_create(g_win);
        if (!g_rows[i].visual) {
            destroy_menu_internal(FALSE, 0);
            return FALSE;
        }
        if (g_rows[i].entry.separator) {
            g_rows[i].rc = (RECT){ pad_outer + sep_inset, y, win_w - pad_outer - sep_inset, y + sep_h };
            y += sep_h;
        } else {
            g_rows[i].rc = (RECT){ pad_outer, y, pad_outer + row_w, y + row_h };
            y += row_h;
        }
        paint_row(i);
    }

    g_hovered = -1;
    g_on_select = on_select;
    g_on_dismiss = on_dismiss;
    g_ctx = ctx;

    as_window_commit(g_win);
    ShowWindow(g_hwnd, SW_SHOW);
    SetForegroundWindow(g_hwnd);
    return TRUE;
}

void as_popup_menu_close(void)
{
    if (g_hwnd || g_win) {
        destroy_menu_internal(TRUE, 0);
    }
}

BOOL as_popup_menu_is_open(void)
{
    return g_hwnd != NULL && IsWindow(g_hwnd);
}

BOOL as_popup_menu_selftest(HINSTANCE instance, HWND owner, UINT dpi, BOOL dark)
{
    AsRenderStats before = as_render_get_stats();

    AsMenuEntry items[5] = {0};
    lstrcpynW(items[0].text, L"\x6253\x5F00", ARRAYSIZE(items[0].text));
    items[0].command_id = 1;
    items[0].enabled = TRUE;

    items[1].separator = TRUE;

    lstrcpynW(items[2].text, L"\x4ECE Dock \x4E2D\x79FB\x9664", ARRAYSIZE(items[2].text));
    items[2].command_id = 2;
    items[2].enabled = TRUE;

    items[3].separator = TRUE;

    lstrcpynW(items[4].text, L"Dock \x8BBE\x7F6E\x2026", ARRAYSIZE(items[4].text));
    items[4].command_id = 3;
    items[4].enabled = TRUE;

    POINT pt = { 400, 400 };
    if (!as_popup_menu_show(instance, owner, items, 5, pt, TRUE, TRUE, dpi, dark, NULL, NULL, NULL)) {
        return FALSE;
    }
    if (!as_popup_menu_is_open()) return FALSE;

    /* Verify hover hit-test and keyboard navigation */
    move_selection(1);
    BOOL hover_ok = (g_hovered == 0);
    as_popup_menu_close();

    AsRenderStats after = as_render_get_stats();
    return hover_ok && !as_popup_menu_is_open() &&
           after.live_windows == before.live_windows &&
           after.live_visuals == before.live_visuals;
}
