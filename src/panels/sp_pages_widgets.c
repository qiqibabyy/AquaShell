#include "sp_widgets.h"
#include <stdio.h>
#include <string.h>
#include <wchar.h>

/* Hidden control gallery (--panel-settings widgets): every A4 control in one place for visual checks
   and the self-test. Only touches st->demo, except colour-picker history which is persisted. */

enum { k_key_swatch = 1, k_list_demo = 1, k_preset_row = 2, k_reveal_demo = 1 };

static void fmt_px(double v, wchar_t *out, size_t cap) { swprintf(out, cap, L"%d", (int)(v + 0.5)); }
static void fmt_pct(double v, wchar_t *out, size_t cap) { swprintf(out, cap, L"%d%%", (int)(v + 0.5)); }

static void paint_backdrop(SpState *st, float x, float y, float w, float h, uint32_t a, uint32_t b)
{
    AsColor cols[2] = { rgb(a), rgb(b) };
    as_canvas_gradient_round_rect(st->canvas, x, y, w, h, S(st, 10), cols, NULL, 2, x, y, x + w, y + h);
}

static void paint_material(SpState *st, int index, float x, float y, float w, float h, void *ctx)
{
    (void)ctx;
    paint_backdrop(st, x, y, w, h, 0x5E5CE6, 0xFF9F0A);
    AsColor base = st->dark ? rgb(0x2C2C2E) : rgb(0xF5F5F7);
    float alpha = index == 0 ? 1.0f : (index == 1 ? 0.62f : (index == 2 ? 0.78f : 0.30f));
    float px = x + S(st, 10), pw = w - S(st, 20), py = y + h - S(st, 24), ph = S(st, 16);
    as_canvas_fill_rect(st->canvas, x + S(st, 1), y + S(st, 1), w - S(st, 2), S(st, 9), sp_alpha(base, alpha));
    as_canvas_round_rect(st->canvas, px, py, pw, ph, S(st, 6), sp_alpha(base, alpha),
        index == 3 ? as_rgba(255, 255, 255, 150) : SP_NONE, S(st, 1));
    if (index == 3) as_canvas_line(st->canvas, px + S(st, 6), py + S(st, 1.5f), px + pw - S(st, 6), py + S(st, 1.5f), as_rgba(255, 255, 255, 200), S(st, 1));
    for (int i = 0; i < 4; i++) {
        as_canvas_round_rect(st->canvas, px + S(st, 6) + (float)i * S(st, 14), py + S(st, 3), S(st, 10), S(st, 10), S(st, 3),
            rgb(i % 2 ? 0x34C759 : 0x0A84FF), SP_NONE, 0);
    }
}

static void paint_preset(SpState *st, int index, float x, float y, float w, float h, void *ctx)
{
    (void)ctx;
    static const uint32_t k_a[7] = { 0x0A84FF, 0x1C1C1E, 0xF2F2F7, 0x30B0C7, 0xFF375F, 0x5E5CE6, 0x34C759 };
    static const uint32_t k_b[7] = { 0x5E5CE6, 0x3A3A3C, 0xD1D1D6, 0x34C759, 0xFF9F0A, 0xBF5AF2, 0x30B0C7 };
    paint_backdrop(st, x, y, w, h, k_a[index % 7], k_b[index % 7]);
    BOOL dark_plate = index == 1 || index == 5;
    AsColor plate = dark_plate ? as_rgba(30, 30, 32, 190) : as_rgba(255, 255, 255, 170);
    as_canvas_fill_rect(st->canvas, x + S(st, 1), y + S(st, 1), w - S(st, 2), S(st, 10), plate);
    as_canvas_round_rect(st->canvas, x + w * 0.2f, y + h - S(st, 22), w * 0.6f, S(st, 16), S(st, 6), plate, SP_NONE, 0);
}

static void demo_init(SpState *st)
{
    if (st->demo.size > 0) return;
    st->demo.size = 48;
    st->demo.opacity = 60;
    st->demo.swatch = 5;
    st->demo.custom = rgb(0xFF6A00);
    st->demo.material = 2;
    st->demo.popup = 1;
    st->demo.toggle = TRUE;
    st->demo.reveal = TRUE;
    st->demo.order_count = 6;
    for (int i = 0; i < 6; i++) st->demo.order[i] = i;
}

void page_widgets(SpState *st)
{
    demo_init(st);
    ui_title(st, L"\x63A7\x4EF6\x5E93");
    ui_infobar(st, SP_INFO, L"\x8FD9\x662F\x8BBE\x7F6E\x754C\x9762\x7684\x63A7\x4EF6\x9884\x89C8\x9875\xFF0C\x8FD9\x91CC\x7684\x6539\x52A8\x4E0D\x4F1A\x5199\x5165\x914D\x7F6E\xFF08\x53D6\x8272\x5668\x7684\x201C\x6700\x8FD1\x4F7F\x7528\x201D\x9664\x5916\xFF09\x3002", NULL);
    if (ui_infobar(st, SP_INFO_WARN, L"\x5F53\x524D\x58C1\x7EB8\x504F\x4EAE\xFF0C\x6DF1\x8272\x6587\x5B57\x5BF9\x6BD4\x5EA6\x4E0D\x8DB3\x3002", L"\x6539\x7528\x81EA\x52A8"))
        sp_notice(st, L"\x5DF2\x6539\x7528\x81EA\x52A8");

    ui_caption(st, L"\x6ED1\x5757");
    ui_group_begin(st);
    if (ui_slider(st, L"\x56FE\x6807\x5927\x5C0F", NULL, &st->demo.size, 32, 96, 2, fmt_px, 0xE73B, 0xE73B) == SP_SLIDE_COMMIT)
        sp_notice(st, L"\x6ED1\x5757\x5DF2\x63D0\x4EA4");
    ui_slider(st, L"\x4E0D\x900F\x660E\x5EA6", L"\x62D6\x52A8\x65F6\x663E\x793A\x6570\x503C\x6C14\x6CE1\xFF0C\x2190 \x2192 \x5FAE\x8C03\xFF0C" L"Shift \x5927\x6B65", &st->demo.opacity, 0, 100, 1, fmt_pct, 0, 0);
    ui_group_end(st);

    ui_caption(st, L"\x989C\x8272");
    ui_group_begin(st);
    BOOL final = FALSE;
    int sw = ui_swatches(st, L"\x83DC\x5355\x680F\x989C\x8272", NULL, k_key_swatch, st->demo.swatch, &st->demo.custom,
        SP_SW_AUTO | SP_SW_ACCENT | SP_SW_CUSTOM, &final);
    if (sw != SP_SWATCH_NONE) {
        st->demo.swatch = sw;
        if (final && sw == SP_SWATCH_CUSTOM) sp_commit(st);
    }
    ui_group_end(st);

    ui_caption(st, L"\x6750\x8D28");
    ui_group_begin(st);
    static const wchar_t *const k_mats[4] = { L"\x7EAF\x8272", L"\x534A\x900F\x660E", L"\x6A21\x7CCA", L"\x6DB2\x6001\x73BB\x7483" };
    int m = ui_material_cards(st, k_mats, 4, st->demo.material, paint_material, NULL);
    if (m >= 0) st->demo.material = m;
    ui_group_end(st);

    ui_caption(st, L"\x9884\x8BBE");
    ui_group_begin(st);
    static const wchar_t *const k_presets[7] = {
        L"macOS \x7ECF\x5178", L"\x6DF1\x8272\x78E8\x7802", L"\x6D45\x8272\x7EAF\x51C0", L"\x6E05\x65B0",
        L"\x65E5\x843D", L"\x591C\x7A7A", L"\x68EE\x6797"
    };
    int p = ui_preset_cards(st, k_preset_row, k_presets, 7, st->demo.preset, paint_preset, NULL, L"\x5B58\x4E3A\x9884\x8BBE");
    if (p >= 0 && p < 7) st->demo.preset = p;
    else if (p == 7) sp_notice(st, L"\x5B58\x4E3A\x9884\x8BBE\xFF08" L"A5 \x5B9E\x73B0\xFF09");
    ui_group_end(st);

    ui_caption(st, L"\x5F00\x5173\x4E0E\x9009\x62E9");
    ui_group_begin(st);
    static const wchar_t *const k_pad[3] = { L"\x7D27\x51D1", L"\x6807\x51C6", L"\x5BBD\x677E" };
    ui_popup(st, L"\x5185\x8FB9\x8DDD", NULL, k_pad, 3, &st->demo.popup);
    static const wchar_t *const k_seg[3] = { L"\x7EB8\x5F20", L"\x73BB\x7483", L"\x9ED1\x6697" };
    ui_segmented(st, L"\x5206\x6BB5\x63A7\x4EF6", NULL, k_seg, 3, &st->demo.seg);
    ui_toggle(st, L"\x663E\x793A\x66F4\x591A\x9009\x9879", L"\x5C55\x5F00\x548C\x6536\x8D77\x65F6\x884C\x9AD8\x6709 160 ms \x52A8\x753B", &st->demo.reveal);
    SpReveal rv;
    if (ui_reveal_begin(st, k_reveal_demo, st->demo.reveal, &rv)) {
        ui_toggle(st, L"\x9644\x52A0\x5F00\x5173", NULL, &st->demo.toggle);
        ui_value(st, L"\x9644\x52A0\x8BF4\x660E", NULL, L"\x53EA\x8BFB");
        ui_reveal_end(st, &rv);
    }
    ui_group_end(st);

    ui_caption(st, L"\x56FE\x6807\x5217\x8868");
    ui_group_begin(st);
    static const wchar_t *const k_names[6] = {
        L"\x8D44\x6E90\x7BA1\x7406\x5668", L"Microsoft Edge", L"\x8BB0\x4E8B\x672C", L"\x7EC8\x7AEF",
        L"\x5468\x62A5.docx", L"\x4E0B\x8F7D"
    };
    static const wchar_t k_glyphs[6] = { 0xE8B7, 0xE774, 0xE70B, 0xE756, 0xE8A5, 0xE896 };
    static const uint32_t k_tiles[6] = { 0x0A84FF, 0x30B0C7, 0xFFCC00, 0x3A3A3C, 0x2B579A, 0x5E5CE6 };
    int split = 0;
    for (int i = 0; i < st->demo.order_count; i++) if (st->demo.order[i] < 4) split++;
    SpList list;
    ui_list_begin(st, &list, k_list_demo, st->demo.order_count, split, L"\x6587\x4EF6\x548C\x6587\x4EF6\x5939");
    for (int i = 0; i < st->demo.order_count; i++) {
        int k = st->demo.order[i];
        SpListRowSpec row;
        memset(&row, 0, sizeof(row));
        row.glyph = k_glyphs[k];
        row.tile = rgb(k_tiles[k]);
        row.title = k_names[k];
        row.sub = k < 4 ? L"\x5E94\x7528" : L"\x6587\x4EF6";
        row.locked = k == 0;
        row.warn = k == 3;
        ui_list_row_ex(st, &list, i, &row);
    }
    ui_list_end(st, &list, L"\x6062\x590D\x9ED8\x8BA4\x2026", st->demo.order_count < 6);
    if (list.move_from >= 0) {
        int item = st->demo.order[list.move_from];
        if (list.move_from < list.move_to) {
            for (int i = list.move_from; i < list.move_to; i++) st->demo.order[i] = st->demo.order[i + 1];
        } else {
            for (int i = list.move_from; i > list.move_to; i--) st->demo.order[i] = st->demo.order[i - 1];
        }
        st->demo.order[list.move_to] = item;
    } else if (list.remove >= 0 && list.remove < st->demo.order_count) {
        for (int i = list.remove; i + 1 < st->demo.order_count; i++) st->demo.order[i] = st->demo.order[i + 1];
        st->demo.order_count--;
        st->list_sel[k_list_demo] = -1;
    } else if (list.add || list.extra) {
        st->demo.order_count = 6;
        for (int i = 0; i < 6; i++) st->demo.order[i] = i;
    }
    ui_group_end(st);
}
