#include "sp_widgets.h"
#include "../apps/window_scan.h"
#include "../apps/dock_actions.h"
#include "../apps/pin_resolve.h"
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

static wchar_t pin_glyph(const AsPinnedApp *pin)
{
    if (_wcsicmp(pin->kind, L"internal") == 0) return 0xE80F;
    if (_wcsicmp(pin->kind, L"url") == 0) return 0xE774;
    if (_wcsicmp(pin->kind, L"folder") == 0 || _wcsicmp(pin->kind, L"shellitem") == 0) return 0xE8B7;
    if (_wcsicmp(pin->kind, L"document") == 0) return 0xE8A5;
    return 0xE8FC;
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
    wchar_t v[48];
    ui_title(st, L"Dock");
    ui_caption(st, L"\x5927\x5C0F\x4E0E\x653E\x5927");
    ui_group_begin(st);
    double size = (double)c->dock.icon_size;
    int r = ui_slider(st, L"\x56FE\x6807\x5927\x5C0F", NULL, &size, 32, 96, 2, fmt_icon_size, 0xE73B, 0xE73B);
    if (r != SP_SLIDE_NONE) {
        c->dock.icon_size = (int)(size + 0.5);
        if (r == SP_SLIDE_COMMIT) sp_commit(st);
    }
    if (ui_toggle(st, L"\x653E\x5927\x6548\x679C", L"\x5173\x95ED\x540E\x4EC5\x4FDD\x7559\x8F7B\x5FAE\x7684\x60AC\x505C\x9AD8\x4EAE", &c->dock.magnification_enabled)) sp_commit(st);
    SpReveal rv;
    if (ui_reveal_begin(st, k_reveal_magnify, c->dock.magnification_enabled, &rv)) {
        double scale = c->dock.magnification_max_scale;
        r = ui_slider(st, L"\x6700\x5927\x653E\x5927\x500D\x6570", NULL, &scale, 1.0, 2.5, 0.1, fmt_scale, 0, 0);
        if (r != SP_SLIDE_NONE) {
            c->dock.magnification_max_scale = scale;
            if (r == SP_SLIDE_COMMIT) sp_commit(st);
        }
        swprintf(v, ARRAYSIZE(v), L"%d \x4E2A", c->dock.magnification_range);
        int d = ui_stepper(st, L"\x653E\x5927\x5F71\x54CD\x8303\x56F4", NULL, v, c->dock.magnification_range > 1, c->dock.magnification_range < 3);
        if (d) { c->dock.magnification_range += d; sp_commit(st); }
        ui_reveal_end(st, &rv);
    }
    ui_group_end(st);

    ui_caption(st, L"\x884C\x4E3A");
    ui_group_begin(st);
    if (ui_toggle(st, L"\x81EA\x52A8\x9690\x85CF Dock", L"\x9F20\x6807\x79FB\x5230\x5C4F\x5E55\x5E95\x90E8\x65F6\x6ED1\x51FA", &c->dock.auto_hide)) sp_commit(st);
    static const wchar_t *const k_mon[2] = { L"\x4E3B\x663E\x793A\x5668", L"\x9F20\x6807\x6240\x5728\x663E\x793A\x5668" };
    int mon = (int)c->dock.monitor;
    if (ui_segmented(st, L"\x663E\x793A\x5728", NULL, k_mon, 2, &mon)) { c->dock.monitor = (AsMonitorMode)mon; sp_commit(st); }
    if (ui_toggle(st, L"\x663E\x793A\x8FD0\x884C\x6307\x793A\x70B9", NULL, &c->dock.show_running_indicator)) sp_commit(st);
    if (ui_toggle(st, L"\x663E\x793A\x672A\x56FA\x5B9A\x7684\x8FD0\x884C\x4E2D\x5E94\x7528", NULL, &c->dock.show_unpinned_running_apps)) sp_commit(st);
    if (ui_toggle(st, L"\x663E\x793A\x56DE\x6536\x7AD9", NULL, &c->dock.show_recycle_bin)) sp_commit(st);
    if (ui_toggle(st, L"\x70B9\x51FB\x524D\x53F0\x5E94\x7528\x65F6\x5C06\x5176\x6700\x5C0F\x5316", NULL, &c->dock.click_minimizes_if_frontmost)) sp_commit(st);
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

    ui_caption(st, L"\x5DF2\x56FA\x5B9A\x7684\x9879\x76EE");
    ui_infobar(st, SP_INFO, L"\x62D6\x52A8\x884C\x53EF\x4EE5\x6392\x5E8F\xFF08\x5E94\x7528\x548C\x6587\x4EF6\x5404\x81EA\x6392\x5E8F\xFF09\xFF0C\x60AC\x505C\x540E\x70B9 \x2296 \x79FB\x9664\x3002\x4E5F\x53EF\x4EE5\x628A\x5E94\x7528\x3001\x6587\x6863\x3001\x6587\x4EF6\x5939\x6216\x7F51\x5740\x76F4\x63A5\x62D6\x5230 Dock \x4E0A\x56FA\x5B9A\x3002", NULL);
    ui_group_begin(st);
    SpList list;
    int split = pins_split(c);
    ui_list_begin(st, &list, k_list_pins, c->dock.pinned_count, split, L"\x6587\x4EF6\x3001\x6587\x4EF6\x5939\x548C\x7F51\x5740");
    for (int i = 0; i < c->dock.pinned_count; i++) {
        const AsPinnedApp *pin = &c->dock.pinned[i];
        wchar_t sub[AS_PATH_CAP + 64];
        BOOL internal = _wcsicmp(pin->kind, L"internal") == 0;
        const wchar_t *where = internal ? L"AquaShell" : (pin->target[0] ? pin->target : pin->app_user_model_id);
        swprintf(sub, ARRAYSIZE(sub), L"%ls \x00B7 %ls%ls", pin_kind_label(pin), where, st->pin_ok[i] ? L"" : L"  \x00B7 \x76EE\x6807\x4E0D\x53EF\x7528");
        SpListRowSpec row;
        memset(&row, 0, sizeof(row));
        row.glyph = pin_glyph(pin);
        row.title = pin->name[0] ? pin->name : pin->id;
        row.sub = sub;
        row.sub_color = st->pin_ok[i] ? SP_NONE : st->pal.danger;
        row.locked = internal;
        row.warn = !st->pin_ok[i];
        ui_list_row_ex(st, &list, i, &row);
    }
    ui_list_end(st, &list, L"\x6062\x590D\x9ED8\x8BA4\x2026", c->dock.pinned_count < AS_MAX_PINNED_APPS);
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
        sp_add_pins_from_picker(st);
    } else if (list.extra) {
        sp_confirm(st, L"\x6062\x590D\x9ED8\x8BA4 Dock\xFF1F", L"\x5DF2\x56FA\x5B9A\x7684\x9879\x76EE\x5C06\x6062\x590D\x4E3A\x9ED8\x8BA4\x503C\x3002", L"\x6062\x590D", TRUE, on_confirm_reset_pins);
    }
    ui_group_end(st);
}
