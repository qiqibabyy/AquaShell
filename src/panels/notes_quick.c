#include "notes_quick.h"
#include "notes_chrome.h"
#include "notes_panel.h"
#include "notes_store.h"
#include "../core/log.h"
#include "../shell/monitors.h"
#include <commctrl.h>
#include <stdlib.h>
#include <wchar.h>
#include <wctype.h>
#include <windowsx.h>

#define QUICK_CLASS L"AquaShell.QuickNote"

/* Quick note: a yellow Stickies-style card with a title strip, a borderless editor and a save pill */

enum {
    quick_editor = 101, quick_save = 102, quick_close = 103, quick_text_max = 64 * 1024,
    k_quick_w = 460, k_quick_h = 270, k_quick_strip = 30, k_quick_footer = 46
};

static const wchar_t k_hint[] = L"Ctrl+Enter 保存 · Esc 关闭";

static struct {
    HWND hwnd, editor;
    HBRUSH paper;
    HFONT font;
    AsCanvas *canvas;
    AsNotePaperPalette palette;
    NcTheme theme;
    UINT dpi;
    BOOL dark, active, render_ok, warn;
    int w, h, hover, press;
    wchar_t status[96];
} g_quick;

static int px(int value)
{
    return as_dpi_scale(value, g_quick.dpi);
}

static float fs(float value)
{
    return value * (float)(g_quick.dpi ? g_quick.dpi : USER_DEFAULT_SCREEN_DPI) / 96.0f;
}

static void set_status(const wchar_t *text, BOOL warn)
{
    lstrcpynW(g_quick.status, text, ARRAYSIZE(g_quick.status));
    g_quick.warn = warn;
    if (g_quick.hwnd) InvalidateRect(g_quick.hwnd, NULL, FALSE);
}

static void save_rect(float *x, float *y, float *w, float *h)
{
    *w = fs(104);
    *h = fs(28);
    *x = (float)g_quick.w - fs(16) - *w;
    *y = (float)g_quick.h - fs(k_quick_footer) + (fs(k_quick_footer) - *h) / 2;
}

static int hit(POINT pt)
{
    float x, y, w, h;
    save_rect(&x, &y, &w, &h);
    if (pt.x >= x && pt.x < x + w && pt.y >= y && pt.y < y + h) return quick_save;
    if (pt.y < px(k_quick_strip) && pt.x < px(30)) return quick_close;
    return 0;
}

static void layout(HWND hwnd)
{
    RECT rect;
    GetClientRect(hwnd, &rect);
    g_quick.w = rect.right;
    g_quick.h = rect.bottom;
    if (g_quick.canvas) as_canvas_resize(g_quick.canvas, max(1, (int)rect.right), max(1, (int)rect.bottom));
    int top = px(k_quick_strip) + px(10), bottom = rect.bottom - px(k_quick_footer);
    MoveWindow(g_quick.editor, px(18), top, max(0, (int)rect.right - px(36)), max(0, bottom - top), TRUE);
    InvalidateRect(hwnd, NULL, FALSE);
}

static void setup_font(void)
{
    HFONT font = CreateFontW(-px(15), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, 0, L"Microsoft YaHei UI");
    if (!font) return;
    SendMessageW(g_quick.editor, WM_SETFONT, (WPARAM)font, TRUE);
    if (g_quick.font) DeleteObject(g_quick.font);
    g_quick.font = font;
}

void as_notes_quick_set_theme(BOOL dark)
{
    if (!g_quick.hwnd || (g_quick.paper && g_quick.dark == dark)) return;
    g_quick.dark = dark;
    nc_theme(dark, &g_quick.theme);
    as_note_color_palette(AS_NOTE_COLOR_YELLOW, dark, TRUE, &g_quick.palette);
    if (g_quick.theme.high_contrast) {
        g_quick.palette.body_bg = g_quick.palette.header_bg = g_quick.theme.list;
        g_quick.palette.text = g_quick.palette.subtext = g_quick.palette.accent = g_quick.theme.text;
    }
    HBRUSH paper = CreateSolidBrush(nc_ref(g_quick.palette.body_bg));
    if (paper) {
        if (g_quick.paper) DeleteObject(g_quick.paper);
        g_quick.paper = paper;
    }
    AsColor border = g_quick.theme.high_contrast ? as_rgba(0, 0, 0, 0)
        : nc_mix(g_quick.palette.header_bg, as_rgba(0, 0, 0, 255), dark ? 0.28f : 0.12f);
    nc_set_frame(g_quick.hwnd, dark && !g_quick.theme.high_contrast, 2 /* DWMWCP_ROUND */, border);
    RedrawWindow(g_quick.hwnd, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
}

static void paint(HDC dc)
{
    if (!g_quick.canvas && g_quick.render_ok) g_quick.canvas = as_canvas_create(g_quick.hwnd);
    AsCanvas *c = g_quick.canvas;
    if (!c || !as_canvas_begin(c, g_quick.palette.body_bg)) {
        RECT area;
        GetClientRect(g_quick.hwnd, &area);
        FillRect(dc, &area, g_quick.paper ? g_quick.paper : GetSysColorBrush(COLOR_WINDOW));
        return;
    }
    float s = fs(1), width = (float)g_quick.w, strip = fs(k_quick_strip);
    AsColor ink = g_quick.palette.text;
    as_canvas_fill_rect(c, 0, 0, width, strip, g_quick.palette.header_bg);
    float box = 11 * s;
    nc_close_box(c, 10 * s, (strip - box) / 2, box, s, nc_alpha(ink, g_quick.active ? 0.45f : 0.28f),
        g_quick.hover == quick_close);
    nc_label(c, 40 * s, 0, width - 80 * s, strip, L"快速便签", nc_text(12.5f * s, 600, nc_alpha(ink, 0.72f),
        AS_TEXT_ALIGN_CENTER));

    float x, y, w, h;
    save_rect(&x, &y, &w, &h);
    nc_label(c, 18 * s, y, x - 30 * s, h, g_quick.status[0] ? g_quick.status : k_hint,
        nc_text(12 * s, 400, g_quick.warn ? g_quick.theme.warn : nc_alpha(ink, 0.5f), AS_TEXT_ALIGN_LEFT));
    AsColor fill = g_quick.theme.high_contrast ? g_quick.palette.accent : g_quick.theme.accent;
    if (g_quick.hover == quick_save) fill = nc_mix(fill, as_rgba(0, 0, 0, 255), g_quick.press == quick_save ? 0.22f : 0.1f);
    as_canvas_round_rect(c, x, y, w, h, h / 2, fill, as_rgba(0, 0, 0, 0), 0);
    nc_label(c, x, y, w, h, L"存为便签", nc_text(12.5f * s, 600, nc_ink_on(fill), AS_TEXT_ALIGN_CENTER));
    as_canvas_end(c);
}

BOOL as_notes_quick_flush(void)
{
    if (!g_quick.editor) return TRUE;
    int length = GetWindowTextLengthW(g_quick.editor);
    if (!length) return TRUE;
    wchar_t *text = malloc(((size_t)length + 1) * sizeof(*text));
    if (!text) return FALSE;
    GetWindowTextW(g_quick.editor, text, length + 1);
    BOOL has_text = FALSE;
    for (const wchar_t *p = text; *p && !has_text; p++) has_text = !iswspace(*p);
    BOOL saved = !has_text || as_notes_capture_text(text);
    free(text);
    if (saved) {
        SetWindowTextW(g_quick.editor, L"");
    } else {
        set_status(L"保存失败，草稿仍在窗口中", TRUE);
    }
    return saved;
}

static void save_and_hide(void)
{
    if (!as_notes_quick_flush()) return;
    set_status(L"", FALSE);
    ShowWindow(g_quick.hwnd, SW_HIDE);
}

static LRESULT CALLBACK edit_proc(HWND editor, UINT message, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR data)
{
    (void)id;
    (void)data;
    if (message == WM_KEYDOWN && wp == VK_ESCAPE) {
        ShowWindow(g_quick.hwnd, SW_HIDE);
        return 0;
    }
    if (message == WM_KEYDOWN && (wp == VK_RETURN || wp == 'S') && (GetKeyState(VK_CONTROL) & 0x8000)) {
        SendMessageW(g_quick.hwnd, WM_COMMAND, MAKEWPARAM(quick_save, BN_CLICKED), 0);
        return 0;
    }
    if (message == WM_CHAR && ((GetKeyState(VK_CONTROL) & 0x8000) && (wp == 10 || wp == 13 || wp == 19)))
        return 0;
    return DefSubclassProc(editor, message, wp, lp);
}

static void set_hover(int id)
{
    if (g_quick.hover == id) return;
    g_quick.hover = id;
    InvalidateRect(g_quick.hwnd, NULL, FALSE);
}

static LRESULT CALLBACK quick_proc(HWND hwnd, UINT message, WPARAM wp, LPARAM lp)
{
    switch (message) {
    case WM_CREATE: {
        HINSTANCE instance = ((const CREATESTRUCTW *)lp)->hInstance;
        g_quick.hwnd = hwnd;
        g_quick.dpi = GetDpiForWindow(hwnd);
        g_quick.editor = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP |
            ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN, 0, 0, 0, 0,
            hwnd, (HMENU)(INT_PTR)quick_editor, instance, NULL);
        if (!g_quick.editor || !SetWindowSubclass(g_quick.editor, edit_proc, 1, 0)) return -1;
        SendMessageW(g_quick.editor, EM_LIMITTEXT, quick_text_max, 0);
        SendMessageW(g_quick.editor, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, 0);
        setup_font();
        return 0;
    }
    case WM_NCCALCSIZE:
        return nc_calc_size(hwnd, wp, lp, g_quick.dpi);
    case WM_NCHITTEST: {
        POINT pt;
        LRESULT result = nc_hit_frame(hwnd, lp, px(4), &pt);
        if (result != HTCLIENT) return result;
        if (pt.y < px(k_quick_strip) && !hit(pt)) return HTCAPTION;
        return HTCLIENT;
    }
    case WM_NCMOUSEMOVE:
        set_hover(0);
        break;
    case WM_MOUSEMOVE: {
        POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        TRACKMOUSEEVENT track = { sizeof(track), TME_LEAVE, hwnd, 0 };
        TrackMouseEvent(&track);
        set_hover(hit(pt));
        return 0;
    }
    case WM_MOUSELEAVE:
        if (!g_quick.press) set_hover(0);
        return 0;
    case WM_LBUTTONDOWN: {
        POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        g_quick.press = hit(pt);
        if (g_quick.press) SetCapture(hwnd);
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    }
    case WM_LBUTTONUP: {
        POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        int pressed = g_quick.press;
        g_quick.press = 0;
        if (GetCapture() == hwnd) ReleaseCapture();
        InvalidateRect(hwnd, NULL, FALSE);
        if (pressed && pressed == hit(pt)) {
            if (pressed == quick_save) save_and_hide();
            else ShowWindow(hwnd, SW_HIDE);
        }
        return 0;
    }
    case WM_ACTIVATE:
        g_quick.active = LOWORD(wp) != WA_INACTIVE;
        InvalidateRect(hwnd, NULL, FALSE);
        if (g_quick.active && !HIWORD(wp)) {
            SetFocus(g_quick.editor);
            return 0;
        }
        break;
    case WM_SIZE:
        layout(hwnd);
        return 0;
    case WM_GETMINMAXINFO: {
        MINMAXINFO *limits = (MINMAXINFO *)lp;
        int frame = nc_frame(g_quick.dpi);
        limits->ptMinTrackSize.x = px(340) + frame * 2;
        limits->ptMinTrackSize.y = px(190) + frame;
        return 0;
    }
    case WM_DPICHANGED: {
        const RECT *rect = (const RECT *)lp;
        g_quick.dpi = HIWORD(wp);
        setup_font();
        SetWindowPos(hwnd, NULL, rect->left, rect->top, rect->right - rect->left, rect->bottom - rect->top,
            SWP_NOACTIVATE | SWP_NOZORDER);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        paint(dc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORSTATIC:
        SetTextColor((HDC)wp, nc_ref(g_quick.palette.text));
        SetBkColor((HDC)wp, nc_ref(g_quick.palette.body_bg));
        return (LRESULT)g_quick.paper;
    case WM_COMMAND:
        if (LOWORD(wp) == quick_save && HIWORD(wp) == BN_CLICKED) save_and_hide();
        return 0;
    case WM_CLOSE:
        ShowWindow(hwnd, SW_HIDE);
        return 0;
    case WM_QUERYENDSESSION:
        return as_notes_quick_flush();
    case WM_NCDESTROY:
        as_canvas_destroy(g_quick.canvas);
        if (g_quick.paper) DeleteObject(g_quick.paper);
        if (g_quick.font) DeleteObject(g_quick.font);
        g_quick.hwnd = g_quick.editor = NULL;
        g_quick.canvas = NULL;
        g_quick.paper = NULL;
        g_quick.font = NULL;
        break;
    }
    return DefWindowProcW(hwnd, message, wp, lp);
}

static BOOL create_window(HINSTANCE instance, BOOL dark)
{
    if (g_quick.hwnd) {
        as_notes_quick_set_theme(dark);
        return TRUE;
    }
    g_quick.render_ok = as_render_init();
    WNDCLASSW wc = { .lpfnWndProc = quick_proc, .hInstance = instance,
        .hCursor = LoadCursorW(NULL, IDC_ARROW), .lpszClassName = QUICK_CLASS };
    if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return FALSE;
    POINT where = {0};
    GetCursorPos(&where);
    HMONITOR monitor = MonitorFromPoint(where, MONITOR_DEFAULTTONEAREST);
    AsMonitorDesc screen;
    if (!as_monitor_get_desc(monitor, &screen)) return FALSE;
    int width = min(screen.work.right - screen.work.left, as_dpi_scale(k_quick_w, screen.dpi));
    int height = min(screen.work.bottom - screen.work.top, as_dpi_scale(k_quick_h, screen.dpi));
    int x = screen.work.left + ((screen.work.right - screen.work.left) - width) / 2;
    int y = screen.work.top + ((screen.work.bottom - screen.work.top) - height) / 3;
    g_quick.paper = NULL;
    g_quick.status[0] = 0;
    HWND hwnd = CreateWindowExW(WS_EX_TOOLWINDOW, QUICK_CLASS, L"快速便签",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME | WS_CLIPCHILDREN, x, y, width, height,
        NULL, NULL, instance, NULL);
    if (!hwnd) return FALSE;
    SetWindowPos(hwnd, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    as_notes_quick_set_theme(dark);
    layout(hwnd);
    return TRUE;
}

BOOL as_notes_quick_open(HINSTANCE instance, BOOL dark)
{
    if (!create_window(instance, dark)) return FALSE;
    ShowWindow(g_quick.hwnd, SW_SHOW);
    SetForegroundWindow(g_quick.hwnd);
    SetFocus(g_quick.editor);
    return TRUE;
}

void as_notes_quick_shutdown(void)
{
    if (!g_quick.hwnd) return;
    if (!as_notes_quick_flush()) as_log_error("Could not save AquaShell quick note on exit");
    DestroyWindow(g_quick.hwnd);
}

BOOL as_notes_quick_selftest(HINSTANCE instance, BOOL dark, const wchar_t *text)
{
    if (g_quick.hwnd || !create_window(instance, dark)) return FALSE;
    SetWindowTextW(g_quick.editor, text);
    SendMessageW(g_quick.hwnd, WM_CLOSE, 0, 0);
    BOOL kept = GetWindowTextLengthW(g_quick.editor) > 0;
    SendMessageW(g_quick.hwnd, WM_COMMAND, MAKEWPARAM(quick_save, BN_CLICKED), 0);
    BOOL saved = kept && GetWindowTextLengthW(g_quick.editor) == 0;
    DestroyWindow(g_quick.hwnd);
    return saved;
}
