#include "dock_backdrop.h"
#include <dwmapi.h>
#include <string.h>

static const wchar_t k_backdrop_class[] = L"AquaShell.DockBackdrop";

static HWND g_hwnd;
static RECT g_rect;
static int g_radius = -1;
static BOOL g_shown;
static int g_state = -1;
static AsColor g_gradient;
static BOOL g_dark;

static LRESULT CALLBACK backdrop_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    switch (msg) {
    case WM_NCHITTEST:
        return HTTRANSPARENT;
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        /* GDI black has zero alpha in the redirection surface, so the accent blur shows through. */
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        FillRect(dc, &ps.rcPaint, (HBRUSH)GetStockObject(BLACK_BRUSH));
        EndPaint(hwnd, &ps);
        return 0;
    }
    default:
        return DefWindowProcW(hwnd, msg, wparam, lparam);
    }
}

static BOOL ensure_window(void)
{
    if (g_hwnd && IsWindow(g_hwnd)) return TRUE;
    HINSTANCE inst = GetModuleHandleW(NULL);
    WNDCLASSW wc = {0};
    wc.hInstance = inst;
    wc.lpszClassName = k_backdrop_class;
    wc.lpfnWndProc = backdrop_proc;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return FALSE;
    /* Not owned by the Dock: an owned window always stays above its owner. */
    g_hwnd = CreateWindowExW(
        WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST | WS_EX_TRANSPARENT,
        k_backdrop_class, L"", WS_POPUP, 0, 0, 1, 1, NULL, NULL, inst, NULL);
    g_rect = (RECT){0};
    g_radius = -1;
    g_shown = FALSE;
    g_state = -1;
    return g_hwnd != NULL;
}

static BOOL same_color(AsColor a, AsColor b)
{
    return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a;
}

static HRGN plate_region(int w, int h, int radius)
{
    /* One pixel inside the plate: the Dock's anti-aliased edge stroke covers the stair-stepped region border. */
    int dia = radius > 1 ? (radius - 1) * 2 : 0;
    return dia > 0 ? CreateRoundRectRgn(1, 1, w, h, dia, dia) : CreateRectRgn(1, 1, w - 1, h - 1);
}

static void apply_region(int w, int h, int radius)
{
    /* DWM clips the accent blur only to the blur-behind region, and only while the frame is not
       extended into the client area; the window region alone leaves square corners. */
    HRGN blur = plate_region(w, h, radius);
    if (blur) {
        DWM_BLURBEHIND bb;
        memset(&bb, 0, sizeof(bb));
        bb.dwFlags = DWM_BB_ENABLE | DWM_BB_BLURREGION;
        bb.fEnable = TRUE;
        bb.hRgnBlur = blur;
        DwmEnableBlurBehindWindow(g_hwnd, &bb);
        DeleteObject(blur);
    }
    HRGN rgn = plate_region(w, h, radius);
    if (rgn && !SetWindowRgn(g_hwnd, rgn, FALSE)) DeleteObject(rgn);
}

BOOL as_dock_backdrop_sync(HWND dock, BOOL want, BOOL visible, RECT screen_rc, int radius_px,
    const AsBackdropSpec *spec)
{
    if (!want || !spec) {
        as_dock_backdrop_destroy();
        return TRUE;
    }
    if (!ensure_window()) return FALSE;

    BOOL ok = TRUE;
    if (g_state != spec->accent_state || g_dark != spec->dark_frame || !same_color(g_gradient, spec->gradient)) {
        /* Acrylic ignores every clip DWM offers, so the plate always uses the rounded blur; the Dock's
           DComp plate adds the acrylic tint and grain on top. */
        ok = as_hwnd_set_accent(g_hwnd, 3, spec->gradient);
        g_state = ok ? spec->accent_state : -1;
        g_gradient = spec->gradient;
        g_dark = spec->dark_frame;
    }

    int w = screen_rc.right - screen_rc.left;
    int h = screen_rc.bottom - screen_rc.top;
    BOOL show = visible && ok && w > 2 && h > 2;
    if (show) {
        BOOL moved = !EqualRect(&g_rect, &screen_rc);
        BOOL resized = (g_rect.right - g_rect.left) != w || (g_rect.bottom - g_rect.top) != h || g_radius != radius_px;
        if (resized) apply_region(w, h, radius_px);
        if (!g_shown) {
            SetWindowPos(g_hwnd, dock ? dock : HWND_TOPMOST, screen_rc.left, screen_rc.top, w, h,
                SWP_NOACTIVATE | SWP_SHOWWINDOW);
            g_shown = TRUE;
        } else if (moved) {
            SetWindowPos(g_hwnd, NULL, screen_rc.left, screen_rc.top, w, h,
                SWP_NOACTIVATE | SWP_NOZORDER);
        }
        g_rect = screen_rc;
        g_radius = radius_px;
    } else if (g_shown) {
        ShowWindow(g_hwnd, SW_HIDE);
        g_shown = FALSE;
    }
    return ok;
}

void as_dock_backdrop_restack(HWND dock)
{
    if (!g_hwnd || !g_shown || !dock) return;
    SetWindowPos(g_hwnd, dock, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

void as_dock_backdrop_destroy(void)
{
    if (g_hwnd) DestroyWindow(g_hwnd);
    g_hwnd = NULL;
    g_rect = (RECT){0};
    g_radius = -1;
    g_shown = FALSE;
    g_state = -1;
}

HWND as_dock_backdrop_hwnd(void)
{
    return g_hwnd;
}

BOOL as_dock_backdrop_rect(RECT *out_screen_rc)
{
    if (!g_hwnd || !g_shown) return FALSE;
    if (out_screen_rc) *out_screen_rc = g_rect;
    return TRUE;
}
