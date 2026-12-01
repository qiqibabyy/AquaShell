#include "sp_color_picker.h"
#include "sp_widgets.h"
#include "../ui/surface_style.h"
#include <stdio.h>
#include <string.h>
#include <wchar.h>

/* Popover geometry, in dp from the popover origin */
#define PK_W 248.0f
#define PK_PAD 12.0f
#define PK_SV_H 150.0f
#define PK_HUE_H 12.0f
#define PK_FIELD_H 28.0f

typedef struct {
    float sv_x, sv_y, sv_w, sv_h;
    float hue_x, hue_y, hue_w, hue_h;
    float sw_x, field_x, field_y, field_w;
    float hint_y;
    float recent_y;
    float h;
} PkLayout;

static PkLayout pk_layout(const SpState *st)
{
    const SpPicker *p = &st->picker;
    PkLayout L;
    float pad = S(st, PK_PAD);
    L.sv_x = p->x + pad;
    L.sv_y = p->y + pad;
    L.sv_w = p->w - pad * 2;
    L.sv_h = S(st, PK_SV_H);
    L.hue_x = L.sv_x;
    L.hue_y = L.sv_y + L.sv_h + S(st, 12);
    L.hue_w = L.sv_w;
    L.hue_h = S(st, PK_HUE_H);
    L.field_y = L.hue_y + L.hue_h + S(st, 12);
    L.sw_x = L.sv_x;
    L.field_x = L.sv_x + S(st, PK_FIELD_H) + S(st, 8);
    L.field_w = S(st, 112);
    L.hint_y = L.field_y + S(st, PK_FIELD_H) + S(st, 4);
    L.recent_y = L.hint_y + S(st, 20);
    L.h = L.recent_y + S(st, 18) + S(st, 24) + pad - p->y;
    return L;
}

static void pk_set_hex_from_color(SpPicker *p)
{
    swprintf(p->hex, ARRAYSIZE(p->hex), L"#%02X%02X%02X", p->color.r, p->color.g, p->color.b);
    p->hex_invalid = FALSE;
}

static void pk_set_color_from_hsv(SpPicker *p)
{
    uint8_t r, g, b;
    as_sp_hsv_to_rgb(p->hue, p->sat, p->val, &r, &g, &b);
    p->color = as_rgba(r, g, b, 255);
    pk_set_hex_from_color(p);
    p->result = SP_PICK_LIVE;
}

static void pk_set_color(SpPicker *p, AsColor c)
{
    c.a = 255;
    p->color = c;
    as_sp_rgb_to_hsv(c.r, c.g, c.b, &p->hue, &p->sat, &p->val);
    pk_set_hex_from_color(p);
    p->result = SP_PICK_LIVE;
}

static void pk_place(SpState *st)
{
    SpPicker *p = &st->picker;
    p->w = S(st, PK_W);
    p->x = p->ax - p->w / 2;
    p->y = p->ay;
    PkLayout L = pk_layout(st);
    p->h = L.h;
    float margin = S(st, 8);
    if (p->x + p->w > (float)st->client_w - margin) p->x = (float)st->client_w - margin - p->w;
    if (p->x < margin) p->x = margin;
    if (p->y + p->h > (float)st->client_h - margin) p->y = p->ay - S(st, 40) - p->h;
    if (p->y < margin) p->y = margin;
}

void sp_picker_open(SpState *st, int owner, int prev_sel, AsColor initial, float anchor_x, float anchor_y)
{
    SpPicker *p = &st->picker;
    memset(p, 0, sizeof(*p));
    p->open = TRUE;
    p->owner = owner;
    p->prev_sel = prev_sel;
    initial.a = 255;
    p->original = initial;
    pk_set_color(p, initial);
    p->result = SP_PICK_NONE;
    p->ax = anchor_x;
    p->ay = anchor_y;
    pk_place(st);
    sp_invalidate(st);
}

static void pk_push_recent(SpState *st, AsColor c)
{
    char hex[24];
    snprintf(hex, sizeof(hex), "#%02X%02X%02X", c.r, c.g, c.b);
    AsAppearanceConfig *a = &st->cfg.appearance;
    a->recent_color_count = as_sp_recent_colors_push(a->recent_colors, a->recent_color_count, 8, hex);
}

void sp_picker_close(SpState *st, BOOL confirm)
{
    SpPicker *p = &st->picker;
    if (!p->open) return;
    p->open = FALSE;
    p->drag = 0;
    p->hex_focus = FALSE;
    if (confirm) {
        p->result = SP_PICK_CONFIRM;
        pk_push_recent(st, p->color);
    } else {
        p->color = p->original;
        p->result = SP_PICK_CANCEL;
    }
    sp_invalidate(st);
}

int sp_picker_take(SpState *st, int owner, AsColor *out_color, int *out_prev_sel)
{
    SpPicker *p = &st->picker;
    if (p->owner != owner || p->result == SP_PICK_NONE) return SP_PICK_NONE;
    int r = p->result;
    p->result = SP_PICK_NONE;
    if (out_color) *out_color = p->color;
    if (out_prev_sel) *out_prev_sel = p->prev_sel;
    return r;
}

BOOL sp_picker_submit_hex(SpState *st, const wchar_t *text)
{
    SpPicker *p = &st->picker;
    uint8_t r, g, b;
    if (!as_sp_parse_hex_w(text, &r, &g, &b)) {
        p->hex_invalid = TRUE;
        sp_invalidate(st);
        return FALSE;
    }
    pk_set_color(p, as_rgba(r, g, b, 255));
    sp_invalidate(st);
    return TRUE;
}

static AsColor pk_recent_color(const SpState *st, int i, BOOL *ok)
{
    AsColor c = SP_NONE;
    *ok = i < st->cfg.appearance.recent_color_count &&
          as_surface_parse_hex_color(st->cfg.appearance.recent_colors[i], &c);
    c.a = 255;
    return c;
}

void sp_picker_paint(SpState *st)
{
    SpPicker *p = &st->picker;
    if (!p->open || !st->canvas) return;
    st->mode = UI_PAINT;
    pk_place(st);
    PkLayout L = pk_layout(st);
    sp_draw_shadow(st, p->x, p->y, p->w, p->h, S(st, 12), S(st, 10));
    as_canvas_round_rect(st->canvas, p->x, p->y, p->w, p->h, S(st, 12), st->pal.popover, st->pal.border, S(st, 1));

    /* saturation (left to right) and value (top to bottom) over the pure hue */
    uint8_t hr, hg, hb;
    as_sp_hsv_to_rgb(p->hue, 1.0f, 1.0f, &hr, &hg, &hb);
    float rad = S(st, 6);
    as_canvas_round_rect(st->canvas, L.sv_x, L.sv_y, L.sv_w, L.sv_h, rad, as_rgba(hr, hg, hb, 255), SP_NONE, 0);
    AsColor sat[2] = { as_rgba(255, 255, 255, 255), as_rgba(255, 255, 255, 0) };
    as_canvas_gradient_round_rect(st->canvas, L.sv_x, L.sv_y, L.sv_w, L.sv_h, rad, sat, NULL, 2, L.sv_x, 0, L.sv_x + L.sv_w, 0);
    AsColor val[2] = { as_rgba(0, 0, 0, 0), as_rgba(0, 0, 0, 255) };
    as_canvas_gradient_round_rect(st->canvas, L.sv_x, L.sv_y, L.sv_w, L.sv_h, rad, val, NULL, 2, 0, L.sv_y, 0, L.sv_y + L.sv_h);
    as_canvas_round_rect(st->canvas, L.sv_x, L.sv_y, L.sv_w, L.sv_h, rad, SP_NONE, as_rgba(0, 0, 0, 30), S(st, 1));
    float cx = L.sv_x + p->sat * L.sv_w, cy = L.sv_y + (1.0f - p->val) * L.sv_h;
    float cr = S(st, 7);
    as_canvas_round_rect(st->canvas, cx - cr, cy - cr, cr * 2, cr * 2, cr, p->color, rgb(0xFFFFFF), S(st, 2));
    as_canvas_round_rect(st->canvas, cx - cr - S(st, 1), cy - cr - S(st, 1), cr * 2 + S(st, 2), cr * 2 + S(st, 2), cr + S(st, 1),
        SP_NONE, as_rgba(0, 0, 0, 60), S(st, 1));

    static const uint32_t k_hue[7] = { 0xFF0000, 0xFFFF00, 0x00FF00, 0x00FFFF, 0x0000FF, 0xFF00FF, 0xFF0000 };
    AsColor hue[7];
    for (int i = 0; i < 7; i++) hue[i] = rgb(k_hue[i]);
    as_canvas_gradient_round_rect(st->canvas, L.hue_x, L.hue_y, L.hue_w, L.hue_h, L.hue_h / 2, hue, NULL, 7,
        L.hue_x, 0, L.hue_x + L.hue_w, 0);
    float hx = L.hue_x + p->hue / 360.0f * L.hue_w;
    float kw = S(st, 8);
    as_canvas_round_rect(st->canvas, hx - kw / 2, L.hue_y - S(st, 3), kw, L.hue_h + S(st, 6), kw / 2, rgb(0xFFFFFF), as_rgba(0, 0, 0, 70), S(st, 1));

    float fh = S(st, PK_FIELD_H);
    as_canvas_round_rect(st->canvas, L.sw_x, L.field_y, fh, fh, S(st, 6), p->color, as_rgba(0, 0, 0, 30), S(st, 1));
    AsColor field_border = p->hex_invalid ? st->pal.danger : (p->hex_focus ? st->pal.accent : st->pal.border);
    as_canvas_round_rect(st->canvas, L.field_x, L.field_y, L.field_w, fh, S(st, 6), st->pal.field, field_border,
        S(st, (p->hex_invalid || p->hex_focus) ? 2.0f : 1.0f));
    AsTextStyle fs = sp_style(st, 13, 400, st->pal.text, AS_TEXT_ALIGN_LEFT);
    fs.font_family = L"Consolas";
    if (p->hex_focus && p->hex_fresh && p->hex[0]) {
        as_canvas_fill_rect(st->canvas, L.field_x + S(st, 7), L.field_y + S(st, 6), text_width(st, p->hex, fs) + S(st, 2),
            fh - S(st, 12), sp_alpha(st->pal.accent, 0.30f));
    }
    as_canvas_draw_text(st->canvas, L.field_x + S(st, 8), L.field_y, L.field_w - S(st, 12), fh, p->hex, fs, FALSE);
    if (p->hex_focus) {
        float tw = text_width(st, p->hex, fs);
        float caret_x = L.field_x + S(st, 8) + tw + S(st, 1);
        as_canvas_line(st->canvas, caret_x, L.field_y + S(st, 6), caret_x, L.field_y + fh - S(st, 6), st->pal.text, S(st, 1));
    }
    if (p->hex_invalid) {
        as_canvas_draw_text(st->canvas, L.sv_x, L.hint_y, L.sv_w, S(st, 18), L"\x683C\x5F0F\x5E94\x4E3A #RRGGBB\xFF0C\x989C\x8272\x672A\x6539\x53D8",
            sp_style(st, 11.5f, 400, st->pal.danger, AS_TEXT_ALIGN_LEFT), FALSE);
    }
    as_canvas_draw_text(st->canvas, L.sv_x, L.recent_y, L.sv_w, S(st, 16), L"\x6700\x8FD1\x4F7F\x7528",
        sp_style(st, 11.5f, 600, st->pal.sub, AS_TEXT_ALIGN_LEFT), FALSE);
    float d = S(st, 20), gap = (L.sv_w - d * 8) / 7.0f;
    for (int i = 0; i < 8; i++) {
        BOOL ok = FALSE;
        AsColor c = pk_recent_color(st, i, &ok);
        float x = L.sv_x + (float)i * (d + gap), y = L.recent_y + S(st, 18);
        if (ok) {
            as_canvas_fill_ellipse(st->canvas, x + d / 2, y + d / 2, d / 2, d / 2, c);
            as_canvas_round_rect(st->canvas, x, y, d, d, d / 2, SP_NONE, as_rgba(0, 0, 0, 30), S(st, 0.75f));
        } else {
            as_canvas_round_rect(st->canvas, x, y, d, d, d / 2, SP_NONE, sp_alpha(st->pal.sub, 0.35f), S(st, 1));
        }
    }
}

static void pk_drag_to(SpState *st, POINT pt)
{
    SpPicker *p = &st->picker;
    PkLayout L = pk_layout(st);
    if (p->drag == 1) {
        float s = ((float)pt.x - L.sv_x) / L.sv_w;
        float v = 1.0f - ((float)pt.y - L.sv_y) / L.sv_h;
        p->sat = s < 0 ? 0 : (s > 1 ? 1 : s);
        p->val = v < 0 ? 0 : (v > 1 ? 1 : v);
        pk_set_color_from_hsv(p);
    } else if (p->drag == 2) {
        float h = ((float)pt.x - L.hue_x) / L.hue_w * 360.0f;
        p->hue = h < 0 ? 0 : (h > 359.9f ? 359.9f : h);
        pk_set_color_from_hsv(p);
    }
    sp_invalidate(st);
}

BOOL sp_picker_mouse_down(SpState *st, POINT pt)
{
    SpPicker *p = &st->picker;
    if (!p->open) return FALSE;
    if (!pt_in(pt, p->x, p->y, p->w, p->h)) {
        sp_picker_close(st, TRUE);
        return TRUE;
    }
    PkLayout L = pk_layout(st);
    BOOL was_focus = p->hex_focus;
    p->hex_focus = FALSE;
    if (pt_in(pt, L.sv_x - S(st, 4), L.sv_y - S(st, 4), L.sv_w + S(st, 8), L.sv_h + S(st, 8))) {
        p->drag = 1;
        pk_drag_to(st, pt);
    } else if (pt_in(pt, L.hue_x - S(st, 4), L.hue_y - S(st, 6), L.hue_w + S(st, 8), L.hue_h + S(st, 12))) {
        p->drag = 2;
        pk_drag_to(st, pt);
    } else if (pt_in(pt, L.field_x, L.field_y, L.field_w, S(st, PK_FIELD_H))) {
        p->hex_focus = TRUE;
        p->hex_fresh = !was_focus;
    } else {
        float d = S(st, 20), gap = (L.sv_w - d * 8) / 7.0f;
        for (int i = 0; i < 8; i++) {
            float x = L.sv_x + (float)i * (d + gap), y = L.recent_y + S(st, 18);
            BOOL ok = FALSE;
            AsColor c = pk_recent_color(st, i, &ok);
            if (ok && pt_in(pt, x, y, d, d)) {
                pk_set_color(p, c);
                break;
            }
        }
    }
    if (was_focus && !p->hex_focus) sp_picker_submit_hex(st, p->hex);
    sp_invalidate(st);
    return TRUE;
}

void sp_picker_mouse_move(SpState *st, POINT pt)
{
    if (st->picker.open && st->picker.drag) pk_drag_to(st, pt);
}

void sp_picker_mouse_up(SpState *st)
{
    st->picker.drag = 0;
}

BOOL sp_picker_key(SpState *st, UINT vk)
{
    SpPicker *p = &st->picker;
    if (!p->open) return FALSE;
    if (vk == VK_ESCAPE) {
        sp_picker_close(st, FALSE);
    } else if (vk == VK_RETURN) {
        if (p->hex_focus) {
            if (sp_picker_submit_hex(st, p->hex)) p->hex_focus = FALSE;
        } else {
            sp_picker_close(st, TRUE);
        }
    } else if (vk == VK_TAB) {
        if (p->hex_focus) sp_picker_submit_hex(st, p->hex);
        p->hex_focus = !p->hex_focus;
        p->hex_fresh = p->hex_focus;
    } else if (p->hex_focus && vk == VK_BACK) {
        size_t n = wcslen(p->hex);
        if (p->hex_fresh) p->hex[0] = 0;
        else if (n > 0) p->hex[n - 1] = 0;
        p->hex_fresh = FALSE;
        p->hex_invalid = FALSE;
    } else if (!p->hex_focus && (vk == VK_LEFT || vk == VK_RIGHT)) {
        p->hue += vk == VK_LEFT ? -2.0f : 2.0f;
        if (p->hue < 0) p->hue += 360.0f;
        if (p->hue >= 360.0f) p->hue -= 360.0f;
        pk_set_color_from_hsv(p);
    }
    sp_invalidate(st);
    return TRUE;
}

BOOL sp_picker_char(SpState *st, wchar_t ch)
{
    SpPicker *p = &st->picker;
    if (!p->open || !p->hex_focus) return p->open;
    BOOL hex = (ch >= L'0' && ch <= L'9') || (ch >= L'a' && ch <= L'f') || (ch >= L'A' && ch <= L'F') || ch == L'#';
    BOOL printable = ch >= 0x20 && ch != 0x7F;
    if (printable && p->hex_fresh) {
        p->hex[0] = 0;
        p->hex_invalid = FALSE;
    }
    if (printable) p->hex_fresh = FALSE;
    size_t n = wcslen(p->hex);
    if (printable && n + 1 < ARRAYSIZE(p->hex)) {
        if (!hex) p->hex_invalid = TRUE;
        p->hex[n] = (ch >= L'a' && ch <= L'f') ? (wchar_t)(ch - 32) : ch;
        p->hex[n + 1] = 0;
        sp_invalidate(st);
    }
    return TRUE;
}
