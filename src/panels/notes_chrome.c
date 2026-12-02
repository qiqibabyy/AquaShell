#include "notes_chrome.h"
#include <dwmapi.h>
#include <math.h>
#include <windowsx.h>

static AsColor hex(unsigned value)
{
    return as_rgba((uint8_t)(value >> 16), (uint8_t)(value >> 8), (uint8_t)value, 255);
}

static AsColor sys(int index)
{
    COLORREF c = GetSysColor(index);
    return as_rgba(GetRValue(c), GetGValue(c), GetBValue(c), 255);
}

BOOL nc_high_contrast(void)
{
    HIGHCONTRASTW hc = { .cbSize = sizeof(hc) };
    return SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(hc), &hc, 0) && (hc.dwFlags & HCF_HIGHCONTRASTON);
}

AsColor nc_alpha(AsColor c, float k)
{
    if (k < 0.0f) k = 0.0f;
    if (k > 1.0f) k = 1.0f;
    c.a = (uint8_t)((float)c.a * k + 0.5f);
    return c;
}

AsColor nc_mix(AsColor a, AsColor b, float t)
{
    if (t < 0.0f) t = 0.0f;
    if (t > 1.0f) t = 1.0f;
    return as_rgba((uint8_t)(a.r + (b.r - a.r) * t + 0.5f), (uint8_t)(a.g + (b.g - a.g) * t + 0.5f),
        (uint8_t)(a.b + (b.b - a.b) * t + 0.5f), (uint8_t)(a.a + (b.a - a.a) * t + 0.5f));
}

AsColor nc_over(AsColor top, AsColor bottom)
{
    AsColor solid = top;
    solid.a = 255;
    AsColor out = nc_mix(bottom, solid, (float)top.a / 255.0f);
    out.a = 255;
    return out;
}

COLORREF nc_ref(AsColor c)
{
    return RGB(c.r, c.g, c.b);
}

AsColor nc_ink_on(AsColor bg)
{
    float luma = 0.299f * bg.r + 0.587f * bg.g + 0.114f * bg.b;
    return luma > 150.0f ? hex(0x1D1D1F) : hex(0xFFFFFF);
}

void nc_theme(BOOL dark, NcTheme *t)
{
    BOOL high = nc_high_contrast();
    *t = (NcTheme){ .dark = dark && !high, .high_contrast = high };
    if (high) {
        AsColor window = sys(COLOR_WINDOW), ink = sys(COLOR_WINDOWTEXT);
        t->sidebar = t->list = t->field = window;
        t->sidebar_tint = as_rgba(0, 0, 0, 0);
        t->text = t->sub = t->faint = t->accent = t->separator = ink;
        t->select = t->select_idle = t->side_select = sys(COLOR_HIGHLIGHT);
        t->select_text = sys(COLOR_HIGHLIGHTTEXT);
        t->hover = nc_alpha(ink, 0.12f);
        t->press = nc_alpha(ink, 0.24f);
        t->warn = ink;
        return;
    }
    if (dark) {
        t->sidebar = hex(0x2A2A2D);
        t->sidebar_tint = as_rgba(255, 255, 255, 6);
        t->side_select = as_rgba(255, 255, 255, 28);
        t->list = hex(0x1F1F21);
        t->separator = as_rgba(255, 255, 255, 22);
        t->text = hex(0xF5F5F7);
        t->sub = hex(0x98989D);
        t->faint = hex(0x636366);
        t->accent = hex(0xFFD43B);
        t->select = hex(0x6A5517);
        t->select_idle = hex(0x3A3A3D);
        t->select_text = hex(0xFFFFFF);
        t->hover = as_rgba(255, 255, 255, 18);
        t->press = as_rgba(255, 255, 255, 34);
        t->field = hex(0x323235);
        t->warn = hex(0xFF6961);
    } else {
        t->sidebar = hex(0xECECEE);
        t->sidebar_tint = as_rgba(255, 255, 255, 34);
        t->side_select = as_rgba(0, 0, 0, 22);
        t->list = hex(0xFBFBFC);
        t->separator = as_rgba(0, 0, 0, 22);
        t->text = hex(0x1D1D1F);
        t->sub = hex(0x6E6E73);
        t->faint = hex(0xAEAEB2);
        t->accent = hex(0xE0A400);
        t->select = hex(0xFFE08C);
        t->select_idle = hex(0xE6E6E9);
        t->select_text = hex(0x1D1D1F);
        t->hover = as_rgba(0, 0, 0, 13);
        t->press = as_rgba(0, 0, 0, 26);
        t->field = hex(0xEDEDEF);
        t->warn = hex(0xD70015);
    }
}

AsTextStyle nc_text(float size_px, int weight, AsColor color, AsTextAlign align)
{
    AsTextStyle style = { NC_FONT, size_px, weight, color, align, TRUE };
    return style;
}

void nc_label(AsCanvas *c, float x, float y, float w, float h, const wchar_t *text, AsTextStyle style)
{
    if (c && text && text[0] && w > 1.0f && h > 1.0f) as_canvas_draw_text(c, x, y, w, h, text, style, FALSE);
}

void nc_glyph(AsCanvas *c, float x, float y, float w, float h, wchar_t glyph, float size_px, AsColor color)
{
    wchar_t text[2] = { glyph, 0 };
    AsTextStyle style = { NC_ICON_FONT, size_px, 400, color, AS_TEXT_ALIGN_CENTER, FALSE };
    if (c) as_canvas_draw_text(c, x, y, w, h, text, style, FALSE);
}

float nc_text_width(const wchar_t *text, AsTextStyle style)
{
    SIZE size = {0, 0};
    if (!text || !text[0]) return 0.0f;
    style.ellipsis = FALSE;
    if (!as_visual_measure_text(text, style, 4000.0f, 400.0f, &size)) return (float)wcslen(text) * style.font_size_px;
    return (float)size.cx;
}

/* ---------- traffic lights ---------- */

static float light_cx(float x, float s, int which)
{
    return x + 6.0f * s + (float)which * 20.0f * s;
}

int nc_traffic_hit(float x, float cy, float s, POINT pt)
{
    float px = (float)pt.x, py = (float)pt.y;
    if (py < cy - 11.0f * s || py > cy + 11.0f * s) return -1;
    for (int i = 0; i < 3; i++) {
        float cx = light_cx(x, s, i);
        if (px >= cx - 10.0f * s && px < cx + 10.0f * s) return i;
    }
    return -1;
}

void nc_traffic_bounds(float x, float cy, float s, RECT *out)
{
    out->left = (LONG)(x - 4.0f * s);
    out->top = (LONG)(cy - 11.0f * s);
    out->right = (LONG)(light_cx(x, s, 2) + 10.0f * s);
    out->bottom = (LONG)(cy + 11.0f * s);
}

void nc_traffic_paint(AsCanvas *c, float x, float cy, float s, BOOL active, BOOL hover, int pressed, BOOL dark)
{
    static const unsigned fills[3] = { 0xFF5F57, 0xFEBC2E, 0x28C840 };
    static const unsigned rims[3] = { 0xE2463F, 0xE1A116, 0x14AE2E };
    static const unsigned marks[3] = { 0x8C1A10, 0x985712, 0x0B650D };
    float r = 6.0f * s;
    for (int i = 0; i < 3; i++) {
        float cx = light_cx(x, s, i);
        BOOL lit = active || hover;
        AsColor fill = lit ? hex(fills[i]) : (dark ? hex(0x4B4B4E) : hex(0xD8D8DB));
        AsColor rim = lit ? hex(rims[i]) : (dark ? hex(0x5A5A5D) : hex(0xC6C6CA));
        if (pressed == i) {
            fill = nc_mix(fill, hex(0x000000), 0.18f);
            rim = nc_mix(rim, hex(0x000000), 0.18f);
        }
        as_canvas_fill_ellipse(c, cx, cy, r, r, rim);
        as_canvas_fill_ellipse(c, cx, cy, r - 0.6f * s, r - 0.6f * s, fill);
        if (!hover) continue;
        AsColor mark = nc_alpha(hex(marks[i]), 0.9f);
        float k = 2.6f * s, w = 1.15f * s;
        if (i == NC_LIGHT_CLOSE) {
            as_canvas_line(c, cx - k, cy - k, cx + k, cy + k, mark, w);
            as_canvas_line(c, cx - k, cy + k, cx + k, cy - k, mark, w);
        } else if (i == NC_LIGHT_MIN) {
            as_canvas_line(c, cx - 3.3f * s, cy, cx + 3.3f * s, cy, mark, w * 1.1f);
        } else {
            as_canvas_line(c, cx - 3.2f * s, cy, cx + 3.2f * s, cy, mark, w);
            as_canvas_line(c, cx, cy - 3.2f * s, cx, cy + 3.2f * s, mark, w);
        }
    }
}

void nc_close_box(AsCanvas *c, float x, float y, float size, float s, AsColor line, BOOL hover)
{
    as_canvas_round_rect(c, x, y, size, size, 2.5f * s, hover ? nc_alpha(line, 0.18f) : as_rgba(0, 0, 0, 0),
        line, 1.0f * s);
    if (!hover) return;
    float k = size * 0.24f, cx = x + size * 0.5f, cy = y + size * 0.5f;
    as_canvas_line(c, cx - k, cy - k, cx + k, cy + k, line, 1.1f * s);
    as_canvas_line(c, cx - k, cy + k, cx + k, cy - k, line, 1.1f * s);
}

/* ---------- caption-less frame ---------- */

int nc_frame(UINT dpi)
{
    return GetSystemMetricsForDpi(SM_CYFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
}

LRESULT nc_calc_size(HWND hwnd, WPARAM wp, LPARAM lp, UINT dpi)
{
    if (!wp) return DefWindowProcW(hwnd, WM_NCCALCSIZE, wp, lp);
    NCCALCSIZE_PARAMS *params = (NCCALCSIZE_PARAMS *)lp;
    LONG top = params->rgrc[0].top;
    LRESULT result = DefWindowProcW(hwnd, WM_NCCALCSIZE, wp, lp);
    params->rgrc[0].top = top;
    if (IsZoomed(hwnd)) params->rgrc[0].top += nc_frame(dpi);
    return result;
}

LRESULT nc_hit_frame(HWND hwnd, LPARAM lp, int top_band, POINT *out_client)
{
    LRESULT hit = DefWindowProcW(hwnd, WM_NCHITTEST, 0, lp);
    POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
    ScreenToClient(hwnd, &pt);
    if (out_client) *out_client = pt;
    if (hit != HTCLIENT) return hit;
    if (top_band > 0 && pt.y < top_band && !IsZoomed(hwnd) &&
        (GetWindowLongPtrW(hwnd, GWL_STYLE) & WS_THICKFRAME)) {
        RECT rc;
        GetClientRect(hwnd, &rc);
        if (pt.x < top_band * 2) return HTTOPLEFT;
        if (pt.x >= rc.right - top_band * 2) return HTTOPRIGHT;
        return HTTOP;
    }
    return HTCLIENT;
}

void nc_set_frame(HWND hwnd, BOOL dark, int corner, AsColor border)
{
    if (!hwnd) return;
    BOOL dark_frame = dark;
    DwmSetWindowAttribute(hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark_frame, sizeof(dark_frame));
    DwmSetWindowAttribute(hwnd, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &corner, sizeof(corner));
    COLORREF color = border.a ? nc_ref(border) : 0xFFFFFFFF /* DWMWA_COLOR_DEFAULT */;
    DwmSetWindowAttribute(hwnd, 34 /* DWMWA_BORDER_COLOR */, &color, sizeof(color));
}

BOOL nc_set_mica(HWND hwnd, BOOL enable, int glass_px)
{
    if (!hwnd) return FALSE;
    int type = enable ? 2 /* DWMSBT_MAINWINDOW */ : 1 /* DWMSBT_NONE */;
    BOOL ok = SUCCEEDED(DwmSetWindowAttribute(hwnd, 38 /* DWMWA_SYSTEMBACKDROP_TYPE */, &type, sizeof(type)));
    MARGINS margins = { 0, 0, 0, 0 };
    if (ok && enable) margins.cxLeftWidth = glass_px;
    DwmExtendFrameIntoClientArea(hwnd, &margins);
    return ok && enable;
}
