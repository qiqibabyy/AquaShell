#include "sp_widgets.h"
#include "../core/paths.h"
#include <shellapi.h>

void page_about(SpState *st)
{
    ui_title(st, L"\x5173\x4E8E AquaShell");
    float lsz = S(st, 96), cx = st->x0 + st->w / 2;
    if (painting(st)) {
        if (st->logo) as_canvas_draw_bitmap(st->canvas, st->logo, cx - lsz / 2, st->y, lsz, lsz);
        else as_canvas_round_rect(st->canvas, cx - lsz / 2, st->y, lsz, lsz, S(st, 20), st->pal.accent, SP_NONE, 0);
    }
    AsTextStyle title = sp_style(st, 24, 600, st->pal.text, AS_TEXT_ALIGN_CENTER);
    title.font_family = SP_DISPLAY_FONT;
    draw_text(st, st->x0, st->y + lsz + S(st, 10), st->w, S(st, 32), L"AquaShell", title);
    draw_text(st, st->x0, st->y + lsz + S(st, 44), st->w, S(st, 20), L"\u7248\u672c " SP_VERSION L" \u00b7 \u539f\u751f Win32",
        sp_style(st, 13, 400, st->pal.sub, AS_TEXT_ALIGN_CENTER));
    st->y += lsz + S(st, 76);
    static const wchar_t *const links[] = {L"\u6253\u5f00\u65e5\u5fd7\u6587\u4ef6\u5939", L"\u6253\u5f00\u914d\u7f6e\u6587\u4ef6\u5939", L"MIT \u8bb8\u53ef"};
    int link = ui_buttons(st, links, ARRAYSIZE(links), 0, 0);
    if (link >= 0 && !st->selftest) {
        wchar_t path[AS_PATH_CAP];
        if ((link == 0 && as_paths_log_dir(path, ARRAYSIZE(path), TRUE)) ||
            (link == 1 && as_paths_roaming_dir(path, ARRAYSIZE(path), TRUE))) sp_open_folder(path);
        if (link == 2 && as_paths_asset_file(L"LICENSE.txt", path, ARRAYSIZE(path)))
            ShellExecuteW(st->hwnd, L"open", path, NULL, NULL, SW_SHOWNORMAL);
    }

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
