#include "sp_widgets.h"
#include "../shell/tray_layout.h"
#include <stdio.h>
#include <string.h>
#include <wchar.h>

static void on_confirm_reset_tray_layout(void *ctx)
{
    SpState *st = (SpState *)ctx;
    st->cfg.menu_bar.tray_layout_count = 0;
    memset(st->cfg.menu_bar.tray_layout, 0, sizeof(st->cfg.menu_bar.tray_layout));
    sp_commit(st);
    sp_notice(st, L"\x5DF2\x91CD\x7F6E\x83DC\x5355\x680F\x56FE\x6807\x987A\x5E8F");
}

void page_menubar(SpState *st)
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
    static const wchar_t *const tray_styles[] = { L"\x7EA2\x70B9", L"\x95EA\x70C1", L"\x4E24\x8005", L"\x5173\x95ED" };
    int tray_style = (int)c->menu_bar.tray_attention_style;
    if (ui_segmented(st, L"\x6258\x76D8\x65B0\x6D88\x606F\x63D0\x793A", NULL, tray_styles, ARRAYSIZE(tray_styles), &tray_style)) {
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
