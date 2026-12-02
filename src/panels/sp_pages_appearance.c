#include "sp_widgets.h"
#include "sp_color_picker.h"
#include "../ui/surface_env.h"
#include <commdlg.h>
#include <shellapi.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

enum { k_preset_row = 1, k_style_picker = 20, k_reveal_border = 2, k_reveal_glass = 3, k_reveal_noise = 4 };

static void fmt_percent(double v, wchar_t *out, size_t cap) { swprintf(out, cap, L"%.0f%%", v); }
static void fmt_dp(double v, wchar_t *out, size_t cap) { swprintf(out, cap, L"%.0f", v); }

static void update_style(SpState *st, AsSurfaceStyle *s, BOOL final)
{
    unsigned flags = st->appearance_target ? AS_PREVIEW_DOCK : AS_PREVIEW_MENU;
    if (st->cfg.appearance.linked) {
        st->cfg.appearance.menu_bar = st->cfg.appearance.dock = *s;
        flags = AS_PREVIEW_MENU | AS_PREVIEW_DOCK;
    }
    sp_preview_change(st, flags, final);
}

static void style_slider(SpState *st, AsSurfaceStyle *s, int *field, const wchar_t *label, int max, SpFormatFn fmt)
{
    double value = *field;
    int change = ui_slider(st, label, NULL, &value, 0, max, 1, fmt, 0, 0);
    if (change != SP_SLIDE_NONE) {
        *field = (int)value;
        update_style(st, s, change == SP_SLIDE_COMMIT);
    }
}

static int style_swatch(SpState *st, const AsSurfaceStyle *s)
{
    if (s->tint_mode == AS_TINT_AUTO) return SP_SWATCH_AUTO;
    if (s->tint_mode == AS_TINT_ACCENT) return SP_SWATCH_ACCENT;
    for (int i = 0; i < 8; i++) {
        AsColor c = sp_swatch_color(i, st->dark);
        if (c.r == s->tint_custom.r && c.g == s->tint_custom.g && c.b == s->tint_custom.b) return i;
    }
    return SP_SWATCH_CUSTOM;
}

static void select_material(AsSurfaceStyle *style, AsMaterial material)
{
    static const int opacity[AS_MAT_COUNT] = {100, 70, 60, 75, 18, 0};
    style->material = material;
    style->opacity = opacity[material];
    if (material == AS_MAT_ACRYLIC && !style->noise) style->noise = 20;
    if (material == AS_MAT_LIQUID_GLASS && !style->highlight && !style->edge_thickness) {
        style->highlight = 70;
        style->edge_thickness = 60;
    }
}

static void paint_material(SpState *st, int index, float x, float y, float w, float h, void *ctx)
{
    AsSurfaceStyle style = *(const AsSurfaceStyle *)ctx;
    if ((AsMaterial)index != style.material) select_material(&style, (AsMaterial)index);
    sp_draw_material_preview(st, &style, st->appearance_target != 0, x, y, w, h);
}

static void paint_preset(SpState *st, int index, float x, float y, float w, float h, void *ctx)
{
    const AsAppearancePreset *p = (const AsAppearancePreset *)ctx + index;
    sp_draw_desktop_preview(st, x, y, w, h, &p->menu_bar, &p->dock, p->menu_bar_height, p->dock_icon_size);
}

static BOOL pick_theme_file(SpState *st, BOOL save, wchar_t *path, size_t cap)
{
    OPENFILENAMEW ofn = {0};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = st->hwnd;
    ofn.lpstrFilter = L"AquaShell \u4e3b\u9898 (*.aquatheme)\0*.aquatheme\0\0";
    ofn.lpstrFile = path;
    ofn.nMaxFile = (DWORD)cap;
    ofn.lpstrDefExt = L"aquatheme";
    ofn.Flags = OFN_NOCHANGEDIR | OFN_PATHMUSTEXIST | (save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
    return save ? GetSaveFileNameW(&ofn) : GetOpenFileNameW(&ofn);
}

static BOOL store_preset(SpState *st, AsAppearancePreset *preset)
{
    AsAppearanceConfig *a = &st->cfg.appearance;
    if (a->user_preset_count >= AS_MAX_USER_PRESETS) {
        sp_notice(st, L"\u6700\u591a\u4fdd\u5b58 12 \u4e2a\u81ea\u5b9a\u4e49\u9884\u8bbe");
        return FALSE;
    }
    for (int id = 1; id <= AS_MAX_USER_PRESETS + 1; id++) {
        snprintf(preset->id, sizeof(preset->id), "u-%d", id);
        BOOL used = FALSE;
        for (int i = 0; i < a->user_preset_count; i++)
            if (_stricmp(a->user_presets[i].id, preset->id) == 0) used = TRUE;
        if (!used) {
            a->user_presets[a->user_preset_count++] = *preset;
            as_settings_apply_preset(&st->cfg, preset);
            sp_commit(st);
            return TRUE;
        }
    }
    return FALSE;
}

static void save_current_preset(SpState *st)
{
    AsAppearancePreset p;
    as_settings_capture_preset(&st->cfg, &p);
    lstrcpynW(p.name, L"\u6211\u7684\u5916\u89c2", ARRAYSIZE(p.name));
    if (sp_prompt_fields(st, L"\u5b58\u4e3a\u9884\u8bbe", L"\u540d\u79f0", p.name, ARRAYSIZE(p.name), NULL, NULL, 0) && p.name[0])
        store_preset(st, &p);
}

static void delete_preset(SpState *st, int user_index)
{
    AsAppearanceConfig *a = &st->cfg.appearance;
    memmove(&a->user_presets[user_index], &a->user_presets[user_index + 1],
        (size_t)(a->user_preset_count - user_index - 1) * sizeof(a->user_presets[0]));
    memset(&a->user_presets[--a->user_preset_count], 0, sizeof(a->user_presets[0]));
    memcpy(a->preset, "custom", sizeof("custom"));
    sp_commit(st);
}

static void reset_appearance(void *ctx)
{
    SpState *st = (SpState *)ctx;
    as_surface_style_defaults(&st->cfg.appearance.menu_bar, FALSE);
    as_surface_style_defaults(&st->cfg.appearance.dock, TRUE);
    st->cfg.appearance.linked = FALSE;
    sp_preview_change(st, AS_PREVIEW_MENU | AS_PREVIEW_DOCK, TRUE);
}

void page_appearance(SpState *st)
{
    AsConfig *cfg = &st->cfg;
    AsAppearanceConfig *a = &cfg->appearance;
    ui_title(st, L"\u5916\u89c2");

    float w = fminf(st->w, S(st, 520));
    float h = w * 9 / 16;
    sp_draw_desktop_preview(st, st->x0 + (st->w - w) / 2, st->y, w, h,
        &a->menu_bar, &a->dock, cfg->menu_bar.height, cfg->dock.icon_size);
    st->y += h + S(st, 16);

    int n = AS_BUILTIN_PRESET_COUNT + a->user_preset_count;
    AsAppearancePreset presets[AS_BUILTIN_PRESET_COUNT + AS_MAX_USER_PRESETS];
    const wchar_t *names[ARRAYSIZE(presets)];
    int selected = -1;
    for (int i = 0; i < n; i++) {
        if (i < AS_BUILTIN_PRESET_COUNT) as_settings_builtin_preset(i, &presets[i]);
        else presets[i] = a->user_presets[i - AS_BUILTIN_PRESET_COUNT];
        names[i] = presets[i].name;
        if (as_settings_matches_preset(cfg, &presets[i]) &&
            (selected < 0 || _stricmp(a->preset, presets[i].id) == 0)) selected = i;
    }

    ui_caption(st, selected < 0 ? L"\u9884\u8bbe \u00b7 \u81ea\u5b9a\u4e49" : L"\u9884\u8bbe");
    int chosen = ui_preset_cards(st, k_preset_row, names, n, selected, paint_preset, presets,
        a->user_preset_count < AS_MAX_USER_PRESETS ? L"\u5b58\u4e3a\u9884\u8bbe" : NULL);
    if (chosen >= 0 && chosen < n) {
        as_settings_apply_preset(cfg, &presets[chosen]);
        sp_commit(st);
    } else if (chosen == n) {
        save_current_preset(st);
    }
    if (selected >= AS_BUILTIN_PRESET_COUNT) {
        static const wchar_t *const manage[] = {L"\u91cd\u547d\u540d\u9884\u8bbe\u2026", L"\u5220\u9664\u9884\u8bbe"};
        int action = ui_buttons(st, manage, ARRAYSIZE(manage), 2, 0);
        int index = selected - AS_BUILTIN_PRESET_COUNT;
        if (action == 0) {
            wchar_t name[ARRAYSIZE(a->user_presets[0].name)];
            lstrcpynW(name, a->user_presets[index].name, ARRAYSIZE(name));
            if (sp_prompt_fields(st, L"\u91cd\u547d\u540d\u9884\u8bbe", L"\u540d\u79f0", name, ARRAYSIZE(name), NULL, NULL, 0) && name[0]) {
                lstrcpynW(a->user_presets[index].name, name, ARRAYSIZE(a->user_presets[index].name));
                sp_commit(st);
            }
        } else if (action == 1) {
            delete_preset(st, index);
        }
    }

    ui_group_begin(st);
    if (ui_toggle(st, L"\u83dc\u5355\u680f\u4e0e Dock \u4f7f\u7528\u76f8\u540c\u5916\u89c2", NULL, &a->linked)) {
        if (a->linked) {
            if (st->appearance_target) a->menu_bar = a->dock;
            else a->dock = a->menu_bar;
        }
        sp_preview_change(st, AS_PREVIEW_MENU | AS_PREVIEW_DOCK, TRUE);
    }
    static const wchar_t *const targets[] = {L"\u83dc\u5355\u680f", L"Dock"};
    if (!a->linked) ui_segmented(st, L"\u7f16\u8f91", NULL, targets, ARRAYSIZE(targets), &st->appearance_target);
    ui_group_end(st);

    AsSurfaceStyle *style = st->appearance_target ? &a->dock : &a->menu_bar;
    ui_caption(st, L"\u6750\u8d28");
    ui_group_begin(st);
    static const wchar_t *const materials[] = {L"\u7eaf\u8272", L"\u534a\u900f\u660e", L"\u6bdb\u73bb\u7483", L"\u4e9a\u514b\u529b", L"\u6db2\u6001\u73bb\u7483", L"\u5168\u900f\u660e"};
    int material = ui_material_cards(st, materials, ARRAYSIZE(materials), style->material, paint_material, style);
    if (material >= 0 && material != (int)style->material) {
        select_material(style, (AsMaterial)material);
        update_style(st, style, TRUE);
    }
    ui_group_end(st);

    ui_caption(st, L"\u989c\u8272");
    ui_group_begin(st);
    if (style->material != AS_MAT_CLEAR) {
        BOOL final = FALSE;
        AsColor custom = style->tint_custom;
        BOOL cancelled = st->picker.owner == k_style_picker && st->picker.result == SP_PICK_CANCEL;
        int next = ui_swatches(st, L"\u8272\u8c03", NULL, k_style_picker, style_swatch(st, style), &custom,
            SP_SW_AUTO | SP_SW_ACCENT | SP_SW_CUSTOM, &final);
        if (next != SP_SWATCH_NONE) {
            style->tint_mode = next == SP_SWATCH_AUTO ? AS_TINT_AUTO :
                (next == SP_SWATCH_ACCENT ? AS_TINT_ACCENT : AS_TINT_CUSTOM);
            style->tint_custom = next >= 0 ? sp_swatch_color(next, st->dark) : custom;
            update_style(st, style, final);
            if (cancelled) sp_preview_cancel(st);
        }
        style_slider(st, style, &style->opacity, L"\u4e0d\u900f\u660e\u5ea6", 100, fmt_percent);
    }
    static const wchar_t *const fg_modes[] = {L"\u81ea\u52a8", L"\u6d45\u8272", L"\u6df1\u8272"};
    int fg = style->foreground;
    if (ui_segmented(st, L"\u524d\u666f\u989c\u8272", NULL, fg_modes, ARRAYSIZE(fg_modes), &fg)) {
        style->foreground = (AsForegroundMode)fg;
        update_style(st, style, TRUE);
    }
    ui_group_end(st);

    if (style->material != AS_MAT_CLEAR) {
        ui_caption(st, L"\u5f62\u72b6\u4e0e\u8d28\u611f");
        ui_group_begin(st);
        if (st->appearance_target || a->linked || cfg->menu_bar.floating)
            style_slider(st, style, &style->corner_radius, L"\u5706\u89d2", 32, fmt_dp);
        if (ui_toggle(st, L"\u63cf\u8fb9", NULL, &style->border)) update_style(st, style, TRUE);
        SpReveal reveal;
        if (ui_reveal_begin(st, k_reveal_border, style->border, &reveal)) {
            style_slider(st, style, &style->border_opacity, L"\u63cf\u8fb9\u4e0d\u900f\u660e\u5ea6", 100, fmt_percent);
            ui_reveal_end(st, &reveal);
        }
        if (st->appearance_target || a->linked || cfg->menu_bar.floating)
            style_slider(st, style, &style->shadow, L"\u9634\u5f71", 100, fmt_percent);
        if (ui_reveal_begin(st, k_reveal_glass, style->material == AS_MAT_LIQUID_GLASS, &reveal)) {
            style_slider(st, style, &style->highlight, L"\u9ad8\u5149", 100, fmt_percent);
            style_slider(st, style, &style->edge_thickness, L"\u8fb9\u7f18\u539a\u5ea6", 100, fmt_percent);
            if ((st->appearance_target || a->linked) &&
                ui_toggle(st, L"\u8ddf\u968f\u9f20\u6807\u9ad8\u5149", NULL, &style->cursor_highlight)) update_style(st, style, TRUE);
            ui_reveal_end(st, &reveal);
        }
        if (ui_reveal_begin(st, k_reveal_noise, style->material == AS_MAT_ACRYLIC, &reveal)) {
            style_slider(st, style, &style->noise, L"\u566a\u70b9", 100, fmt_percent);
            ui_reveal_end(st, &reveal);
        }
        ui_group_end(st);
    }

    AsSurfaceResolved resolved;
    as_surface_resolve(style, &st->preview_env, st->appearance_target, st->dpi, &resolved);
    if (resolved.fallback_reason && ui_infobar(st, SP_INFO, resolved.fallback_reason, L"\u6253\u5f00 Windows \u8bbe\u7f6e") && !st->selftest)
        ShellExecuteW(st->hwnd, L"open", L"ms-settings:personalization-colors", NULL, NULL, SW_SHOWNORMAL);

    static const wchar_t *const buttons[] = {L"\u5bfc\u5165\u2026", L"\u5bfc\u51fa\u2026", L"\u6062\u590d\u9ed8\u8ba4\u2026"};
    int action = ui_buttons(st, buttons, ARRAYSIZE(buttons), 0, 0);
    if (action == 2) {
        sp_confirm(st, L"\u6062\u590d\u9ed8\u8ba4\u5916\u89c2\uff1f", L"\u83dc\u5355\u680f\u548c Dock \u7684\u6750\u8d28\u5c06\u6062\u590d\u4e3a\u9ed8\u8ba4\u503c\u3002", L"\u6062\u590d", FALSE, reset_appearance);
    } else if (action >= 0 && !st->selftest) {
        wchar_t path[AS_PATH_CAP] = {0};
        if (!pick_theme_file(st, action == 1, path, ARRAYSIZE(path))) return;
        AsAppearancePreset p;
        if (action == 0) {
            if (as_aquatheme_load(path, &p)) store_preset(st, &p);
            else sp_notice(st, L"\u4e3b\u9898\u6587\u4ef6\u65e0\u6548\uff0c\u672a\u5bfc\u5165");
        } else {
            as_settings_capture_preset(cfg, &p);
            lstrcpynW(p.name, selected >= 0 ? presets[selected].name : L"AquaShell \u5916\u89c2", ARRAYSIZE(p.name));
            sp_notice(st, as_aquatheme_save(path, &p) ? L"\u4e3b\u9898\u5df2\u5bfc\u51fa" : L"\u5bfc\u51fa\u5931\u8d25");
        }
    }
}
