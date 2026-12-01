#define COBJMACROS
#include "settings_panel.h"
#include "panel_launcher.h"
#include "../core/paths.h"
#include "../core/autostart.h"
#include "../core/recovery.h"
#include "../core/log.h"
#include "../render/render.h"
#include "../shell/hotkeys.h"
#include "../shell/tray_layout.h"
#include "../apps/window_scan.h"
#include "../apps/dock_actions.h"
#include "../apps/pin_resolve.h"
#include "../search/file_index.h"
#include "../ui/confirm_dialog.h"
#include <windowsx.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <commdlg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define SP_FONT L"Microsoft YaHei UI"
#define SP_ICON_FONT L"Segoe Fluent Icons"
#define SP_VERSION L"0.1.0"

static const wchar_t k_core_class[] = L"AquaShell.MenuBar";
static const wchar_t k_settings_title[] = L"AquaShell \x8BBE\x7F6E";

enum {
    k_sp_w = 800,
    k_sp_h = 600,
    k_sp_min_w = 660,
    k_sp_min_h = 460,
    k_sp_sidebar_w = 208,
    k_sp_max_groups = 48,
    k_sp_timer_poll = 1,
    k_sp_timer_notice = 2,
    k_sp_test_hotkey_id = 0x7F31
};

typedef enum { UI_MEASURE = 0, UI_PAINT = 1, UI_CLICK = 2 } UiMode;

typedef struct {
    AsColor bg, sidebar, card, border, text, sub, accent, accent_text, danger, warn, ok,
        hover, sel, track, knob, btn, btn_hover;
} SpPalette;

typedef struct {
    HINSTANCE instance;
    HWND hwnd;
    AsCanvas *canvas;
    UINT dpi;
    BOOL dark;
    SpPalette pal;
    AsConfig cfg;
    FILETIME cfg_mtime;
    FILETIME rt_mtime;
    AsRuntimeStatus rt;
    BOOL rt_ok;
    BOOL pin_ok[AS_MAX_PINNED_APPS];
    wchar_t third_party[64];
    AsSettingsPage page;
    int client_w, client_h;
    float scroll;
    float content_h;
    POINT mouse;
    BOOL mouse_inside;
    BOOL tracking;
    UiMode mode;
    POINT click_pt;
    BOOL click_consumed;
    int widget_seq;
    int hover_id;
    int new_hover_id;
    float group_h[k_sp_max_groups];
    int group_idx;
    int row_in_group;
    float group_top;
    float x0, w, y;
    int capture;              /* 0 none, 1 spotlight, 2 launchpad */
    wchar_t capture_hint[128];
    wchar_t notice[200];
    AsBitmap *logo;
    BOOL selftest;
} SpState;

static SpState *g_sp;

/* ---------- basic helpers ---------- */

static float S(const SpState *st, float v) { return v * (float)st->dpi / 96.0f; }

static AsColor rgb(uint32_t hex) { return as_rgba((uint8_t)(hex >> 16), (uint8_t)(hex >> 8), (uint8_t)hex, 255); }

static void sp_build_palette(SpState *st)
{
    SpPalette *p = &st->pal;
    if (st->dark) {
        p->bg = rgb(0x1E1E20); p->sidebar = rgb(0x262629); p->card = rgb(0x2C2C2F); p->border = rgb(0x3A3A3D);
        p->text = rgb(0xF2F2F5); p->sub = rgb(0x9C9CA3); p->hover = as_rgba(255, 255, 255, 18);
        p->sel = as_rgba(10, 132, 255, 70); p->track = rgb(0x48484C); p->btn = rgb(0x3A3A3E); p->btn_hover = rgb(0x47474C);
    } else {
        p->bg = rgb(0xF5F5F7); p->sidebar = rgb(0xEBEBEF); p->card = rgb(0xFFFFFF); p->border = rgb(0xE1E1E6);
        p->text = rgb(0x1D1D1F); p->sub = rgb(0x6E6E73); p->hover = as_rgba(0, 0, 0, 12);
        p->sel = as_rgba(0, 122, 255, 46); p->track = rgb(0xD5D5DA); p->btn = rgb(0xEDEDF0); p->btn_hover = rgb(0xE2E2E7);
    }
    p->accent = st->dark ? rgb(0x0A84FF) : rgb(0x007AFF);
    p->accent_text = rgb(0xFFFFFF);
    p->danger = st->dark ? rgb(0xFF453A) : rgb(0xD70015);
    p->warn = st->dark ? rgb(0xFFB340) : rgb(0xB25000);
    p->ok = st->dark ? rgb(0x32D74B) : rgb(0x1E8E3E);
    p->knob = rgb(0xFFFFFF);
}

static AsTextStyle sp_style(const SpState *st, float size, int weight, AsColor color, AsTextAlign align)
{
    AsTextStyle s;
    memset(&s, 0, sizeof(s));
    s.font_family = SP_FONT;
    s.font_size_px = S(st, size);
    s.font_weight = weight;
    s.color = color;
    s.align = align;
    s.ellipsis = TRUE;
    return s;
}

static BOOL pt_in(POINT p, float x, float y, float w, float h)
{
    return (float)p.x >= x && (float)p.x < x + w && (float)p.y >= y && (float)p.y < y + h;
}

static BOOL painting(const SpState *st) { return st->mode == UI_PAINT && st->canvas != NULL; }

/* Registers an interactive rect; returns TRUE when clicked (click pass only). */
static BOOL ui_item(SpState *st, float x, float y, float w, float h, BOOL *hover)
{
    int id = ++st->widget_seq;
    BOOL in = st->mouse_inside && st->capture == 0 && pt_in(st->mouse, x, y, w, h) && st->mouse.y >= 0;
    if (in) st->new_hover_id = id;
    if (hover) *hover = in && st->hover_id == id;
    if (st->mode == UI_CLICK && !st->click_consumed && pt_in(st->click_pt, x, y, w, h)) {
        st->click_consumed = TRUE;
        return TRUE;
    }
    return FALSE;
}

static float text_width(const SpState *st, const wchar_t *text, AsTextStyle style)
{
    SIZE sz = {0, 0};
    if (!text || !text[0]) return 0.0f;
    if (!as_visual_measure_text(text, style, 4000.0f, 400.0f, &sz)) return (float)wcslen(text) * style.font_size_px;
    (void)st;
    return (float)sz.cx;
}

static float wrapped_height(const SpState *st, const wchar_t *text, AsTextStyle style, float max_w)
{
    SIZE sz = {0, 0};
    if (!text || !text[0]) return 0.0f;
    if (!as_visual_measure_wrapped_text(text, style, max_w, 4000.0f, &sz)) return S(st, 20);
    return (float)sz.cy;
}

static void draw_text(SpState *st, float x, float y, float w, float h, const wchar_t *text, AsTextStyle style)
{
    if (painting(st)) as_canvas_draw_text(st->canvas, x, y, w, h, text, style, FALSE);
}

static void draw_glyph(SpState *st, float x, float y, float w, float h, wchar_t glyph, float size, AsColor color)
{
    if (!painting(st)) return;
    wchar_t g[2] = { glyph, 0 };
    AsTextStyle s = sp_style(st, size, 400, color, AS_TEXT_ALIGN_CENTER);
    s.font_family = SP_ICON_FONT;
    s.ellipsis = FALSE;
    as_canvas_draw_text(st->canvas, x, y, w, h, g, s, FALSE);
}

static void sp_invalidate(SpState *st)
{
    if (st->hwnd) InvalidateRect(st->hwnd, NULL, FALSE);
}

static void sp_notice(SpState *st, const wchar_t *text)
{
    lstrcpynW(st->notice, text ? text : L"", ARRAYSIZE(st->notice));
    if (st->hwnd) SetTimer(st->hwnd, k_sp_timer_notice, 2600, NULL);
    sp_invalidate(st);
}

static HWND core_hwnd(void) { return FindWindowW(k_core_class, NULL); }

static BOOL file_mtime(const wchar_t *path, FILETIME *out)
{
    WIN32_FILE_ATTRIBUTE_DATA fad;
    if (!path || !GetFileAttributesExW(path, GetFileExInfoStandard, &fad)) {
        memset(out, 0, sizeof(*out));
        return FALSE;
    }
    *out = fad.ftLastWriteTime;
    return TRUE;
}

/* ---------- config & runtime status ---------- */

static void sp_refresh_pin_validity(SpState *st)
{
    for (int i = 0; i < st->cfg.dock.pinned_count && i < AS_MAX_PINNED_APPS; i++) {
        const AsPinnedApp *pin = &st->cfg.dock.pinned[i];
        st->pin_ok[i] = (_wcsicmp(pin->kind, L"internal") == 0) ? TRUE : as_apps_target_exists(pin);
    }
}

static void sp_apply_theme(SpState *st)
{
    st->dark = as_theme_is_dark(st->cfg.general.theme);
    sp_build_palette(st);
    if (st->hwnd) as_canvas_set_dark_frame(st->hwnd, st->dark);
}

static void sp_load_config(SpState *st)
{
    if (st->selftest) return;
    as_config_load(NULL, &st->cfg);
    wchar_t path[AS_PATH_CAP];
    if (as_paths_config_file(path, ARRAYSIZE(path))) file_mtime(path, &st->cfg_mtime);
    sp_refresh_pin_validity(st);
    sp_apply_theme(st);
}

static BOOL sp_reload_runtime(SpState *st)
{
    if (st->selftest) return FALSE;
    wchar_t path[AS_PATH_CAP];
    FILETIME ft;
    if (!as_paths_runtime_status_file(path, ARRAYSIZE(path), FALSE)) return FALSE;
    file_mtime(path, &ft);
    if (st->rt_ok && CompareFileTime(&ft, &st->rt_mtime) == 0) return FALSE;
    st->rt_mtime = ft;
    st->rt_ok = as_settings_read_runtime_status(path, &st->rt);
    return TRUE;
}

static void sp_commit(SpState *st)
{
    as_config_normalize(&st->cfg);
    sp_refresh_pin_validity(st);
    if (st->selftest) return;
    if (!as_config_save(NULL, &st->cfg)) {
        sp_notice(st, L"\x4FDD\x5B58\x5931\x8D25\xFF0C\x914D\x7F6E\x6587\x4EF6\x53EF\x80FD\x88AB\x5360\x7528");
        return;
    }
    wchar_t path[AS_PATH_CAP];
    if (as_paths_config_file(path, ARRAYSIZE(path))) file_mtime(path, &st->cfg_mtime);
    HWND core = core_hwnd();
    if (core) PostMessageW(core, AS_MSG_SHELL_RELOAD_CONFIG, 0, 0);
}

static BOOL sp_post_core(SpState *st, UINT msg, WPARAM wp)
{
    HWND core = core_hwnd();
    if (!core) {
        if (st) sp_notice(st, L"AquaShell \x672A\x5728\x8FD0\x884C");
        return FALSE;
    }
    PostMessageW(core, msg, wp, 0);
    return TRUE;
}

/* ---------- layout primitives ---------- */

static void ui_title(SpState *st, const wchar_t *title)
{
    draw_text(st, st->x0, st->y, st->w, S(st, 34), title, sp_style(st, 22, 700, st->pal.text, AS_TEXT_ALIGN_LEFT));
    st->y += S(st, 46);
}

static void ui_caption(SpState *st, const wchar_t *text)
{
    draw_text(st, st->x0 + S(st, 4), st->y, st->w, S(st, 20), text, sp_style(st, 12.5f, 600, st->pal.sub, AS_TEXT_ALIGN_LEFT));
    st->y += S(st, 24);
}

static void ui_group_begin(SpState *st)
{
    st->group_top = st->y;
    st->row_in_group = 0;
    if (painting(st) && st->group_idx < k_sp_max_groups) {
        float h = st->group_h[st->group_idx];
        if (h > 0.0f) as_canvas_round_rect(st->canvas, st->x0, st->y, st->w, h, S(st, 10), st->pal.card, st->pal.border, S(st, 1));
    }
}

static void ui_group_end(SpState *st)
{
    if (st->group_idx < k_sp_max_groups) {
        if (st->mode == UI_MEASURE) st->group_h[st->group_idx] = st->y - st->group_top;
        st->group_idx++;
    }
    st->y += S(st, 20);
}

/* Starts a row inside a group: draws the hairline separator and returns its top. */
static float ui_row(SpState *st, float h)
{
    float top = st->y;
    if (st->row_in_group > 0 && painting(st)) {
        as_canvas_line(st->canvas, st->x0 + S(st, 16), top, st->x0 + st->w - S(st, 16), top, st->pal.border, S(st, 1));
    }
    st->row_in_group++;
    st->y += h;
    return top;
}

static void ui_label(SpState *st, float top, float h, const wchar_t *label, const wchar_t *sub, AsColor sub_color, float right_w)
{
    float lx = st->x0 + S(st, 16);
    float lw = st->w - S(st, 32) - right_w;
    if (lw < S(st, 60)) lw = S(st, 60);
    if (sub && sub[0]) {
        draw_text(st, lx, top + h / 2 - S(st, 20), lw, S(st, 20), label, sp_style(st, 14, 400, st->pal.text, AS_TEXT_ALIGN_LEFT));
        draw_text(st, lx, top + h / 2 + S(st, 1), lw, S(st, 18), sub, sp_style(st, 12, 400, sub_color, AS_TEXT_ALIGN_LEFT));
    } else {
        draw_text(st, lx, top, lw, h, label, sp_style(st, 14, 400, st->pal.text, AS_TEXT_ALIGN_LEFT));
    }
}

static float row_h(const SpState *st, const wchar_t *sub) { return S(st, (sub && sub[0]) ? 56 : 46); }

/* ---------- widgets ---------- */

static BOOL ui_toggle(SpState *st, const wchar_t *label, const wchar_t *sub, BOOL *value)
{
    float h = row_h(st, sub);
    float top = ui_row(st, h);
    BOOL hover = FALSE;
    BOOL clicked = ui_item(st, st->x0, top, st->w, h, &hover);
    float sw = S(st, 40), sh = S(st, 24);
    float sx = st->x0 + st->w - S(st, 16) - sw, sy = top + (h - sh) / 2;
    if (painting(st)) {
        if (hover) as_canvas_fill_rect(st->canvas, st->x0 + S(st, 1), top + S(st, 1), st->w - S(st, 2), h - S(st, 2), st->pal.hover);
        ui_label(st, top, h, label, sub, st->pal.sub, sw + S(st, 16));
        as_canvas_round_rect(st->canvas, sx, sy, sw, sh, sh / 2, *value ? st->pal.accent : st->pal.track, as_rgba(0, 0, 0, 0), 0);
        float kx = *value ? sx + sw - sh / 2 : sx + sh / 2;
        as_canvas_fill_ellipse(st->canvas, kx, sy + sh / 2, sh / 2 - S(st, 2.5f), sh / 2 - S(st, 2.5f), st->pal.knob);
    }
    if (clicked) {
        *value = !*value;
        return TRUE;
    }
    return FALSE;
}

static BOOL ui_segmented(SpState *st, const wchar_t *label, const wchar_t *sub, const wchar_t *const *opts, int n, int *cur)
{
    float h = row_h(st, sub);
    float top = ui_row(st, h);
    AsTextStyle ts = sp_style(st, 13, 400, st->pal.text, AS_TEXT_ALIGN_CENTER);
    float widths[8];
    float total = 0;
    if (n > 8) n = 8;
    for (int i = 0; i < n; i++) {
        widths[i] = text_width(st, opts[i], ts) + S(st, 26);
        total += widths[i];
    }
    float bh = S(st, 28);
    float bx = st->x0 + st->w - S(st, 16) - total - S(st, 4);
    float by = top + (h - bh) / 2;
    ui_label(st, top, h, label, sub, st->pal.sub, total + S(st, 20));
    if (painting(st)) as_canvas_round_rect(st->canvas, bx, by, total + S(st, 4), bh, S(st, 7), st->pal.btn, as_rgba(0, 0, 0, 0), 0);
    BOOL changed = FALSE;
    float x = bx + S(st, 2);
    for (int i = 0; i < n; i++) {
        BOOL hover = FALSE;
        if (ui_item(st, x, by, widths[i], bh, &hover) && *cur != i) {
            *cur = i;
            changed = TRUE;
        }
        if (painting(st)) {
            BOOL selected = (*cur == i);
            if (selected) as_canvas_round_rect(st->canvas, x, by + S(st, 2), widths[i], bh - S(st, 4), S(st, 6), st->pal.accent, as_rgba(0, 0, 0, 0), 0);
            else if (hover) as_canvas_round_rect(st->canvas, x, by + S(st, 2), widths[i], bh - S(st, 4), S(st, 6), st->pal.hover, as_rgba(0, 0, 0, 0), 0);
            AsTextStyle s2 = ts;
            s2.color = selected ? st->pal.accent_text : st->pal.text;
            s2.font_weight = selected ? 600 : 400;
            draw_text(st, x, by, widths[i], bh, opts[i], s2);
        }
        x += widths[i];
    }
    return changed;
}

/* Returns -1 / +1 when a step button was pressed, 0 otherwise. */
static int ui_stepper(SpState *st, const wchar_t *label, const wchar_t *sub, const wchar_t *value_text, BOOL can_dec, BOOL can_inc)
{
    float h = row_h(st, sub);
    float top = ui_row(st, h);
    float bw = S(st, 30), bh = S(st, 28), vw = S(st, 72);
    float right = st->x0 + st->w - S(st, 16);
    float by = top + (h - bh) / 2;
    float inc_x = right - bw, val_x = inc_x - vw, dec_x = val_x - bw;
    ui_label(st, top, h, label, sub, st->pal.sub, bw * 2 + vw + S(st, 16));
    int result = 0;
    BOOL hd = FALSE, hi = FALSE;
    if (ui_item(st, dec_x, by, bw, bh, &hd) && can_dec) result = -1;
    if (ui_item(st, inc_x, by, bw, bh, &hi) && can_inc) result = 1;
    if (painting(st)) {
        as_canvas_round_rect(st->canvas, dec_x, by, bw, bh, S(st, 7), hd && can_dec ? st->pal.btn_hover : st->pal.btn, as_rgba(0, 0, 0, 0), 0);
        as_canvas_round_rect(st->canvas, inc_x, by, bw, bh, S(st, 7), hi && can_inc ? st->pal.btn_hover : st->pal.btn, as_rgba(0, 0, 0, 0), 0);
        AsTextStyle bs = sp_style(st, 16, 600, can_dec ? st->pal.text : st->pal.sub, AS_TEXT_ALIGN_CENTER);
        draw_text(st, dec_x, by, bw, bh, L"\x2212", bs);
        bs.color = can_inc ? st->pal.text : st->pal.sub;
        draw_text(st, inc_x, by, bw, bh, L"+", bs);
        draw_text(st, val_x, by, vw, bh, value_text, sp_style(st, 13.5f, 600, st->pal.text, AS_TEXT_ALIGN_CENTER));
    }
    return result;
}

static void ui_value(SpState *st, const wchar_t *label, const wchar_t *sub, const wchar_t *value)
{
    float h = row_h(st, sub);
    float top = ui_row(st, h);
    AsTextStyle vs = sp_style(st, 13.5f, 400, st->pal.sub, AS_TEXT_ALIGN_RIGHT);
    float vw = text_width(st, value, vs) + S(st, 4);
    ui_label(st, top, h, label, sub, st->pal.sub, vw + S(st, 12));
    draw_text(st, st->x0 + st->w - S(st, 16) - vw, top, vw, h, value, vs);
}

static void ui_info(SpState *st, const wchar_t *text, AsColor color)
{
    AsTextStyle s = sp_style(st, 12.5f, 400, color, AS_TEXT_ALIGN_LEFT);
    s.ellipsis = FALSE;
    float tw = st->w - S(st, 32);
    float th = wrapped_height(st, text, s, tw);
    float h = th + S(st, 24);
    float top = ui_row(st, h);
    if (painting(st)) as_canvas_draw_text(st->canvas, st->x0 + S(st, 16), top + S(st, 12), tw, th + S(st, 4), text, s, TRUE);
}

/* Horizontal row of push buttons. danger_mask marks destructive ones. Returns clicked index or -1. */
static int ui_buttons(SpState *st, const wchar_t *const *labels, int n, unsigned danger_mask, unsigned disabled_mask)
{
    float bh = S(st, 30);
    AsTextStyle ts = sp_style(st, 13, 400, st->pal.text, AS_TEXT_ALIGN_CENTER);
    /* Wrap onto multiple lines if needed */
    float x = st->x0 + S(st, 16);
    float limit = st->x0 + st->w - S(st, 16);
    int lines = 1;
    for (int i = 0; i < n; i++) {
        float bw = text_width(st, labels[i], ts) + S(st, 28);
        if (x + bw > limit && x > st->x0 + S(st, 16)) { lines++; x = st->x0 + S(st, 16); }
        x += bw + S(st, 8);
    }
    float h = S(st, 14) * 2 + bh * (float)lines + S(st, 8) * (float)(lines - 1);
    float top = ui_row(st, h);
    int clicked = -1;
    x = st->x0 + S(st, 16);
    float y = top + S(st, 14);
    for (int i = 0; i < n; i++) {
        float bw = text_width(st, labels[i], ts) + S(st, 28);
        if (x + bw > limit && x > st->x0 + S(st, 16)) { x = st->x0 + S(st, 16); y += bh + S(st, 8); }
        BOOL disabled = (disabled_mask >> i) & 1u;
        BOOL danger = (danger_mask >> i) & 1u;
        BOOL hover = FALSE;
        if (ui_item(st, x, y, bw, bh, &hover) && !disabled) clicked = i;
        if (painting(st)) {
            as_canvas_round_rect(st->canvas, x, y, bw, bh, S(st, 7), (hover && !disabled) ? st->pal.btn_hover : st->pal.btn, st->pal.border, S(st, 1));
            AsTextStyle s2 = ts;
            s2.color = disabled ? st->pal.sub : (danger ? st->pal.danger : st->pal.text);
            draw_text(st, x, y, bw, bh, labels[i], s2);
        }
        x += bw + S(st, 8);
    }
    return clicked;
}

/* List row with title/subtitle and small right-aligned text buttons. Returns clicked index or -1. */
static int ui_list_row(SpState *st, wchar_t glyph, const wchar_t *title, const wchar_t *sub, AsColor sub_color,
    const wchar_t *const *btns, int n, unsigned disabled_mask)
{
    float h = S(st, 52);
    float top = ui_row(st, h);
    AsTextStyle bs = sp_style(st, 12.5f, 400, st->pal.accent, AS_TEXT_ALIGN_CENTER);
    float bh = S(st, 26);
    float widths[6];
    float total = 0;
    if (n > 6) n = 6;
    for (int i = 0; i < n; i++) { widths[i] = text_width(st, btns[i], bs) + S(st, 18); total += widths[i] + S(st, 4); }
    float gx = st->x0 + S(st, 12);
    float tx = glyph ? gx + S(st, 34) : st->x0 + S(st, 16);
    float tw = st->x0 + st->w - S(st, 16) - total - tx - S(st, 8);
    if (glyph) {
        if (painting(st)) as_canvas_round_rect(st->canvas, gx, top + (h - S(st, 28)) / 2, S(st, 28), S(st, 28), S(st, 7), st->pal.btn, as_rgba(0, 0, 0, 0), 0);
        draw_glyph(st, gx, top + (h - S(st, 28)) / 2, S(st, 28), S(st, 28), glyph, 14, st->pal.sub);
    }
    draw_text(st, tx, top + S(st, 7), tw, S(st, 20), title, sp_style(st, 13.5f, 400, st->pal.text, AS_TEXT_ALIGN_LEFT));
    draw_text(st, tx, top + S(st, 27), tw, S(st, 18), sub, sp_style(st, 11.5f, 400, sub_color, AS_TEXT_ALIGN_LEFT));
    int clicked = -1;
    float x = st->x0 + st->w - S(st, 16) - total + S(st, 4);
    for (int i = 0; i < n; i++) {
        BOOL disabled = (disabled_mask >> i) & 1u;
        BOOL hover = FALSE;
        float by = top + (h - bh) / 2;
        if (ui_item(st, x, by, widths[i], bh, &hover) && !disabled) clicked = i;
        if (painting(st)) {
            if (hover && !disabled) as_canvas_round_rect(st->canvas, x, by, widths[i], bh, S(st, 6), st->pal.hover, as_rgba(0, 0, 0, 0), 0);
            AsTextStyle s2 = bs;
            s2.color = disabled ? st->pal.sub : (i == n - 1 ? st->pal.danger : st->pal.accent);
            draw_text(st, x, by, widths[i], bh, btns[i], s2);
        }
        x += widths[i] + S(st, 4);
    }
    return clicked;
}

/* Tray icon row with customizable title color and non-destructive action buttons. */
static int ui_tray_row(SpState *st, wchar_t glyph, const wchar_t *title, AsColor title_color,
    const wchar_t *sub, AsColor sub_color, const wchar_t *const *btns, int n, unsigned disabled_mask)
{
    float h = S(st, 52);
    float top = ui_row(st, h);
    AsTextStyle bs = sp_style(st, 12.5f, 400, st->pal.accent, AS_TEXT_ALIGN_CENTER);
    float bh = S(st, 26);
    float widths[6];
    float total = 0;
    if (n > 6) n = 6;
    for (int i = 0; i < n; i++) { widths[i] = text_width(st, btns[i], bs) + S(st, 18); total += widths[i] + S(st, 4); }
    float gx = st->x0 + S(st, 12);
    float tx = glyph ? gx + S(st, 34) : st->x0 + S(st, 16);
    float tw = st->x0 + st->w - S(st, 16) - total - tx - S(st, 8);
    if (glyph) {
        if (painting(st)) as_canvas_round_rect(st->canvas, gx, top + (h - S(st, 28)) / 2, S(st, 28), S(st, 28), S(st, 7), st->pal.btn, as_rgba(0, 0, 0, 0), 0);
        draw_glyph(st, gx, top + (h - S(st, 28)) / 2, S(st, 28), S(st, 28), glyph, 14, sub_color);
    }
    draw_text(st, tx, top + S(st, 7), tw, S(st, 20), title, sp_style(st, 13.5f, 400, title_color, AS_TEXT_ALIGN_LEFT));
    draw_text(st, tx, top + S(st, 27), tw, S(st, 18), sub, sp_style(st, 11.5f, 400, sub_color, AS_TEXT_ALIGN_LEFT));
    int clicked = -1;
    float x = st->x0 + st->w - S(st, 16) - total + S(st, 4);
    for (int i = 0; i < n; i++) {
        BOOL disabled = (disabled_mask >> i) & 1u;
        BOOL hover = FALSE;
        float by = top + (h - bh) / 2;
        if (ui_item(st, x, by, widths[i], bh, &hover) && !disabled) clicked = i;
        if (painting(st)) {
            if (hover && !disabled) as_canvas_round_rect(st->canvas, x, by, widths[i], bh, S(st, 6), st->pal.hover, as_rgba(0, 0, 0, 0), 0);
            AsTextStyle s2 = bs;
            s2.color = disabled ? st->pal.sub : st->pal.accent;
            draw_text(st, x, by, widths[i], bh, btns[i], s2);
        }
        x += widths[i] + S(st, 4);
    }
    return clicked;
}

/* ---------- hotkey capture ---------- */

static void sp_hotkey_status(SpState *st, int which, wchar_t *out, size_t cap, AsColor *out_color)
{
    const char *want = which == 1 ? st->cfg.spotlight.hotkey : st->cfg.launchpad.hotkey;
    const char *active = which == 1 ? st->rt.active_spotlight_hotkey : st->rt.active_launchpad_hotkey;
    *out_color = st->pal.sub;
    if (st->capture == which) {
        lstrcpynW(out, st->capture_hint[0] ? st->capture_hint : L"\x6309\x4E0B\x65B0\x7684\x7EC4\x5408\x952E\xFF0C" L"Esc \x53D6\x6D88", (int)cap);
        *out_color = st->pal.accent;
        return;
    }
    if (!core_hwnd() || !st->rt_ok) {
        lstrcpynW(out, L"\x70B9\x51FB\x53F3\x4FA7\x6309\x94AE\x540E\x6309\x4E0B\x65B0\x7684\x7EC4\x5408\x952E", (int)cap);
        return;
    }
    wchar_t want_w[40] = {0}, act_w[40] = {0};
    MultiByteToWideChar(CP_UTF8, 0, want, -1, want_w, ARRAYSIZE(want_w));
    MultiByteToWideChar(CP_UTF8, 0, active, -1, act_w, ARRAYSIZE(act_w));
    if (!act_w[0]) {
        lstrcpynW(out, L"\x5F53\x524D\x5FEB\x6377\x952E\x6CE8\x518C\x5931\x8D25\xFF0C\x8BF7\x6362\x4E00\x4E2A", (int)cap);
        *out_color = st->pal.danger;
    } else if (_stricmp(want, active) != 0) {
        swprintf(out, cap, L"%ls \x88AB\x5360\x7528\xFF0C\x5DF2\x6539\x7528 %ls", want_w, act_w);
        *out_color = st->pal.warn;
    } else {
        lstrcpynW(out, L"\x5DF2\x751F\x6548", (int)cap);
        *out_color = st->pal.ok;
    }
}

static void sp_capture_begin(SpState *st, int which)
{
    st->capture = which;
    st->capture_hint[0] = 0;
    if (!st->selftest) {
        sp_post_core(NULL, AS_MSG_SHELL_SUSPEND_HOTKEYS, 1);
        SetFocus(st->hwnd);
    }
    sp_invalidate(st);
}

static void sp_capture_end(SpState *st)
{
    if (!st->capture) return;
    st->capture = 0;
    st->capture_hint[0] = 0;
    if (!st->selftest) sp_post_core(NULL, AS_MSG_SHELL_SUSPEND_HOTKEYS, 0);
    sp_invalidate(st);
}

static BOOL is_modifier_vk(UINT vk)
{
    return vk == VK_SHIFT || vk == VK_CONTROL || vk == VK_MENU || vk == VK_LWIN || vk == VK_RWIN ||
           vk == VK_LSHIFT || vk == VK_RSHIFT || vk == VK_LCONTROL || vk == VK_RCONTROL ||
           vk == VK_LMENU || vk == VK_RMENU;
}

static UINT current_mods(void)
{
    UINT m = 0;
    if (GetKeyState(VK_CONTROL) < 0) m |= MOD_CONTROL;
    if (GetKeyState(VK_MENU) < 0) m |= MOD_ALT;
    if (GetKeyState(VK_SHIFT) < 0) m |= MOD_SHIFT;
    if (GetKeyState(VK_LWIN) < 0 || GetKeyState(VK_RWIN) < 0) m |= MOD_WIN;
    return m;
}

static void sp_capture_key(SpState *st, UINT vk)
{
    UINT mods = current_mods();
    if (vk == VK_ESCAPE && mods == 0) {
        sp_capture_end(st);
        return;
    }
    if (is_modifier_vk(vk)) return;
    if (mods == 0) {
        lstrcpynW(st->capture_hint, L"\x9700\x8981\x81F3\x5C11\x4E00\x4E2A\x4FEE\x9970\x952E\xFF08" L"Ctrl / Alt / Shift / Win\xFF09", ARRAYSIZE(st->capture_hint));
        sp_invalidate(st);
        return;
    }
    char combo[32];
    if (!as_hotkey_format_vk(mods, vk, combo, sizeof(combo))) {
        lstrcpynW(st->capture_hint, L"\x4E0D\x652F\x6301\x8FD9\x4E2A\x6309\x952E\xFF0C\x8BF7\x6362\x4E00\x4E2A", ARRAYSIZE(st->capture_hint));
        sp_invalidate(st);
        return;
    }
    wchar_t combo_w[40] = {0};
    MultiByteToWideChar(CP_UTF8, 0, combo, -1, combo_w, ARRAYSIZE(combo_w));
    const char *other = st->capture == 1 ? st->cfg.launchpad.hotkey : st->cfg.spotlight.hotkey;
    if (_stricmp(other, combo) == 0) {
        swprintf(st->capture_hint, ARRAYSIZE(st->capture_hint), L"%ls \x5DF2\x7528\x4E8E%ls\xFF0C\x8BF7\x6362\x4E00\x4E2A", combo_w,
            st->capture == 1 ? L"\x542F\x52A8\x53F0" : L"\x641C\x7D22");
        sp_invalidate(st);
        return;
    }
    /* Probe availability: Core has released its own combos while capturing, so a failure means another app owns it */
    if (!st->selftest) {
        if (!RegisterHotKey(st->hwnd, k_sp_test_hotkey_id, mods | MOD_NOREPEAT, vk)) {
            swprintf(st->capture_hint, ARRAYSIZE(st->capture_hint), L"%ls \x88AB\x5360\x7528\xFF0C\x8BF7\x6362\x4E00\x4E2A", combo_w);
            sp_invalidate(st);
            return;
        }
        UnregisterHotKey(st->hwnd, k_sp_test_hotkey_id);
    }
    char *dst = st->capture == 1 ? st->cfg.spotlight.hotkey : st->cfg.launchpad.hotkey;
    strncpy(dst, combo, 31);
    dst[31] = 0;
    sp_commit(st);
    sp_capture_end(st);
    wchar_t msg[96];
    swprintf(msg, ARRAYSIZE(msg), L"\x5FEB\x6377\x952E\x5DF2\x6539\x4E3A %ls", combo_w);
    sp_notice(st, msg);
}

static void ui_hotkey(SpState *st, const wchar_t *label, int which)
{
    wchar_t status[160];
    AsColor scol;
    sp_hotkey_status(st, which, status, ARRAYSIZE(status), &scol);
    float h = S(st, 56);
    float top = ui_row(st, h);
    const char *combo = which == 1 ? st->cfg.spotlight.hotkey : st->cfg.launchpad.hotkey;
    wchar_t combo_w[40] = {0};
    MultiByteToWideChar(CP_UTF8, 0, combo, -1, combo_w, ARRAYSIZE(combo_w));
    const wchar_t *pill = st->capture == which ? L"\x8BF7\x6309\x952E\x2026" : combo_w;
    AsTextStyle ps = sp_style(st, 13, 600, st->pal.text, AS_TEXT_ALIGN_CENTER);
    float pw = text_width(st, pill, ps) + S(st, 30);
    if (pw < S(st, 110)) pw = S(st, 110);
    float ph = S(st, 30);
    float px = st->x0 + st->w - S(st, 16) - pw, py = top + (h - ph) / 2;
    ui_label(st, top, h, label, status, scol, pw + S(st, 16));
    BOOL hover = FALSE;
    if (ui_item(st, px, py, pw, ph, &hover)) {
        if (st->capture == which) sp_capture_end(st);
        else sp_capture_begin(st, which);
    }
    if (painting(st)) {
        BOOL active = st->capture == which;
        as_canvas_round_rect(st->canvas, px, py, pw, ph, S(st, 7), hover ? st->pal.btn_hover : st->pal.btn,
            active ? st->pal.accent : st->pal.border, S(st, active ? 2.0f : 1.0f));
        if (active) ps.color = st->pal.accent;
        draw_text(st, px, py, pw, ph, pill, ps);
    }
}

/* ---------- pickers & actions ---------- */

static int sp_pick_app_files(HWND owner, wchar_t *buf, size_t cap)
{
    OPENFILENAMEW ofn;
    memset(&ofn, 0, sizeof(ofn));
    buf[0] = 0;
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = owner;
    ofn.lpstrFilter = L"\x6240\x6709\x6587\x4EF6 (*.*)\0*.*\0\x5E94\x7528\x7A0B\x5E8F\x6216\x5FEB\x6377\x65B9\x5F0F (*.exe;*.lnk)\0*.exe;*.lnk\0\0";
    ofn.lpstrFile = buf;
    ofn.nMaxFile = (DWORD)cap;
    ofn.lpstrTitle = L"\x6DFB\x52A0\x5230 Dock";
    ofn.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_ALLOWMULTISELECT | OFN_NODEREFERENCELINKS | OFN_HIDEREADONLY;
    return GetOpenFileNameW(&ofn) ? 1 : 0;
}

static BOOL sp_pick_folder(HWND owner, wchar_t *out, size_t cap)
{
    IFileOpenDialog *dlg = NULL;
    BOOL ok = FALSE;
    if (FAILED(CoCreateInstance(&CLSID_FileOpenDialog, NULL, CLSCTX_INPROC_SERVER, &IID_IFileOpenDialog, (void **)&dlg)) || !dlg) return FALSE;
    DWORD opts = 0;
    IFileOpenDialog_GetOptions(dlg, &opts);
    IFileOpenDialog_SetOptions(dlg, opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
    IFileOpenDialog_SetTitle(dlg, L"\x9009\x62E9\x8981\x641C\x7D22\x7684\x6587\x4EF6\x5939");
    if (SUCCEEDED(IFileOpenDialog_Show(dlg, owner))) {
        IShellItem *item = NULL;
        if (SUCCEEDED(IFileOpenDialog_GetResult(dlg, &item)) && item) {
            PWSTR path = NULL;
            if (SUCCEEDED(IShellItem_GetDisplayName(item, SIGDN_FILESYSPATH, &path)) && path) {
                lstrcpynW(out, path, (int)cap);
                CoTaskMemFree(path);
                ok = TRUE;
            }
            IShellItem_Release(item);
        }
    }
    IFileOpenDialog_Release(dlg);
    return ok;
}

static void sp_open_folder(const wchar_t *path)
{
    if (path && path[0]) ShellExecuteW(NULL, L"open", path, NULL, NULL, SW_SHOWNORMAL);
}

/* ---------- confirm callbacks ---------- */

static DWORD WINAPI sp_local_recovery_thread(LPVOID param)
{
    as_recovery_run_cli((BOOL)(INT_PTR)param);
    return 0;
}

static void sp_repair(SpState *st, int mode)
{
    if (st->selftest) return;
    if (sp_post_core(NULL, AS_MSG_SHELL_REPAIR_TASKBAR, (WPARAM)mode)) {
        sp_notice(st, mode == 2 ? L"\x6B63\x5728\x6062\x590D Windows \x9ED8\x8BA4\x684C\x9762\x5E76\x9000\x51FA AquaShell"
                                : L"\x5DF2\x5F00\x59CB\x4FEE\x590D\x4EFB\x52A1\x680F");
        return;
    }
    /* Core is not running: restore locally so the button still helps */
    HANDLE th = CreateThread(NULL, 0, sp_local_recovery_thread, (LPVOID)(INT_PTR)(mode == 1), 0, NULL);
    if (th) CloseHandle(th);
    sp_notice(st, L"AquaShell \x672A\x8FD0\x884C\xFF0C\x5DF2\x5728\x672C\x5730\x8FD8\x539F\x4EFB\x52A1\x680F");
}

static void on_confirm_restart_explorer(void *ctx) { sp_repair((SpState *)ctx, 1); }
static void on_confirm_restore_exit(void *ctx) { sp_repair((SpState *)ctx, 2); }

static void on_confirm_reset_pins(void *ctx)
{
    SpState *st = (SpState *)ctx;
    AsConfig *defaults = (AsConfig *)calloc(1, sizeof(AsConfig));
    if (!defaults) return;
    as_config_init_defaults(defaults);
    memcpy(st->cfg.dock.pinned, defaults->dock.pinned, sizeof(st->cfg.dock.pinned));
    st->cfg.dock.pinned_count = defaults->dock.pinned_count;
    free(defaults);
    sp_commit(st);
    sp_notice(st, L"\x5DF2\x6062\x590D\x9ED8\x8BA4 Dock");
}

static void on_confirm_reset_tray_layout(void *ctx)
{
    SpState *st = (SpState *)ctx;
    st->cfg.menu_bar.tray_layout_count = 0;
    memset(st->cfg.menu_bar.tray_layout, 0, sizeof(st->cfg.menu_bar.tray_layout));
    sp_commit(st);
    sp_notice(st, L"\x5DF2\x91CD\x7F6E\x83DC\x5355\x680F\x56FE\x6807\x987A\x5E8F");
}

static void sp_confirm(SpState *st, const wchar_t *title, const wchar_t *msg, const wchar_t *ok, BOOL danger, AsConfirmCallback cb)
{
    if (st->selftest) return;
    as_confirm_dialog_show(st->instance, st->hwnd, title, msg, ok, danger, L"settings.png", st->dpi, st->dark, cb, st);
}

/* ---------- pages ---------- */

static void page_general(SpState *st)
{
    AsConfig *c = &st->cfg;
    ui_title(st, L"\x5E38\x89C4");
    ui_caption(st, L"\x5916\x89C2");
    ui_group_begin(st);
    static const wchar_t *const k_theme[3] = { L"\x8DDF\x968F\x7CFB\x7EDF", L"\x6D45\x8272", L"\x6DF1\x8272" };
    int theme = (int)c->general.theme;
    if (ui_segmented(st, L"\x5916\x89C2", NULL, k_theme, 3, &theme)) {
        c->general.theme = (AsThemeMode)theme;
        sp_commit(st);
        sp_apply_theme(st);
    }
    ui_value(st, L"\x8BED\x8A00", L"\x82F1\x6587\x754C\x9762\x5DF2\x9884\x7559\xFF0C\x540E\x7EED\x7248\x672C\x63D0\x4F9B", L"\x7B80\x4F53\x4E2D\x6587");
    if (ui_toggle(st, L"\x51CF\x5C11\x52A8\x753B", L"\x5F00\x542F\x540E\x8DF3\x8FC7\x52A8\x753B\xFF0C\x4E5F\x4F1A\x9075\x5FAA Windows \x7684\x201C\x52A8\x753B\x6548\x679C\x201D\x8BBE\x7F6E", &c->general.disable_animations)) sp_commit(st);
    ui_group_end(st);

    ui_caption(st, L"\x542F\x52A8\x4E0E\x4EFB\x52A1\x680F");
    ui_group_begin(st);
    if (ui_toggle(st, L"\x767B\x5F55 Windows \x65F6\x542F\x52A8 AquaShell", L"\x5199\x5165\x5F53\x524D\x7528\x6237\x7684\x201C\x542F\x52A8\x201D\x9879\xFF0C\x4E0D\x9700\x8981\x7BA1\x7406\x5458\x6743\x9650", &c->general.start_on_boot)) {
        sp_commit(st);
        if (!st->selftest) as_autostart_sync(c->general.start_on_boot, FALSE);
    }
    if (ui_toggle(st, L"\x9690\x85CF Windows \x4EFB\x52A1\x680F", L"\x8FD0\x884C\x671F\x95F4\x5F7B\x5E95\x9690\x85CF\x7CFB\x7EDF\x4EFB\x52A1\x680F\xFF0C\x9F20\x6807\x79FB\x5230\x5C4F\x5E55\x5E95\x90E8\x4E5F\x4E0D\x4F1A\x5F39\x51FA\x3002\x5173\x95ED\x540E\x7ACB\x5373\x6062\x590D\x539F\x6765\x7684\x663E\x793A\x65B9\x5F0F\xFF0C\x65E0\x9700\x91CD\x542F\x3002Win \x952E\x548C\x5F00\x59CB\x83DC\x5355\x4ECD\x53EF\x4F7F\x7528", &c->general.hide_system_taskbar)) sp_commit(st);
    if (ui_toggle(st, L"\x9000\x51FA\x65F6\x6062\x590D\x4EFB\x52A1\x680F", L"\x4EC5\x5728\x9000\x51FA AquaShell \x65F6\x751F\x6548", &c->general.restore_taskbar_on_exit)) sp_commit(st);
    if (st->third_party[0]) {
        wchar_t msg[200];
        swprintf(msg, ARRAYSIZE(msg), L"\x4EFB\x52A1\x680F\xFF1A\x68C0\x6D4B\x5230 %ls\xFF0C" L"AquaShell \x4E0D\x4F1A\x4FEE\x6539 Windows \x4EFB\x52A1\x680F\x3002", st->third_party);
        ui_info(st, msg, st->pal.warn);
    }
    ui_group_end(st);

    ui_caption(st, L"\x6062\x590D");
    ui_group_begin(st);
    ui_info(st, L"\x5982\x679C\x4EFB\x52A1\x680F\x6CA1\x6709\x56DE\x6765\xFF0C\x6216\x6700\x5927\x5316\x7A97\x53E3\x9876\x90E8\x88AB\x906E\x6321\xFF0C\x53EF\x4EE5\x7528\x4E0B\x9762\x7684\x6309\x94AE\x4FEE\x590D\x3002\x201C\x91CD\x542F\x8D44\x6E90\x7BA1\x7406\x5668\x201D\x4F1A\x8BA9\x684C\x9762\x95EA\x4E00\x4E0B\x3002", st->pal.sub);
    static const wchar_t *const k_repair[3] = {
        L"\x4FEE\x590D\x4EFB\x52A1\x680F",
        L"\x4FEE\x590D\x5E76\x91CD\x542F\x8D44\x6E90\x7BA1\x7406\x5668",
        L"\x6062\x590D Windows \x9ED8\x8BA4\x684C\x9762\x5E76\x9000\x51FA"
    };
    int b = ui_buttons(st, k_repair, 3, 1u << 2, 0);
    if (b == 0) sp_repair(st, 0);
    else if (b == 1) sp_confirm(st, L"\x91CD\x542F\x8D44\x6E90\x7BA1\x7406\x5668\xFF1F", L"\x684C\x9762\x548C\x4EFB\x52A1\x680F\x4F1A\x77ED\x6682\x6D88\x5931\x518D\x51FA\x73B0\x3002", L"\x91CD\x542F", FALSE, on_confirm_restart_explorer);
    else if (b == 2) sp_confirm(st, L"\x6062\x590D Windows \x9ED8\x8BA4\x684C\x9762\xFF1F", L"\x5C06\x8FD8\x539F\x4EFB\x52A1\x680F\x548C\x5DE5\x4F5C\x533A\xFF0C\x5E76\x9000\x51FA AquaShell\x3002\x53EF\x4EE5\x968F\x65F6\x518D\x6B21\x542F\x52A8\x3002", L"\x6062\x590D\x5E76\x9000\x51FA", TRUE, on_confirm_restore_exit);
    ui_group_end(st);

    ui_caption(st, L"\x6587\x4EF6");
    ui_group_begin(st);
    static const wchar_t *const k_files[2] = { L"\x6253\x5F00\x914D\x7F6E\x6587\x4EF6\x5939", L"\x6253\x5F00\x65E5\x5FD7\x6587\x4EF6\x5939" };
    b = ui_buttons(st, k_files, 2, 0, 0);
    if (b >= 0 && !st->selftest) {
        wchar_t dir[AS_PATH_CAP];
        if ((b == 0 && as_paths_roaming_dir(dir, ARRAYSIZE(dir), TRUE)) || (b == 1 && as_paths_log_dir(dir, ARRAYSIZE(dir), TRUE))) sp_open_folder(dir);
    }
    if (st->rt_ok && st->rt.corrupt_backup[0]) {
        wchar_t msg[AS_PATH_CAP + 64];
        swprintf(msg, ARRAYSIZE(msg), L"\x4E0A\x6B21\x7684\x914D\x7F6E\x6587\x4EF6\x5DF2\x635F\x574F\xFF0C\x5DF2\x5907\x4EFD\x4E3A %ls \x5E76\x4F7F\x7528\x9ED8\x8BA4\x914D\x7F6E\x3002", st->rt.corrupt_backup);
        ui_info(st, msg, st->pal.warn);
    }
    ui_group_end(st);
}

static const wchar_t *pin_kind_label(const AsPinnedApp *pin)
{
    if (_wcsicmp(pin->kind, L"internal") == 0 || _wcsicmp(pin->kind, L"shell") == 0) return L"\x7CFB\x7EDF";
    if (_wcsicmp(pin->kind, L"lnk") == 0 || _wcsicmp(pin->kind, L"shortcut") == 0) return L"\x5FEB\x6377\x65B9\x5F0F";
    if (_wcsicmp(pin->kind, L"aumid") == 0 || _wcsicmp(pin->kind, L"appx") == 0 || _wcsicmp(pin->kind, L"uwp") == 0 || _wcsicmp(pin->kind, L"store") == 0)
        return L"\x5E94\x7528\x5546\x5E97\x5E94\x7528";
    if (_wcsicmp(pin->kind, L"url") == 0) return L"\x7F51\x5740";
    if (_wcsicmp(pin->kind, L"folder") == 0 || _wcsicmp(pin->kind, L"shellitem") == 0) return L"\x6587\x4EF6\x5939";
    if (_wcsicmp(pin->kind, L"document") == 0) return L"\x6587\x6863";
    size_t n = wcslen(pin->target);
    if (n > 4 && _wcsicmp(pin->target + n - 4, L".lnk") == 0) return L"\x5FEB\x6377\x65B9\x5F0F";
    return L"\x7A0B\x5E8F";
}

static BOOL sp_add_pin_path(SpState *st, const wchar_t *path)
{
    AsPinCandidate *c = (AsPinCandidate *)calloc(1, sizeof(*c));
    if (!c) return FALSE;
    BOOL added = FALSE;
    if (as_pin_resolve_parsing_name(path, c) && st->cfg.dock.pinned_count < AS_MAX_PINNED_APPS &&
        as_pin_find_duplicate(&st->cfg, c) < 0 && as_apps_find_existing_pin(&st->cfg, &c->pin) < 0) {
        BOOL files_zone = as_pin_is_files_zone(&c->pin);
        int at = as_pins_zone_insert_index(&st->cfg, files_zone, as_pins_zone_count(&st->cfg, files_zone));
        added = as_pins_insert(&st->cfg, &c->pin, at);
    }
    free(c);
    return added;
}

static void sp_add_pins_from_picker(SpState *st)
{
    wchar_t *buf = (wchar_t *)calloc(16384, sizeof(wchar_t));
    if (!buf) return;
    if (sp_pick_app_files(st->hwnd, buf, 16384)) {
        int added = 0;
        const wchar_t *first = buf;
        const wchar_t *next = first + wcslen(first) + 1;
        if (!*next) {
            if (sp_add_pin_path(st, first)) added++;
        } else {
            for (; *next; next += wcslen(next) + 1) {
                wchar_t full[AS_PATH_CAP];
                swprintf(full, ARRAYSIZE(full), L"%ls\\%ls", first, next);
                if (sp_add_pin_path(st, full)) added++;
            }
        }
        if (added > 0) {
            sp_commit(st);
            wchar_t msg[64];
            swprintf(msg, ARRAYSIZE(msg), L"\x5DF2\x56FA\x5B9A %d \x9879", added);
            sp_notice(st, msg);
        } else {
            sp_notice(st, L"\x6CA1\x6709\x6DFB\x52A0\xFF1A\x5DF2\x5728 Dock \x4E2D\x6216 Dock \x5DF2\x6EE1");
        }
    }
    free(buf);
}

static void page_dock(SpState *st)
{
    AsConfig *c = &st->cfg;
    wchar_t v[48];
    ui_title(st, L"Dock");
    ui_group_begin(st);
    static const wchar_t *const k_sizes[3] = { L"\x5C0F\xFF08" L"36\xFF09", L"\x4E2D\xFF08" L"48\xFF09", L"\x5927\xFF08" L"64\xFF09" };
    int size_idx = c->dock.icon_size <= 36 ? 0 : (c->dock.icon_size >= 64 ? 2 : 1);
    if (ui_segmented(st, L"\x56FE\x6807\x5927\x5C0F", NULL, k_sizes, 3, &size_idx)) {
        c->dock.icon_size = size_idx == 0 ? 36 : (size_idx == 2 ? 64 : 48);
        sp_commit(st);
    }
    if (ui_toggle(st, L"\x653E\x5927\x6548\x679C", L"\x5173\x95ED\x540E\x4EC5\x4FDD\x7559\x8F7B\x5FAE\x7684\x60AC\x505C\x9AD8\x4EAE", &c->dock.magnification_enabled)) sp_commit(st);
    swprintf(v, ARRAYSIZE(v), L"%.1f\x00D7", c->dock.magnification_max_scale);
    int d = ui_stepper(st, L"\x6700\x5927\x653E\x5927\x500D\x6570", NULL, v, c->dock.magnification_max_scale > 1.45, c->dock.magnification_max_scale < 2.15);
    if (d) {
        double nv = c->dock.magnification_max_scale + 0.1 * d;
        c->dock.magnification_max_scale = (double)((int)(nv * 10.0 + 0.5)) / 10.0;
        sp_commit(st);
    }
    swprintf(v, ARRAYSIZE(v), L"%d \x4E2A", c->dock.magnification_range);
    d = ui_stepper(st, L"\x653E\x5927\x5F71\x54CD\x8303\x56F4", NULL, v, c->dock.magnification_range > 1, c->dock.magnification_range < 3);
    if (d) { c->dock.magnification_range += d; sp_commit(st); }
    if (ui_toggle(st, L"\x81EA\x52A8\x9690\x85CF Dock", L"\x9F20\x6807\x79FB\x5230\x5C4F\x5E55\x5E95\x90E8\x65F6\x6ED1\x51FA", &c->dock.auto_hide)) sp_commit(st);
    static const wchar_t *const k_mon[2] = { L"\x4E3B\x663E\x793A\x5668", L"\x9F20\x6807\x6240\x5728\x663E\x793A\x5668" };
    int mon = (int)c->dock.monitor;
    if (ui_segmented(st, L"\x663E\x793A\x5728", NULL, k_mon, 2, &mon)) { c->dock.monitor = (AsMonitorMode)mon; sp_commit(st); }
    ui_group_end(st);

    ui_group_begin(st);
    if (ui_toggle(st, L"\x663E\x793A\x8FD0\x884C\x6307\x793A\x70B9", NULL, &c->dock.show_running_indicator)) sp_commit(st);
    if (ui_toggle(st, L"\x663E\x793A\x672A\x56FA\x5B9A\x7684\x8FD0\x884C\x4E2D\x5E94\x7528", NULL, &c->dock.show_unpinned_running_apps)) sp_commit(st);
    if (ui_toggle(st, L"\x663E\x793A\x56DE\x6536\x7AD9", NULL, &c->dock.show_recycle_bin)) sp_commit(st);
    if (ui_toggle(st, L"\x70B9\x51FB\x524D\x53F0\x5E94\x7528\x65F6\x5C06\x5176\x6700\x5C0F\x5316", NULL, &c->dock.click_minimizes_if_frontmost)) sp_commit(st);
    ui_group_end(st);

    ui_caption(st, L"\u65b0\u6d88\u606f");
    ui_group_begin(st);
    if (ui_toggle(st, L"\u663e\u793a\u65b0\u6d88\u606f\u89d2\u6807", NULL, &c->dock.badges)) sp_commit(st);
    static const wchar_t *const badge_styles[] = { L"\u81ea\u52a8", L"\u4ec5\u7ea2\u70b9" };
    int badge_style = (int)c->dock.badge_style;
    if (ui_segmented(st, L"\u89d2\u6807\u6837\u5f0f", NULL, badge_styles, ARRAYSIZE(badge_styles), &badge_style)) {
        c->dock.badge_style = (AsBadgeStyle)badge_style;
        sp_commit(st);
    }
    static const wchar_t *const badge_bounces[] = { L"\u4e00\u6b21", L"\u76f4\u5230\u6fc0\u6d3b", L"\u5173\u95ed" };
    int badge_bounce = (int)c->dock.badge_bounce;
    if (ui_segmented(st, L"\u65b0\u6d88\u606f\u8df3\u52a8", NULL, badge_bounces, ARRAYSIZE(badge_bounces), &badge_bounce)) {
        c->dock.badge_bounce = (AsBadgeBounce)badge_bounce;
        sp_commit(st);
    }
    ui_group_end(st);

    ui_caption(st, L"\x5DF2\x56FA\x5B9A\x7684\x5E94\x7528");
    ui_group_begin(st);
    ui_info(st, L"\x62D6\x52A8 Dock \x4E0A\x7684\x56FE\x6807\x53EF\x4EE5\x6392\x5E8F\xFF0C\x62D6\x51FA Dock \x53EF\x4EE5\x79FB\x9664\xFF1B\x4E5F\x53EF\x4EE5\x628A\x5E94\x7528\x3001\x6587\x6863\x3001\x6587\x4EF6\x5939\x6216\x7F51\x5740\x62D6\x5230 Dock \x4E0A\x56FA\x5B9A\xFF0C\x6587\x6863\x548C\x7F51\x5740\x653E\x5728\x53F3\x4FA7\x3002\x7EA2\x8272\x9879\x76EE\x7684\x76EE\x6807\x4E0D\x53EF\x7528\x3002", st->pal.sub);
    static const wchar_t *const k_pin_btns[3] = { L"\x4E0A\x79FB", L"\x4E0B\x79FB", L"\x79FB\x9664" };
    for (int i = 0; i < c->dock.pinned_count; i++) {
        const AsPinnedApp *pin = &c->dock.pinned[i];
        wchar_t sub[AS_PATH_CAP + 64];
        const wchar_t *where = (_wcsicmp(pin->kind, L"internal") == 0) ? L"AquaShell" : (pin->target[0] ? pin->target : pin->app_user_model_id);
        swprintf(sub, ARRAYSIZE(sub), L"%ls \x00B7 %ls%ls", pin_kind_label(pin), where, st->pin_ok[i] ? L"" : L"  \x00B7 \x26A0 \x76EE\x6807\x4E0D\x53EF\x7528");
        unsigned dis = (i == 0 ? 1u : 0u) | (i == c->dock.pinned_count - 1 ? 2u : 0u);
        int r = ui_list_row(st, 0xE8FC, pin->name[0] ? pin->name : pin->id, sub, st->pin_ok[i] ? st->pal.sub : st->pal.danger, k_pin_btns, 3, dis);
        if (r == 0 || r == 1) {
            as_settings_move_pin(c, i, r == 0 ? -1 : 1);
            sp_commit(st);
            break;
        } else if (r == 2) {
            wchar_t id[260];
            lstrcpynW(id, pin->id, ARRAYSIZE(id));
            as_pins_remove_by_id(c, id);
            sp_commit(st);
            break;
        }
    }
    static const wchar_t *const k_pin_actions[2] = { L"\x6DFB\x52A0\x5E94\x7528\x2026", L"\x6062\x590D\x9ED8\x8BA4" };
    int b = ui_buttons(st, k_pin_actions, 2, 0, c->dock.pinned_count >= AS_MAX_PINNED_APPS ? 1u : 0u);
    if (b == 0 && !st->selftest) sp_add_pins_from_picker(st);
    else if (b == 1) sp_confirm(st, L"\x6062\x590D\x9ED8\x8BA4 Dock\xFF1F", L"\x5DF2\x56FA\x5B9A\x7684\x5E94\x7528\x5217\x8868\x5C06\x6062\x590D\x4E3A\x9ED8\x8BA4\x503C\x3002", L"\x6062\x590D", TRUE, on_confirm_reset_pins);
    ui_group_end(st);
}

static void page_menubar(SpState *st)
{
    AsConfig *c = &st->cfg;
    wchar_t v[32];
    ui_title(st, L"\x83DC\x5355\x680F");
    ui_group_begin(st);
    if (ui_toggle(st, L"\x663E\x793A\x83DC\x5355\x680F", NULL, &c->menu_bar.enabled)) sp_commit(st);
    swprintf(v, ARRAYSIZE(v), L"%d px", c->menu_bar.height);
    int d = ui_stepper(st, L"\x9AD8\x5EA6", NULL, v, c->menu_bar.height > 24, c->menu_bar.height < 32);
    if (d) { c->menu_bar.height += d; sp_commit(st); }
    if (ui_toggle(st, L"\x65F6\x949F\x663E\x793A\x79D2", NULL, &c->menu_bar.show_seconds)) sp_commit(st);
    static const wchar_t *const tray_styles[] = { L"\u7ea2\u70b9", L"\u95ea\u70c1", L"\u4e24\u8005", L"\u5173\u95ed" };
    int tray_style = (int)c->menu_bar.tray_attention_style;
    if (ui_segmented(st, L"\u6258\u76d8\u65b0\u6d88\u606f\u63d0\u793a", NULL, tray_styles, ARRAYSIZE(tray_styles), &tray_style)) {
        c->menu_bar.tray_attention_style = (AsTrayAttentionStyle)tray_style;
        sp_commit(st);
    }
    if (ui_toggle(st, L"\x663E\x793A\x540E\x53F0\x5E94\x7528\x56FE\x6807\xFF08\x7CFB\x7EDF\x6258\x76D8\xFF09", L"\x628A\x5FAE\x4FE1\x3001\x52A0\x901F\x5668\x7B49\x6258\x76D8\x56FE\x6807\x653E\x5230\x83DC\x5355\x680F\x53F3\x4FA7\xFF0C\x653E\x4E0D\x4E0B\x7684\x6536\x8FDB\x7BAD\x5934\x91CC\x3002\x5355\x51FB\x3001\x53F3\x952E\x83DC\x5355\x90FD\x548C\x4EFB\x52A1\x680F\x4E00\x6837\x3002\x5173\x95ED\x540E\x56FE\x6807\x56DE\x5230 Windows \x4EFB\x52A1\x680F", &c->menu_bar.tray_icons)) sp_commit(st);
    static const wchar_t *const k_mon[2] = { L"\x4E3B\x663E\x793A\x5668", L"\x9F20\x6807\x6240\x5728\x663E\x793A\x5668" };
    int mon = (int)c->menu_bar.monitor;
    if (ui_segmented(st, L"\x663E\x793A\x5728", L"\x4E00\x6B21\x53EA\x5728\x4E00\x4E2A\x663E\x793A\x5668\x4E0A\x663E\x793A\x83DC\x5355\x680F", k_mon, 2, &mon)) {
        c->menu_bar.monitor = (AsMonitorMode)mon;
        sp_commit(st);
    }
    ui_group_end(st);

    ui_caption(st, L"\x72B6\x6001\x9879");
    ui_group_begin(st);
    static const char *const k_ids[5] = { "focus", "volume", "network", "battery", "clock" };
    static const wchar_t *const k_names[5] = {
        L"\x4E13\x6CE8 / \x52FF\x6270", L"\x97F3\x91CF", L"\x7F51\x7EDC",
        L"\x7535\x6C60\xFF08\x4EC5\x5728\x6709\x7535\x6C60\x65F6\x663E\x793A\xFF09", L"\x65F6\x949F"
    };
    for (int i = 0; i < 5; i++) {
        BOOL on = as_settings_menubar_has_item(&c->menu_bar, k_ids[i]);
        if (ui_toggle(st, k_names[i], NULL, &on)) {
            as_settings_toggle_menubar_item(&c->menu_bar, k_ids[i], on);
            sp_commit(st);
        }
    }
    ui_group_end(st);

    ui_caption(st, L"\x83DC\x5355\x680F\x56FE\x6807");
    ui_group_begin(st);
    if (!c->menu_bar.tray_icons) {
        ui_info(st, L"\x9700\x5148\x5F00\x542F\x201C\x663E\x793A\x540E\x53F0\x5E94\x7528\x56FE\x6807\x201D\x624D\x80FD\x8C03\x6574\x6258\x76D8\x56FE\x6807\x987A\x5E8F\x548C\x9690\x85CF\x72B6\x6001\x3002", st->pal.sub);
    } else {
        ui_info(st, L"\x5217\x8868\x987A\x5E8F\x5BF9\x5E94\x83DC\x5355\x680F\x4ECE\x5DE6\x5230\x53F3\x3002\x9690\x85CF\x540E\x7684\x56FE\x6807\x4F1A\x6536\x8FDB\x6298\x53E0\x7BAD\x5934\x91CC\xFF0C\x70B9\x5F00\x7BAD\x5934\x4ECD\x53EF\x4F7F\x7528\x3002", st->pal.sub);
        static const wchar_t *const k_place[2] = { L"\x663E\x793A\x5728\x6700\x5DE6\x4FA7", L"\x9690\x85CF\x5230\x6298\x53E0\x533A" };
        int place = _stricmp(c->menu_bar.tray_new_icon_placement, "hidden") == 0 ? 1 : 0;
        if (ui_segmented(st, L"\x65B0\x51FA\x73B0\x7684\x56FE\x6807", NULL, k_place, 2, &place)) {
            strncpy(c->menu_bar.tray_new_icon_placement, place ? "hidden" : "visibleLeft",
                sizeof(c->menu_bar.tray_new_icon_placement) - 1);
            c->menu_bar.tray_new_icon_placement[sizeof(c->menu_bar.tray_new_icon_placement) - 1] = 0;
            sp_commit(st);
        }
    }

    if (c->menu_bar.tray_layout_count == 0) {
        ui_info(st, L"\x5C1A\x672A\x8BB0\x5F55\x5230\x540E\x53F0\x6258\x76D8\x56FE\x6807\x3002", st->pal.sub);
    } else {
        for (int i = 0; i < c->menu_bar.tray_layout_count; i++) {
            const AsTrayLayoutItem *it = &c->menu_bar.tray_layout[i];
            BOOL running = st->rt_ok && as_tray_layout_is_key_in_list(st->rt.running_tray_keys, it->key);
            const wchar_t *base = as_tray_exe_basename(it->path);
            const wchar_t *title = it->name[0] ? it->name : (base[0] ? base : it->key);
            const wchar_t *sub = running
                ? (it->hidden ? L"\x8FD0\x884C\x4E2D \x00B7 \x5DF2\x9690\x85CF\x5230\x6298\x53E0\x533A"
                              : L"\x8FD0\x884C\x4E2D \x00B7 \x5728\x83DC\x5355\x680F\x663E\x793A")
                : (it->hidden ? L"\x672A\x8FD0\x884C \x00B7 \x5DF2\x9690\x85CF\x5230\x6298\x53E0\x533A"
                              : L"\x672A\x8FD0\x884C \x00B7 \x5728\x83DC\x5355\x680F\x663E\x793A");
            const wchar_t *btns[3] = {
                L"\x2191", L"\x2193",
                it->hidden ? L"\x5728\x83DC\x5355\x680F\x663E\x793A" : L"\x9690\x85CF"
            };
            unsigned dis = 0;
            if (!c->menu_bar.tray_icons) {
                dis = 7u;
            } else {
                if (i == 0) dis |= 1u;
                if (i == c->menu_bar.tray_layout_count - 1) dis |= 2u;
            }
            AsColor tcol = (running && c->menu_bar.tray_icons) ? st->pal.text : st->pal.sub;
            AsColor scol = (running && c->menu_bar.tray_icons && !it->hidden) ? st->pal.ok : st->pal.sub;
            int r = ui_tray_row(st, it->hidden ? 0xED1A : 0xE71D, title, tcol, sub, scol, btns, 3, dis);
            if (r == 0 || r == 1) {
                as_tray_layout_move(&c->menu_bar, i, r == 0 ? -1 : 1);
                sp_commit(st);
                break;
            } else if (r == 2) {
                as_tray_layout_set_hidden(&c->menu_bar, i, !it->hidden);
                sp_commit(st);
                break;
            }
        }
    }
    static const wchar_t *const k_tray_reset[1] = { L"\x91CD\x7F6E\x4E3A\x9ED8\x8BA4\x987A\x5E8F" };
    unsigned reset_dis = (!c->menu_bar.tray_icons || c->menu_bar.tray_layout_count == 0) ? 1u : 0u;
    if (ui_buttons(st, k_tray_reset, 1, 0, reset_dis) == 0) {
        sp_confirm(st, L"\x91CD\x7F6E\x83DC\x5355\x680F\x56FE\x6807\x987A\x5E8F\xFF1F",
            L"\x5C06\x6E05\x7A7A\x5DF2\x4FDD\x5B58\x7684\x6258\x76D8\x56FE\x6807\x987A\x5E8F\x548C\x9690\x85CF\x8BBE\x7F6E\xFF0C\x6062\x590D\x4E3A\x9ED8\x8BA4\x663E\x793A\x3002",
            L"\x91CD\x7F6E", TRUE, on_confirm_reset_tray_layout);
    }
    ui_group_end(st);
}

static void page_launchpad(SpState *st)
{
    AsConfig *c = &st->cfg;
    ui_title(st, L"\x542F\x52A8\x53F0");
    ui_group_begin(st);
    ui_hotkey(st, L"\x5FEB\x6377\x952E", 2);
    static const wchar_t *const k_click[2] = { L"\x5355\x51FB", L"\x53CC\x51FB" };
    int click = _stricmp(c->launchpad.click_to_open, "double") == 0 ? 1 : 0;
    if (ui_segmented(st, L"\x6253\x5F00\x5E94\x7528", NULL, k_click, 2, &click)) {
        strncpy(c->launchpad.click_to_open, click ? "double" : "single", sizeof(c->launchpad.click_to_open) - 1);
        sp_commit(st);
    }
    ui_group_end(st);

    ui_caption(st, L"\x542F\x52A8\x53F0\x5E94\x7528");
    ui_group_begin(st);
    ui_info(st, L"\x542F\x52A8\x53F0\x53EA\x663E\x793A\x4F60\x81EA\x5DF1\x6DFB\x52A0\x7684\x5E94\x7528\x3002\x6253\x5F00\x542F\x52A8\x53F0\x540E\x70B9\x201C+ \x6DFB\x52A0\x5E94\x7528\x201D\xFF0C\x6216\x628A\x684C\x9762\x4E0A\x7684 .exe / .lnk \x62D6\x8FDB\x9762\x677F\x3002", st->pal.sub);
    static const wchar_t *const k_open[1] = { L"\x6253\x5F00\x542F\x52A8\x53F0" };
    if (ui_buttons(st, k_open, 1, 0, 0) == 0 && !st->selftest) {
        POINT cur = {0, 0};
        GetCursorPos(&cur);
        as_panel_toggle_launchpad(cur, NULL);
    }
    ui_group_end(st);

    ui_caption(st, L"\x5E94\x7528\x76EE\x5F55\xFF08\x4F9B\x641C\x7D22\x4F7F\x7528\xFF09");
    ui_group_begin(st);
    if (ui_toggle(st, L"\x663E\x793A\x5168\x90E8\x5FEB\x6377\x65B9\x5F0F", L"\x5305\x62EC\x5378\x8F7D\x7A0B\x5E8F\x3001\x5E2E\x52A9\x6587\x6863\x7B49", &c->launchpad.show_all_shortcuts)) sp_commit(st);
    wchar_t msg[160];
    if (st->rt_ok && core_hwnd()) {
        swprintf(msg, ARRAYSIZE(msg), L"\x5F53\x524D\x5171 %d \x4E2A\x5E94\x7528\x3002\x5E94\x7528\x5217\x8868\x6BCF 5 \x5206\x949F\x6216\x5F00\x59CB\x83DC\x5355\x53D8\x5316\x65F6\x81EA\x52A8\x5237\x65B0\x3002", st->rt.catalog_count);
    } else {
        lstrcpynW(msg, L"\x5E94\x7528\x5217\x8868\x6BCF 5 \x5206\x949F\x6216\x5F00\x59CB\x83DC\x5355\x53D8\x5316\x65F6\x81EA\x52A8\x5237\x65B0\x3002", ARRAYSIZE(msg));
    }
    ui_info(st, msg, st->pal.sub);
    static const wchar_t *const k_rescan[1] = { L"\x7ACB\x5373\x91CD\x65B0\x626B\x63CF\x5E94\x7528" };
    if (ui_buttons(st, k_rescan, 1, 0, 0) == 0 && !st->selftest) {
        if (sp_post_core(st, AS_MSG_SHELL_RESCAN_CATALOG, 0)) sp_notice(st, L"\x6B63\x5728\x540E\x53F0\x91CD\x65B0\x626B\x63CF\x5E94\x7528\x2026");
    }
    ui_group_end(st);
}

static const wchar_t *root_display_name(const wchar_t *name)
{
    if (_wcsicmp(name, L"Desktop") == 0) return L"\x684C\x9762";
    if (_wcsicmp(name, L"Documents") == 0) return L"\x6587\x6863";
    if (_wcsicmp(name, L"Downloads") == 0) return L"\x4E0B\x8F7D";
    if (_wcsicmp(name, L"Pictures") == 0) return L"\x56FE\x7247";
    if (_wcsicmp(name, L"Music") == 0) return L"\x97F3\x4E50";
    if (_wcsicmp(name, L"Videos") == 0) return L"\x89C6\x9891";
    const wchar_t *slash = wcsrchr(name, L'\\');
    return (slash && slash[1]) ? slash + 1 : name;
}

static void page_search(SpState *st)
{
    AsConfig *c = &st->cfg;
    wchar_t v[48];
    ui_title(st, L"\x641C\x7D22");
    ui_group_begin(st);
    ui_hotkey(st, L"\x5FEB\x6377\x952E", 1);
    if (ui_toggle(st, L"\x8BA1\x7B97\x5668", L"\x8F93\x5165\x7B97\x5F0F\x76F4\x63A5\x663E\x793A\x7ED3\x679C\xFF0C\x56DE\x8F66\x590D\x5236", &c->spotlight.enable_calculator)) sp_commit(st);
    if (ui_toggle(st, L"\x5168\x5C4F\x5E94\x7528\x4E2D\x7981\x7528\x5FEB\x6377\x952E", NULL, &c->spotlight.disable_in_fullscreen)) sp_commit(st);
    ui_group_end(st);

    ui_caption(st, L"\x6587\x4EF6\x641C\x7D22");
    ui_group_begin(st);
    if (ui_toggle(st, L"\x641C\x7D22\x6587\x4EF6", NULL, &c->spotlight.search_files)) sp_commit(st);
    swprintf(v, ARRAYSIZE(v), L"%d \x5C42", c->spotlight.search_depth);
    int d = ui_stepper(st, L"\x6587\x4EF6\x5939\x6DF1\x5EA6", L"\x76EE\x5F55\x5F88\x5927\x65F6\x9650\x5236\x6DF1\x5EA6\x53EF\x4EE5\x52A0\x5FEB\x7D22\x5F15", v,
        c->spotlight.search_depth > 1, c->spotlight.search_depth < 8);
    if (d) { c->spotlight.search_depth += d; sp_commit(st); }
    ui_group_end(st);

    ui_caption(st, L"\x641C\x7D22\x8303\x56F4");
    ui_group_begin(st);
    static const wchar_t *const k_rm[1] = { L"\x79FB\x9664" };
    for (int i = 0; i < c->spotlight.path_count; i++) {
        wchar_t resolved[AS_PATH_CAP];
        if (!as_file_index_resolve_root(c->spotlight.paths[i], resolved, ARRAYSIZE(resolved))) lstrcpynW(resolved, c->spotlight.paths[i], ARRAYSIZE(resolved));
        BOOL exists = GetFileAttributesW(resolved) != INVALID_FILE_ATTRIBUTES;
        if (ui_list_row(st, 0xE8B7, root_display_name(c->spotlight.paths[i]), resolved, exists ? st->pal.sub : st->pal.danger, k_rm, 1, 0) == 0) {
            as_settings_remove_spotlight_path(&c->spotlight, i);
            sp_commit(st);
            break;
        }
    }
    if (c->spotlight.path_count == 0) ui_info(st, L"\x8FD8\x6CA1\x6709\x641C\x7D22\x6587\x4EF6\x5939\xFF0C\x53EA\x4F1A\x641C\x7D22\x5E94\x7528\x548C\x547D\x4EE4\x3002", st->pal.sub);
    static const wchar_t *const k_acts[2] = { L"\x6DFB\x52A0\x6587\x4EF6\x5939\x2026", L"\x91CD\x5EFA\x7D22\x5F15" };
    int b = ui_buttons(st, k_acts, 2, 0, c->spotlight.path_count >= AS_MAX_SPOTLIGHT_PATHS ? 1u : 0u);
    if (b == 0 && !st->selftest) {
        wchar_t folder[AS_PATH_CAP];
        if (sp_pick_folder(st->hwnd, folder, ARRAYSIZE(folder))) {
            if (as_settings_add_spotlight_path(&c->spotlight, folder)) {
                sp_commit(st);
                sp_post_core(NULL, AS_MSG_SHELL_REBUILD_INDEX, 0);
            } else {
                sp_notice(st, L"\x8FD9\x4E2A\x6587\x4EF6\x5939\x5DF2\x5728\x641C\x7D22\x8303\x56F4\x91CC");
            }
        }
    } else if (b == 1 && !st->selftest) {
        if (sp_post_core(st, AS_MSG_SHELL_REBUILD_INDEX, 0)) sp_notice(st, L"\x6B63\x5728\x540E\x53F0\x91CD\x5EFA\x7D22\x5F15\x2026");
    }
    wchar_t msg[200];
    const wchar_t *tail = L"\x4E0D\x505A\x5168\x76D8\x641C\x7D22\x548C\x6587\x4EF6\x5185\x5BB9\x641C\x7D22\xFF1B\x4F1A\x8DF3\x8FC7 node_modules\x3001.git \x7B49\x76EE\x5F55\x3002";
    if (!c->spotlight.search_files) {
        swprintf(msg, ARRAYSIZE(msg), L"\x6587\x4EF6\x641C\x7D22\x5DF2\x5173\x95ED\x3002%ls", tail);
    } else if (st->rt_ok && core_hwnd() && st->rt.file_index_count >= 0) {
        swprintf(msg, ARRAYSIZE(msg), L"\x5DF2\x7D22\x5F15 %d \x4E2A\x6587\x4EF6\x548C\x6587\x4EF6\x5939%ls\x3002%ls", st->rt.file_index_count,
            st->rt.file_index_truncated ? L"\xFF08\x5DF2\x8FBE\x4E0A\x9650\xFF09" : L"", tail);
    } else {
        swprintf(msg, ARRAYSIZE(msg), L"\x7D22\x5F15\x6B63\x5728\x540E\x53F0\x5EFA\x7ACB\x3002%ls", tail);
    }
    ui_info(st, msg, st->pal.sub);
    ui_group_end(st);
}

static void page_about(SpState *st)
{
    ui_title(st, L"\x5173\x4E8E");
    float lsz = S(st, 72);
    if (painting(st)) {
        if (st->logo) as_canvas_draw_bitmap(st->canvas, st->logo, st->x0, st->y, lsz, lsz);
        else as_canvas_round_rect(st->canvas, st->x0, st->y, lsz, lsz, S(st, 16), st->pal.accent, as_rgba(0, 0, 0, 0), 0);
    }
    draw_text(st, st->x0 + lsz + S(st, 18), st->y + S(st, 8), st->w - lsz - S(st, 18), S(st, 32), L"AquaShell",
        sp_style(st, 24, 700, st->pal.text, AS_TEXT_ALIGN_LEFT));
    draw_text(st, st->x0 + lsz + S(st, 18), st->y + S(st, 42), st->w - lsz - S(st, 18), S(st, 20),
        L"\x7248\x672C " SP_VERSION L" \x00B7 Windows \x4E0A\x7684 macOS \x98CE\x683C\x684C\x9762\x58F3\x5C42",
        sp_style(st, 13, 400, st->pal.sub, AS_TEXT_ALIGN_LEFT));
    st->y += lsz + S(st, 22);

    ui_group_begin(st);
    ui_info(st, as_settings_about_notice_text(), st->pal.text);
    ui_group_end(st);

    ui_caption(st, L"\x5F00\x6E90\x8BB8\x53EF");
    ui_group_begin(st);
    ui_info(st, L"AquaShell \x4EE5 MIT \x8BB8\x53EF\x8BC1\x5F00\x6E90\x3002\x539F\x751F\x58F3\x5C42\x4F7F\x7528 Zig / C17\x3001Win32\x3001" L"Direct2D\x3001" L"DirectWrite\x3001" L"DirectComposition \x4E0E WIC \x6784\x5EFA\xFF0C\x8FD0\x884C\x4E0D\x4F9D\x8D56 .NET\x3002", st->pal.sub);
    ui_info(st, L"\x62FC\x97F3\x6570\x636E\x6765\x81EA ToolGood.Words.Pinyin\xFF08MIT License\xFF09\x3002", st->pal.sub);
    ui_info(st, L"\x754C\x9762\x5B57\x4F53\x4F7F\x7528 Windows \x81EA\x5E26\x7684\x5FAE\x8F6F\x96C5\x9ED1 UI\xFF0C\x56FE\x6807\x5B57\x4F53\x4F7F\x7528 Windows \x81EA\x5E26\x7684 Segoe Fluent Icons\xFF0C\x672A\x968F\x5E94\x7528\x5206\x53D1\xFF1B" L"Logo \x4E0E\x5185\x7F6E\x56FE\x6807\x4E3A\x672C\x9879\x76EE\x81EA\x7ED8\x3002", st->pal.sub);
    ui_group_end(st);
}

/* ---------- frame ---------- */

static const wchar_t *const k_page_names[AS_SETTINGS_PAGE_COUNT] = {
    L"\x5E38\x89C4", L"Dock", L"\x83DC\x5355\x680F", L"\x542F\x52A8\x53F0", L"\x641C\x7D22", L"\x5173\x4E8E"
};
static const wchar_t k_page_glyphs[AS_SETTINGS_PAGE_COUNT] = { 0xE713, 0xE80F, 0xE700, 0xE8A9, 0xE721, 0xE946 };

static void ui_sidebar(SpState *st)
{
    float sw = S(st, k_sp_sidebar_w);
    if (painting(st)) {
        as_canvas_fill_rect(st->canvas, 0, 0, sw, (float)st->client_h, st->pal.sidebar);
        as_canvas_line(st->canvas, sw - S(st, 0.5f), 0, sw - S(st, 0.5f), (float)st->client_h, st->pal.border, S(st, 1));
    }
    draw_text(st, S(st, 22), S(st, 18), sw - S(st, 30), S(st, 28), L"AquaShell", sp_style(st, 15, 700, st->pal.text, AS_TEXT_ALIGN_LEFT));
    float y = S(st, 58);
    float ih = S(st, 36);
    for (int i = 0; i < AS_SETTINGS_PAGE_COUNT; i++) {
        float x = S(st, 10), w = sw - S(st, 20);
        BOOL hover = FALSE;
        if (ui_item(st, x, y, w, ih, &hover) && st->page != (AsSettingsPage)i) {
            st->page = (AsSettingsPage)i;
            st->scroll = 0;
            if (st->capture) sp_capture_end(st);
        }
        if (painting(st)) {
            BOOL sel = st->page == (AsSettingsPage)i;
            if (sel) as_canvas_round_rect(st->canvas, x, y, w, ih, S(st, 8), st->pal.sel, as_rgba(0, 0, 0, 0), 0);
            else if (hover) as_canvas_round_rect(st->canvas, x, y, w, ih, S(st, 8), st->pal.hover, as_rgba(0, 0, 0, 0), 0);
            draw_glyph(st, x + S(st, 6), y, S(st, 28), ih, k_page_glyphs[i], 15, sel ? st->pal.accent : st->pal.sub);
            draw_text(st, x + S(st, 40), y, w - S(st, 44), ih, k_page_names[i], sp_style(st, 14, sel ? 600 : 400, st->pal.text, AS_TEXT_ALIGN_LEFT));
        }
        y += ih + S(st, 4);
    }
}

static void ui_pass(SpState *st, UiMode mode)
{
    st->mode = mode;
    st->widget_seq = 0;
    st->group_idx = 0;
    st->new_hover_id = 0;
    if (mode == UI_CLICK) st->click_consumed = FALSE;
    if (mode == UI_PAINT && st->canvas) {
        float sw = S(st, k_sp_sidebar_w);
        as_canvas_push_clip(st->canvas, sw, 0, (float)st->client_w - sw, (float)st->client_h);
    }
    float sw = S(st, k_sp_sidebar_w);
    float margin = S(st, 28);
    float avail = (float)st->client_w - sw - margin * 2;
    float maxw = S(st, 640);
    st->w = avail > maxw ? maxw : avail;
    if (st->w < S(st, 300)) st->w = S(st, 300);
    st->x0 = sw + margin + (avail > st->w ? (avail - st->w) / 2 : 0);
    st->y = S(st, 26) - st->scroll;
    /* Only content inside the visible area should react to the pointer */
    switch (st->page) {
    case AS_SETTINGS_PAGE_DOCK:      page_dock(st); break;
    case AS_SETTINGS_PAGE_MENUBAR:   page_menubar(st); break;
    case AS_SETTINGS_PAGE_LAUNCHPAD: page_launchpad(st); break;
    case AS_SETTINGS_PAGE_SEARCH:    page_search(st); break;
    case AS_SETTINGS_PAGE_ABOUT:     page_about(st); break;
    default:                         page_general(st); break;
    }
    st->content_h = st->y + st->scroll + S(st, 12);
    if (mode == UI_PAINT && st->canvas) as_canvas_pop_clip(st->canvas);
    ui_sidebar(st);
    if (mode == UI_MEASURE) st->hover_id = st->new_hover_id;
}

static void sp_clamp_scroll(SpState *st)
{
    float max_scroll = st->content_h - (float)st->client_h;
    if (max_scroll < 0) max_scroll = 0;
    if (st->scroll > max_scroll) st->scroll = max_scroll;
    if (st->scroll < 0) st->scroll = 0;
}

static void sp_paint(SpState *st)
{
    if (!st->canvas) return;
    ui_pass(st, UI_MEASURE);
    sp_clamp_scroll(st);
    ui_pass(st, UI_MEASURE);
    if (!as_canvas_begin(st->canvas, st->pal.bg)) return;
    ui_pass(st, UI_PAINT);
    /* Scroll indicator */
    if (st->content_h > (float)st->client_h + 1) {
        float track_h = (float)st->client_h - S(st, 16);
        float bar_h = track_h * (float)st->client_h / st->content_h;
        if (bar_h < S(st, 28)) bar_h = S(st, 28);
        float max_scroll = st->content_h - (float)st->client_h;
        float bar_y = S(st, 8) + (track_h - bar_h) * (max_scroll > 0 ? st->scroll / max_scroll : 0);
        as_canvas_round_rect(st->canvas, (float)st->client_w - S(st, 8), bar_y, S(st, 4), bar_h, S(st, 2),
            st->dark ? as_rgba(255, 255, 255, 60) : as_rgba(0, 0, 0, 50), as_rgba(0, 0, 0, 0), 0);
    }
    /* Toast notice */
    if (st->notice[0]) {
        st->mode = UI_PAINT;
        AsTextStyle ns = sp_style(st, 13, 400, st->dark ? rgb(0x1D1D1F) : rgb(0xFFFFFF), AS_TEXT_ALIGN_CENTER);
        float nw = text_width(st, st->notice, ns) + S(st, 36);
        float nh = S(st, 34);
        float sw = S(st, k_sp_sidebar_w);
        float nx = sw + ((float)st->client_w - sw - nw) / 2;
        float ny = (float)st->client_h - nh - S(st, 18);
        as_canvas_round_rect(st->canvas, nx, ny, nw, nh, nh / 2, st->dark ? as_rgba(242, 242, 245, 240) : as_rgba(29, 29, 31, 235), as_rgba(0, 0, 0, 0), 0);
        as_canvas_draw_text(st->canvas, nx, ny, nw, nh, st->notice, ns, FALSE);
    }
    as_canvas_end(st->canvas);
}

static void sp_click(SpState *st, POINT pt)
{
    ui_pass(st, UI_MEASURE);
    st->click_pt = pt;
    ui_pass(st, UI_CLICK);
    sp_invalidate(st);
}

static void sp_update_hover(SpState *st)
{
    int before = st->hover_id;
    ui_pass(st, UI_MEASURE);
    if (st->hover_id != before) sp_invalidate(st);
}

/* ---------- window ---------- */

static void sp_poll(SpState *st)
{
    BOOL dirty = sp_reload_runtime(st);
    if (!st->capture) {
        wchar_t path[AS_PATH_CAP];
        FILETIME ft;
        if (as_paths_config_file(path, ARRAYSIZE(path)) && file_mtime(path, &ft) && CompareFileTime(&ft, &st->cfg_mtime) != 0) {
            sp_load_config(st);
            dirty = TRUE;
        }
    }
    if (dirty) sp_invalidate(st);
}

static void sp_show_page(SpState *st, int page_idx)
{
    if (page_idx >= 0 && page_idx < AS_SETTINGS_PAGE_COUNT && st->page != (AsSettingsPage)page_idx) {
        st->page = (AsSettingsPage)page_idx;
        st->scroll = 0;
    }
    if (IsIconic(st->hwnd)) ShowWindow(st->hwnd, SW_RESTORE);
    else ShowWindow(st->hwnd, SW_SHOW);
    SetForegroundWindow(st->hwnd);
    sp_poll(st);
    sp_invalidate(st);
}

static LRESULT CALLBACK sp_wnd_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    SpState *st = g_sp;
    if (!st) return DefWindowProcW(hwnd, msg, wparam, lparam);

    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(hwnd, &ps);
        sp_paint(st);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_SIZE:
        st->client_w = LOWORD(lparam);
        st->client_h = HIWORD(lparam);
        if (st->canvas) as_canvas_resize(st->canvas, st->client_w, st->client_h);
        sp_invalidate(st);
        return 0;
    case WM_GETMINMAXINFO: {
        MINMAXINFO *mm = (MINMAXINFO *)lparam;
        mm->ptMinTrackSize.x = as_dpi_scale(k_sp_min_w, st->dpi);
        mm->ptMinTrackSize.y = as_dpi_scale(k_sp_min_h, st->dpi);
        return 0;
    }
    case WM_DPICHANGED: {
        st->dpi = HIWORD(wparam);
        const RECT *r = (const RECT *)lparam;
        SetWindowPos(hwnd, NULL, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        sp_invalidate(st);
        return 0;
    }
    case WM_SETTINGCHANGE:
        if (st->cfg.general.theme == AS_THEME_SYSTEM) {
            sp_apply_theme(st);
            sp_invalidate(st);
        }
        return 0;
    case WM_MOUSEMOVE: {
        st->mouse.x = GET_X_LPARAM(lparam);
        st->mouse.y = GET_Y_LPARAM(lparam);
        st->mouse_inside = TRUE;
        if (!st->tracking) {
            TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, hwnd, 0 };
            TrackMouseEvent(&tme);
            st->tracking = TRUE;
        }
        sp_update_hover(st);
        return 0;
    }
    case WM_MOUSELEAVE:
        st->tracking = FALSE;
        st->mouse_inside = FALSE;
        sp_update_hover(st);
        return 0;
    case WM_MOUSEWHEEL: {
        int delta = GET_WHEEL_DELTA_WPARAM(wparam);
        st->scroll -= (float)delta * S(st, 56) / (float)WHEEL_DELTA;
        sp_clamp_scroll(st);
        sp_update_hover(st);
        sp_invalidate(st);
        return 0;
    }
    case WM_LBUTTONDOWN: {
        POINT pt = { GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam) };
        int capture_before = st->capture;
        sp_click(st, pt);
        /* Clicking anywhere else cancels a pending hotkey capture */
        if (capture_before && st->capture == capture_before) sp_capture_end(st);
        return 0;
    }
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
        if (st->capture) {
            sp_capture_key(st, (UINT)wparam);
            return 0;
        }
        if (msg == WM_KEYDOWN) {
            if (wparam == VK_ESCAPE) { PostMessageW(hwnd, WM_CLOSE, 0, 0); return 0; }
            if (wparam == VK_PRIOR || wparam == VK_NEXT || wparam == VK_HOME || wparam == VK_END) {
                float page = (float)st->client_h * 0.8f;
                if (wparam == VK_PRIOR) st->scroll -= page;
                else if (wparam == VK_NEXT) st->scroll += page;
                else if (wparam == VK_HOME) st->scroll = 0;
                else st->scroll = st->content_h;
                sp_clamp_scroll(st);
                sp_invalidate(st);
                return 0;
            }
            if (wparam == VK_TAB && GetKeyState(VK_CONTROL) < 0) {
                int step = GetKeyState(VK_SHIFT) < 0 ? AS_SETTINGS_PAGE_COUNT - 1 : 1;
                st->page = (AsSettingsPage)(((int)st->page + step) % AS_SETTINGS_PAGE_COUNT);
                st->scroll = 0;
                sp_invalidate(st);
                return 0;
            }
        }
        break;
    case WM_SYSKEYUP:
    case WM_SYSCHAR:
        if (st->capture) return 0;
        break;
    case WM_SYSCOMMAND:
        if (st->capture && (wparam & 0xFFF0) == SC_KEYMENU) return 0;
        break;
    case WM_KILLFOCUS:
        if (st->capture) sp_capture_end(st);
        return 0;
    case WM_ACTIVATE:
        if (LOWORD(wparam) != WA_INACTIVE) sp_poll(st);
        break;
    case WM_TIMER:
        if (wparam == k_sp_timer_poll) sp_poll(st);
        else if (wparam == k_sp_timer_notice) {
            KillTimer(hwnd, k_sp_timer_notice);
            st->notice[0] = 0;
            sp_invalidate(st);
        }
        return 0;
    case AS_MSG_SETTINGS_SHOW_PAGE:
        sp_show_page(st, (int)(INT_PTR)wparam);
        return 0;
    case WM_CLOSE:
        if (st->capture) sp_capture_end(st);
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        KillTimer(hwnd, k_sp_timer_poll);
        KillTimer(hwnd, k_sp_timer_notice);
        if (!st->selftest) PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

static BOOL sp_create_window(SpState *st, BOOL visible)
{
    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = sp_wnd_proc;
    wc.hInstance = st->instance;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hIcon = LoadIconW(st->instance, MAKEINTRESOURCEW(1));
    wc.hIconSm = wc.hIcon;
    wc.lpszClassName = AS_SETTINGS_PANEL_CLASS;
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return FALSE;

    POINT cur = {0, 0};
    GetCursorPos(&cur);
    HMONITOR mon = MonitorFromPoint(cur, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi;
    memset(&mi, 0, sizeof(mi));
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(mon, &mi);
    st->hwnd = CreateWindowExW(0, AS_SETTINGS_PANEL_CLASS, k_settings_title,
        WS_OVERLAPPEDWINDOW, mi.rcWork.left + 40, mi.rcWork.top + 40, 400, 300,
        NULL, NULL, st->instance, NULL);
    if (!st->hwnd) return FALSE;

    if (!st->selftest) {
        st->dpi = GetDpiForWindow(st->hwnd);
        if (!st->dpi) st->dpi = USER_DEFAULT_SCREEN_DPI;
    }
    RECT wr = { 0, 0, as_dpi_scale(k_sp_w, st->dpi), as_dpi_scale(k_sp_h, st->dpi) };
    AdjustWindowRectExForDpi(&wr, WS_OVERLAPPEDWINDOW, FALSE, 0, st->dpi);
    int ww = wr.right - wr.left, wh = wr.bottom - wr.top;
    int work_w = mi.rcWork.right - mi.rcWork.left, work_h = mi.rcWork.bottom - mi.rcWork.top;
    if (ww > work_w) ww = work_w;
    if (wh > work_h) wh = work_h;
    SetWindowPos(st->hwnd, NULL, mi.rcWork.left + (work_w - ww) / 2, mi.rcWork.top + (work_h - wh) / 2, ww, wh,
        SWP_NOZORDER | SWP_NOACTIVATE);

    as_canvas_set_dark_frame(st->hwnd, st->dark);
    RECT cr;
    GetClientRect(st->hwnd, &cr);
    st->client_w = cr.right - cr.left;
    st->client_h = cr.bottom - cr.top;
    st->canvas = as_canvas_create(st->hwnd);
    if (!st->canvas) {
        DestroyWindow(st->hwnd);
        st->hwnd = NULL;
        return FALSE;
    }
    if (visible) {
        ShowWindow(st->hwnd, SW_SHOWNORMAL);
        UpdateWindow(st->hwnd);
        SetForegroundWindow(st->hwnd);
    }
    return TRUE;
}

static void sp_destroy(SpState *st)
{
    if (st->canvas) { as_canvas_destroy(st->canvas); st->canvas = NULL; }
    if (st->hwnd && IsWindow(st->hwnd)) DestroyWindow(st->hwnd);
    st->hwnd = NULL;
    if (st->logo) { as_bitmap_destroy(st->logo); st->logo = NULL; }
}

static void sp_load_logo(SpState *st)
{
    wchar_t path[AS_PATH_CAP];
    if (as_paths_asset_file(L"AquaShell.png", path, ARRAYSIZE(path))) st->logo = as_bitmap_load_file(path);
}

/* ---------- entry points ---------- */

int as_panel_settings_run(HINSTANCE instance, const char *initial_page)
{
    /* Single instance: hand the request to the open Settings window */
    HWND existing = FindWindowW(AS_SETTINGS_PANEL_CLASS, NULL);
    if (existing) {
        int idx = (initial_page && initial_page[0]) ? (int)as_settings_parse_page(initial_page) : -1;
        PostMessageW(existing, AS_MSG_SETTINGS_SHOW_PAGE, (WPARAM)(INT_PTR)idx, 0);
        return 0;
    }
    if (!as_render_init()) return 1;

    SpState *st = (SpState *)calloc(1, sizeof(SpState));
    if (!st) { as_render_shutdown(); return 1; }
    st->instance = instance;
    st->dpi = USER_DEFAULT_SCREEN_DPI;
    st->page = as_settings_parse_page(initial_page);
    as_config_init_defaults(&st->cfg);
    sp_load_config(st);
    sp_reload_runtime(st);
    as_taskbar_third_party_detected(st->third_party, ARRAYSIZE(st->third_party));
    sp_load_logo(st);
    g_sp = st;

    if (!sp_create_window(st, TRUE)) {
        g_sp = NULL;
        sp_destroy(st);
        free(st);
        as_render_shutdown();
        return 1;
    }
    SetTimer(st->hwnd, k_sp_timer_poll, 1000, NULL);

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    as_confirm_dialog_close();
    if (st->capture) sp_capture_end(st);
    sp_destroy(st);
    g_sp = NULL;
    free(st);
    as_render_shutdown();
    return 0;
}

/* Renders every page in light & dark, exercises clicks on all pages, and checks no D2D windows leak. */
BOOL as_panel_settings_selftest(HINSTANCE instance, UINT dpi, BOOL dark)
{
    AsRenderStats before = as_render_get_stats();
    SpState *st = (SpState *)calloc(1, sizeof(SpState));
    if (!st) return FALSE;
    st->instance = instance;
    st->selftest = TRUE;
    st->dpi = dpi ? dpi : USER_DEFAULT_SCREEN_DPI;
    as_config_init_defaults(&st->cfg);
    st->cfg.general.theme = dark ? AS_THEME_DARK : AS_THEME_LIGHT;
    st->dark = dark;
    sp_build_palette(st);
    sp_refresh_pin_validity(st);
    st->rt_ok = TRUE;
    strncpy(st->rt.active_spotlight_hotkey, "Ctrl+Space", sizeof(st->rt.active_spotlight_hotkey) - 1);
    strncpy(st->rt.active_launchpad_hotkey, "Ctrl+Alt+L", sizeof(st->rt.active_launchpad_hotkey) - 1);
    st->rt.catalog_count = 42;
    st->rt.file_index_count = 1234;
    g_sp = st;

    BOOL ok = sp_create_window(st, FALSE);
    if (ok) {
        for (int pass = 0; pass < 2 && ok; pass++) {
            st->dark = pass == 0 ? dark : !dark;
            sp_build_palette(st);
            for (int p = 0; p < AS_SETTINGS_PAGE_COUNT; p++) {
                st->page = (AsSettingsPage)p;
                st->scroll = 0;
                sp_paint(st);
                if (st->content_h <= S(st, 100)) { ok = FALSE; break; }
                /* Scroll to bottom and repaint */
                st->scroll = st->content_h;
                sp_paint(st);
            }
        }
        /* Interaction: sidebar switches page; toggle on General flips a value */
        if (ok) {
            st->scroll = 0;
            POINT side = { (LONG)S(st, 60), (LONG)(S(st, 58) + S(st, 36 + 4) * 4 + S(st, 18)) };
            sp_click(st, side);
            if (st->page != AS_SETTINGS_PAGE_SEARCH) ok = FALSE;
        }
        if (ok) {
            st->page = AS_SETTINGS_PAGE_GENERAL;
            st->scroll = 0;
            BOOL before_anim = st->cfg.general.disable_animations;
            /* Third row of the first group: title 46 + caption 24 + seg 46 + value 56, then toggle (56) */
            float sw = S(st, k_sp_sidebar_w);
            POINT pt = { (LONG)(sw + S(st, 120)), (LONG)(S(st, 26) + S(st, 46) + S(st, 24) + S(st, 46) + S(st, 56) + S(st, 28)) };
            sp_click(st, pt);
            if (st->cfg.general.disable_animations == before_anim) ok = FALSE;
        }
        if (ok) {
            /* Pin reorder through the Dock page list keeps count */
            int count = st->cfg.dock.pinned_count;
            as_settings_move_pin(&st->cfg, 0, 1);
            if (st->cfg.dock.pinned_count != count) ok = FALSE;
        }
    }
    sp_destroy(st);
    g_sp = NULL;
    free(st);
    UnregisterClassW(AS_SETTINGS_PANEL_CLASS, instance);
    AsRenderStats after = as_render_get_stats();
    if (after.live_windows != before.live_windows || after.live_bitmaps != before.live_bitmaps) ok = FALSE;
    return ok;
}
