#include "dock_backdrop.h"
#include <dwmapi.h>
#include <string.h>

#ifndef WS_EX_NOREDIRECTIONBITMAP
#define WS_EX_NOREDIRECTIONBITMAP 0x00200000L
#endif

static const wchar_t k_backdrop_class[] = L"AquaShell.RoundedBackdrop";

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

static HWND create_backdrop_window(HINSTANCE inst, DWORD extra_ex_style)
{
    /* Not owned by the Dock: an owned window always stays above its owner. */
    return CreateWindowExW(
        WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST | WS_EX_TRANSPARENT | extra_ex_style,
        k_backdrop_class, L"", WS_POPUP, 0, 0, 1, 1, NULL, NULL, inst, NULL);
}

static BOOL ensure_window(AsRoundedBackdrop *bg)
{
    if (bg->hwnd && IsWindow(bg->hwnd)) return TRUE;
    HINSTANCE inst = GetModuleHandleW(NULL);
    WNDCLASSW wc = {0};
    wc.hInstance = inst;
    wc.lpszClassName = k_backdrop_class;
    wc.lpfnWndProc = backdrop_proc;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return FALSE;
    as_host_backdrop_destroy(bg->host);
    bg->host = NULL;
    bg->hwnd = NULL;
    /* Build 26200 ignores every DWM clip for accent blur and leaves square corners around the plate;
       a HostBackdropBrush sprite takes an anti-aliased rounded clip. */
    if (as_host_backdrop_available()) {
        bg->hwnd = create_backdrop_window(inst, WS_EX_NOREDIRECTIONBITMAP);
        bg->host = bg->hwnd ? as_host_backdrop_create(bg->hwnd) : NULL;
        if (!bg->host && bg->hwnd) {
            DestroyWindow(bg->hwnd);
            bg->hwnd = NULL;
        }
    }
    if (!bg->hwnd) bg->hwnd = create_backdrop_window(inst, 0);
    bg->rect = (RECT){0};
    bg->radius = -1;
    bg->shown = FALSE;
    bg->accent_state = -1;
    return bg->hwnd != NULL;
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

static void apply_region(AsRoundedBackdrop *bg, int w, int h, int radius)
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
        DwmEnableBlurBehindWindow(bg->hwnd, &bb);
        DeleteObject(blur);
    }
    HRGN rgn = plate_region(w, h, radius);
    if (rgn && !SetWindowRgn(bg->hwnd, rgn, FALSE)) DeleteObject(rgn);
}

BOOL as_rounded_backdrop_sync(AsRoundedBackdrop *bg, HWND front, BOOL want, BOOL visible, RECT screen_rc,
    int radius_px, const AsBackdropSpec *spec)
{
    if (!want || !spec) {
        as_rounded_backdrop_destroy(bg);
        return TRUE;
    }
    if (!visible && !bg->hwnd) return TRUE;
    if (!ensure_window(bg)) return FALSE;

    BOOL ok = TRUE;
    if (bg->accent_state != spec->accent_state || bg->dark != spec->dark_frame || !same_color(bg->gradient, spec->gradient)) {
        /* Blur only: the surface's DComp plate adds the acrylic tint and grain on top. */
        if (!bg->host) ok = as_hwnd_set_accent(bg->hwnd, 3, spec->gradient);
        bg->accent_state = ok ? spec->accent_state : -1;
        bg->gradient = spec->gradient;
        bg->dark = spec->dark_frame;
    }

    int w = screen_rc.right - screen_rc.left;
    int h = screen_rc.bottom - screen_rc.top;
    BOOL show = visible && ok && w > 2 && h > 2;
    if (show) {
        BOOL moved = !EqualRect(&bg->rect, &screen_rc);
        BOOL resized = (bg->rect.right - bg->rect.left) != w || (bg->rect.bottom - bg->rect.top) != h || bg->radius != radius_px;
        if (resized) {
            if (bg->host) {
                if (!as_host_backdrop_resize(bg->host, (float)w, (float)h, (float)radius_px)) return FALSE;
            } else {
                apply_region(bg, w, h, radius_px);
            }
        }
        if (!bg->shown) {
            if (!SetWindowPos(bg->hwnd, front ? front : HWND_TOPMOST, screen_rc.left, screen_rc.top, w, h,
                    SWP_NOACTIVATE | SWP_SHOWWINDOW)) return FALSE;
            bg->shown = TRUE;
        } else if (moved) {
            if (!SetWindowPos(bg->hwnd, NULL, screen_rc.left, screen_rc.top, w, h,
                    SWP_NOACTIVATE | SWP_NOZORDER)) return FALSE;
        }
        bg->rect = screen_rc;
        bg->radius = radius_px;
    } else if (bg->shown) {
        ShowWindow(bg->hwnd, SW_HIDE);
        bg->shown = FALSE;
    }
    return ok;
}

void as_rounded_backdrop_restack(AsRoundedBackdrop *bg, HWND front)
{
    if (!bg->hwnd || !bg->shown || !front) return;
    SetWindowPos(bg->hwnd, front, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

void as_rounded_backdrop_destroy(AsRoundedBackdrop *bg)
{
    as_host_backdrop_destroy(bg->host);
    bg->host = NULL;
    if (bg->hwnd) DestroyWindow(bg->hwnd);
    bg->hwnd = NULL;
    bg->rect = (RECT){0};
    bg->radius = -1;
    bg->shown = FALSE;
    bg->accent_state = -1;
}

BOOL as_rounded_backdrop_rect(const AsRoundedBackdrop *bg, RECT *out_screen_rc)
{
    if (!bg->hwnd || !bg->shown || !IsWindowVisible(bg->hwnd)) return FALSE;
    return out_screen_rc ? GetWindowRect(bg->hwnd, out_screen_rc) : TRUE;
}
