#include "sp_widgets.h"
#include "sp_color_picker.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

/* Animation keys: widget ids own 8 channels each; lists and reveals live in their own ranges. */
static int akey(int id, int channel) { return id * 8 + channel; }
static int list_akey(int key, int index) { return 1000000 + key * 1000 + index; }
static int reveal_akey(int key) { return 2000000 + key; }

/* ---------- colour & text ---------- */

AsColor sp_alpha(AsColor c, float k)
{
    if (k < 0.0f) k = 0.0f;
    if (k > 1.0f) k = 1.0f;
    c.a = (uint8_t)((float)c.a * k + 0.5f);
    return c;
}

AsColor sp_mix(AsColor a, AsColor b, float t)
{
    if (t < 0.0f) t = 0.0f;
    if (t > 1.0f) t = 1.0f;
    AsColor c;
    c.r = (uint8_t)((float)a.r + ((float)b.r - (float)a.r) * t + 0.5f);
    c.g = (uint8_t)((float)a.g + ((float)b.g - (float)a.g) * t + 0.5f);
    c.b = (uint8_t)((float)a.b + ((float)b.b - (float)a.b) * t + 0.5f);
    c.a = (uint8_t)((float)a.a + ((float)b.a - (float)a.a) * t + 0.5f);
    return c;
}

AsColor sp_swatch_color(int index, BOOL dark)
{
    static const uint32_t k_light[8] = { 0xFF3B30, 0xFF9500, 0xFFCC00, 0x34C759, 0x30B0C7, 0x007AFF, 0xAF52DE, 0x8E8E93 };
    static const uint32_t k_dark[8] = { 0xFF453A, 0xFF9F0A, 0xFFD60A, 0x30D158, 0x40C8E0, 0x0A84FF, 0xBF5AF2, 0x98989D };
    if (index < 0 || index > 7) index = 5;
    return rgb(dark ? k_dark[index] : k_light[index]);
}

AsTextStyle sp_style(const SpState *st, float size, int weight, AsColor color, AsTextAlign align)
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

float text_width(const SpState *st, const wchar_t *text, AsTextStyle style)
{
    SIZE sz = {0, 0};
    (void)st;
    if (!text || !text[0]) return 0.0f;
    if (!as_visual_measure_text(text, style, 4000.0f, 400.0f, &sz)) return (float)wcslen(text) * style.font_size_px;
    return (float)sz.cx;
}

float wrapped_height(const SpState *st, const wchar_t *text, AsTextStyle style, float max_w)
{
    SIZE sz = {0, 0};
    if (!text || !text[0]) return 0.0f;
    if (!as_visual_measure_wrapped_text(text, style, max_w, 4000.0f, &sz)) return S(st, 20);
    return (float)sz.cy;
}

void draw_text(SpState *st, float x, float y, float w, float h, const wchar_t *text, AsTextStyle style)
{
    if (painting(st)) as_canvas_draw_text(st->canvas, x, y, w, h, text, style, FALSE);
}

void draw_glyph(SpState *st, float x, float y, float w, float h, wchar_t glyph, float size, AsColor color)
{
    if (!painting(st)) return;
    wchar_t g[2] = { glyph, 0 };
    AsTextStyle s = sp_style(st, size, 400, color, AS_TEXT_ALIGN_CENTER);
    s.font_family = SP_ICON_FONT;
    s.ellipsis = FALSE;
    as_canvas_draw_text(st->canvas, x, y, w, h, g, s, FALSE);
}

/* Soft drop shadow from stacked translucent rounded rects (the canvas has no blur primitive). */
void sp_draw_shadow(SpState *st, float x, float y, float w, float h, float radius, float spread)
{
    if (!painting(st)) return;
    int steps = 4;
    AsColor base = st->pal.shadow;
    for (int i = steps; i >= 1; i--) {
        float g = spread * (float)i / (float)steps;
        float k = 1.0f - (float)(i - 1) / (float)steps;
        as_canvas_round_rect(st->canvas, x - g, y - g + spread * 0.35f, w + g * 2, h + g * 2, radius + g,
            sp_alpha(base, k * 0.35f), SP_NONE, 0);
    }
}

/* ---------- interaction core ---------- */

static BOOL in_band(const SpState *st, float y)
{
    return !st->in_content || (y >= st->clip_top && y < st->clip_bottom);
}

BOOL ui_item(SpState *st, float x, float y, float w, float h, BOOL *hover)
{
    int id = ++st->widget_seq;
    st->last_id = id;
    st->focus_count = id;
    BOOL overlay = st->picker.open || st->dropdown.open;
    BOOL in = !overlay && st->mouse_inside && st->capture == 0 && st->drag.id == 0 &&
              pt_in(st->mouse, x, y, w, h) && in_band(st, (float)st->mouse.y);
    if (in) st->new_hover_id = id;
    if (hover) *hover = in && st->hover_id == id;
    if (id == st->focus_id && (st->mode == UI_PAINT || st->mode == UI_MEASURE)) {
        st->focus_rc[0] = x; st->focus_rc[1] = y; st->focus_rc[2] = w; st->focus_rc[3] = h;
        st->focus_rc[4] = S(st, 6);
        st->focus_rc_valid = TRUE;
        st->focus_in_content = st->in_content;
    }
    if (st->mode == UI_CLICK && !st->click_consumed && !overlay && pt_in(st->click_pt, x, y, w, h) &&
        in_band(st, (float)st->click_pt.y)) {
        st->click_consumed = TRUE;
        st->focus_id = id;
        return TRUE;
    }
    if (st->mode == UI_KEY && !st->key_consumed && id == st->focus_id &&
        (st->key_vk == VK_SPACE || st->key_vk == VK_RETURN)) {
        st->key_consumed = TRUE;
        return TRUE;
    }
    return FALSE;
}

void ui_focus_shape(SpState *st, float x, float y, float w, float h, float radius)
{
    if (st->last_id != st->focus_id || (st->mode != UI_PAINT && st->mode != UI_MEASURE)) return;
    st->focus_rc[0] = x; st->focus_rc[1] = y; st->focus_rc[2] = w; st->focus_rc[3] = h;
    st->focus_rc[4] = radius;
}

float ui_hover_t(SpState *st, int id, BOOL hover)
{
    return sp_anim_track(&st->anim, akey(id, 0), hover ? 1.0f : 0.0f, 0.08f, SP_EASE_OUT);
}

void sp_mark(SpState *st, const wchar_t *label, int id, float x, float y, float w, float h)
{
    if ((!st->selftest && !st->search_mark) || st->mode != UI_MEASURE ||
        !label || st->mark_count >= k_sp_max_marks) return;
    SpMark *m = &st->marks[st->mark_count++];
    m->label = label;
    m->id = id;
    m->x = x; m->y = y; m->w = w; m->h = h;
}

const SpMark *sp_find_mark(const SpState *st, const wchar_t *label)
{
    for (int i = 0; i < st->mark_count; i++) {
        if (st->marks[i].label && wcscmp(st->marks[i].label, label) == 0) return &st->marks[i];
    }
    return NULL;
}

/* ---------- layout ---------- */

void ui_title(SpState *st, const wchar_t *title)
{
    st->page_title = title;
}

void ui_caption(SpState *st, const wchar_t *text)
{
    draw_text(st, st->x0 + S(st, 4), st->y, st->w, S(st, 20), text, sp_style(st, 13, 600, st->pal.sub, AS_TEXT_ALIGN_LEFT));
    st->y += S(st, 26);
}

void ui_group_begin(SpState *st)
{
    st->group_top = st->y;
    st->row_in_group = 0;
    if (painting(st) && st->group_idx < k_sp_max_groups) {
        float h = st->group_h[st->group_idx];
        if (h > 0.0f) as_canvas_round_rect(st->canvas, st->x0, st->y, st->w, h, S(st, 12), st->pal.card, st->pal.border, S(st, 1));
    }
}

void ui_group_end(SpState *st)
{
    if (st->group_idx < k_sp_max_groups) {
        if (st->mode == UI_MEASURE) st->group_h[st->group_idx] = st->y - st->group_top;
        st->group_idx++;
    }
    st->y += S(st, 20);
}

float ui_row(SpState *st, float h)
{
    float top = st->y;
    if (st->row_in_group > 0 && painting(st)) {
        as_canvas_line(st->canvas, st->x0 + S(st, 14), top, st->x0 + st->w - S(st, 14), top, st->pal.separator, S(st, 1));
    }
    st->row_in_group++;
    st->y += h;
    return top;
}

void ui_label(SpState *st, float top, float h, const wchar_t *label, const wchar_t *sub, AsColor sub_color, float right_w)
{
    float lx = st->x0 + S(st, 14);
    float lw = st->w - S(st, 28) - right_w;
    if (lw < S(st, 60)) lw = S(st, 60);
    if (sub && sub[0]) {
        draw_text(st, lx, top + h / 2 - S(st, 19), lw, S(st, 20), label, sp_style(st, 13.5f, 400, st->pal.text, AS_TEXT_ALIGN_LEFT));
        draw_text(st, lx, top + h / 2 + S(st, 1), lw, S(st, 18), sub, sp_style(st, 12, 400, sub_color, AS_TEXT_ALIGN_LEFT));
    } else {
        draw_text(st, lx, top, lw, h, label, sp_style(st, 13.5f, 400, st->pal.text, AS_TEXT_ALIGN_LEFT));
    }
}

float row_h(const SpState *st, const wchar_t *sub) { return S(st, (sub && sub[0]) ? 58 : 44); }

static void row_hover(SpState *st, float top, float h, float t)
{
    if (!painting(st) || t <= 0.0f) return;
    as_canvas_round_rect(st->canvas, st->x0 + S(st, 4), top + S(st, 3), st->w - S(st, 8), h - S(st, 6), S(st, 8),
        sp_alpha(st->pal.hover, t), SP_NONE, 0);
}

BOOL ui_reveal_begin(SpState *st, int key, BOOL shown, SpReveal *r)
{
    memset(r, 0, sizeof(*r));
    if (key < 0 || key >= k_sp_max_reveals) key = 0;
    r->key = key;
    r->t = sp_anim_track(&st->anim, reveal_akey(key), shown ? 1.0f : 0.0f, 0.16f, SP_EASE_OUT);
    r->y0 = st->y;
    r->saved_clip_bottom = st->clip_bottom;
    if (r->t <= 0.001f) return FALSE;
    if (r->t < 0.999f) {
        float vis = st->reveal_h[key] * r->t;
        if (st->clip_bottom > r->y0 + vis) st->clip_bottom = r->y0 + vis;
        if (painting(st)) as_canvas_push_clip(st->canvas, st->x0, r->y0, st->w, vis);
        r->clipped = TRUE;
    }
    return TRUE;
}

void ui_reveal_end(SpState *st, SpReveal *r)
{
    float natural = st->y - r->y0;
    if (st->mode == UI_MEASURE) st->reveal_h[r->key] = natural;
    if (r->clipped && painting(st)) as_canvas_pop_clip(st->canvas);
    st->clip_bottom = r->saved_clip_bottom;
    st->y = r->y0 + natural * (r->t > 1.0f ? 1.0f : r->t);
}

/* ---------- basic controls ---------- */

BOOL ui_toggle(SpState *st, const wchar_t *label, const wchar_t *sub, BOOL *value)
{
    float h = row_h(st, sub);
    float top = ui_row(st, h);
    BOOL hover = FALSE;
    BOOL clicked = ui_item(st, st->x0, top, st->w, h, &hover);
    int id = st->last_id;
    ui_focus_shape(st, st->x0 + S(st, 3), top + S(st, 2), st->w - S(st, 6), h - S(st, 4), S(st, 9));
    sp_mark(st, label, id, st->x0, top, st->w, h);
    if (clicked) *value = !*value;
    float t = sp_anim_track(&st->anim, akey(id, 1), *value ? 1.0f : 0.0f, 0.16f, SP_EASE_SPRING);
    float ht = ui_hover_t(st, id, hover);
    float sw = S(st, 40), sh = S(st, 24);
    float sx = st->x0 + st->w - S(st, 14) - sw, sy = top + (h - sh) / 2;
    if (painting(st)) {
        row_hover(st, top, h, ht * 0.6f);
        ui_label(st, top, h, label, sub, st->pal.sub, sw + S(st, 16));
        as_canvas_round_rect(st->canvas, sx, sy, sw, sh, sh / 2, sp_mix(st->pal.track, st->pal.accent, t), SP_NONE, 0);
        float r = sh / 2 - S(st, 2);
        float kx = sx + sh / 2 + t * (sw - sh);
        as_canvas_fill_ellipse(st->canvas, kx, sy + sh / 2 + S(st, 0.75f), r + S(st, 0.5f), r + S(st, 0.5f), as_rgba(0, 0, 0, 40));
        as_canvas_fill_ellipse(st->canvas, kx, sy + sh / 2, r, r, st->pal.knob);
    }
    return clicked;
}

BOOL ui_segmented(SpState *st, const wchar_t *label, const wchar_t *sub, const wchar_t *const *opts, int n, int *cur)
{
    float h = row_h(st, sub);
    float top = ui_row(st, h);
    AsTextStyle ts = sp_style(st, 13, 400, st->pal.text, AS_TEXT_ALIGN_CENTER);
    float widths[8];
    float total = 0;
    if (n > 8) n = 8;
    for (int i = 0; i < n; i++) {
        widths[i] = text_width(st, opts[i], ts) + S(st, 24);
        total += widths[i];
    }
    float bh = S(st, 28);
    float bx = st->x0 + st->w - S(st, 14) - total - S(st, 4);
    float by = top + (h - bh) / 2;
    BOOL changed = FALSE;
    BOOL hovers[8] = { FALSE };
    int first_id = st->widget_seq + 1;
    float x = bx + S(st, 2);
    float sel_x = 0, sel_w = 0;
    for (int i = 0; i < n; i++) {
        if (ui_item(st, x, by, widths[i], bh, &hovers[i]) && *cur != i) {
            *cur = i;
            changed = TRUE;
        }
        ui_focus_shape(st, x, by + S(st, 1), widths[i], bh - S(st, 2), S(st, 6));
        x += widths[i];
    }
    if (st->mode == UI_KEY && !st->key_consumed && st->focus_id >= first_id && st->focus_id < first_id + n &&
        (st->key_vk == VK_LEFT || st->key_vk == VK_RIGHT)) {
        int next = *cur + (st->key_vk == VK_LEFT ? -1 : 1);
        if (next >= 0 && next < n) {
            *cur = next;
            st->focus_id = first_id + next;
            changed = TRUE;
        }
        st->key_consumed = TRUE;
    }
    sp_mark(st, label, first_id, bx, by, total + S(st, 4), bh);
    x = bx + S(st, 2);
    for (int i = 0; i < n; i++) {
        if (i == *cur) { sel_x = x - bx; sel_w = widths[i]; }
        x += widths[i];
    }
    float ax = sp_anim_track(&st->anim, akey(first_id, 2), sel_x, 0.16f, SP_EASE_SPRING);
    float aw = sp_anim_track(&st->anim, akey(first_id, 3), sel_w, 0.16f, SP_EASE_SPRING);
    if (painting(st)) {
        ui_label(st, top, h, label, sub, st->pal.sub, total + S(st, 20));
        as_canvas_round_rect(st->canvas, bx, by, total + S(st, 4), bh, S(st, 7), st->pal.btn, SP_NONE, 0);
        x = bx + S(st, 2);
        for (int i = 0; i < n; i++) {
            if (hovers[i] && i != *cur) {
                as_canvas_round_rect(st->canvas, x, by + S(st, 2), widths[i], bh - S(st, 4), S(st, 6), st->pal.hover, SP_NONE, 0);
            }
            x += widths[i];
        }
        if (aw > 0.0f) {
            as_canvas_round_rect(st->canvas, bx + ax, by + S(st, 2), aw, bh - S(st, 4), S(st, 6), st->pal.accent, SP_NONE, 0);
        }
        x = bx + S(st, 2);
        for (int i = 0; i < n; i++) {
            AsTextStyle s2 = ts;
            BOOL selected = (*cur == i);
            s2.color = selected ? st->pal.accent_text : st->pal.text;
            s2.font_weight = selected ? 600 : 400;
            draw_text(st, x, by, widths[i], bh, opts[i], s2);
            x += widths[i];
        }
    }
    return changed;
}

int ui_stepper(SpState *st, const wchar_t *label, const wchar_t *sub, const wchar_t *value_text, BOOL can_dec, BOOL can_inc)
{
    float h = row_h(st, sub);
    float top = ui_row(st, h);
    float bw = S(st, 30), bh = S(st, 28), vw = S(st, 72);
    float right = st->x0 + st->w - S(st, 14);
    float by = top + (h - bh) / 2;
    float inc_x = right - bw, val_x = inc_x - vw, dec_x = val_x - bw;
    int result = 0;
    BOOL hd = FALSE, hi = FALSE;
    if (ui_item(st, dec_x, by, bw, bh, &hd) && can_dec) result = -1;
    if (ui_item(st, inc_x, by, bw, bh, &hi) && can_inc) result = 1;
    sp_mark(st, label, st->last_id, dec_x, by, inc_x + bw - dec_x, bh);
    if (painting(st)) {
        ui_label(st, top, h, label, sub, st->pal.sub, bw * 2 + vw + S(st, 16));
        as_canvas_round_rect(st->canvas, dec_x, by, bw, bh, S(st, 7), hd && can_dec ? st->pal.btn_hover : st->pal.btn, SP_NONE, 0);
        as_canvas_round_rect(st->canvas, inc_x, by, bw, bh, S(st, 7), hi && can_inc ? st->pal.btn_hover : st->pal.btn, SP_NONE, 0);
        AsTextStyle bs = sp_style(st, 16, 600, can_dec ? st->pal.text : st->pal.sub, AS_TEXT_ALIGN_CENTER);
        draw_text(st, dec_x, by, bw, bh, L"\x2212", bs);
        bs.color = can_inc ? st->pal.text : st->pal.sub;
        draw_text(st, inc_x, by, bw, bh, L"+", bs);
        draw_text(st, val_x, by, vw, bh, value_text, sp_style(st, 13.5f, 600, st->pal.text, AS_TEXT_ALIGN_CENTER));
    }
    return result;
}

void ui_value(SpState *st, const wchar_t *label, const wchar_t *sub, const wchar_t *value)
{
    float h = row_h(st, sub);
    float top = ui_row(st, h);
    AsTextStyle vs = sp_style(st, 13.5f, 400, st->pal.sub, AS_TEXT_ALIGN_RIGHT);
    float vw = text_width(st, value, vs) + S(st, 4);
    ui_label(st, top, h, label, sub, st->pal.sub, vw + S(st, 12));
    draw_text(st, st->x0 + st->w - S(st, 14) - vw, top, vw, h, value, vs);
}

void ui_info(SpState *st, const wchar_t *text, AsColor color)
{
    AsTextStyle s = sp_style(st, 12.5f, 400, color, AS_TEXT_ALIGN_LEFT);
    s.ellipsis = FALSE;
    float tw = st->w - S(st, 28);
    float th = wrapped_height(st, text, s, tw);
    float h = th + S(st, 24);
    float top = ui_row(st, h);
    if (painting(st)) as_canvas_draw_text(st->canvas, st->x0 + S(st, 14), top + S(st, 12), tw, th + S(st, 4), text, s, TRUE);
}

int ui_buttons(SpState *st, const wchar_t *const *labels, int n, unsigned danger_mask, unsigned disabled_mask)
{
    float bh = S(st, 28);
    AsTextStyle ts = sp_style(st, 13, 400, st->pal.text, AS_TEXT_ALIGN_CENTER);
    float left = st->x0 + S(st, 14);
    float limit = st->x0 + st->w - S(st, 14);
    float x = left;
    int lines = 1;
    for (int i = 0; i < n; i++) {
        float bw = text_width(st, labels[i], ts) + S(st, 28);
        if (x + bw > limit && x > left) { lines++; x = left; }
        x += bw + S(st, 8);
    }
    float h = S(st, 12) * 2 + bh * (float)lines + S(st, 8) * (float)(lines - 1);
    float top = ui_row(st, h);
    int clicked = -1;
    x = left;
    float y = top + S(st, 12);
    for (int i = 0; i < n; i++) {
        float bw = text_width(st, labels[i], ts) + S(st, 28);
        if (x + bw > limit && x > left) { x = left; y += bh + S(st, 8); }
        BOOL disabled = (disabled_mask >> i) & 1u;
        BOOL danger = (danger_mask >> i) & 1u;
        BOOL hover = FALSE;
        if (ui_item(st, x, y, bw, bh, &hover) && !disabled) clicked = i;
        sp_mark(st, labels[i], st->last_id, x, y, bw, bh);
        if (painting(st)) {
            as_canvas_round_rect(st->canvas, x, y, bw, bh, S(st, 7), (hover && !disabled) ? st->pal.btn_hover : st->pal.btn, st->pal.border, S(st, 1));
            AsTextStyle s2 = ts;
            s2.color = disabled ? st->pal.sub : ((danger && hover) ? st->pal.danger : st->pal.text);
            draw_text(st, x, y, bw, bh, labels[i], s2);
        }
        x += bw + S(st, 8);
    }
    return clicked;
}

static int text_button_row(SpState *st, wchar_t glyph, AsColor glyph_color, const wchar_t *title, AsColor title_color,
    const wchar_t *sub, AsColor sub_color, const wchar_t *const *btns, int n, unsigned disabled_mask, int danger_index)
{
    float h = S(st, 56);
    float top = ui_row(st, h);
    AsTextStyle bs = sp_style(st, 12.5f, 400, st->pal.accent, AS_TEXT_ALIGN_CENTER);
    float bh = S(st, 26);
    float widths[6];
    float total = 0;
    if (n > 6) n = 6;
    for (int i = 0; i < n; i++) { widths[i] = text_width(st, btns[i], bs) + S(st, 18); total += widths[i] + S(st, 4); }
    float gx = st->x0 + S(st, 12);
    float tx = glyph ? gx + S(st, 38) : st->x0 + S(st, 14);
    float tw = st->x0 + st->w - S(st, 14) - total - tx - S(st, 8);
    if (glyph) {
        if (painting(st)) as_canvas_round_rect(st->canvas, gx, top + (h - S(st, 28)) / 2, S(st, 28), S(st, 28), S(st, 7), st->pal.btn, SP_NONE, 0);
        draw_glyph(st, gx, top + (h - S(st, 28)) / 2, S(st, 28), S(st, 28), glyph, 14, glyph_color);
    }
    draw_text(st, tx, top + S(st, 8), tw, S(st, 20), title, sp_style(st, 13.5f, 400, title_color, AS_TEXT_ALIGN_LEFT));
    draw_text(st, tx, top + S(st, 29), tw, S(st, 18), sub, sp_style(st, 12, 400, sub_color, AS_TEXT_ALIGN_LEFT));
    int clicked = -1;
    float x = st->x0 + st->w - S(st, 14) - total + S(st, 4);
    for (int i = 0; i < n; i++) {
        BOOL disabled = (disabled_mask >> i) & 1u;
        BOOL hover = FALSE;
        float by = top + (h - bh) / 2;
        if (ui_item(st, x, by, widths[i], bh, &hover) && !disabled) clicked = i;
        if (painting(st)) {
            if (hover && !disabled) as_canvas_round_rect(st->canvas, x, by, widths[i], bh, S(st, 6), st->pal.hover, SP_NONE, 0);
            AsTextStyle s2 = bs;
            s2.color = disabled ? st->pal.sub : ((i == danger_index && hover) ? st->pal.danger : st->pal.accent);
            draw_text(st, x, by, widths[i], bh, btns[i], s2);
        }
        x += widths[i] + S(st, 4);
    }
    return clicked;
}

int ui_list_row(SpState *st, wchar_t glyph, const wchar_t *title, const wchar_t *sub, AsColor sub_color,
    const wchar_t *const *btns, int n, unsigned disabled_mask)
{
    return text_button_row(st, glyph, st->pal.sub, title, st->pal.text, sub, sub_color, btns, n, disabled_mask, n - 1);
}

int ui_tray_row(SpState *st, wchar_t glyph, const wchar_t *title, AsColor title_color,
    const wchar_t *sub, AsColor sub_color, const wchar_t *const *btns, int n, unsigned disabled_mask)
{
    return text_button_row(st, glyph, sub_color, title, title_color, sub, sub_color, btns, n, disabled_mask, -1);
}

/* ---------- slider ---------- */

int ui_slider(SpState *st, const wchar_t *label, const wchar_t *sub, double *value, double min, double max, double step,
    SpFormatFn fmt, wchar_t lo_glyph, wchar_t hi_glyph)
{
    float h = row_h(st, sub);
    float top = ui_row(st, h);
    float vw = S(st, 54);
    float gw = S(st, 18);
    float tw = st->w * 0.40f;
    if (tw < S(st, 140)) tw = S(st, 140);
    if (tw > S(st, 260)) tw = S(st, 260);
    float right = st->x0 + st->w - S(st, 14);
    float vx = right - vw;
    float track_end = hi_glyph ? vx - S(st, 4) - gw - S(st, 4) : vx - S(st, 8);
    float hi_x = vx - S(st, 4) - gw;
    float tx = track_end - tw;
    float lo_x = tx - S(st, 4) - gw;
    float controls_left = lo_glyph ? lo_x : tx - S(st, 10);
    float kr = S(st, 10);
    float cy = top + h / 2;

    BOOL hover = FALSE;
    BOOL clicked = ui_item(st, tx - kr, top + S(st, 4), tw + kr * 2, h - S(st, 8), &hover);
    int id = st->last_id;
    sp_mark(st, label, id, tx, cy, tw, 0);
    int result = SP_SLIDE_NONE;
    double old = *value;
    if (clicked && st->mode == UI_CLICK) {
        st->drag.id = id;
        st->drag.kind = 1;
        st->drag.value0 = old;
        st->drag.moved = FALSE;
        double nv = as_sp_slider_value_at(min, max, step, tx, tw, (float)st->click_pt.x);
        if (nv != old) { *value = nv; result = SP_SLIDE_LIVE; }
    } else if (st->mode == UI_DRAG && st->drag.id == id) {
        double nv = as_sp_slider_value_at(min, max, step, tx, tw, (float)st->mouse.x);
        st->drag.moved = TRUE;
        if (nv != old) { *value = nv; result = SP_SLIDE_LIVE; }
    } else if (st->mode == UI_RELEASE && st->drag.id == id) {
        if (*value != st->drag.value0) result = SP_SLIDE_COMMIT;
    } else if (st->mode == UI_KEY && !st->key_consumed && st->focus_id == id) {
        double nv = old;
        BOOL handled = TRUE;
        switch (st->key_vk) {
        case VK_LEFT: case VK_DOWN:  nv = as_sp_slider_key_step(old, min, max, step, -1, st->key_shift); break;
        case VK_RIGHT: case VK_UP:   nv = as_sp_slider_key_step(old, min, max, step, 1, st->key_shift); break;
        case VK_NEXT:                nv = as_sp_slider_key_step(old, min, max, step, -1, TRUE); break;
        case VK_PRIOR:               nv = as_sp_slider_key_step(old, min, max, step, 1, TRUE); break;
        case VK_HOME:                nv = as_sp_slider_snap(min, min, max, step); break;
        case VK_END:                 nv = as_sp_slider_snap(max, min, max, step); break;
        default: handled = FALSE; break;
        }
        if (handled) {
            st->key_consumed = TRUE;
            if (nv != old) { *value = nv; result = SP_SLIDE_COMMIT; }
        }
    }

    float frac = as_sp_slider_fraction(*value, min, max);
    float kx = tx + frac * tw;
    ui_focus_shape(st, kx - kr - S(st, 3), cy - kr - S(st, 3), kr * 2 + S(st, 6), kr * 2 + S(st, 6), kr + S(st, 3));
    if (painting(st)) {
        ui_label(st, top, h, label, sub, st->pal.sub, right - controls_left + S(st, 12));
        if (lo_glyph) draw_glyph(st, lo_x, top, gw, h, lo_glyph, 10, st->pal.sub);
        if (hi_glyph) draw_glyph(st, hi_x, top, gw, h, hi_glyph, 15, st->pal.sub);
        as_canvas_round_rect(st->canvas, tx, cy - S(st, 2), tw, S(st, 4), S(st, 2), st->pal.track, SP_NONE, 0);
        if (frac > 0.0f) as_canvas_round_rect(st->canvas, tx, cy - S(st, 2), frac * tw, S(st, 4), S(st, 2), st->pal.accent, SP_NONE, 0);
        BOOL active = hover || st->drag.id == id;
        as_canvas_fill_ellipse(st->canvas, kx, cy + S(st, 1), kr + S(st, 1.5f), kr + S(st, 1.5f), as_rgba(0, 0, 0, active ? 34 : 24));
        as_canvas_round_rect(st->canvas, kx - kr, cy - kr, kr * 2, kr * 2, kr, st->pal.knob, as_rgba(0, 0, 0, 30), S(st, 0.75f));
        wchar_t vt[32] = {0};
        if (fmt) fmt(*value, vt, ARRAYSIZE(vt));
        else swprintf(vt, ARRAYSIZE(vt), L"%g", *value);
        draw_text(st, vx, top, vw, h, vt, sp_style(st, 13, 400, st->pal.sub, AS_TEXT_ALIGN_RIGHT));
        if (st->drag.id == id) {
            AsTextStyle bs = sp_style(st, 12, 600, st->dark ? rgb(0x1D1D1F) : rgb(0xFFFFFF), AS_TEXT_ALIGN_CENTER);
            float bw = text_width(st, vt, bs) + S(st, 18);
            float bh = S(st, 24);
            float bx = kx - bw / 2, byy = cy - kr - S(st, 6) - bh;
            as_canvas_round_rect(st->canvas, bx, byy, bw, bh, bh / 2, st->dark ? as_rgba(242, 242, 245, 245) : as_rgba(29, 29, 31, 235), SP_NONE, 0);
            as_canvas_draw_text(st->canvas, bx, byy, bw, bh, vt, bs, FALSE);
        }
    }
    return result;
}

/* ---------- swatches ---------- */

static void paint_rainbow_circle(SpState *st, float cx, float cy, float r)
{
    static const uint32_t k_hues[7] = { 0xFF3B30, 0xFFCC00, 0x34C759, 0x30B0C7, 0x007AFF, 0xAF52DE, 0xFF3B30 };
    AsColor cols[7];
    for (int i = 0; i < 7; i++) cols[i] = rgb(k_hues[i]);
    as_canvas_gradient_round_rect(st->canvas, cx - r, cy - r, r * 2, r * 2, r, cols, NULL, 7, cx - r, cy - r, cx + r, cy + r);
}

int ui_swatches(SpState *st, const wchar_t *label, const wchar_t *sub, int key, int selected, AsColor *io_custom,
    unsigned flags, BOOL *out_final)
{
    if (out_final) *out_final = FALSE;
    int result = SP_SWATCH_NONE;
    AsColor picked;
    int prev = SP_SWATCH_NONE;
    int pr = sp_picker_take(st, key, &picked, &prev);
    if (pr == SP_PICK_LIVE || pr == SP_PICK_CONFIRM) {
        if (io_custom) *io_custom = picked;
        result = SP_SWATCH_CUSTOM;
        if (out_final) *out_final = pr == SP_PICK_CONFIRM;
    } else if (pr == SP_PICK_CANCEL) {
        if (io_custom) *io_custom = picked;
        result = prev;
    }
    int shown_sel = result != SP_SWATCH_NONE ? result : selected;

    AsTextStyle ps = sp_style(st, 12, 400, st->pal.text, AS_TEXT_ALIGN_CENTER);
    const wchar_t *auto_text = L"\x81EA\x52A8";
    const wchar_t *accent_text = L"\x5F3A\x8C03\x8272";
    float d = S(st, 22), gap = S(st, 8), ph = S(st, 22);
    float auto_w = (flags & SP_SW_AUTO) ? text_width(st, auto_text, ps) + S(st, 18) : 0;
    float accent_w = (flags & SP_SW_ACCENT) ? text_width(st, accent_text, ps) + S(st, 18) : 0;
    float total = 8 * d + 7 * gap;
    if (flags & SP_SW_AUTO) total += auto_w + gap;
    if (flags & SP_SW_ACCENT) total += accent_w + gap;
    if (flags & SP_SW_CUSTOM) total += gap + S(st, 4) + d;
    AsTextStyle ls = sp_style(st, 13.5f, 400, st->pal.text, AS_TEXT_ALIGN_LEFT);
    float label_w = text_width(st, label, ls);
    if (sub && sub[0]) {
        float sw2 = text_width(st, sub, sp_style(st, 12, 400, st->pal.sub, AS_TEXT_ALIGN_LEFT));
        if (sw2 > label_w) label_w = sw2;
    }
    BOOL two_lines = label_w + S(st, 28 + 16) + total > st->w;
    float h = two_lines ? row_h(st, sub) + S(st, 30) : row_h(st, sub);
    float top = ui_row(st, h);
    float line_y = two_lines ? top + row_h(st, sub) - S(st, 6) : top + (h - d) / 2;
    float x = two_lines ? st->x0 + S(st, 14) : st->x0 + st->w - S(st, 14) - total;
    float label_h = two_lines ? row_h(st, sub) : h;
    if (painting(st)) ui_label(st, top, label_h, label, sub, st->pal.sub, two_lines ? 0 : total + S(st, 12));
    int first_id = st->widget_seq + 1;
    sp_mark(st, label, first_id, x, line_y, total, d);

    for (int slot = 0; slot < 11; slot++) {
        int code;
        float w;
        if (slot == 0) { if (!(flags & SP_SW_AUTO)) continue; code = SP_SWATCH_AUTO; w = auto_w; }
        else if (slot == 1) { if (!(flags & SP_SW_ACCENT)) continue; code = SP_SWATCH_ACCENT; w = accent_w; }
        else if (slot < 10) { code = slot - 2; w = d; }
        else { if (!(flags & SP_SW_CUSTOM)) continue; code = SP_SWATCH_CUSTOM; w = d; x += S(st, 4); }
        BOOL is_pill = slot < 2;
        float iy = is_pill ? line_y + (d - ph) / 2 : line_y;
        float ih = is_pill ? ph : d;
        BOOL hover = FALSE;
        if (ui_item(st, x, iy, w, ih, &hover)) {
            if (code == SP_SWATCH_CUSTOM) {
                AsColor start = (io_custom && io_custom->a) ? *io_custom : st->pal.accent;
                sp_picker_open(st, key, shown_sel, start, x + w / 2, iy + ih + S(st, 6));
            } else if (code != shown_sel) {
                result = code;
                shown_sel = code;
                if (out_final) *out_final = TRUE;
            }
        }
        ui_focus_shape(st, x - S(st, 3), iy - S(st, 3), w + S(st, 6), ih + S(st, 6), is_pill ? (ih + S(st, 6)) / 2 : d / 2 + S(st, 3));
        if (painting(st)) {
            BOOL sel = code == shown_sel;
            if (is_pill) {
                as_canvas_round_rect(st->canvas, x, iy, w, ih, ih / 2, sel ? st->pal.accent : (hover ? st->pal.btn_hover : st->pal.btn), SP_NONE, 0);
                AsTextStyle s2 = ps;
                s2.color = sel ? st->pal.accent_text : st->pal.text;
                draw_text(st, x, iy, w, ih, slot == 0 ? auto_text : accent_text, s2);
            } else {
                float cx = x + d / 2, cy = line_y + d / 2, r = d / 2;
                if (sel || hover) {
                    as_canvas_round_rect(st->canvas, cx - r - S(st, 3), cy - r - S(st, 3), (r + S(st, 3)) * 2, (r + S(st, 3)) * 2, r + S(st, 3),
                        SP_NONE, sel ? sp_alpha(st->pal.text, 0.45f) : sp_alpha(st->pal.text, 0.18f), S(st, 1.5f));
                }
                if (code == SP_SWATCH_CUSTOM) {
                    if (sel && io_custom && io_custom->a) as_canvas_fill_ellipse(st->canvas, cx, cy, r, r, *io_custom);
                    else paint_rainbow_circle(st, cx, cy, r);
                } else {
                    as_canvas_fill_ellipse(st->canvas, cx, cy, r, r, sp_swatch_color(code, st->dark));
                }
                as_canvas_round_rect(st->canvas, cx - r, cy - r, r * 2, r * 2, r, SP_NONE, as_rgba(0, 0, 0, 30), S(st, 0.75f));
                if (sel) as_canvas_fill_ellipse(st->canvas, cx, cy, r * 0.32f, r * 0.32f, rgb(0xFFFFFF));
            }
        }
        x += w + gap;
    }
    return result;
}

/* ---------- material & preset cards ---------- */

static void paint_card_check(SpState *st, float x, float y, float w, float h)
{
    float r = S(st, 8);
    float cx = x + w - S(st, 9), cy = y + h - S(st, 9);
    as_canvas_fill_ellipse(st->canvas, cx, cy, r + S(st, 1.5f), r + S(st, 1.5f), rgb(0xFFFFFF));
    as_canvas_fill_ellipse(st->canvas, cx, cy, r, r, st->pal.accent);
    draw_glyph(st, cx - r, cy - r, r * 2, r * 2, 0xE73E, 9, st->pal.accent_text);
}

int ui_material_cards(SpState *st, const wchar_t *const *labels, int n, int selected, SpCardPaintFn paint, void *ctx)
{
    float cw = S(st, 96), ch = S(st, 64), lh = S(st, 20), gap = S(st, 14);
    float inner = st->w - S(st, 28);
    int per = (int)((inner + gap) / (cw + gap));
    if (per < 1) per = 1;
    if (per > n) per = n;
    int lines = n > 0 ? (n + per - 1) / per : 0;
    float h = S(st, 16) + (float)lines * (ch + S(st, 6) + lh) + (float)(lines > 0 ? lines - 1 : 0) * S(st, 10) + S(st, 10);
    float top = ui_row(st, h);
    int clicked = -1;
    for (int i = 0; i < n; i++) {
        int line = i / per, col = i % per;
        float x = st->x0 + S(st, 14) + (float)col * (cw + gap);
        float y = top + S(st, 16) + (float)line * (ch + S(st, 6) + lh + S(st, 10));
        BOOL hover = FALSE;
        if (ui_item(st, x, y, cw, ch + S(st, 6) + lh, &hover)) clicked = i;
        ui_focus_shape(st, x - S(st, 4), y - S(st, 4), cw + S(st, 8), ch + S(st, 8), S(st, 13));
        sp_mark(st, labels[i], st->last_id, x, y, cw, ch);
        if (painting(st)) {
            BOOL sel = i == selected;
            if (paint) paint(st, i, x, y, cw, ch, ctx);
            else as_canvas_round_rect(st->canvas, x, y, cw, ch, S(st, 10), st->pal.btn, SP_NONE, 0);
            as_canvas_round_rect(st->canvas, x, y, cw, ch, S(st, 10), SP_NONE, hover ? sp_alpha(st->pal.text, 0.25f) : st->pal.border, S(st, 1));
            if (sel) {
                as_canvas_round_rect(st->canvas, x - S(st, 3), y - S(st, 3), cw + S(st, 6), ch + S(st, 6), S(st, 13), SP_NONE, st->pal.accent, S(st, 2));
                paint_card_check(st, x, y, cw, ch);
            }
            AsTextStyle ls = sp_style(st, 12, sel ? 600 : 400, sel ? st->pal.text : st->pal.sub, AS_TEXT_ALIGN_CENTER);
            draw_text(st, x - S(st, 6), y + ch + S(st, 6), cw + S(st, 12), lh, labels[i], ls);
        }
    }
    return clicked;
}

int ui_preset_cards(SpState *st, int key, const wchar_t *const *names, int n, int selected, SpCardPaintFn paint, void *ctx,
    const wchar_t *add_label)
{
    if (key < 0 || key >= k_sp_max_lists) key = 0;
    float cw = S(st, 128), ch = S(st, 80), lh = S(st, 20), gap = S(st, 12);
    float h = S(st, 14) + ch + S(st, 6) + lh + S(st, 12);
    float top = ui_row(st, h);
    float vx = st->x0 + S(st, 14), vw = st->w - S(st, 28);
    int total_n = n + (add_label ? 1 : 0);
    float total = (float)total_n * (cw + gap) - gap;
    float max_scroll = total > vw ? total - vw : 0;
    st->hscroll_max[key] = max_scroll;
    if (st->hscroll[key] > max_scroll) st->hscroll[key] = max_scroll;
    if (st->hscroll[key] < 0) st->hscroll[key] = 0;
    st->hscroll_rc[key][0] = vx; st->hscroll_rc[key][1] = top; st->hscroll_rc[key][2] = vw; st->hscroll_rc[key][3] = h;
    float sx = sp_anim_track(&st->anim, list_akey(key, 999), st->hscroll[key], 0.16f, SP_EASE_OUT);
    float cy = top + S(st, 14);
    /* The chevrons are drawn over the cards, so their hit targets need first
       refusal in the click pass. Keep both IDs stable as the scroll changes. */
    float r = S(st, 13);
    float bx[2] = {vx - S(st, 4), vx + vw - r * 2 + S(st, 4)};
    float by = cy + ch / 2 - r;
    BOOL can_scroll[2] = {st->hscroll[key] > 0.5f, st->hscroll[key] < max_scroll - 0.5f};
    BOOL arrow_hover[2] = {FALSE, FALSE};
    if (max_scroll > 0) {
        for (int side = 0; side < 2; side++) {
            BOOL pressed = ui_item(st, bx[side], by, r * 2, r * 2, &arrow_hover[side]);
            ui_focus_shape(st, bx[side], by, r * 2, r * 2, r);
            if (pressed && can_scroll[side]) {
                float delta = (side == 0 ? -1.0f : 1.0f) * (cw + gap) * 2;
                st->hscroll[key] = fmaxf(0.0f, fminf(max_scroll, st->hscroll[key] + delta));
            }
        }
    }
    int clicked = -1;
    if (painting(st)) as_canvas_push_clip(st->canvas, vx - S(st, 4), top, vw + S(st, 8), h);
    for (int i = 0; i < total_n; i++) {
        float x = vx + (float)i * (cw + gap) - sx;
        float hx = x < vx ? vx : x;
        float hr = x + cw > vx + vw ? vx + vw : x + cw;
        BOOL hover = FALSE;
        BOOL hit = ui_item(st, hx, cy, hr > hx ? hr - hx : 0, ch + S(st, 6) + lh, &hover);
        ui_focus_shape(st, x - S(st, 4), cy - S(st, 4), cw + S(st, 8), ch + S(st, 8), S(st, 13));
        if (hit) {
            clicked = i;
            if (x < vx) st->hscroll[key] -= vx - x;
            else if (x + cw > vx + vw) st->hscroll[key] += x + cw - (vx + vw);
        }
        if (st->last_id == st->focus_id && st->focus_visible && st->mode == UI_MEASURE) {
            if (x < vx) st->hscroll[key] -= vx - x;
            else if (x + cw > vx + vw) st->hscroll[key] += x + cw - (vx + vw);
        }
        BOOL is_add = i == n;
        if (is_add) sp_mark(st, add_label, st->last_id, x, cy, cw, ch);
        if (!painting(st) || x + cw < vx - S(st, 8) || x > vx + vw + S(st, 8)) continue;
        if (is_add) {
            as_canvas_round_rect(st->canvas, x, cy, cw, ch, S(st, 10), hover ? st->pal.btn_hover : sp_alpha(st->pal.btn, 0.6f),
                sp_alpha(st->pal.text, 0.18f), S(st, 1));
            draw_glyph(st, x, cy, cw, ch, 0xE710, 18, st->pal.sub);
            draw_text(st, x - S(st, 6), cy + ch + S(st, 6), cw + S(st, 12), lh, add_label, sp_style(st, 12, 400, st->pal.sub, AS_TEXT_ALIGN_CENTER));
            continue;
        }
        BOOL sel = i == selected;
        if (paint) paint(st, i, x, cy, cw, ch, ctx);
        else as_canvas_round_rect(st->canvas, x, cy, cw, ch, S(st, 10), st->pal.btn, SP_NONE, 0);
        as_canvas_round_rect(st->canvas, x, cy, cw, ch, S(st, 10), SP_NONE, hover ? sp_alpha(st->pal.text, 0.25f) : st->pal.border, S(st, 1));
        if (sel) {
            as_canvas_round_rect(st->canvas, x - S(st, 3), cy - S(st, 3), cw + S(st, 6), ch + S(st, 6), S(st, 13), SP_NONE, st->pal.accent, S(st, 2));
            paint_card_check(st, x, cy, cw, ch);
        }
        draw_text(st, x - S(st, 6), cy + ch + S(st, 6), cw + S(st, 12), lh, names[i],
            sp_style(st, 12, sel ? 600 : 400, sel ? st->pal.text : st->pal.sub, AS_TEXT_ALIGN_CENTER));
    }
    if (painting(st)) as_canvas_pop_clip(st->canvas);
    if (painting(st) && max_scroll > 0) {
        for (int side = 0; side < 2; side++) {
            BOOL enabled = can_scroll[side];
            if (enabled) sp_draw_shadow(st, bx[side], by, r * 2, r * 2, r, S(st, 3));
            AsColor bg = enabled && arrow_hover[side] ? st->pal.btn_hover : st->pal.popover;
            AsColor fg = enabled ? st->pal.sub : sp_alpha(st->pal.sub, 0.45f);
            as_canvas_round_rect(st->canvas, bx[side], by, r * 2, r * 2, r, bg, st->pal.border, S(st, 1));
            draw_glyph(st, bx[side], by, r * 2, r * 2, side == 0 ? 0xE76B : 0xE76C, 10, fg);
        }
    }
    return clicked;
}

BOOL sp_hscroll_wheel(SpState *st, POINT pt, float delta_px)
{
    for (int k = 0; k < k_sp_max_lists; k++) {
        if (st->hscroll_max[k] <= 0) continue;
        const float *rc = st->hscroll_rc[k];
        if (!pt_in(pt, rc[0], rc[1], rc[2], rc[3])) continue;
        st->hscroll[k] += delta_px;
        if (st->hscroll[k] < 0) st->hscroll[k] = 0;
        if (st->hscroll[k] > st->hscroll_max[k]) st->hscroll[k] = st->hscroll_max[k];
        return TRUE;
    }
    return FALSE;
}

/* ---------- popup button & dropdown ---------- */

static void dropdown_open(SpState *st, int owner, const wchar_t *const *items, int n, int cur, float bx, float by, float bw, float bh)
{
    SpDropdown *d = &st->dropdown;
    memset(d, 0, sizeof(*d));
    if (n > 12) n = 12;
    d->open = TRUE;
    d->owner = owner;
    d->count = n;
    d->current = cur;
    d->hover = cur;
    d->result = -1;
    for (int i = 0; i < n; i++) lstrcpynW(d->items[i], items[i], ARRAYSIZE(d->items[i]));
    d->item_h = S(st, 28);
    float h = d->item_h * (float)n + S(st, 10);
    d->w = bw < S(st, 140) ? S(st, 140) : bw;
    d->x = bx + bw - d->w;
    d->y = by + bh + S(st, 4);
    if (d->y + h > (float)st->client_h - S(st, 8)) d->y = by - h - S(st, 4);
    if (d->y < S(st, 8)) d->y = S(st, 8);
    sp_invalidate(st);
}

BOOL ui_popup(SpState *st, const wchar_t *label, const wchar_t *sub, const wchar_t *const *items, int n, int *cur)
{
    float h = row_h(st, sub);
    float top = ui_row(st, h);
    AsTextStyle ts = sp_style(st, 13, 400, st->pal.text, AS_TEXT_ALIGN_LEFT);
    float maxw = 0;
    for (int i = 0; i < n; i++) {
        float tw = text_width(st, items[i], ts);
        if (tw > maxw) maxw = tw;
    }
    float bw = maxw + S(st, 42), bh = S(st, 28);
    float bx = st->x0 + st->w - S(st, 14) - bw, by = top + (h - bh) / 2;
    BOOL hover = FALSE;
    BOOL clicked = ui_item(st, bx, by, bw, bh, &hover);
    int id = st->last_id;
    ui_focus_shape(st, bx - S(st, 2), by - S(st, 2), bw + S(st, 4), bh + S(st, 4), S(st, 8));
    sp_mark(st, label, id, bx, by, bw, bh);
    BOOL changed = FALSE;
    if (clicked && !st->dropdown.open) dropdown_open(st, id, items, n, *cur, bx, by, bw, bh);
    if (!st->dropdown.open && st->dropdown.owner == id && st->dropdown.result >= 0) {
        if (st->dropdown.result != *cur && st->dropdown.result < n) {
            *cur = st->dropdown.result;
            changed = TRUE;
        }
        st->dropdown.result = -1;
        st->dropdown.owner = 0;
    }
    if (painting(st)) {
        ui_label(st, top, h, label, sub, st->pal.sub, bw + S(st, 12));
        BOOL open = st->dropdown.open && st->dropdown.owner == id;
        as_canvas_round_rect(st->canvas, bx, by, bw, bh, S(st, 7), (hover || open) ? st->pal.btn_hover : st->pal.btn, st->pal.border, S(st, 1));
        const wchar_t *cur_text = (*cur >= 0 && *cur < n) ? items[*cur] : L"";
        draw_text(st, bx + S(st, 10), by, bw - S(st, 34), bh, cur_text, ts);
        draw_glyph(st, bx + bw - S(st, 26), by, S(st, 20), bh, 0xE70D, 9, st->pal.sub);
    }
    return changed;
}

void sp_dropdown_paint(SpState *st)
{
    SpDropdown *d = &st->dropdown;
    if (!d->open || !st->canvas) return;
    st->mode = UI_PAINT;
    float h = d->item_h * (float)d->count + S(st, 10);
    sp_draw_shadow(st, d->x, d->y, d->w, h, S(st, 10), S(st, 8));
    as_canvas_round_rect(st->canvas, d->x, d->y, d->w, h, S(st, 10), st->pal.popover, st->pal.border, S(st, 1));
    for (int i = 0; i < d->count; i++) {
        float iy = d->y + S(st, 5) + d->item_h * (float)i;
        BOOL hl = i == d->hover;
        if (hl) as_canvas_round_rect(st->canvas, d->x + S(st, 5), iy, d->w - S(st, 10), d->item_h, S(st, 6), st->pal.accent, SP_NONE, 0);
        AsColor fg = hl ? st->pal.accent_text : st->pal.text;
        if (i == d->current) draw_glyph(st, d->x + S(st, 8), iy, S(st, 18), d->item_h, 0xE73E, 10, fg);
        draw_text(st, d->x + S(st, 30), iy, d->w - S(st, 40), d->item_h, d->items[i], sp_style(st, 13, 400, fg, AS_TEXT_ALIGN_LEFT));
    }
}

static int dropdown_hit(const SpState *st, POINT pt)
{
    const SpDropdown *d = &st->dropdown;
    for (int i = 0; i < d->count; i++) {
        float iy = d->y + S(st, 5) + d->item_h * (float)i;
        if (pt_in(pt, d->x, iy, d->w, d->item_h)) return i;
    }
    return -1;
}

BOOL sp_dropdown_mouse_down(SpState *st, POINT pt)
{
    SpDropdown *d = &st->dropdown;
    if (!d->open) return FALSE;
    int hit = dropdown_hit(st, pt);
    d->result = hit;
    d->open = FALSE;
    sp_invalidate(st);
    return TRUE;
}

void sp_dropdown_mouse_move(SpState *st, POINT pt)
{
    SpDropdown *d = &st->dropdown;
    if (!d->open) return;
    int hit = dropdown_hit(st, pt);
    if (hit >= 0 && hit != d->hover) {
        d->hover = hit;
        sp_invalidate(st);
    }
}

BOOL sp_dropdown_key(SpState *st, UINT vk)
{
    SpDropdown *d = &st->dropdown;
    if (!d->open) return FALSE;
    if (vk == VK_UP && d->hover > 0) d->hover--;
    else if (vk == VK_DOWN && d->hover < d->count - 1) d->hover++;
    else if (vk == VK_RETURN || vk == VK_SPACE) { d->result = d->hover; d->open = FALSE; }
    else if (vk == VK_ESCAPE) { d->result = -1; d->open = FALSE; }
    sp_invalidate(st);
    return TRUE;
}

/* ---------- info bar ---------- */

BOOL ui_infobar(SpState *st, int kind, const wchar_t *text, const wchar_t *link)
{
    AsColor tint = kind == SP_INFO_ERROR ? st->pal.danger : (kind == SP_INFO_WARN ? st->pal.warn : st->pal.accent);
    wchar_t glyph = kind == SP_INFO_ERROR ? 0xEA39 : (kind == SP_INFO_WARN ? 0xE7BA : 0xE946);
    AsTextStyle ts = sp_style(st, 12.5f, 400, st->pal.text, AS_TEXT_ALIGN_LEFT);
    ts.ellipsis = FALSE;
    AsTextStyle ls = sp_style(st, 12.5f, 600, tint, AS_TEXT_ALIGN_RIGHT);
    float link_w = link ? text_width(st, link, ls) + S(st, 12) : 0;
    float tx = st->x0 + S(st, 40);
    float tw = st->w - S(st, 40) - S(st, 14) - link_w;
    float th = wrapped_height(st, text, ts, tw);
    float h = th + S(st, 20);
    if (h < S(st, 40)) h = S(st, 40);
    float top = st->y;
    BOOL clicked = FALSE;
    if (link) {
        BOOL hover = FALSE;
        float lx = st->x0 + st->w - S(st, 10) - link_w;
        clicked = ui_item(st, lx, top + (h - S(st, 26)) / 2, link_w, S(st, 26), &hover);
        if (painting(st) && hover) as_canvas_round_rect(st->canvas, lx, top + (h - S(st, 26)) / 2, link_w, S(st, 26), S(st, 6), st->pal.hover, SP_NONE, 0);
        draw_text(st, lx, top, link_w - S(st, 6), h, link, ls);
    }
    if (painting(st)) {
        as_canvas_round_rect(st->canvas, st->x0, top, st->w, h, S(st, 10), sp_alpha(tint, st->dark ? 0.20f : 0.10f),
            sp_alpha(tint, st->dark ? 0.40f : 0.30f), S(st, 1));
        draw_glyph(st, st->x0 + S(st, 12), top, S(st, 20), h, glyph, 14, tint);
        as_canvas_draw_text(st->canvas, tx, top + (h - th) / 2, tw, th + S(st, 4), text, ts, TRUE);
    }
    st->y += h + S(st, 16);
    return clicked;
}

/* ---------- icon list ---------- */

void ui_list_begin(SpState *st, SpList *l, int key, int count, int split, const wchar_t *split_label)
{
    memset(l, 0, sizeof(*l));
    if (key < 0 || key >= k_sp_max_lists) key = 0;
    l->key = key;
    l->count = count;
    l->split = (split < 0 || split > count) ? count : split;
    l->split_label = split_label;
    l->top = st->y;
    l->row_h = S(st, 52);
    l->section_h = (l->split < count && split_label) ? S(st, 30) : 0;
    l->move_from = l->move_to = -1;
    l->remove = l->activate = l->switched = -1;
    if (st->list_sel[key] >= count) st->list_sel[key] = -1;
    l->selected = st->list_sel[key];
    SpDrag *dg = &st->drag;
    if (dg->kind == 2 && dg->list_key == key && dg->id != 0 && st->mode == UI_DRAG) {
        if (!dg->moved && fabsf((float)st->mouse.y - dg->start_y) > S(st, 4)) dg->moved = TRUE;
        if (dg->moved) {
            float center = (float)st->mouse.y - dg->grab_dy + l->row_h / 2;
            float base = dg->index < l->split ? l->top : l->top + l->section_h;
            dg->target = as_sp_list_drop_index(base, l->row_h, center, dg->lo, dg->hi);
        }
    }
}

static void paint_list_icon(SpState *st, float x, float y, float sz, const AsBitmap *icon, wchar_t glyph, AsColor tile, BOOL warn)
{
    if (icon) {
        as_canvas_draw_bitmap(st->canvas, icon, x, y, sz, sz);
    } else {
        BOOL colored = tile.a > 0;
        as_canvas_round_rect(st->canvas, x, y, sz, sz, S(st, 7), colored ? tile : st->pal.btn, SP_NONE, 0);
        draw_glyph(st, x, y, sz, sz, glyph ? glyph : 0xE8FC, 14, colored ? rgb(0xFFFFFF) : st->pal.sub);
    }
    if (warn) {
        float r = S(st, 7);
        as_canvas_fill_ellipse(st->canvas, x + sz - S(st, 2), y + sz - S(st, 2), r + S(st, 1), r + S(st, 1), st->pal.popover);
        as_canvas_fill_ellipse(st->canvas, x + sz - S(st, 2), y + sz - S(st, 2), r, r, st->pal.warn);
        draw_glyph(st, x + sz - S(st, 2) - r, y + sz - S(st, 2) - r, r * 2, r * 2, 0xE7BA, 8, rgb(0xFFFFFF));
    }
}

static void paint_list_body(SpState *st, const SpList *l, float y, const AsBitmap *icon, wchar_t glyph, AsColor tile,
    BOOL warn, BOOL locked, const wchar_t *title, const wchar_t *sub, AsColor sub_color, float handle_alpha, float right_pad)
{
    float h = l->row_h;
    float isz = S(st, 28);
    float hx = st->x0 + S(st, 8);
    if (handle_alpha > 0.0f) draw_glyph(st, hx, y, S(st, 18), h, 0xE700, 11, sp_alpha(st->pal.sub, handle_alpha));
    float ix = st->x0 + S(st, 30);
    paint_list_icon(st, ix, y + (h - isz) / 2, isz, icon, glyph, tile, warn);
    float tx = ix + isz + S(st, 12);
    float tw = st->x0 + st->w - S(st, 14) - right_pad - tx;
    AsTextStyle ts = sp_style(st, 13.5f, 400, st->pal.text, AS_TEXT_ALIGN_LEFT);
    float title_w = text_width(st, title, ts);
    float title_box = locked ? (title_w + S(st, 4) < tw - S(st, 18) ? title_w + S(st, 4) : tw - S(st, 18)) : tw;
    BOOL has_sub = sub && sub[0];
    float ty = has_sub ? y + h / 2 - S(st, 19) : y;
    float tth = has_sub ? S(st, 20) : h;
    draw_text(st, tx, ty, title_box, tth, title, ts);
    if (locked) draw_glyph(st, tx + title_box + S(st, 2), ty, S(st, 14), tth, 0xE72E, 10, st->pal.sub);
    if (has_sub) draw_text(st, tx, y + h / 2 + S(st, 1), tw, S(st, 18), sub, sp_style(st, 12, 400, sub_color, AS_TEXT_ALIGN_LEFT));
}

void ui_list_row_ex(SpState *st, SpList *l, int index, const SpListRowSpec *row)
{
    float h = l->row_h;
    if (index == l->split && l->section_h > 0) {
        float sy = l->top + (float)l->split * h;
        if (painting(st)) {
            as_canvas_line(st->canvas, st->x0 + S(st, 14), sy, st->x0 + st->w - S(st, 14), sy, st->pal.separator, S(st, 1));
            draw_text(st, st->x0 + S(st, 14), sy + S(st, 4), st->w - S(st, 28), l->section_h - S(st, 4), l->split_label,
                sp_style(st, 11.5f, 600, st->pal.sub, AS_TEXT_ALIGN_LEFT));
        }
    }
    float slot_y = l->top + (float)index * h + (index >= l->split ? l->section_h : 0);
    SpDrag *dg = &st->drag;
    BOOL dragging_list = dg->kind == 2 && dg->list_key == l->key && dg->id != 0 && dg->moved;
    float shift = 0;
    if (dragging_list && index != dg->index) {
        if (dg->index < dg->target && index > dg->index && index <= dg->target) shift = -h;
        if (dg->target < dg->index && index >= dg->target && index < dg->index) shift = h;
    }
    float off = sp_anim_track(&st->anim, list_akey(l->key, index), shift, 0.16f, SP_EASE_OUT);
    float y = slot_y + off;
    AsColor sub_color = row->sub_color.a ? row->sub_color : st->pal.sub;
    if (index == l->selected) l->selected_locked = row->locked;

    /* hover remove button first so it wins the click over the row */
    float rr = S(st, 10);
    float rx = st->x0 + st->w - S(st, 14) - rr * 2, ry = y + h / 2 - rr;
    BOOL rm_hover = FALSE;
    BOOL rm_clicked = FALSE;
    if (!row->locked) {
        rm_clicked = ui_item(st, rx - S(st, 4), ry - S(st, 4), rr * 2 + S(st, 8), rr * 2 + S(st, 8), &rm_hover);
        ui_focus_shape(st, rx - S(st, 3), ry - S(st, 3), rr * 2 + S(st, 6), rr * 2 + S(st, 6), rr + S(st, 3));
    }
    int rm_id = row->locked ? -1 : st->last_id;
    float sw = S(st, 38), sh = S(st, 22);
    float sx = st->x0 + st->w - S(st, 14) - sw, sy = y + (h - sh) / 2;
    if (row->visibility_switch) {
        if (ui_item(st, sx, sy, sw, sh, NULL) && row->switch_enabled) l->switched = index;
        ui_focus_shape(st, sx - S(st, 3), sy - S(st, 3), sw + S(st, 6), sh + S(st, 6), sh / 2 + S(st, 3));
    }
    BOOL hover = FALSE;
    BOOL clicked = ui_item(st, st->x0, y, st->w, h, &hover);
    int row_id = st->last_id;
    ui_focus_shape(st, st->x0 + S(st, 3), y + S(st, 2), st->w - S(st, 6), h - S(st, 4), S(st, 9));
    if (index == 0) sp_mark(st, row->title, row_id, st->x0, y, st->w, h);
    if (rm_clicked) {
        l->remove = index;
    } else if (clicked) {
        st->list_sel[l->key] = index;
        l->selected = index;
        if (st->mode == UI_CLICK) {
            memset(dg, 0, sizeof(*dg));
            dg->id = row_id;
            dg->kind = 2;
            dg->list_key = l->key;
            dg->index = index;
            dg->target = index;
            dg->lo = index < l->split ? 0 : l->split;
            dg->hi = index < l->split ? l->split - 1 : l->count - 1;
            dg->start_y = (float)st->click_pt.y;
            dg->grab_dy = (float)st->click_pt.y - y;
        }
    }
    if (st->mode == UI_KEY && !st->key_consumed && st->focus_id == row_id) {
        int lo = index < l->split ? 0 : l->split;
        int hi = index < l->split ? l->split - 1 : l->count - 1;
        if ((st->key_vk == VK_DELETE || st->key_vk == VK_BACK) && !row->locked) {
            l->remove = index;
            st->key_consumed = TRUE;
        } else if (st->key_alt && (st->key_vk == VK_UP || st->key_vk == VK_DOWN)) {
            int to = index + (st->key_vk == VK_UP ? -1 : 1);
            if (to >= lo && to <= hi) {
                l->move_from = index;
                l->move_to = to;
                st->list_sel[l->key] = to;
            }
            st->key_consumed = TRUE;
        }
    }

    if (row->warn && !row->locked) {
        if (st->mode == UI_RELEASE && dg->id == row_id && !dg->moved &&
            st->mouse.x > st->x0 + S(st, 65) && st->mouse.x < rx - S(st, 5))
            l->activate = index;
        if (st->mode == UI_KEY && clicked) l->activate = index;
    }

    BOOL is_dragged = dragging_list && index == dg->index;
    if (is_dragged) {
        l->drag_valid = TRUE;
        l->drag_icon = row->icon;
        l->drag_glyph = row->glyph;
        l->drag_tile = row->tile;
        l->drag_warn = row->warn;
        l->drag_locked = row->locked;
        lstrcpynW(l->drag_title, row->title ? row->title : L"", ARRAYSIZE(l->drag_title));
        lstrcpynW(l->drag_sub, row->sub ? row->sub : L"", ARRAYSIZE(l->drag_sub));
    }
    if (!painting(st) || is_dragged) return;
    BOOL sel = index == l->selected;
    float ht = ui_hover_t(st, row_id, hover || rm_hover);
    if (index > 0 && index != l->split) {
        as_canvas_line(st->canvas, st->x0 + S(st, 70), slot_y, st->x0 + st->w - S(st, 14), slot_y, st->pal.separator, S(st, 1));
    }
    if (sel) as_canvas_round_rect(st->canvas, st->x0 + S(st, 4), y + S(st, 2), st->w - S(st, 8), h - S(st, 4), S(st, 8), st->pal.accent_soft, SP_NONE, 0);
    else row_hover(st, y - S(st, 1), h + S(st, 2), ht * 0.6f);
    float right_pad = row->visibility_switch ? sw + S(st, 10) : (row->locked ? 0 : rr * 2 + S(st, 8));
    paint_list_body(st, l, y, row->icon, row->glyph, row->tile, row->warn, row->locked && !row->visibility_switch,
        row->title, row->sub, sub_color, ht, right_pad);
    if (row->visibility_switch) {
        AsColor track = row->visible && row->switch_enabled ? st->pal.accent : st->pal.track;
        as_canvas_round_rect(st->canvas, sx, sy, sw, sh, sh / 2, track, SP_NONE, 0);
        float cx = sx + (row->visible ? sw - sh / 2 : sh / 2);
        as_canvas_fill_ellipse(st->canvas, cx, sy + sh / 2, sh / 2 - S(st, 2), sh / 2 - S(st, 2), st->pal.knob);
    }
    if (!row->locked && (ht > 0.0f || st->focus_id == rm_id)) {
        float a = st->focus_id == rm_id ? 1.0f : ht;
        AsColor fill = rm_hover ? st->pal.danger : sp_alpha(st->pal.sub, 0.16f * a);
        as_canvas_round_rect(st->canvas, rx, ry, rr * 2, rr * 2, rr, fill, SP_NONE, 0);
        draw_glyph(st, rx, ry, rr * 2, rr * 2, 0xE738, 10, rm_hover ? rgb(0xFFFFFF) : sp_alpha(st->pal.sub, a));
    }
}

BOOL ui_list_end(SpState *st, SpList *l, const wchar_t *extra_label, BOOL can_add)
{
    float h = l->row_h;
    float list_h = (float)l->count * h + l->section_h;
    SpDrag *dg = &st->drag;
    if (l->drag_valid && painting(st)) {
        float y = (float)st->mouse.y - dg->grab_dy;
        if (y < l->top - h / 2) y = l->top - h / 2;
        if (y > l->top + list_h - h / 2) y = l->top + list_h - h / 2;
        sp_draw_shadow(st, st->x0 + S(st, 2), y, st->w - S(st, 4), h, S(st, 10), S(st, 6));
        as_canvas_round_rect(st->canvas, st->x0 + S(st, 2), y, st->w - S(st, 4), h, S(st, 10), st->pal.popover, st->pal.border, S(st, 1));
        paint_list_body(st, l, y, l->drag_icon, l->drag_glyph, l->drag_tile, l->drag_warn, l->drag_locked, l->drag_title,
            l->drag_sub, st->pal.sub, 1.0f, 0);
    }
    if (st->mode == UI_RELEASE && dg->kind == 2 && dg->list_key == l->key && dg->id != 0) {
        if (dg->moved && dg->target != dg->index && dg->target >= 0 && dg->target < l->count) {
            l->move_from = dg->index;
            l->move_to = dg->target;
            st->list_sel[l->key] = dg->target;
        }
        for (int i = 0; i < l->count; i++) sp_anim_forget(&st->anim, list_akey(l->key, i));
    }
    st->y = l->top + list_h;
    st->row_in_group++;
    if (l->hide_footer) return l->move_from >= 0 || l->switched >= 0;

    /* footer: + and - on the left, an optional text action on the right */
    float fh = S(st, 40);
    float top = ui_row(st, fh);
    float bw = S(st, 28), bh = S(st, 24);
    float bx = st->x0 + S(st, 10), by = top + (fh - bh) / 2;
    BOOL minus_ok = l->selected >= 0 && !l->selected_locked;
    BOOL hp = FALSE, hm = FALSE;
    if (ui_item(st, bx, by, bw, bh, &hp) && can_add) l->add = TRUE;
    ui_focus_shape(st, bx - S(st, 2), by - S(st, 2), bw + S(st, 4), bh + S(st, 4), S(st, 7));
    if (ui_item(st, bx + bw, by, bw, bh, &hm) && minus_ok) {
        l->minus = TRUE;
        l->remove = l->selected;
    }
    ui_focus_shape(st, bx + bw - S(st, 2), by - S(st, 2), bw + S(st, 4), bh + S(st, 4), S(st, 7));
    if (painting(st)) {
        as_canvas_round_rect(st->canvas, bx, by, bw * 2, bh, S(st, 6), st->pal.btn, st->pal.border, S(st, 1));
        if (hp && can_add) as_canvas_round_rect(st->canvas, bx + S(st, 1), by + S(st, 1), bw - S(st, 1), bh - S(st, 2), S(st, 5), st->pal.btn_hover, SP_NONE, 0);
        if (hm && minus_ok) as_canvas_round_rect(st->canvas, bx + bw, by + S(st, 1), bw - S(st, 1), bh - S(st, 2), S(st, 5), st->pal.btn_hover, SP_NONE, 0);
        as_canvas_line(st->canvas, bx + bw, by + S(st, 5), bx + bw, by + bh - S(st, 5), st->pal.border, S(st, 1));
        draw_glyph(st, bx, by, bw, bh, 0xE710, 10, can_add ? st->pal.text : sp_alpha(st->pal.sub, 0.5f));
        draw_glyph(st, bx + bw, by, bw, bh, 0xE738, 10, minus_ok ? (hm ? st->pal.danger : st->pal.text) : sp_alpha(st->pal.sub, 0.5f));
    }
    if (extra_label) {
        AsTextStyle es = sp_style(st, 12.5f, 400, st->pal.accent, AS_TEXT_ALIGN_CENTER);
        float ew = text_width(st, extra_label, es) + S(st, 18);
        float ex = st->x0 + st->w - S(st, 10) - ew;
        BOOL he = FALSE;
        if (ui_item(st, ex, by, ew, bh, &he)) l->extra = TRUE;
        sp_mark(st, extra_label, st->last_id, ex, by, ew, bh);
        if (painting(st)) {
            if (he) as_canvas_round_rect(st->canvas, ex, by, ew, bh, S(st, 6), st->pal.hover, SP_NONE, 0);
            draw_text(st, ex, by, ew, bh, extra_label, es);
        }
    }
    return l->move_from >= 0 || l->remove >= 0 || l->add || l->extra;
}
