#include "confirm_dialog.h"
#include "../core/paths.h"
#include "../render/render.h"
#include <windowsx.h>
#include <wchar.h>

static const wchar_t k_confirm_class[] = L"AquaShell.ConfirmDialog";

enum {
    k_hit_cancel = 1,
    k_hit_ok = 2
};

static HWND g_hwnd;
static AsWindow *g_win;
static AsVisual *g_bg_vis;
static AsVisual *g_icon_vis;
static AsVisual *g_title_vis;
static AsVisual *g_msg_vis;
static AsVisual *g_cancel_vis;
static AsVisual *g_ok_vis;
static AsBitmap *g_icon_bmp;

static UINT g_dpi = USER_DEFAULT_SCREEN_DPI;
static BOOL g_dark = TRUE;
static BOOL g_danger;
static BOOL g_closing;
static int g_hovered_btn = 0;
static RECT g_cancel_rc;
static RECT g_ok_rc;
static wchar_t g_ok_text[64];
static AsConfirmCallback g_on_ok;
static void *g_ctx;

static int px(int logical)
{
    return as_dpi_scale(logical, g_dpi);
}

static void paint_buttons(void)
{
    if (!g_win || !g_cancel_vis || !g_ok_vis) return;

    int cw = g_cancel_rc.right - g_cancel_rc.left;
    int ch = g_cancel_rc.bottom - g_cancel_rc.top;
    int ow = g_ok_rc.right - g_ok_rc.left;
    int oh = g_ok_rc.bottom - g_ok_rc.top;
    float radius = (float)px(7);

    /* Cancel button (plain glass) */
    BOOL cancel_hov = (g_hovered_btn == k_hit_cancel);
    AsColor cancel_bg = g_dark
        ? (cancel_hov ? as_rgba(255, 255, 255, 48) : as_rgba(255, 255, 255, 28))
        : (cancel_hov ? as_rgba(0, 0, 0, 26) : as_rgba(0, 0, 0, 14));
    AsColor cancel_bd = g_dark ? as_rgba(255, 255, 255, 40) : as_rgba(0, 0, 0, 24);
    AsTextStyle cancel_style = {
        L"Microsoft YaHei UI", (float)px(13), 400,
        g_dark ? as_rgba(242, 242, 244, 255) : as_rgba(20, 20, 22, 255),
        AS_TEXT_ALIGN_CENTER, TRUE
    };
    as_visual_render_round_button(g_cancel_vis, cw, ch, L"\x53D6\x6D88", cancel_style, radius, cancel_bg, cancel_bd);
    as_visual_set_transform(g_cancel_vis, (float)g_cancel_rc.left, (float)g_cancel_rc.top, 1.0f, 1.0f);
    as_visual_set_hit_box(g_cancel_vis, k_hit_cancel, g_cancel_rc);

    /* Confirm button uses the selected accent, with red reserved for destructive actions. */
    BOOL ok_hov = (g_hovered_btn == k_hit_ok);
    AsColor ok_bg;
    if (g_danger) {
        ok_bg = ok_hov
            ? (g_dark ? as_rgba(255, 92, 82, 255) : as_rgba(235, 38, 38, 255))
            : (g_dark ? as_rgba(255, 69, 58, 245) : as_rgba(215, 0, 21, 245));
    } else {
        ok_bg = as_render_ui_accent(g_dark);
        if (ok_hov) {
            ok_bg.r += (255 - ok_bg.r) / 8;
            ok_bg.g += (255 - ok_bg.g) / 8;
            ok_bg.b += (255 - ok_bg.b) / 8;
        }
    }
    AsColor white = as_rgba(255, 255, 255, 255);
    AsColor black = as_rgba(0, 0, 0, 255);
    AsTextStyle ok_style = {
        L"Microsoft YaHei UI", (float)px(13), 600,
        as_color_contrast_ratio(white, ok_bg) >= 4.5f ? white : black,
        AS_TEXT_ALIGN_CENTER, TRUE
    };
    as_visual_render_round_button(g_ok_vis, ow, oh, g_ok_text, ok_style, radius, ok_bg, as_rgba(0, 0, 0, 0));
    as_visual_set_transform(g_ok_vis, (float)g_ok_rc.left, (float)g_ok_rc.top, 1.0f, 1.0f);
    as_visual_set_hit_box(g_ok_vis, k_hit_ok, g_ok_rc);
}

static void destroy_dialog_internal(BOOL run_ok)
{
    if (g_closing) return;
    g_closing = TRUE;

    AsConfirmCallback ok_cb = g_on_ok;
    void *ctx = g_ctx;
    g_on_ok = NULL;
    g_ctx = NULL;

    if (g_icon_bmp) {
        as_bitmap_destroy(g_icon_bmp);
        g_icon_bmp = NULL;
    }
    if (g_win) {
        as_window_destroy(g_win);
        g_win = NULL;
    }
    g_bg_vis = g_icon_vis = g_title_vis = g_msg_vis = g_cancel_vis = g_ok_vis = NULL;
    g_hovered_btn = 0;

    HWND h = g_hwnd;
    g_hwnd = NULL;
    if (h && IsWindow(h)) {
        DestroyWindow(h);
    }

    g_closing = FALSE;

    if (run_ok && ok_cb) {
        ok_cb(ctx);
    }
}

static LRESULT CALLBACK confirm_wnd_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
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
        int hit = g_win ? as_window_hit_test(g_win, pt, NULL) : 0;
        if (hit < 0) hit = 0;
        if (hit != g_hovered_btn) {
            g_hovered_btn = hit;
            paint_buttons();
            if (g_win) as_window_commit(g_win);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        if (g_hovered_btn != 0) {
            g_hovered_btn = 0;
            paint_buttons();
            if (g_win) as_window_commit(g_win);
        }
        return 0;
    case WM_LBUTTONUP: {
        POINT pt = { GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam) };
        int hit = g_win ? as_window_hit_test(g_win, pt, NULL) : 0;
        if (hit == k_hit_cancel) {
            destroy_dialog_internal(FALSE);
        } else if (hit == k_hit_ok) {
            destroy_dialog_internal(TRUE);
        }
        return 0;
    }
    case WM_KEYDOWN:
        if (wparam == VK_ESCAPE) {
            destroy_dialog_internal(FALSE);
            return 0;
        }
        if (wparam == VK_RETURN) {
            destroy_dialog_internal(TRUE);
            return 0;
        }
        return 0;
    case WM_ACTIVATE:
        if (LOWORD(wparam) == WA_INACTIVE && !g_closing) {
            destroy_dialog_internal(FALSE);
        }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

BOOL as_confirm_dialog_show(HINSTANCE instance, HWND owner,
    const wchar_t *title, const wchar_t *message, const wchar_t *ok_text,
    BOOL danger, const wchar_t *asset_icon,
    UINT dpi, BOOL dark,
    AsConfirmCallback on_ok, void *ctx)
{
    as_confirm_dialog_close();
    if (!title || !title[0] || !as_render_init()) return FALSE;

    g_dpi = dpi ? dpi : USER_DEFAULT_SCREEN_DPI;
    g_dark = dark;
    g_danger = danger;
    lstrcpynW(g_ok_text, (ok_text && ok_text[0]) ? ok_text : L"\x786E\x5B9A", ARRAYSIZE(g_ok_text));

    int pad_x = px(20);
    int pad_top = px(18);
    int pad_bot = px(16);
    int content_w = px(280);
    int win_w = content_w + 2 * pad_x;

    int icon_sz = px(52);
    int gap_icon = px(10);
    int gap_msg = px(6);
    int gap_btn = px(18);
    int btn_h = px(32);
    int btn_gap = px(10);

    AsColor fg = g_dark ? as_rgba(244, 244, 246, 255) : as_rgba(20, 20, 22, 255);
    AsColor fg_sec = g_dark ? as_rgba(210, 210, 216, 215) : as_rgba(70, 70, 78, 220);

    AsTextStyle title_style = {
        L"Microsoft YaHei UI", (float)px(15), 600, fg, AS_TEXT_ALIGN_CENTER, FALSE
    };
    AsTextStyle msg_style = {
        L"Microsoft YaHei UI", (float)px(12), 400, fg_sec, AS_TEXT_ALIGN_CENTER, FALSE
    };

    SIZE title_sz = {0, 0}, msg_sz = {0, 0};
    as_visual_measure_wrapped_text(title, title_style, (float)content_w, (float)px(120), &title_sz);
    int title_h = title_sz.cy + px(4);
    if (title_h < px(22)) title_h = px(22);

    int msg_h = 0;
    if (message && message[0]) {
        as_visual_measure_wrapped_text(message, msg_style, (float)content_w, (float)px(180), &msg_sz);
        msg_h = msg_sz.cy + px(4);
        if (msg_h < px(18)) msg_h = px(18);
    }

    int y = pad_top;
    int icon_y = y;
    y += icon_sz + gap_icon;
    int title_y = y;
    y += title_h;
    int msg_y = y + gap_msg;
    if (msg_h > 0) y = msg_y + msg_h;
    int btn_y = y + gap_btn;
    int win_h = btn_y + btn_h + pad_bot;

    POINT cursor = {0, 0};
    GetCursorPos(&cursor);
    HMONITOR mon = MonitorFromPoint(cursor, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi = {0};
    mi.cbSize = sizeof(mi);
    RECT bounds = { 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
    if (mon && GetMonitorInfoW(mon, &mi)) {
        bounds = mi.rcMonitor;
    }

    int left = bounds.left + ((bounds.right - bounds.left) - win_w) / 2;
    int top = bounds.top + (int)((bounds.bottom - bounds.top) * 0.28);

    WNDCLASSW wc = {0};
    wc.hInstance = instance;
    wc.lpszClassName = k_confirm_class;
    wc.lpfnWndProc = confirm_wnd_proc;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return FALSE;
    }

    DWORD ex_style = WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOREDIRECTIONBITMAP;
    g_hwnd = CreateWindowExW(ex_style, k_confirm_class, L"AquaShell \x786E\x8BA4", WS_POPUP,
        left, top, win_w, win_h, owner, NULL, instance, NULL);
    if (!g_hwnd) return FALSE;

    g_win = as_window_attach(g_hwnd);
    if (!g_win) {
        DestroyWindow(g_hwnd);
        g_hwnd = NULL;
        return FALSE;
    }

    AsColor acrylic_tint = g_dark ? as_rgba(34, 34, 38, 214) : as_rgba(248, 248, 250, 222);
    as_window_set_acrylic(g_win, acrylic_tint, g_dark, AS_CORNER_ROUND);

    g_bg_vis = as_visual_create(g_win);
    g_icon_vis = as_visual_create(g_win);
    g_title_vis = as_visual_create(g_win);
    g_msg_vis = as_visual_create(g_win);
    g_cancel_vis = as_visual_create(g_win);
    g_ok_vis = as_visual_create(g_win);
    if (!g_bg_vis || !g_icon_vis || !g_title_vis || !g_msg_vis || !g_cancel_vis || !g_ok_vis) {
        destroy_dialog_internal(FALSE);
        return FALSE;
    }

    AsColor bg_fill = as_window_has_acrylic(g_win)
        ? as_rgba(0, 0, 0, 0)
        : (g_dark ? as_rgba(36, 36, 40, 248) : as_rgba(248, 248, 250, 250));
    AsColor bg_border = g_dark ? as_rgba(255, 255, 255, 44) : as_rgba(0, 0, 0, 28);
    as_visual_render_round_rect_in_canvas(
        g_bg_vis, win_w, win_h,
        0.0f, 0.0f, (float)win_w, (float)win_h,
        (float)px(12), bg_fill, bg_border, 1.0f);
    as_visual_set_transform(g_bg_vis, 0.0f, 0.0f, 1.0f, 1.0f);

    wchar_t icon_path[AS_PATH_CAP];
    const wchar_t *asset = (asset_icon && asset_icon[0]) ? asset_icon : L"trash-full.png";
    if (as_paths_asset_file(asset, icon_path, ARRAYSIZE(icon_path))) {
        g_icon_bmp = as_bitmap_load_file(icon_path);
    }
    if (g_icon_bmp) {
        as_visual_render_bitmap(g_icon_vis, g_icon_bmp, icon_sz, icon_sz);
        as_visual_set_transform(g_icon_vis, (float)((win_w - icon_sz) / 2), (float)icon_y, 1.0f, 1.0f);
    } else {
        as_visual_set_visible(g_icon_vis, FALSE);
    }

    as_visual_render_wrapped_text(g_title_vis, content_w, title_h, title, title_style);
    as_visual_set_transform(g_title_vis, (float)pad_x, (float)title_y, 1.0f, 1.0f);

    if (msg_h > 0) {
        as_visual_render_wrapped_text(g_msg_vis, content_w, msg_h, message, msg_style);
        as_visual_set_transform(g_msg_vis, (float)pad_x, (float)msg_y, 1.0f, 1.0f);
    } else {
        as_visual_set_visible(g_msg_vis, FALSE);
    }

    int btn_w = (content_w - btn_gap) / 2;
    g_cancel_rc = (RECT){ pad_x, btn_y, pad_x + btn_w, btn_y + btn_h };
    g_ok_rc = (RECT){ pad_x + btn_w + btn_gap, btn_y, pad_x + content_w, btn_y + btn_h };

    g_hovered_btn = 0;
    g_on_ok = on_ok;
    g_ctx = ctx;

    paint_buttons();
    as_window_commit(g_win);
    ShowWindow(g_hwnd, SW_SHOW);
    SetForegroundWindow(g_hwnd);
    return TRUE;
}

void as_confirm_dialog_close(void)
{
    if (g_hwnd || g_win) {
        destroy_dialog_internal(FALSE);
    }
}

BOOL as_confirm_dialog_is_open(void)
{
    return g_hwnd != NULL && IsWindow(g_hwnd);
}

BOOL as_confirm_dialog_selftest(HINSTANCE instance, HWND owner, UINT dpi, BOOL dark)
{
    AsRenderStats before = as_render_get_stats();
    if (!as_confirm_dialog_show(instance, owner,
            L"\x6E05\x7A7A\x56DE\x6536\x7AD9\xFF1F",
            L"\x56DE\x6536\x7AD9\x4E2D\x7684\x9879\x76EE\x5C06\x88AB\x6C38\x4E45\x5220\x9664\xFF0C\x65E0\x6CD5\x64A4\x9500\x3002",
            L"\x6E05\x7A7A", TRUE, L"trash-full.png", dpi, dark, NULL, NULL)) {
        return FALSE;
    }
    BOOL opened = as_confirm_dialog_is_open();
    as_confirm_dialog_close();
    AsRenderStats after = as_render_get_stats();
    return opened && !as_confirm_dialog_is_open() &&
           after.live_windows == before.live_windows &&
           after.live_visuals == before.live_visuals &&
           after.live_bitmaps == before.live_bitmaps;
}
