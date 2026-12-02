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

static void fmt_height(double value, wchar_t *out, size_t cap)
{
    swprintf(out, cap, L"%.0f", value);
}

enum { k_list_tray = 2, k_list_bar_items = 3, k_list_cc_modules = 4 };

typedef struct {
    const char *id;
    wchar_t glyph;
    const wchar_t *title;
    const wchar_t *sub;
} ArrangeItem;

/* Drag-to-order list with visibility switches over a stored id list; TRUE when the list changed. */
static BOOL arrange_list(SpState *st, int key, char (*items)[24], int *count, int cap,
    const char *const *catalog, int catalog_count, const ArrangeItem *info, int info_count)
{
    const char *ids[16];
    BOOL visible[16];
    if (catalog_count > (int)ARRAYSIZE(ids)) catalog_count = (int)ARRAYSIZE(ids);
    int n = as_settings_item_layout(items, *count, catalog, catalog_count, ids, visible);
    int shown = 0;
    for (int i = 0; i < n; i++) shown += visible[i] ? 1 : 0;

    SpList list;
    ui_list_begin(st, &list, key, n, n, NULL);
    list.hide_footer = TRUE;
    for (int i = 0; i < n; i++) {
        const ArrangeItem *it = NULL;
        for (int k = 0; k < info_count && !it; k++) {
            if (strcmp(info[k].id, ids[i]) == 0) it = &info[k];
        }
        SpListRowSpec row = {0};
        row.glyph = it ? it->glyph : 0xE712;
        row.title = it ? it->title : L"";
        row.sub = it ? it->sub : NULL;
        row.locked = TRUE;
        row.visibility_switch = TRUE;
        row.visible = visible[i];
        row.switch_enabled = TRUE;
        ui_list_row_ex(st, &list, i, &row);
    }
    ui_list_end(st, &list, NULL, FALSE);

    BOOL changed = FALSE;
    if (list.move_from >= 0 && list.move_to >= 0) {
        /* Dropping a hidden row among the shown ones shows it there */
        if (!visible[list.move_from] && list.move_to < shown) visible[list.move_from] = TRUE;
        as_settings_item_move(ids, visible, n, list.move_from, list.move_to);
        changed = TRUE;
    }
    if (list.switched >= 0 && list.switched < n) {
        visible[list.switched] = !visible[list.switched];
        changed = TRUE;
    }
    if (changed) as_settings_item_apply(items, count, cap, ids, visible, n);
    return changed;
}

void page_menubar(SpState *st)
{
    AsConfig *c = &st->cfg;
    ui_title(st, L"\x83DC\x5355\x680F");
    static const wchar_t *const appearance[] = { L"\u5916\u89c2\u8bbe\u7f6e \u203a" };
    if (ui_buttons(st, appearance, 1, 0, 0) == 0) sp_set_page(st, AS_SETTINGS_PAGE_APPEARANCE);
    ui_group_begin(st);
    if (ui_toggle(st, L"\u663e\u793a\u83dc\u5355\u680f", NULL, &c->menu_bar.enabled)) sp_commit(st);
    static const wchar_t *const shapes[] = {L"\u8d34\u9876", L"\u60ac\u6d6e"};
    int shape = c->menu_bar.floating ? 1 : 0;
    if (ui_segmented(st, L"\u83dc\u5355\u680f\u5f62\u6001", NULL, shapes, ARRAYSIZE(shapes), &shape)) {
        c->menu_bar.floating = shape == 1;
        sp_commit(st);
    }
    double height = c->menu_bar.height;
    int change = ui_slider(st, L"\u9ad8\u5ea6", NULL, &height, 24, 40, 1, fmt_height, 0, 0);
    if (change != SP_SLIDE_NONE) {
        c->menu_bar.height = (int)height;
        sp_preview_change(st, AS_PREVIEW_MENU | AS_PREVIEW_SIZE, change == SP_SLIDE_COMMIT);
    }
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

    static const ArrangeItem k_bar_items[] = {
        { "input", 0xE765, L"\u8f93\u5165\u6cd5", L"\u663e\u793a\u5f53\u524d\u8f93\u5165\u6cd5\uff0c\u70b9\u6309\u5207\u6362" },
        { "focus", 0xE708, L"\u52ff\u6270\u6a21\u5f0f", L"\u70b9\u6309\u76f4\u63a5\u5f00\u5173" },
        { "bluetooth", 0xE702, L"\u84dd\u7259", L"\u70b9\u6309\u76f4\u63a5\u5f00\u5173" },
        { "volume", 0xE767, L"\u97f3\u91cf", L"\u70b9\u6309\u6253\u5f00\u63a7\u5236\u4e2d\u5fc3" },
        { "network", 0xE701, L"\u7f51\u7edc", L"\u70b9\u6309\u6253\u5f00\u63a7\u5236\u4e2d\u5fc3" },
        { "battery", 0xE83F, L"\u7535\u6c60", L"\u70b9\u6309\u67e5\u770b\u7535\u91cf\u548c\u7535\u6e90\u6a21\u5f0f\uff1b\u4ec5\u5728\u6709\u7535\u6c60\u65f6\u663e\u793a" },
        { "control", 0xE9E9, L"\u63a7\u5236\u4e2d\u5fc3", L"\u70b9\u6309\u6253\u5f00\u63a7\u5236\u4e2d\u5fc3" },
        { "settings", 0xE713, L"\u8bbe\u7f6e", L"AquaShell \u4e0e Windows \u8bbe\u7f6e\u7684\u7edf\u4e00\u5165\u53e3" },
        { "clock", 0xE823, L"\u65f6\u949f", L"\u70b9\u6309\u6253\u5f00\u65e5\u5386" },
    };
    static const ArrangeItem k_cc_items[] = {
        { "wifi", 0xE701, L"Wi-Fi", L"\u6309\u94ae" },
        { "bluetooth", 0xE702, L"\u84dd\u7259", L"\u6309\u94ae" },
        { "focus", 0xE708, L"\u52ff\u6270\u6a21\u5f0f", L"\u6309\u94ae" },
        { "dark", 0xE793, L"\u6df1\u8272\u6a21\u5f0f", L"\u6309\u94ae" },
        { "brightness", 0xE706, L"\u663e\u793a\u5668\u4eae\u5ea6", L"\u6ed1\u5757\uff1b\u4ec5\u5728\u652f\u6301\u8c03\u4eae\u5ea6\u7684\u5c4f\u5e55\u4e0a\u663e\u793a" },
        { "volume", 0xE767, L"\u58f0\u97f3", L"\u6ed1\u5757" },
    };
    int n_bar = 0, n_cc = 0;
    const char *const *bar_catalog = as_settings_menubar_catalog(&n_bar);
    const char *const *cc_catalog = as_settings_cc_catalog(&n_cc);

    ui_caption(st, L"\u72b6\u6001\u9879");
    ui_group_begin(st);
    ui_info(st, L"\u5217\u8868\u987a\u5e8f\u5bf9\u5e94\u83dc\u5355\u680f\u4ece\u5de6\u5230\u53f3\u3002\u62d6\u52a8\u8c03\u6574\u4f4d\u7f6e\uff0c\u5f00\u5173\u63a7\u5236\u662f\u5426\u663e\u793a\u3002", st->pal.sub);
    if (arrange_list(st, k_list_bar_items, c->menu_bar.items, &c->menu_bar.item_count, AS_MAX_MENUBAR_ITEMS,
            bar_catalog, n_bar, k_bar_items, ARRAYSIZE(k_bar_items))) {
        sp_commit(st);
    }
    ui_group_end(st);

    ui_caption(st, L"\u63a7\u5236\u4e2d\u5fc3");
    ui_group_begin(st);
    ui_info(st, L"\u5217\u8868\u987a\u5e8f\u5bf9\u5e94\u63a7\u5236\u4e2d\u5fc3\u4ece\u4e0a\u5230\u4e0b\uff0c\u76f8\u90bb\u7684\u6309\u94ae\u4e24\u4e2a\u4e00\u884c\u3002", st->pal.sub);
    if (arrange_list(st, k_list_cc_modules, c->menu_bar.cc_modules, &c->menu_bar.cc_module_count, AS_MAX_CC_MODULES,
            cc_catalog, n_cc, k_cc_items, ARRAYSIZE(k_cc_items))) {
        sp_commit(st);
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
        SpList list;
        int count = c->menu_bar.tray_layout_count;
        ui_list_begin(st, &list, k_list_tray, count, count, NULL);
        list.hide_footer = TRUE;
        for (int i = 0; i < count; i++) {
            const AsTrayLayoutItem *it = &c->menu_bar.tray_layout[i];
            BOOL running = st->rt_ok && as_tray_layout_is_key_in_list(st->rt.running_tray_keys, it->key);
            const wchar_t *base = as_tray_exe_basename(it->path);
            SpListRowSpec row = {0};
            row.icon = sp_list_icon(st, i);
            row.glyph = it->hidden ? 0xED1A : 0xE71D;
            row.title = it->name[0] ? it->name : (base[0] ? base : it->key);
            row.sub = it->hidden ? (running ? L"\u8fd0\u884c\u4e2d \u00b7 \u5df2\u9690\u85cf" : L"\u672a\u8fd0\u884c \u00b7 \u5df2\u9690\u85cf") :
                (running ? L"\u8fd0\u884c\u4e2d \u00b7 \u5df2\u663e\u793a" : L"\u672a\u8fd0\u884c \u00b7 \u5df2\u663e\u793a");
            row.sub_color = running && !it->hidden ? st->pal.ok : SP_NONE;
            row.locked = TRUE;
            row.visibility_switch = TRUE;
            row.visible = !it->hidden;
            row.switch_enabled = c->menu_bar.tray_icons;
            ui_list_row_ex(st, &list, i, &row);
        }
        ui_list_end(st, &list, NULL, FALSE);
        if (list.move_from >= 0 && c->menu_bar.tray_icons) {
            as_tray_layout_move(&c->menu_bar, list.move_from, list.move_to - list.move_from);
            sp_commit(st);
        }
        if (list.switched >= 0) {
            AsTrayLayoutItem *it = &c->menu_bar.tray_layout[list.switched];
            as_tray_layout_set_hidden(&c->menu_bar, list.switched, !it->hidden);
            sp_commit(st);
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
