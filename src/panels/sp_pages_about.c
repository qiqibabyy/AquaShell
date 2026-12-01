#include "sp_widgets.h"

void page_about(SpState *st)
{
    ui_title(st, L"\x5173\x4E8E AquaShell");
    float lsz = S(st, 72);
    if (painting(st)) {
        if (st->logo) as_canvas_draw_bitmap(st->canvas, st->logo, st->x0, st->y, lsz, lsz);
        else as_canvas_round_rect(st->canvas, st->x0, st->y, lsz, lsz, S(st, 16), st->pal.accent, SP_NONE, 0);
    }
    AsTextStyle ts = sp_style(st, 24, 600, st->pal.text, AS_TEXT_ALIGN_LEFT);
    ts.font_family = SP_DISPLAY_FONT;
    draw_text(st, st->x0 + lsz + S(st, 18), st->y + S(st, 8), st->w - lsz - S(st, 18), S(st, 32), L"AquaShell", ts);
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
    ui_info(st, L"\x754C\x9762\x5B57\x4F53\x4F7F\x7528 Windows \x81EA\x5E26\x7684 Segoe UI Variable \x4E0E\x5FAE\x8F6F\x96C5\x9ED1 UI\xFF0C\x56FE\x6807\x5B57\x4F53\x4F7F\x7528 Windows \x81EA\x5E26\x7684 Segoe Fluent Icons\xFF0C\x672A\x968F\x5E94\x7528\x5206\x53D1\xFF1B" L"Logo \x4E0E\x5185\x7F6E\x56FE\x6807\x4E3A\x672C\x9879\x76EE\x81EA\x7ED8\x3002", st->pal.sub);
    ui_group_end(st);
}
