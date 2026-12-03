#include "sp_widgets.h"
#include "../apps/window_scan.h"
#include "../apps/dock_actions.h"
#include "../apps/pin_resolve.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

enum { k_list_pins = 0, k_reveal_magnify = 0 };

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

static wchar_t pin_glyph(const AsPinnedApp *pin)
{
    if (_wcsicmp(pin->kind, L"internal") == 0) return 0xE80F;
    if (_wcsicmp(pin->kind, L"url") == 0) return 0xE774;
    if (_wcsicmp(pin->kind, L"folder") == 0 || _wcsicmp(pin->kind, L"shellitem") == 0) return 0xE8B7;
    if (_wcsicmp(pin->kind, L"document") == 0) return 0xE8A5;
    return 0xE8FC;
}

/* First files-zone row when the pins are stored apps-then-files; count when they are mixed. */
static int pins_split(const AsConfig *c)
{
    int split = c->dock.pinned_count;
    for (int i = 0; i < c->dock.pinned_count; i++) {
        if (as_pin_is_files_zone(&c->dock.pinned[i])) { split = i; break; }
    }
    for (int i = split; i < c->dock.pinned_count; i++) {
        if (!as_pin_is_files_zone(&c->dock.pinned[i])) return c->dock.pinned_count;
    }
    return split;
}

static void fmt_icon_size(double v, wchar_t *out, size_t cap) { swprintf(out, cap, L"%d", (int)(v + 0.5)); }
static void fmt_scale(double v, wchar_t *out, size_t cap) { swprintf(out, cap, L"%.1f\x00D7", v); }

void page_dock(SpState *st)
{
    AsConfig *c = &st->cfg;
    ui_title(st, L"Dock");
    static const wchar_t *const appearance[] = {L"\u5916\u89c2\u8bbe\u7f6e \u203a"};
    if (ui_buttons(st, appearance, 1, 0, 0) == 0) sp_set_page(st, AS_SETTINGS_PAGE_APPEARANCE);
    ui_caption(st, L"\u5927\u5c0f\u4e0e\u4f4d\u7f6e");
    ui_group_begin(st);
    double size = (double)c->dock.icon_size;
    int r = ui_slider(st, L"\u56fe\u6807\u5927\u5c0f", NULL, &size, 32, 96, 1, fmt_icon_size, 0xE73B, 0xE73B);
    if (r != SP_SLIDE_NONE) {
        c->dock.icon_size = (int)(size + 0.5);
        sp_preview_change(st, AS_PREVIEW_DOCK | AS_PREVIEW_SIZE, r == SP_SLIDE_COMMIT);
    }
    if (ui_toggle(st, L"\u653e\u5927\u6548\u679c", NULL, &c->dock.magnification_enabled)) sp_commit(st);
    SpReveal rv;
    if (ui_reveal_begin(st, k_reveal_magnify, c->dock.magnification_enabled, &rv)) {
        double scale = c->dock.magnification_max_scale;
        r = ui_slider(st, L"\u6700\u5927\u653e\u5927\u500d\u6570", NULL, &scale, 1.0, 2.5, 0.1, fmt_scale, 0, 0);
        if (r != SP_SLIDE_NONE) {
            c->dock.magnification_max_scale = scale;
            sp_preview_change(st, AS_PREVIEW_DOCK | AS_PREVIEW_SIZE, r == SP_SLIDE_COMMIT);
        }
        static const wchar_t *const ranges[] = {L"\u5c0f", L"\u4e2d", L"\u5927"};
        int range = c->dock.magnification_range - 1;
        if (ui_segmented(st, L"\u653e\u5927\u5f71\u54cd\u8303\u56f4", NULL, ranges, ARRAYSIZE(ranges), &range)) {
            c->dock.magnification_range = range + 1;
            sp_commit(st);
        }
        ui_reveal_end(st, &rv);
    }
    static const wchar_t *const padding_names[] = {L"\u7d27\u51d1", L"\u6807\u51c6", L"\u5bbd\u677e"};
    int padding = (int)c->dock.padding;
    if (ui_segmented(st, L"\u5e95\u677f\u7559\u767d", NULL, padding_names, ARRAYSIZE(padding_names), &padding)) {
        c->dock.padding = (AsDockPadding)padding;
        sp_preview_change(st, AS_PREVIEW_DOCK | AS_PREVIEW_SIZE, TRUE);
    }
    static const wchar_t *const monitors[] = {L"\u4e3b\u663e\u793a\u5668", L"\u9f20\u6807\u6240\u5728\u663e\u793a\u5668"};
    int mon = (int)c->dock.monitor;
    if (ui_segmented(st, L"\u663e\u793a\u5728", NULL, monitors, ARRAYSIZE(monitors), &mon)) { c->dock.monitor = (AsMonitorMode)mon; sp_commit(st); }
    if (ui_toggle(st, L"\u81ea\u52a8\u9690\u85cf Dock", L"\u9f20\u6807\u79fb\u5230\u5c4f\u5e55\u5e95\u90e8\u65f6\u6ed1\u51fa", &c->dock.auto_hide)) sp_commit(st);
    ui_group_end(st);

    ui_caption(st, L"\u884c\u4e3a");
    ui_group_begin(st);
    if (ui_toggle(st, L"\x663E\x793A\x8FD0\x884C\x6307\x793A\x70B9", NULL, &c->dock.show_running_indicator)) sp_commit(st);
    if (ui_toggle(st, L"\x663E\x793A\x672A\x56FA\x5B9A\x7684\x8FD0\x884C\x4E2D\x5E94\x7528", NULL, &c->dock.show_unpinned_running_apps)) sp_commit(st);
    if (ui_toggle(st, L"\x663E\x793A\x56DE\x6536\x7AD9", NULL, &c->dock.show_recycle_bin)) sp_commit(st);
    if (ui_toggle(st, L"\x70B9\x51FB\x524D\x53F0\x5E94\x7528\x65F6\x5C06\x5176\x6700\x5C0F\x5316", NULL, &c->dock.click_minimizes_if_frontmost)) sp_commit(st);
    static const wchar_t *const animations[] = {
        L"\u5e73\u6ed1\u7f29\u653e", L"\u6f0f\u6597\u6536\u62e2",
        L"\u6de1\u5165\u6de1\u51fa", L"\u5173\u95ed"
    };
    int animation = (int)c->dock.window_animation;
    if (ui_popup(st, L"\u7a97\u53e3\u52a8\u753b", NULL, animations, ARRAYSIZE(animations), &animation)) {
        c->dock.window_animation = (AsDockWindowAnimation)animation;
        sp_commit(st);
    }
    ui_group_end(st);

    ui_caption(st, L"\x65B0\x6D88\x606F");
    ui_group_begin(st);
    if (ui_toggle(st, L"\x663E\x793A\x65B0\x6D88\x606F\x89D2\x6807", NULL, &c->dock.badges)) sp_commit(st);
    static const wchar_t *const badge_styles[] = { L"\x81EA\x52A8", L"\x4EC5\x7EA2\x70B9" };
    int badge_style = (int)c->dock.badge_style;
    if (ui_segmented(st, L"\x89D2\x6807\x6837\x5F0F", NULL, badge_styles, ARRAYSIZE(badge_styles), &badge_style)) {
        c->dock.badge_style = (AsBadgeStyle)badge_style;
        sp_commit(st);
    }
    static const wchar_t *const badge_bounces[] = { L"\x4E00\x6B21", L"\x76F4\x5230\x6FC0\x6D3B", L"\x5173\x95ED" };
    int badge_bounce = (int)c->dock.badge_bounce;
    if (ui_segmented(st, L"\x65B0\x6D88\x606F\x8DF3\x52A8", NULL, badge_bounces, ARRAYSIZE(badge_bounces), &badge_bounce)) {
        c->dock.badge_bounce = (AsBadgeBounce)badge_bounce;
        sp_commit(st);
    }
    ui_group_end(st);

    ui_caption(st, L"\u5df2\u56fa\u5b9a\u7684\u9879\u76ee");
    ui_group_begin(st);
    SpList list;
    int split = pins_split(c);
    ui_list_begin(st, &list, k_list_pins, c->dock.pinned_count, split, L"\x6587\x4EF6\x3001\x6587\x4EF6\x5939\x548C\x7F51\x5740");
    for (int i = 0; i < c->dock.pinned_count; i++) {
        const AsPinnedApp *pin = &c->dock.pinned[i];
        wchar_t sub[AS_PATH_CAP] = {0};
        BOOL internal = _wcsicmp(pin->kind, L"internal") == 0;
        BOOL available = sp_pin_is_available(st, i);
        if (!available) lstrcpynW(sub, L"\u76ee\u6807\u4e0d\u53ef\u7528 \u00b7 \u70b9\u51fb\u91cd\u65b0\u5b9a\u4f4d", ARRAYSIZE(sub));
        else if (as_pin_is_files_zone(pin)) {
            if (_wcsicmp(pin->kind, L"url") != 0 || !as_pin_url_host(pin->target, sub, ARRAYSIZE(sub)))
                lstrcpynW(sub, pin->target, ARRAYSIZE(sub));
        }
        SpListRowSpec row = {0};
        row.icon = sp_list_icon(st, i);
        row.glyph = pin_glyph(pin);
        row.title = pin->name[0] ? pin->name : pin->id;
        row.sub = sub[0] ? sub : NULL;
        row.sub_color = available ? SP_NONE : st->pal.warn;
        row.locked = internal;
        row.warn = !available;
        ui_list_row_ex(st, &list, i, &row);
    }
    ui_list_end(st, &list, L"\x6062\x590D\x9ED8\x8BA4\x2026", c->dock.pinned_count < AS_MAX_PINNED_APPS);
    float drop_top = ui_row(st, S(st, 44));
    if (st->mode == UI_PAINT || st->mode == UI_MEASURE) {
        RECT whole = {(LONG)st->x0, (LONG)fmaxf(list.top, st->view_top),
            (LONG)(st->x0 + st->w), (LONG)fminf(st->y, (float)st->client_h)};
        st->pin_drop_rect = whole;
    }
    if (painting(st)) {
        float gap = S(st, 8), h = S(st, 34);
        as_canvas_round_rect(st->canvas, st->x0 + gap, drop_top + S(st, 4), st->w - 2 * gap, h, S(st, 9),
            st->pin_drag_hover ? st->pal.accent_soft : SP_NONE, st->pin_drag_hover ? st->pal.accent : st->pal.border, S(st, 1));
        draw_text(st, st->x0 + gap, drop_top + S(st, 4), st->w - 2 * gap, h,
            L"\u628a\u5e94\u7528\u3001\u6587\u4ef6\u3001\u6587\u4ef6\u5939\u6216\u7f51\u5740\u62d6\u5230\u8fd9\u91cc", sp_style(st, 12, 400, st->pal.sub, AS_TEXT_ALIGN_CENTER));
    }
    if (list.move_from >= 0) {
        as_settings_move_pin(c, list.move_from, list.move_to - list.move_from);
        sp_commit(st);
    } else if (list.remove >= 0 && list.remove < c->dock.pinned_count) {
        wchar_t id[260];
        lstrcpynW(id, c->dock.pinned[list.remove].id, ARRAYSIZE(id));
        as_pins_remove_by_id(c, id);
        st->list_sel[k_list_pins] = -1;
        sp_commit(st);
    } else if (list.add && !st->selftest) {
        sp_add_pins_menu(st);
    } else if (list.activate >= 0) {
        sp_relink_pin(st, list.activate);
    } else if (list.extra) {
        sp_confirm(st, L"\x6062\x590D\x9ED8\x8BA4 Dock\xFF1F", L"\x5DF2\x56FA\x5B9A\x7684\x9879\x76EE\x5C06\x6062\x590D\x4E3A\x9ED8\x8BA4\x503C\x3002", L"\x6062\x590D", TRUE, on_confirm_reset_pins);
    }
    ui_group_end(st);
}
