#include "config.h"
#include "paths.h"
#include "log.h"
#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

static const char k_default_notes_hotkey[] = "Alt+N";

static int ascii_icmp(const char *a, const char *b)
{
    if (!a || !b) return a == b ? 0 : (a ? 1 : -1);
    while (*a && *b) {
        int d = tolower((unsigned char)*a) - tolower((unsigned char)*b);
        if (d != 0) return d;
        a++;
        b++;
    }
    return tolower((unsigned char)*a) - tolower((unsigned char)*b);
}

static void copy_ascii(char *dst, size_t cap, const char *src)
{
    if (!dst || cap == 0) return;
    if (!src) {
        dst[0] = 0;
        return;
    }
    size_t n = strlen(src);
    if (n >= cap) n = cap - 1;
    memcpy(dst, src, n);
    dst[n] = 0;
}

static void copy_wide_from_utf8(wchar_t *dst, size_t cap, const char *utf8)
{
    if (!dst || cap == 0) return;
    dst[0] = 0;
    if (!utf8 || !utf8[0]) return;
    int written = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, dst, (int)cap);
    if (written <= 0) {
        dst[cap - 1] = 0;
    }
}

void as_config_init_notes_pin(AsPinnedApp *pin)
{
    *pin = (AsPinnedApp){
        .id = AS_DOCK_NOTES_PIN_ID, .name = L"\x4FBF\x7B7E", .kind = L"internal",
        .target = AS_DOCK_NOTES_TARGET, .icon_cache_key = L"internal.notes", .zone = L"apps",
    };
}

BOOL as_config_is_notes_pin(const AsPinnedApp *pin)
{
    return _wcsicmp(pin->id, AS_DOCK_NOTES_PIN_ID) == 0 ||
        (_wcsicmp(pin->kind, L"internal") == 0 && _wcsicmp(pin->target, AS_DOCK_NOTES_TARGET) == 0);
}

static BOOL is_legacy_notepad_pin(const AsPinnedApp *pin, const wchar_t *system_notepad)
{
    if (_wcsicmp(pin->zone, L"files") == 0) return FALSE;
    static const wchar_t notepad_aumid[] = L"Microsoft.WindowsNotepad_8wekyb3d8bbwe!App";
    return _wcsicmp(pin->id, L"app.notepad") == 0 ||
        _wcsicmp(pin->id, L"pin:af:Microsoft.WindowsNotepad_8wekyb3d8bbwe!App") == 0 ||
        _wcsicmp(pin->app_user_model_id, notepad_aumid) == 0 ||
        _wcsicmp(pin->target, L"shell:AppsFolder\\Microsoft.WindowsNotepad_8wekyb3d8bbwe!App") == 0 ||
        _wcsicmp(pin->target, L"notepad.exe") == 0 ||
        (*system_notepad && _wcsicmp(pin->target, system_notepad) == 0);
}

BOOL as_config_upgrade_dock_notes(AsConfig *cfg)
{
    if (!cfg || cfg->dock.notes_pin_migrated) return FALSE;
    AsDockConfig *dock = &cfg->dock;
    dock->notes_pin_migrated = TRUE;

    wchar_t system_notepad[AS_PATH_CAP] = {0};
    DWORD path_len = ExpandEnvironmentStringsW(L"%SystemRoot%\\System32\\notepad.exe",
        system_notepad, ARRAYSIZE(system_notepad));
    if (!path_len || path_len >= ARRAYSIZE(system_notepad)) system_notepad[0] = 0;
    int replace_at = -1;
    for (int i = 0; i < dock->pinned_count; i++) {
        if (is_legacy_notepad_pin(&dock->pinned[i], system_notepad)) {
            replace_at = i;
            break;
        }
    }
    if (replace_at < 0) return TRUE;

    int kept = 0;
    for (int i = 0; i < dock->pinned_count; i++) {
        const AsPinnedApp *pin = &dock->pinned[i];
        if (i == replace_at) {
            as_config_init_notes_pin(&dock->pinned[kept++]);
        } else if (!as_config_is_notes_pin(pin) && !is_legacy_notepad_pin(pin, system_notepad)) {
            if (kept != i) dock->pinned[kept] = *pin;
            kept++;
        }
    }
    dock->pinned_count = kept;
    return TRUE;
}

void as_config_init_defaults(AsConfig *cfg)
{
    if (!cfg) return;
    memset(cfg, 0, sizeof(*cfg));

    cfg->schema_version = AS_CONFIG_SCHEMA_VERSION;

    copy_ascii(cfg->general.language, sizeof(cfg->general.language), "zh-CN");
    cfg->general.theme = AS_THEME_SYSTEM;
    cfg->general.start_on_boot = FALSE;
    cfg->general.hide_system_taskbar = TRUE;
    cfg->general.restore_taskbar_on_exit = TRUE;
    cfg->general.disable_animations = FALSE;
    cfg->general.first_run_completed = FALSE;
    cfg->general.quick_look = TRUE;

    cfg->appearance.linked = TRUE;
    as_surface_style_defaults(&cfg->appearance.menu_bar, FALSE);
    as_surface_style_defaults(&cfg->appearance.dock, TRUE);
    copy_ascii(cfg->appearance.preset, sizeof(cfg->appearance.preset), "custom");
    copy_ascii(cfg->appearance.accent_color, sizeof(cfg->appearance.accent_color), "system");

    cfg->dock.icon_size = 48;
    cfg->dock.padding = AS_DOCK_PADDING_STANDARD;
    cfg->dock.magnification_enabled = TRUE;
    cfg->dock.magnification_max_scale = 1.8;
    cfg->dock.magnification_range = 2;
    cfg->dock.auto_hide = FALSE;
    if ((unsigned)cfg->dock.badge_style > AS_BADGE_DOT_ONLY) cfg->dock.badge_style = AS_BADGE_AUTO;
    if ((unsigned)cfg->dock.badge_bounce > AS_BADGE_BOUNCE_OFF) cfg->dock.badge_bounce = AS_BADGE_BOUNCE_ONCE;
    if ((unsigned)cfg->menu_bar.tray_attention_style > AS_TRAY_ATTENTION_OFF) {
        cfg->menu_bar.tray_attention_style = AS_TRAY_ATTENTION_DOT;
    }
    copy_ascii(cfg->dock.position, sizeof(cfg->dock.position), "bottom");
    cfg->dock.avoid_desktop_icons = TRUE;
    cfg->dock.auto_arrange_new_icons_right = FALSE;
    cfg->dock.monitor = AS_MONITOR_PRIMARY;
    cfg->dock.show_running_indicator = TRUE;
    cfg->dock.jump_lists = TRUE;
    cfg->dock.jump_list_max_per_category = 10;
    cfg->dock.badges = TRUE;
    cfg->dock.badge_style = AS_BADGE_AUTO;
    cfg->dock.badge_bounce = AS_BADGE_BOUNCE_ONCE;
    cfg->dock.show_recycle_bin = TRUE;
    cfg->dock.show_unpinned_running_apps = TRUE;
    cfg->dock.click_minimizes_if_frontmost = TRUE;
    cfg->dock.window_animation = AS_DOCK_WINDOW_ANIMATION_SCALE;
    cfg->dock.badge_source_tray = TRUE;
    cfg->dock.badge_source_flash = TRUE;
    cfg->dock.badge_source_overlay = TRUE;
    cfg->dock.badge_source_title = TRUE;
    {
        static const wchar_t *k_title_apps[] = {
            L"msedge.exe", L"chrome.exe", L"outlook.exe", L"teams.exe", L"thunderbird.exe"
        };
        cfg->dock.badge_title_app_count = (int)ARRAYSIZE(k_title_apps);
        for (int i = 0; i < (int)ARRAYSIZE(k_title_apps); i++) {
            lstrcpynW(cfg->dock.badge_title_apps[i], k_title_apps[i], ARRAYSIZE(cfg->dock.badge_title_apps[i]));
        }
    }
    cfg->dock.badge_alias_count = 0;

    cfg->dock.pinned_count = 4;
    cfg->dock.notes_pin_migrated = TRUE;
    lstrcpynW(cfg->dock.pinned[0].id, L"app.launchpad", ARRAYSIZE(cfg->dock.pinned[0].id));
    lstrcpynW(cfg->dock.pinned[0].name, L"\x542F\x52A8\x53F0", ARRAYSIZE(cfg->dock.pinned[0].name));
    lstrcpynW(cfg->dock.pinned[0].kind, L"internal", ARRAYSIZE(cfg->dock.pinned[0].kind));
    lstrcpynW(cfg->dock.pinned[0].target, L"launchpad", ARRAYSIZE(cfg->dock.pinned[0].target));
    lstrcpynW(cfg->dock.pinned[0].icon_cache_key, L"internal.launchpad", ARRAYSIZE(cfg->dock.pinned[0].icon_cache_key));
    cfg->dock.pinned[0].show_in_launchpad = TRUE;

    lstrcpynW(cfg->dock.pinned[1].id, L"app.explorer", ARRAYSIZE(cfg->dock.pinned[1].id));
    lstrcpynW(cfg->dock.pinned[1].name, L"\x6587\x4EF6\x8D44\x6E90\x7BA1\x7406\x5668", ARRAYSIZE(cfg->dock.pinned[1].name));
    lstrcpynW(cfg->dock.pinned[1].kind, L"shell", ARRAYSIZE(cfg->dock.pinned[1].kind));
    lstrcpynW(cfg->dock.pinned[1].target, L"explorer.exe", ARRAYSIZE(cfg->dock.pinned[1].target));
    lstrcpynW(cfg->dock.pinned[1].app_user_model_id, L"Microsoft.Windows.Explorer", ARRAYSIZE(cfg->dock.pinned[1].app_user_model_id));
    lstrcpynW(cfg->dock.pinned[1].icon_cache_key, L"explorer.exe", ARRAYSIZE(cfg->dock.pinned[1].icon_cache_key));
    cfg->dock.pinned[1].show_in_launchpad = TRUE;

    as_config_init_notes_pin(&cfg->dock.pinned[2]);

    lstrcpynW(cfg->dock.pinned[3].id, L"app.settings", ARRAYSIZE(cfg->dock.pinned[3].id));
    lstrcpynW(cfg->dock.pinned[3].name, L"AquaShell \x8BBE\x7F6E", ARRAYSIZE(cfg->dock.pinned[3].name));
    lstrcpynW(cfg->dock.pinned[3].kind, L"internal", ARRAYSIZE(cfg->dock.pinned[3].kind));
    lstrcpynW(cfg->dock.pinned[3].target, L"settings", ARRAYSIZE(cfg->dock.pinned[3].target));
    lstrcpynW(cfg->dock.pinned[3].icon_cache_key, L"internal.settings", ARRAYSIZE(cfg->dock.pinned[3].icon_cache_key));
    cfg->dock.pinned[3].show_in_launchpad = TRUE;

    cfg->menu_bar.enabled = TRUE;
    cfg->menu_bar.height = 28;
    cfg->menu_bar.monitor = AS_MONITOR_PRIMARY;
    lstrcpynW(cfg->menu_bar.clock_format, L"ddd M\x6708" L"d\x65E5 HH:mm", ARRAYSIZE(cfg->menu_bar.clock_format));
    cfg->menu_bar.show_seconds = FALSE;
    cfg->menu_bar.tray_icons = TRUE;
    cfg->menu_bar.tray_attention_style = AS_TRAY_ATTENTION_DOT;
    cfg->menu_bar.tray_layout_count = 0;
    copy_ascii(cfg->menu_bar.tray_new_icon_placement, sizeof(cfg->menu_bar.tray_new_icon_placement), "visibleLeft");
    static const char *const k_default_items[] = { "input", "focus", "volume", "network", "battery", "settings", "clock" };
    cfg->menu_bar.item_count = (int)ARRAYSIZE(k_default_items);
    for (int i = 0; i < cfg->menu_bar.item_count; i++) {
        copy_ascii(cfg->menu_bar.items[i], sizeof(cfg->menu_bar.items[i]), k_default_items[i]);
    }
    cfg->menu_bar.items_revision = AS_MENUBAR_ITEMS_REVISION;
    static const char *const k_default_cc[] = { "wifi", "bluetooth", "focus", "dark", "brightness", "volume" };
    cfg->menu_bar.cc_module_count = (int)ARRAYSIZE(k_default_cc);
    for (int i = 0; i < cfg->menu_bar.cc_module_count; i++) {
        copy_ascii(cfg->menu_bar.cc_modules[i], sizeof(cfg->menu_bar.cc_modules[i]), k_default_cc[i]);
    }

    cfg->launchpad.columns = 7;
    cfg->launchpad.rows = 5;
    copy_ascii(cfg->launchpad.open_with, sizeof(cfg->launchpad.open_with), "hotkey-or-dock");
    copy_ascii(cfg->launchpad.hotkey, sizeof(cfg->launchpad.hotkey), "Ctrl+Alt+L");
    copy_ascii(cfg->launchpad.click_to_open, sizeof(cfg->launchpad.click_to_open), "single");
    cfg->launchpad.show_all_shortcuts = FALSE;

    copy_ascii(cfg->spotlight.hotkey, sizeof(cfg->spotlight.hotkey), "Alt+Space");
    cfg->spotlight.search_files = TRUE;
    cfg->spotlight.search_depth = 4;
    cfg->spotlight.max_index_entries = 80000;
    cfg->spotlight.path_count = 4;
    lstrcpynW(cfg->spotlight.paths[0], L"Desktop", ARRAYSIZE(cfg->spotlight.paths[0]));
    lstrcpynW(cfg->spotlight.paths[1], L"Documents", ARRAYSIZE(cfg->spotlight.paths[1]));
    lstrcpynW(cfg->spotlight.paths[2], L"Downloads", ARRAYSIZE(cfg->spotlight.paths[2]));
    lstrcpynW(cfg->spotlight.paths[3], L"Pictures", ARRAYSIZE(cfg->spotlight.paths[3]));
    cfg->spotlight.enable_calculator = TRUE;
    cfg->spotlight.disable_in_fullscreen = FALSE;

    copy_ascii(cfg->notes.hotkey, sizeof(cfg->notes.hotkey), k_default_notes_hotkey);

    cfg->recent.count = 0;
}

static void preset_size_defaults(AsAppearancePreset *p)
{
    p->dock_icon_size = 48;
    p->dock_magnification_max_scale = 1.8;
    copy_ascii(p->dock_padding, sizeof(p->dock_padding), "standard");
    p->menu_bar_height = 28;
}

static void normalize_preset(AsAppearancePreset *p)
{
    as_surface_style_normalize(&p->menu_bar);
    as_surface_style_normalize(&p->dock);
    p->dock_icon_size = as_dock_icon_size_normalize(p->dock_icon_size);
    if (!isfinite(p->dock_magnification_max_scale) || p->dock_magnification_max_scale < 1.0) {
        p->dock_magnification_max_scale = 1.0;
    } else if (p->dock_magnification_max_scale > 2.5) {
        p->dock_magnification_max_scale = 2.5;
    }
    const char *padding = "standard";
    if (ascii_icmp(p->dock_padding, "compact") == 0) padding = "compact";
    else if (ascii_icmp(p->dock_padding, "roomy") == 0) padding = "roomy";
    copy_ascii(p->dock_padding, sizeof(p->dock_padding), padding);
    if (p->menu_bar_height < 24) p->menu_bar_height = 24;
    if (p->menu_bar_height > 40) p->menu_bar_height = 40;
}

static void normalize_appearance(AsAppearanceConfig *a)
{
    a->linked = a->linked ? TRUE : FALSE;
    as_surface_style_normalize(&a->menu_bar);
    as_surface_style_normalize(&a->dock);
    if (!a->preset[0]) copy_ascii(a->preset, sizeof(a->preset), "custom");
    if (ascii_icmp(a->accent_color, "system") != 0 && !as_surface_parse_hex_color(a->accent_color, NULL)) {
        copy_ascii(a->accent_color, sizeof(a->accent_color), "system");
    }
    if (a->recent_color_count < 0) a->recent_color_count = 0;
    if (a->recent_color_count > 8) a->recent_color_count = 8;
    int kept_colors = 0;
    for (int i = 0; i < a->recent_color_count; i++) {
        if (!as_surface_parse_hex_color(a->recent_colors[i], NULL)) continue;
        if (kept_colors != i) memcpy(a->recent_colors[kept_colors], a->recent_colors[i], sizeof(a->recent_colors[i]));
        kept_colors++;
    }
    for (int i = kept_colors; i < 8; i++) memset(a->recent_colors[i], 0, sizeof(a->recent_colors[i]));
    a->recent_color_count = kept_colors;

    if (a->user_preset_count < 0) a->user_preset_count = 0;
    if (a->user_preset_count > AS_MAX_USER_PRESETS) a->user_preset_count = AS_MAX_USER_PRESETS;
    for (int i = 0; i < a->user_preset_count; i++) {
        AsAppearancePreset *p = &a->user_presets[i];
        normalize_preset(p);
        if (!p->id[0]) snprintf(p->id, sizeof(p->id), "u-%d", i + 1);
    }
}

static int menubar_item_index(const AsMenuBarConfig *m, const char *id)
{
    for (int i = 0; i < m->item_count; i++) {
        if (ascii_icmp(m->items[i], id) == 0) return i;
    }
    return -1;
}

static void menubar_insert_item(AsMenuBarConfig *m, int at, const char *id)
{
    if (m->item_count >= AS_MAX_MENUBAR_ITEMS || menubar_item_index(m, id) >= 0) return;
    if (at < 0 || at > m->item_count) at = m->item_count;
    for (int i = m->item_count; i > at; i--) memcpy(m->items[i], m->items[i - 1], sizeof(m->items[i]));
    copy_ascii(m->items[at], sizeof(m->items[at]), id);
    m->item_count++;
}

/* Configs written before revision 2 never offered the input-method and settings items. */
static void migrate_menubar_items(AsMenuBarConfig *m)
{
    menubar_insert_item(m, 0, "input");
    menubar_insert_item(m, menubar_item_index(m, "clock"), "settings");
}

void as_config_normalize(AsConfig *cfg)
{
    if (!cfg) return;

    cfg->schema_version = AS_CONFIG_SCHEMA_VERSION;
    if (!cfg->general.language[0]) {
        copy_ascii(cfg->general.language, sizeof(cfg->general.language), "zh-CN");
    }
    if (cfg->general.theme != AS_THEME_SYSTEM &&
        cfg->general.theme != AS_THEME_LIGHT &&
        cfg->general.theme != AS_THEME_DARK) {
        cfg->general.theme = AS_THEME_SYSTEM;
    }

    normalize_appearance(&cfg->appearance);

    cfg->dock.icon_size = as_dock_icon_size_normalize(cfg->dock.icon_size);
    cfg->dock.magnification_max_scale = as_dock_mag_scale_normalize(cfg->dock.magnification_max_scale);
    if ((unsigned)cfg->dock.padding > AS_DOCK_PADDING_ROOMY) cfg->dock.padding = AS_DOCK_PADDING_STANDARD;
    if (cfg->dock.magnification_range < 1) cfg->dock.magnification_range = 1;
    if (cfg->dock.magnification_range > 3) cfg->dock.magnification_range = 3;
    if ((unsigned)cfg->dock.window_animation > AS_DOCK_WINDOW_ANIMATION_OFF) {
        cfg->dock.window_animation = AS_DOCK_WINDOW_ANIMATION_SCALE;
    }

    copy_ascii(cfg->dock.position, sizeof(cfg->dock.position),
        as_dock_position_name(as_dock_position_from_name(cfg->dock.position)));
    if ((unsigned)cfg->dock.jump_list_method > AS_JUMP_LIST_FILES) cfg->dock.jump_list_method = AS_JUMP_LIST_AUTO;
    if (cfg->dock.jump_list_max_per_category < 1 || cfg->dock.jump_list_max_per_category > 10) {
        cfg->dock.jump_list_max_per_category = 10;
    }
    if (cfg->dock.monitor != AS_MONITOR_PRIMARY && cfg->dock.monitor != AS_MONITOR_CURSOR) {
        cfg->dock.monitor = AS_MONITOR_PRIMARY;
    }

    if (cfg->dock.pinned_count < 0) cfg->dock.pinned_count = 0;
    if (cfg->dock.pinned_count > AS_MAX_PINNED_APPS) cfg->dock.pinned_count = AS_MAX_PINNED_APPS;
    int valid_pins = 0;
    for (int i = 0; i < cfg->dock.pinned_count; i++) {
        const wchar_t *id = cfg->dock.pinned[i].id;
        while (*id == L' ' || *id == L'\t') id++;
        if (!*id) continue;
        if (!cfg->dock.pinned[i].kind[0]) {
            lstrcpynW(cfg->dock.pinned[i].kind, L"exe", ARRAYSIZE(cfg->dock.pinned[i].kind));
        }
        if (_wcsicmp(cfg->dock.pinned[i].zone, L"files") == 0) {
            lstrcpynW(cfg->dock.pinned[i].zone, L"files", ARRAYSIZE(cfg->dock.pinned[i].zone));
        } else {
            lstrcpynW(cfg->dock.pinned[i].zone, L"apps", ARRAYSIZE(cfg->dock.pinned[i].zone));
        }
        if (cfg->dock.pinned[i].folder_display[0]) {
            if (_wcsicmp(cfg->dock.pinned[i].folder_display, L"folder") == 0) {
                lstrcpynW(cfg->dock.pinned[i].folder_display, L"folder", ARRAYSIZE(cfg->dock.pinned[i].folder_display));
            } else {
                lstrcpynW(cfg->dock.pinned[i].folder_display, L"stack", ARRAYSIZE(cfg->dock.pinned[i].folder_display));
            }
        }
        if (cfg->dock.pinned[i].folder_sort[0]) {
            if (_wcsicmp(cfg->dock.pinned[i].folder_sort, L"name") == 0) {
                lstrcpynW(cfg->dock.pinned[i].folder_sort, L"name", ARRAYSIZE(cfg->dock.pinned[i].folder_sort));
            } else if (_wcsicmp(cfg->dock.pinned[i].folder_sort, L"created") == 0) {
                lstrcpynW(cfg->dock.pinned[i].folder_sort, L"created", ARRAYSIZE(cfg->dock.pinned[i].folder_sort));
            } else if (_wcsicmp(cfg->dock.pinned[i].folder_sort, L"kind") == 0) {
                lstrcpynW(cfg->dock.pinned[i].folder_sort, L"kind", ARRAYSIZE(cfg->dock.pinned[i].folder_sort));
            } else {
                lstrcpynW(cfg->dock.pinned[i].folder_sort, L"modified", ARRAYSIZE(cfg->dock.pinned[i].folder_sort));
            }
        }
        if (cfg->dock.pinned[i].folder_color[0]) {
            static const wchar_t *const k_fcolors[] = {
                L"auto", L"blue", L"teal", L"green", L"yellow", L"orange", L"red", L"purple", L"gray", L"system"
            };
            const wchar_t *matched = L"auto";
            for (size_t c = 0; c < ARRAYSIZE(k_fcolors); c++) {
                if (_wcsicmp(cfg->dock.pinned[i].folder_color, k_fcolors[c]) == 0) {
                    matched = k_fcolors[c];
                    break;
                }
            }
            lstrcpynW(cfg->dock.pinned[i].folder_color, matched, ARRAYSIZE(cfg->dock.pinned[i].folder_color));
        }
        if (cfg->dock.pinned[i].folder_click[0]) {
            if (_wcsicmp(cfg->dock.pinned[i].folder_click, L"open") == 0) {
                lstrcpynW(cfg->dock.pinned[i].folder_click, L"open", ARRAYSIZE(cfg->dock.pinned[i].folder_click));
            } else {
                lstrcpynW(cfg->dock.pinned[i].folder_click, L"popup", ARRAYSIZE(cfg->dock.pinned[i].folder_click));
            }
        }
        if (valid_pins != i) {
            cfg->dock.pinned[valid_pins] = cfg->dock.pinned[i];
        }
        valid_pins++;
    }
    cfg->dock.pinned_count = valid_pins;

    cfg->menu_bar.floating = cfg->menu_bar.floating ? TRUE : FALSE;
    if (cfg->menu_bar.height < 24) cfg->menu_bar.height = 24;
    if (cfg->menu_bar.height > 40) cfg->menu_bar.height = 40;
    if (cfg->menu_bar.monitor != AS_MONITOR_PRIMARY && cfg->menu_bar.monitor != AS_MONITOR_CURSOR) {
        cfg->menu_bar.monitor = AS_MONITOR_PRIMARY;
    }
    if (!cfg->menu_bar.clock_format[0]) {
        lstrcpynW(cfg->menu_bar.clock_format, L"ddd M\x6708" L"d\x65E5 HH:mm", ARRAYSIZE(cfg->menu_bar.clock_format));
    }
    if (cfg->menu_bar.item_count < 0) cfg->menu_bar.item_count = 0;
    if (cfg->menu_bar.item_count > AS_MAX_MENUBAR_ITEMS) cfg->menu_bar.item_count = AS_MAX_MENUBAR_ITEMS;
    if (cfg->menu_bar.items_revision < AS_MENUBAR_ITEMS_REVISION) {
        migrate_menubar_items(&cfg->menu_bar);
    }
    cfg->menu_bar.items_revision = AS_MENUBAR_ITEMS_REVISION;
    cfg->menu_bar.items_revision_seen = FALSE;
    if (cfg->menu_bar.cc_module_count < 0) cfg->menu_bar.cc_module_count = 0;
    if (cfg->menu_bar.cc_module_count > AS_MAX_CC_MODULES) cfg->menu_bar.cc_module_count = AS_MAX_CC_MODULES;

    if (ascii_icmp(cfg->menu_bar.tray_new_icon_placement, "hidden") == 0) {
        copy_ascii(cfg->menu_bar.tray_new_icon_placement, sizeof(cfg->menu_bar.tray_new_icon_placement), "hidden");
    } else {
        copy_ascii(cfg->menu_bar.tray_new_icon_placement, sizeof(cfg->menu_bar.tray_new_icon_placement), "visibleLeft");
    }

    if (cfg->menu_bar.tray_layout_count < 0) cfg->menu_bar.tray_layout_count = 0;
    if (cfg->menu_bar.tray_layout_count > AS_MAX_TRAY_LAYOUT) cfg->menu_bar.tray_layout_count = AS_MAX_TRAY_LAYOUT;
    int valid_tray = 0;
    for (int i = 0; i < cfg->menu_bar.tray_layout_count; i++) {
        const wchar_t *k = cfg->menu_bar.tray_layout[i].key;
        while (*k == L' ' || *k == L'\t') k++;
        if (!*k) continue;
        BOOL dup = FALSE;
        for (int j = 0; j < valid_tray; j++) {
            if (_wcsicmp(cfg->menu_bar.tray_layout[j].key, cfg->menu_bar.tray_layout[i].key) == 0) {
                dup = TRUE;
                break;
            }
        }
        if (dup) continue;
        cfg->menu_bar.tray_layout[i].hidden = cfg->menu_bar.tray_layout[i].hidden ? TRUE : FALSE;
        if (valid_tray != i) {
            cfg->menu_bar.tray_layout[valid_tray] = cfg->menu_bar.tray_layout[i];
        }
        valid_tray++;
    }
    cfg->menu_bar.tray_layout_count = valid_tray;

    if (cfg->launchpad.columns < 4) cfg->launchpad.columns = 4;
    if (cfg->launchpad.columns > 10) cfg->launchpad.columns = 10;
    if (cfg->launchpad.rows < 2) cfg->launchpad.rows = 2;
    if (cfg->launchpad.rows > 8) cfg->launchpad.rows = 8;
    if (!cfg->launchpad.open_with[0]) {
        copy_ascii(cfg->launchpad.open_with, sizeof(cfg->launchpad.open_with), "hotkey-or-dock");
    }
    if (!cfg->launchpad.hotkey[0]) {
        copy_ascii(cfg->launchpad.hotkey, sizeof(cfg->launchpad.hotkey), "Ctrl+Alt+L");
    }
    if (ascii_icmp(cfg->launchpad.click_to_open, "single") != 0 &&
        ascii_icmp(cfg->launchpad.click_to_open, "double") != 0) {
        copy_ascii(cfg->launchpad.click_to_open, sizeof(cfg->launchpad.click_to_open), "single");
    }

    if (!cfg->spotlight.hotkey[0]) {
        copy_ascii(cfg->spotlight.hotkey, sizeof(cfg->spotlight.hotkey), "Alt+Space");
    }
    if (cfg->spotlight.search_depth < 1) cfg->spotlight.search_depth = 1;
    if (cfg->spotlight.search_depth > 8) cfg->spotlight.search_depth = 8;
    if (cfg->spotlight.max_index_entries < 1000) cfg->spotlight.max_index_entries = 1000;
    if (cfg->spotlight.max_index_entries > 500000) cfg->spotlight.max_index_entries = 500000;
    if (cfg->spotlight.path_count < 0) cfg->spotlight.path_count = 0;
    if (cfg->spotlight.path_count > AS_MAX_SPOTLIGHT_PATHS) cfg->spotlight.path_count = AS_MAX_SPOTLIGHT_PATHS;

    if (!cfg->notes.hotkey[0]) {
        copy_ascii(cfg->notes.hotkey, sizeof(cfg->notes.hotkey), k_default_notes_hotkey);
    }

    if (cfg->recent.count < 0) cfg->recent.count = 0;
    if (cfg->recent.count > AS_MAX_RECENT_APPS) cfg->recent.count = AS_MAX_RECENT_APPS;
}

/* --- Recursive-Descent JSON Parser (Comments + Trailing Commas + UTF-8/UTF-16 Escapes) --- */

typedef struct {
    const char *src;
    size_t len;
    size_t pos;
    int depth;
} JsonReader;

static void jr_skip_ws_and_comments(JsonReader *r)
{
    while (r->pos < r->len) {
        unsigned char c = (unsigned char)r->src[r->pos];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            r->pos++;
            continue;
        }
        if (c == '/' && r->pos + 1 < r->len) {
            char next = r->src[r->pos + 1];
            if (next == '/') {
                r->pos += 2;
                while (r->pos < r->len && r->src[r->pos] != '\n') r->pos++;
                continue;
            }
            if (next == '*') {
                r->pos += 2;
                while (r->pos + 1 < r->len &&
                       !(r->src[r->pos] == '*' && r->src[r->pos + 1] == '/')) {
                    r->pos++;
                }
                if (r->pos + 1 < r->len) r->pos += 2;
                else r->pos = r->len;
                continue;
            }
        }
        break;
    }
}

static int hex_nibble(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

static BOOL jr_read_hex4(JsonReader *r, unsigned *out_u16)
{
    if (r->pos + 4 > r->len) return FALSE;
    unsigned v = 0;
    for (int i = 0; i < 4; i++) {
        int nib = hex_nibble(r->src[r->pos++]);
        if (nib < 0) return FALSE;
        v = (v << 4) | (unsigned)nib;
    }
    *out_u16 = v;
    return TRUE;
}

static void append_utf8_codepoint(unsigned cp, char *out, size_t cap, size_t *w)
{
    if (!out || cap == 0) return;
    if (cp <= 0x7Fu) {
        if (*w + 1 < cap) out[(*w)++] = (char)cp;
    } else if (cp <= 0x7FFu) {
        if (*w + 2 < cap) {
            out[(*w)++] = (char)(0xC0u | (cp >> 6));
            out[(*w)++] = (char)(0x80u | (cp & 0x3Fu));
        }
    } else if (cp <= 0xFFFFu) {
        if (*w + 3 < cap) {
            out[(*w)++] = (char)(0xE0u | (cp >> 12));
            out[(*w)++] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
            out[(*w)++] = (char)(0x80u | (cp & 0x3Fu));
        }
    } else if (cp <= 0x10FFFFu) {
        if (*w + 4 < cap) {
            out[(*w)++] = (char)(0xF0u | (cp >> 18));
            out[(*w)++] = (char)(0x80u | ((cp >> 12) & 0x3Fu));
            out[(*w)++] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
            out[(*w)++] = (char)(0x80u | (cp & 0x3Fu));
        }
    }
}

static BOOL jr_parse_string(JsonReader *r, char *out_utf8, size_t out_cap)
{
    jr_skip_ws_and_comments(r);
    if (r->pos >= r->len || r->src[r->pos] != '"') return FALSE;
    r->pos++;

    size_t w = 0;
    if (out_utf8 && out_cap > 0) out_utf8[0] = 0;

    while (r->pos < r->len) {
        unsigned char c = (unsigned char)r->src[r->pos++];
        if (c == '"') {
            if (out_utf8 && out_cap > 0) out_utf8[w] = 0;
            return TRUE;
        }
        if (c < 0x20u) return FALSE;
        if (c == '\\') {
            if (r->pos >= r->len) return FALSE;
            char esc = r->src[r->pos++];
            switch (esc) {
            case '"': case '\\': case '/':
                if (out_utf8 && w + 1 < out_cap) out_utf8[w++] = esc;
                break;
            case 'b':
                if (out_utf8 && w + 1 < out_cap) out_utf8[w++] = '\b';
                break;
            case 'f':
                if (out_utf8 && w + 1 < out_cap) out_utf8[w++] = '\f';
                break;
            case 'n':
                if (out_utf8 && w + 1 < out_cap) out_utf8[w++] = '\n';
                break;
            case 'r':
                if (out_utf8 && w + 1 < out_cap) out_utf8[w++] = '\r';
                break;
            case 't':
                if (out_utf8 && w + 1 < out_cap) out_utf8[w++] = '\t';
                break;
            case 'u': {
                unsigned u1 = 0;
                if (!jr_read_hex4(r, &u1)) return FALSE;
                unsigned cp = u1;
                if (u1 >= 0xD800u && u1 <= 0xDBFFu &&
                    r->pos + 2 <= r->len && r->src[r->pos] == '\\' && r->src[r->pos + 1] == 'u') {
                    size_t save = r->pos;
                    r->pos += 2;
                    unsigned u2 = 0;
                    if (jr_read_hex4(r, &u2) && u2 >= 0xDC00u && u2 <= 0xDFFFu) {
                        cp = 0x10000u + (((u1 - 0xD800u) << 10) | (u2 - 0xDC00u));
                    } else {
                        r->pos = save;
                    }
                }
                append_utf8_codepoint(cp, out_utf8, out_cap, &w);
                break;
            }
            default:
                return FALSE;
            }
        } else {
            if (out_utf8 && w + 1 < out_cap) out_utf8[w++] = (char)c;
        }
    }
    return FALSE;
}

static BOOL jr_parse_bool(JsonReader *r, BOOL *out_val)
{
    jr_skip_ws_and_comments(r);
    if (r->pos + 4 <= r->len && memcmp(r->src + r->pos, "true", 4) == 0) {
        size_t after = r->pos + 4;
        if (after == r->len || !isalnum((unsigned char)r->src[after])) {
            r->pos = after;
            if (out_val) *out_val = TRUE;
            return TRUE;
        }
    }
    if (r->pos + 5 <= r->len && memcmp(r->src + r->pos, "false", 5) == 0) {
        size_t after = r->pos + 5;
        if (after == r->len || !isalnum((unsigned char)r->src[after])) {
            r->pos = after;
            if (out_val) *out_val = FALSE;
            return TRUE;
        }
    }
    return FALSE;
}

static BOOL jr_parse_null(JsonReader *r)
{
    jr_skip_ws_and_comments(r);
    if (r->pos + 4 <= r->len && memcmp(r->src + r->pos, "null", 4) == 0) {
        size_t after = r->pos + 4;
        if (after == r->len || !isalnum((unsigned char)r->src[after])) {
            r->pos = after;
            return TRUE;
        }
    }
    return FALSE;
}

static BOOL jr_parse_number(JsonReader *r, double *out_num)
{
    jr_skip_ws_and_comments(r);
    if (r->pos >= r->len) return FALSE;
    char buf[64];
    size_t start = r->pos;
    size_t i = 0;
    while (r->pos < r->len && i + 1 < sizeof(buf)) {
        char c = r->src[r->pos];
        if ((c >= '0' && c <= '9') || c == '-' || c == '+' || c == '.' || c == 'e' || c == 'E') {
            buf[i++] = c;
            r->pos++;
        } else {
            break;
        }
    }
    if (i == 0) return FALSE;
    buf[i] = 0;
    char *endp = NULL;
    double val = strtod(buf, &endp);
    if (endp != buf + i || !isfinite(val)) {
        r->pos = start;
        return FALSE;
    }
    if (out_num) *out_num = val;
    return TRUE;
}

static BOOL jr_skip_value(JsonReader *r)
{
    if (r->depth > 32) return FALSE;
    jr_skip_ws_and_comments(r);
    if (r->pos >= r->len) return FALSE;

    char c = r->src[r->pos];
    if (c == '"') return jr_parse_string(r, NULL, 0);
    if (c == 't' || c == 'f') return jr_parse_bool(r, NULL);
    if (c == 'n') return jr_parse_null(r);
    if (c == '-' || (c >= '0' && c <= '9')) return jr_parse_number(r, NULL);

    if (c == '[') {
        r->pos++;
        r->depth++;
        jr_skip_ws_and_comments(r);
        if (r->pos < r->len && r->src[r->pos] == ']') {
            r->pos++;
            r->depth--;
            return TRUE;
        }
        while (r->pos < r->len) {
            jr_skip_ws_and_comments(r);
            if (r->pos < r->len && r->src[r->pos] == ']') {
                r->pos++;
                r->depth--;
                return TRUE;
            }
            if (!jr_skip_value(r)) return FALSE;
            jr_skip_ws_and_comments(r);
            if (r->pos < r->len && r->src[r->pos] == ',') {
                r->pos++;
                continue;
            }
            if (r->pos < r->len && r->src[r->pos] == ']') {
                r->pos++;
                r->depth--;
                return TRUE;
            }
            return FALSE;
        }
        return FALSE;
    }

    if (c == '{') {
        r->pos++;
        r->depth++;
        jr_skip_ws_and_comments(r);
        if (r->pos < r->len && r->src[r->pos] == '}') {
            r->pos++;
            r->depth--;
            return TRUE;
        }
        while (r->pos < r->len) {
            jr_skip_ws_and_comments(r);
            if (r->pos < r->len && r->src[r->pos] == '}') {
                r->pos++;
                r->depth--;
                return TRUE;
            }
            if (!jr_parse_string(r, NULL, 0)) return FALSE;
            jr_skip_ws_and_comments(r);
            if (r->pos >= r->len || r->src[r->pos] != ':') return FALSE;
            r->pos++;
            if (!jr_skip_value(r)) return FALSE;
            jr_skip_ws_and_comments(r);
            if (r->pos < r->len && r->src[r->pos] == ',') {
                r->pos++;
                continue;
            }
            if (r->pos < r->len && r->src[r->pos] == '}') {
                r->pos++;
                r->depth--;
                return TRUE;
            }
            return FALSE;
        }
        return FALSE;
    }

    return FALSE;
}

typedef BOOL (*ObjFieldFn)(const char *key, JsonReader *r, void *ctx);

static BOOL jr_parse_object(JsonReader *r, ObjFieldFn on_field, void *ctx)
{
    jr_skip_ws_and_comments(r);
    if (r->pos >= r->len) return FALSE;
    if (jr_parse_null(r)) return TRUE;
    if (r->src[r->pos] != '{') return FALSE;
    r->pos++;
    r->depth++;

    jr_skip_ws_and_comments(r);
    if (r->pos < r->len && r->src[r->pos] == '}') {
        r->pos++;
        r->depth--;
        return TRUE;
    }

    char key[128];
    while (r->pos < r->len) {
        jr_skip_ws_and_comments(r);
        if (r->pos < r->len && r->src[r->pos] == '}') {
            r->pos++;
            r->depth--;
            return TRUE;
        }
        if (!jr_parse_string(r, key, sizeof(key))) return FALSE;
        jr_skip_ws_and_comments(r);
        if (r->pos >= r->len || r->src[r->pos] != ':') return FALSE;
        r->pos++;
        jr_skip_ws_and_comments(r);

        if (!on_field(key, r, ctx)) return FALSE;

        jr_skip_ws_and_comments(r);
        if (r->pos < r->len && r->src[r->pos] == ',') {
            r->pos++;
            continue;
        }
        if (r->pos < r->len && r->src[r->pos] == '}') {
            r->pos++;
            r->depth--;
            return TRUE;
        }
        return FALSE;
    }
    return FALSE;
}

static BOOL jr_parse_string_or_null_utf8(JsonReader *r, char *dst, size_t cap)
{
    if (jr_parse_null(r)) {
        if (dst && cap > 0) dst[0] = 0;
        return TRUE;
    }
    return jr_parse_string(r, dst, cap);
}

static BOOL jr_parse_string_or_null_wide(JsonReader *r, wchar_t *dst, size_t cap)
{
    char tmp[AS_PATH_CAP * 3];
    if (!jr_parse_string_or_null_utf8(r, tmp, sizeof(tmp))) return FALSE;
    copy_wide_from_utf8(dst, cap, tmp);
    return TRUE;
}

static BOOL jr_parse_int_field(JsonReader *r, int *out_int)
{
    double d = 0.0;
    if (!jr_parse_number(r, &d)) return FALSE;
    if (out_int) *out_int = (int)llround(d);
    return TRUE;
}

static AsMonitorMode parse_monitor_str(const char *s)
{
    return ascii_icmp(s, "cursor") == 0 ? AS_MONITOR_CURSOR : AS_MONITOR_PRIMARY;
}

static BOOL parse_general_field(const char *key, JsonReader *r, void *ctx)
{
    AsGeneralConfig *g = (AsGeneralConfig *)ctx;
    char buf[64];
    if (ascii_icmp(key, "language") == 0) {
        return jr_parse_string_or_null_utf8(r, g->language, sizeof(g->language));
    }
    if (ascii_icmp(key, "theme") == 0) {
        if (!jr_parse_string_or_null_utf8(r, buf, sizeof(buf))) return FALSE;
        if (ascii_icmp(buf, "light") == 0) g->theme = AS_THEME_LIGHT;
        else if (ascii_icmp(buf, "dark") == 0) g->theme = AS_THEME_DARK;
        else g->theme = AS_THEME_SYSTEM;
        return TRUE;
    }
    if (ascii_icmp(key, "startOnBoot") == 0) return jr_parse_bool(r, &g->start_on_boot);
    if (ascii_icmp(key, "hideSystemTaskbar") == 0) return jr_parse_bool(r, &g->hide_system_taskbar);
    if (ascii_icmp(key, "restoreTaskbarOnExit") == 0) return jr_parse_bool(r, &g->restore_taskbar_on_exit);
    if (ascii_icmp(key, "disableAnimations") == 0) return jr_parse_bool(r, &g->disable_animations);
    if (ascii_icmp(key, "firstRunCompleted") == 0) return jr_parse_bool(r, &g->first_run_completed);
    if (ascii_icmp(key, "quickLook") == 0) return jr_parse_bool(r, &g->quick_look);
    return jr_skip_value(r);
}

static BOOL parse_pinned_app_field(const char *key, JsonReader *r, void *ctx)
{
    AsPinnedApp *p = (AsPinnedApp *)ctx;
    if (ascii_icmp(key, "id") == 0) return jr_parse_string_or_null_wide(r, p->id, ARRAYSIZE(p->id));
    if (ascii_icmp(key, "name") == 0) return jr_parse_string_or_null_wide(r, p->name, ARRAYSIZE(p->name));
    if (ascii_icmp(key, "kind") == 0) return jr_parse_string_or_null_wide(r, p->kind, ARRAYSIZE(p->kind));
    if (ascii_icmp(key, "target") == 0) return jr_parse_string_or_null_wide(r, p->target, ARRAYSIZE(p->target));
    if (ascii_icmp(key, "args") == 0) return jr_parse_string_or_null_wide(r, p->args, ARRAYSIZE(p->args));
    if (ascii_icmp(key, "workingDirectory") == 0) return jr_parse_string_or_null_wide(r, p->working_directory, ARRAYSIZE(p->working_directory));
    if (ascii_icmp(key, "appUserModelId") == 0) return jr_parse_string_or_null_wide(r, p->app_user_model_id, ARRAYSIZE(p->app_user_model_id));
    if (ascii_icmp(key, "iconCacheKey") == 0) return jr_parse_string_or_null_wide(r, p->icon_cache_key, ARRAYSIZE(p->icon_cache_key));
    if (ascii_icmp(key, "zone") == 0) return jr_parse_string_or_null_wide(r, p->zone, ARRAYSIZE(p->zone));
    if (ascii_icmp(key, "showInLaunchpad") == 0) return jr_parse_bool(r, &p->show_in_launchpad);
    if (ascii_icmp(key, "folderDisplay") == 0) return jr_parse_string_or_null_wide(r, p->folder_display, ARRAYSIZE(p->folder_display));
    if (ascii_icmp(key, "folderSort") == 0) return jr_parse_string_or_null_wide(r, p->folder_sort, ARRAYSIZE(p->folder_sort));
    if (ascii_icmp(key, "folderColor") == 0) return jr_parse_string_or_null_wide(r, p->folder_color, ARRAYSIZE(p->folder_color));
    if (ascii_icmp(key, "folderClick") == 0) return jr_parse_string_or_null_wide(r, p->folder_click, ARRAYSIZE(p->folder_click));
    return jr_skip_value(r);
}

static BOOL parse_pinned_array(JsonReader *r, AsDockConfig *dock)
{
    jr_skip_ws_and_comments(r);
    if (jr_parse_null(r)) {
        dock->pinned_count = 0;
        return TRUE;
    }
    if (r->pos >= r->len || r->src[r->pos] != '[') return FALSE;
    r->pos++;
    dock->pinned_count = 0;

    jr_skip_ws_and_comments(r);
    if (r->pos < r->len && r->src[r->pos] == ']') {
        r->pos++;
        return TRUE;
    }

    while (r->pos < r->len) {
        jr_skip_ws_and_comments(r);
        if (r->pos < r->len && r->src[r->pos] == ']') {
            r->pos++;
            return TRUE;
        }
        if (jr_parse_null(r)) {
            /* skip null array element */
        } else if (dock->pinned_count < AS_MAX_PINNED_APPS) {
            AsPinnedApp item = {0};
            lstrcpynW(item.kind, L"exe", ARRAYSIZE(item.kind));
            item.show_in_launchpad = TRUE;
            if (!jr_parse_object(r, parse_pinned_app_field, &item)) return FALSE;
            dock->pinned[dock->pinned_count++] = item;
        } else {
            if (!jr_skip_value(r)) return FALSE;
        }

        jr_skip_ws_and_comments(r);
        if (r->pos < r->len && r->src[r->pos] == ',') {
            r->pos++;
            continue;
        }
        if (r->pos < r->len && r->src[r->pos] == ']') {
            r->pos++;
            return TRUE;
        }
        return FALSE;
    }
    return FALSE;
}

static BOOL parse_wide_string_array(JsonReader *r, wchar_t *items, size_t stride_wchars, int max_items, int *out_count);

static const char *const k_tray_attention_styles[] = { "dot", "passthrough", "both", "off" };
static const char *const k_badge_styles[] = { "auto", "dotOnly" };
static const char *const k_badge_bounces[] = { "once", "untilActive", "off" };
static const char *const k_dock_window_animations[] = { "scale", "genie", "fade", "off" };

static int config_option_index(const char *value, const char *const *options, int count)
{
    for (int i = 0; i < count; i++) {
        if (ascii_icmp(value, options[i]) == 0) return i;
    }
    return 0;
}

static BOOL parse_badge_sources_field(const char *key, JsonReader *r, void *ctx)
{
    AsDockConfig *d = (AsDockConfig *)ctx;
    if (ascii_icmp(key, "tray") == 0) return jr_parse_bool(r, &d->badge_source_tray);
    if (ascii_icmp(key, "flash") == 0) return jr_parse_bool(r, &d->badge_source_flash);
    if (ascii_icmp(key, "overlay") == 0) return jr_parse_bool(r, &d->badge_source_overlay);
    if (ascii_icmp(key, "title") == 0) return jr_parse_bool(r, &d->badge_source_title);
    return jr_skip_value(r);
}

static BOOL parse_badge_alias_field(const char *key, JsonReader *r, void *ctx)
{
    AsDockConfig *d = (AsDockConfig *)ctx;
    wchar_t to[64] = {0};
    if (!jr_parse_string_or_null_wide(r, to, ARRAYSIZE(to))) return FALSE;
    if (!key[0] || !to[0] || d->badge_alias_count >= AS_MAX_BADGE_ALIASES) return TRUE;
    int i = d->badge_alias_count++;
    copy_wide_from_utf8(d->badge_alias_from[i], ARRAYSIZE(d->badge_alias_from[i]), key);
    lstrcpynW(d->badge_alias_to[i], to, ARRAYSIZE(d->badge_alias_to[i]));
    return TRUE;
}

static BOOL parse_dock_field(const char *key, JsonReader *r, void *ctx)
{
    AsDockConfig *d = (AsDockConfig *)ctx;
    char buf[32];
    if (ascii_icmp(key, "iconSize") == 0) return jr_parse_int_field(r, &d->icon_size);
    if (ascii_icmp(key, "magnificationEnabled") == 0) return jr_parse_bool(r, &d->magnification_enabled);
    if (ascii_icmp(key, "magnificationMaxScale") == 0) return jr_parse_number(r, &d->magnification_max_scale);
    if (ascii_icmp(key, "magnificationRange") == 0) return jr_parse_int_field(r, &d->magnification_range);
    if (ascii_icmp(key, "padding") == 0) {
        if (!jr_parse_string_or_null_utf8(r, buf, sizeof(buf))) return FALSE;
        d->padding = as_dock_padding_from_name(buf);
        return TRUE;
    }
    if (ascii_icmp(key, "autoHide") == 0) return jr_parse_bool(r, &d->auto_hide);
    if (ascii_icmp(key, "jumpLists") == 0) return jr_parse_bool(r, &d->jump_lists);
    if (ascii_icmp(key, "jumpListMaxPerCategory") == 0) return jr_parse_int_field(r, &d->jump_list_max_per_category);
    if (ascii_icmp(key, "jumpListMethod") == 0) {
        if (!jr_parse_string_or_null_utf8(r, buf, sizeof(buf))) return FALSE;
        d->jump_list_method = ascii_icmp(buf, "com") == 0 ? AS_JUMP_LIST_COM :
            (ascii_icmp(buf, "files") == 0 ? AS_JUMP_LIST_FILES : AS_JUMP_LIST_AUTO);
        return TRUE;
    }
    if (ascii_icmp(key, "position") == 0) return jr_parse_string_or_null_utf8(r, d->position, sizeof(d->position));
    if (ascii_icmp(key, "avoidDesktopIcons") == 0) return jr_parse_bool(r, &d->avoid_desktop_icons);
    if (ascii_icmp(key, "autoArrangeNewIconsRight") == 0) return jr_parse_bool(r, &d->auto_arrange_new_icons_right);
    if (ascii_icmp(key, "monitor") == 0) {
        if (!jr_parse_string_or_null_utf8(r, buf, sizeof(buf))) return FALSE;
        d->monitor = parse_monitor_str(buf);
        return TRUE;
    }
    if (ascii_icmp(key, "showRunningIndicator") == 0) return jr_parse_bool(r, &d->show_running_indicator);
    if (ascii_icmp(key, "showRecycleBin") == 0) return jr_parse_bool(r, &d->show_recycle_bin);
    if (ascii_icmp(key, "showUnpinnedRunningApps") == 0) return jr_parse_bool(r, &d->show_unpinned_running_apps);
    if (ascii_icmp(key, "clickMinimizesIfFrontmost") == 0) return jr_parse_bool(r, &d->click_minimizes_if_frontmost);
    if (ascii_icmp(key, "windowAnimation") == 0) {
        if (!jr_parse_string_or_null_utf8(r, buf, sizeof(buf))) return FALSE;
        d->window_animation = (AsDockWindowAnimation)config_option_index(
            buf, k_dock_window_animations, ARRAYSIZE(k_dock_window_animations));
        return TRUE;
    }
    if (ascii_icmp(key, "notesPinMigrated") == 0) return jr_parse_bool(r, &d->notes_pin_migrated);
    if (ascii_icmp(key, "pinned") == 0) return parse_pinned_array(r, d);
    if (ascii_icmp(key, "badges") == 0) return jr_parse_bool(r, &d->badges);
    if (ascii_icmp(key, "badgeStyle") == 0) {
        if (!jr_parse_string_or_null_utf8(r, buf, sizeof(buf))) return FALSE;
        d->badge_style = (AsBadgeStyle)config_option_index(buf, k_badge_styles, ARRAYSIZE(k_badge_styles));
        return TRUE;
    }
    if (ascii_icmp(key, "badgeBounce") == 0) {
        if (!jr_parse_string_or_null_utf8(r, buf, sizeof(buf))) return FALSE;
        d->badge_bounce = (AsBadgeBounce)config_option_index(buf, k_badge_bounces, ARRAYSIZE(k_badge_bounces));
        return TRUE;
    }
    if (ascii_icmp(key, "badgeSources") == 0) return jr_parse_object(r, parse_badge_sources_field, d);
    if (ascii_icmp(key, "badgeTitleApps") == 0) {
        return parse_wide_string_array(r, &d->badge_title_apps[0][0], ARRAYSIZE(d->badge_title_apps[0]),
            AS_MAX_BADGE_TITLE_APPS, &d->badge_title_app_count);
    }
    if (ascii_icmp(key, "badgeAliases") == 0) {
        d->badge_alias_count = 0;
        return jr_parse_object(r, parse_badge_alias_field, d);
    }
    return jr_skip_value(r);
}

static BOOL parse_ascii_string_array(JsonReader *r, char items[][24], int max_items, int *out_count)
{
    jr_skip_ws_and_comments(r);
    if (jr_parse_null(r)) {
        *out_count = 0;
        return TRUE;
    }
    if (r->pos >= r->len || r->src[r->pos] != '[') return FALSE;
    r->pos++;
    *out_count = 0;

    jr_skip_ws_and_comments(r);
    if (r->pos < r->len && r->src[r->pos] == ']') {
        r->pos++;
        return TRUE;
    }
    while (r->pos < r->len) {
        jr_skip_ws_and_comments(r);
        if (r->pos < r->len && r->src[r->pos] == ']') {
            r->pos++;
            return TRUE;
        }
        char buf[64] = {0};
        if (!jr_parse_string_or_null_utf8(r, buf, sizeof(buf))) return FALSE;
        if (buf[0] && *out_count < max_items) {
            copy_ascii(items[*out_count], 24, buf);
            (*out_count)++;
        }
        jr_skip_ws_and_comments(r);
        if (r->pos < r->len && r->src[r->pos] == ',') {
            r->pos++;
            continue;
        }
        if (r->pos < r->len && r->src[r->pos] == ']') {
            r->pos++;
            return TRUE;
        }
        return FALSE;
    }
    return FALSE;
}

static BOOL parse_wide_string_array(JsonReader *r, wchar_t *items, size_t stride_wchars, int max_items, int *out_count)
{
    jr_skip_ws_and_comments(r);
    if (jr_parse_null(r)) {
        *out_count = 0;
        return TRUE;
    }
    if (r->pos >= r->len || r->src[r->pos] != '[') return FALSE;
    r->pos++;
    *out_count = 0;

    jr_skip_ws_and_comments(r);
    if (r->pos < r->len && r->src[r->pos] == ']') {
        r->pos++;
        return TRUE;
    }
    while (r->pos < r->len) {
        jr_skip_ws_and_comments(r);
        if (r->pos < r->len && r->src[r->pos] == ']') {
            r->pos++;
            return TRUE;
        }
        wchar_t tmp[AS_PATH_CAP] = {0};
        if (!jr_parse_string_or_null_wide(r, tmp, ARRAYSIZE(tmp))) return FALSE;
        if (tmp[0] && *out_count < max_items) {
            lstrcpynW(items + ((size_t)(*out_count) * stride_wchars), tmp, (int)stride_wchars);
            (*out_count)++;
        }
        jr_skip_ws_and_comments(r);
        if (r->pos < r->len && r->src[r->pos] == ',') {
            r->pos++;
            continue;
        }
        if (r->pos < r->len && r->src[r->pos] == ']') {
            r->pos++;
            return TRUE;
        }
        return FALSE;
    }
    return FALSE;
}

static BOOL parse_tray_layout_item_field(const char *key, JsonReader *r, void *ctx)
{
    AsTrayLayoutItem *it = (AsTrayLayoutItem *)ctx;
    if (ascii_icmp(key, "key") == 0) return jr_parse_string_or_null_wide(r, it->key, ARRAYSIZE(it->key));
    if (ascii_icmp(key, "name") == 0) return jr_parse_string_or_null_wide(r, it->name, ARRAYSIZE(it->name));
    if (ascii_icmp(key, "path") == 0) return jr_parse_string_or_null_wide(r, it->path, ARRAYSIZE(it->path));
    if (ascii_icmp(key, "hidden") == 0) return jr_parse_bool(r, &it->hidden);
    if (ascii_icmp(key, "lastSeen") == 0) return jr_parse_string_or_null_utf8(r, it->last_seen, sizeof(it->last_seen));
    return jr_skip_value(r);
}

static BOOL parse_tray_layout_array(JsonReader *r, AsMenuBarConfig *m)
{
    jr_skip_ws_and_comments(r);
    if (jr_parse_null(r)) {
        m->tray_layout_count = 0;
        return TRUE;
    }
    if (r->pos >= r->len || r->src[r->pos] != '[') return FALSE;
    r->pos++;
    m->tray_layout_count = 0;

    jr_skip_ws_and_comments(r);
    if (r->pos < r->len && r->src[r->pos] == ']') {
        r->pos++;
        return TRUE;
    }

    while (r->pos < r->len) {
        jr_skip_ws_and_comments(r);
        if (r->pos < r->len && r->src[r->pos] == ']') {
            r->pos++;
            return TRUE;
        }
        if (jr_parse_null(r)) {
            /* skip null element */
        } else if (m->tray_layout_count < AS_MAX_TRAY_LAYOUT) {
            AsTrayLayoutItem item;
            memset(&item, 0, sizeof(item));
            if (!jr_parse_object(r, parse_tray_layout_item_field, &item)) return FALSE;
            m->tray_layout[m->tray_layout_count++] = item;
        } else {
            if (!jr_skip_value(r)) return FALSE;
        }

        jr_skip_ws_and_comments(r);
        if (r->pos < r->len && r->src[r->pos] == ',') {
            r->pos++;
            continue;
        }
        if (r->pos < r->len && r->src[r->pos] == ']') {
            r->pos++;
            return TRUE;
        }
        return FALSE;
    }
    return FALSE;
}

static BOOL parse_menubar_field(const char *key, JsonReader *r, void *ctx)
{
    AsMenuBarConfig *m = (AsMenuBarConfig *)ctx;
    char buf[32];
    if (ascii_icmp(key, "enabled") == 0) return jr_parse_bool(r, &m->enabled);
    if (ascii_icmp(key, "height") == 0) return jr_parse_int_field(r, &m->height);
    if (ascii_icmp(key, "style") == 0) {
        char style[24] = {0};
        if (!jr_parse_string_or_null_utf8(r, style, sizeof(style))) return FALSE;
        m->floating = ascii_icmp(style, "floating") == 0;
        return TRUE;
    }
    if (ascii_icmp(key, "monitor") == 0) {
        if (!jr_parse_string_or_null_utf8(r, buf, sizeof(buf))) return FALSE;
        m->monitor = parse_monitor_str(buf);
        return TRUE;
    }
    if (ascii_icmp(key, "clockFormat") == 0) return jr_parse_string_or_null_wide(r, m->clock_format, ARRAYSIZE(m->clock_format));
    if (ascii_icmp(key, "showSeconds") == 0) return jr_parse_bool(r, &m->show_seconds);
    if (ascii_icmp(key, "trayIcons") == 0) return jr_parse_bool(r, &m->tray_icons);
    if (ascii_icmp(key, "trayLayout") == 0) return parse_tray_layout_array(r, m);
    if (ascii_icmp(key, "trayNewIconPlacement") == 0) {
        return jr_parse_string_or_null_utf8(r, m->tray_new_icon_placement, sizeof(m->tray_new_icon_placement));
    }
    if (ascii_icmp(key, "trayAttentionIgnore") == 0) {
        return parse_wide_string_array(r, &m->tray_attention_ignore[0][0], ARRAYSIZE(m->tray_attention_ignore[0]),
            AS_MAX_TRAY_ATTENTION_IGNORE, &m->tray_attention_ignore_count);
    }
    if (ascii_icmp(key, "trayAttentionStyle") == 0) {
        if (!jr_parse_string_or_null_utf8(r, buf, sizeof(buf))) return FALSE;
        m->tray_attention_style = (AsTrayAttentionStyle)config_option_index(buf, k_tray_attention_styles,
            ARRAYSIZE(k_tray_attention_styles));
        return TRUE;
    }
    if (ascii_icmp(key, "items") == 0) {
        if (!m->items_revision_seen) m->items_revision = 0;
        return parse_ascii_string_array(r, m->items, AS_MAX_MENUBAR_ITEMS, &m->item_count);
    }
    if (ascii_icmp(key, "itemsRevision") == 0) {
        m->items_revision_seen = TRUE;
        return jr_parse_int_field(r, &m->items_revision);
    }
    if (ascii_icmp(key, "controlCenter") == 0) {
        return parse_ascii_string_array(r, m->cc_modules, AS_MAX_CC_MODULES, &m->cc_module_count);
    }
    return jr_skip_value(r);
}

static BOOL parse_launchpad_field(const char *key, JsonReader *r, void *ctx)
{
    AsLaunchpadConfig *l = (AsLaunchpadConfig *)ctx;
    if (ascii_icmp(key, "columns") == 0) return jr_parse_int_field(r, &l->columns);
    if (ascii_icmp(key, "rows") == 0) return jr_parse_int_field(r, &l->rows);
    if (ascii_icmp(key, "openWith") == 0) return jr_parse_string_or_null_utf8(r, l->open_with, sizeof(l->open_with));
    if (ascii_icmp(key, "hotkey") == 0) return jr_parse_string_or_null_utf8(r, l->hotkey, sizeof(l->hotkey));
    if (ascii_icmp(key, "clickToOpen") == 0) return jr_parse_string_or_null_utf8(r, l->click_to_open, sizeof(l->click_to_open));
    if (ascii_icmp(key, "showAllShortcuts") == 0) return jr_parse_bool(r, &l->show_all_shortcuts);
    if (ascii_icmp(key, "storageDir") == 0) return jr_parse_string_or_null_wide(r, l->storage_dir, ARRAYSIZE(l->storage_dir));
    return jr_skip_value(r);
}

static BOOL parse_spotlight_field(const char *key, JsonReader *r, void *ctx)
{
    AsSpotlightConfig *s = (AsSpotlightConfig *)ctx;
    if (ascii_icmp(key, "hotkey") == 0) return jr_parse_string_or_null_utf8(r, s->hotkey, sizeof(s->hotkey));
    if (ascii_icmp(key, "searchFiles") == 0) return jr_parse_bool(r, &s->search_files);
    if (ascii_icmp(key, "searchDepth") == 0) return jr_parse_int_field(r, &s->search_depth);
    if (ascii_icmp(key, "maxIndexEntries") == 0) return jr_parse_int_field(r, &s->max_index_entries);
    if (ascii_icmp(key, "paths") == 0) {
        return parse_wide_string_array(r, &s->paths[0][0], AS_PATH_CAP, AS_MAX_SPOTLIGHT_PATHS, &s->path_count);
    }
    if (ascii_icmp(key, "enableCalculator") == 0) return jr_parse_bool(r, &s->enable_calculator);
    if (ascii_icmp(key, "disableInFullscreen") == 0) return jr_parse_bool(r, &s->disable_in_fullscreen);
    return jr_skip_value(r);
}

static BOOL parse_notes_field(const char *key, JsonReader *r, void *ctx)
{
    AsNotesConfig *notes = (AsNotesConfig *)ctx;
    if (ascii_icmp(key, "hotkey") == 0)
        return jr_parse_string_or_null_utf8(r, notes->hotkey, sizeof(notes->hotkey));
    return jr_skip_value(r);
}

static BOOL parse_recent_field(const char *key, JsonReader *r, void *ctx)
{
    AsRecentConfig *rc = (AsRecentConfig *)ctx;
    if (ascii_icmp(key, "appIds") == 0) {
        return parse_wide_string_array(r, &rc->app_ids[0][0], ARRAYSIZE(rc->app_ids[0]), AS_MAX_RECENT_APPS, &rc->count);
    }
    return jr_skip_value(r);
}

static BOOL parse_surface_style_field(const char *key, JsonReader *r, void *ctx)
{
    AsSurfaceStyle *s = (AsSurfaceStyle *)ctx;
    char buf[32];
    if (ascii_icmp(key, "material") == 0) {
        if (!jr_parse_string_or_null_utf8(r, buf, sizeof(buf))) return FALSE;
        s->material = as_surface_material_from_name(buf, s->material);
        return TRUE;
    }
    if (ascii_icmp(key, "tint") == 0) {
        if (!jr_parse_string_or_null_utf8(r, buf, sizeof(buf))) return FALSE;
        as_surface_parse_tint(buf, &s->tint_mode, &s->tint_custom);
        return TRUE;
    }
    if (ascii_icmp(key, "foreground") == 0) {
        if (!jr_parse_string_or_null_utf8(r, buf, sizeof(buf))) return FALSE;
        s->foreground = as_surface_foreground_from_name(buf);
        return TRUE;
    }
    if (ascii_icmp(key, "opacity") == 0) return jr_parse_int_field(r, &s->opacity);
    if (ascii_icmp(key, "cornerRadius") == 0) return jr_parse_int_field(r, &s->corner_radius);
    if (ascii_icmp(key, "border") == 0) return jr_parse_bool(r, &s->border);
    if (ascii_icmp(key, "borderOpacity") == 0) return jr_parse_int_field(r, &s->border_opacity);
    if (ascii_icmp(key, "shadow") == 0) return jr_parse_int_field(r, &s->shadow);
    if (ascii_icmp(key, "highlight") == 0) return jr_parse_int_field(r, &s->highlight);
    if (ascii_icmp(key, "edgeThickness") == 0) return jr_parse_int_field(r, &s->edge_thickness);
    if (ascii_icmp(key, "cursorHighlight") == 0) return jr_parse_bool(r, &s->cursor_highlight);
    if (ascii_icmp(key, "noise") == 0) return jr_parse_int_field(r, &s->noise);
    if (ascii_icmp(key, "blurStrength") == 0) return jr_parse_int_field(r, &s->blur_strength);
    return jr_skip_value(r);
}

static BOOL parse_preset_dock_size_field(const char *key, JsonReader *r, void *ctx)
{
    AsAppearancePreset *p = (AsAppearancePreset *)ctx;
    if (ascii_icmp(key, "iconSize") == 0) return jr_parse_int_field(r, &p->dock_icon_size);
    if (ascii_icmp(key, "magnificationMaxScale") == 0) return jr_parse_number(r, &p->dock_magnification_max_scale);
    if (ascii_icmp(key, "padding") == 0) return jr_parse_string_or_null_utf8(r, p->dock_padding, sizeof(p->dock_padding));
    return jr_skip_value(r);
}

static BOOL parse_preset_menubar_size_field(const char *key, JsonReader *r, void *ctx)
{
    AsAppearancePreset *p = (AsAppearancePreset *)ctx;
    if (ascii_icmp(key, "height") == 0) return jr_parse_int_field(r, &p->menu_bar_height);
    return jr_skip_value(r);
}

static BOOL parse_preset_field(const char *key, JsonReader *r, void *ctx)
{
    AsAppearancePreset *p = (AsAppearancePreset *)ctx;
    if (ascii_icmp(key, "id") == 0) return jr_parse_string_or_null_utf8(r, p->id, sizeof(p->id));
    if (ascii_icmp(key, "name") == 0) return jr_parse_string_or_null_wide(r, p->name, ARRAYSIZE(p->name));
    if (ascii_icmp(key, "menuBar") == 0) return jr_parse_object(r, parse_surface_style_field, &p->menu_bar);
    if (ascii_icmp(key, "dock") == 0) return jr_parse_object(r, parse_surface_style_field, &p->dock);
    if (ascii_icmp(key, "dockSize") == 0) return jr_parse_object(r, parse_preset_dock_size_field, p);
    if (ascii_icmp(key, "menuBarSize") == 0) return jr_parse_object(r, parse_preset_menubar_size_field, p);
    return jr_skip_value(r);
}

static BOOL parse_user_presets_array(JsonReader *r, AsAppearanceConfig *a)
{
    jr_skip_ws_and_comments(r);
    if (jr_parse_null(r)) {
        a->user_preset_count = 0;
        return TRUE;
    }
    if (r->pos >= r->len || r->src[r->pos] != '[') return FALSE;
    r->pos++;
    a->user_preset_count = 0;
    while (r->pos < r->len) {
        jr_skip_ws_and_comments(r);
        if (r->pos < r->len && r->src[r->pos] == ']') {
            r->pos++;
            return TRUE;
        }
        if (a->user_preset_count < AS_MAX_USER_PRESETS) {
            AsAppearancePreset *p = &a->user_presets[a->user_preset_count];
            memset(p, 0, sizeof(*p));
            as_surface_style_defaults(&p->menu_bar, FALSE);
            as_surface_style_defaults(&p->dock, TRUE);
            preset_size_defaults(p);
            if (!jr_parse_object(r, parse_preset_field, p)) return FALSE;
            a->user_preset_count++;
        } else if (!jr_skip_value(r)) {
            return FALSE;
        }
        jr_skip_ws_and_comments(r);
        if (r->pos < r->len && r->src[r->pos] == ',') {
            r->pos++;
            continue;
        }
        if (r->pos < r->len && r->src[r->pos] == ']') {
            r->pos++;
            return TRUE;
        }
        return FALSE;
    }
    return FALSE;
}

static BOOL parse_appearance_field(const char *key, JsonReader *r, void *ctx)
{
    AsAppearanceConfig *a = (AsAppearanceConfig *)ctx;
    if (ascii_icmp(key, "linked") == 0) return jr_parse_bool(r, &a->linked);
    if (ascii_icmp(key, "menuBar") == 0) return jr_parse_object(r, parse_surface_style_field, &a->menu_bar);
    if (ascii_icmp(key, "dock") == 0) return jr_parse_object(r, parse_surface_style_field, &a->dock);
    if (ascii_icmp(key, "preset") == 0) return jr_parse_string_or_null_utf8(r, a->preset, sizeof(a->preset));
    if (ascii_icmp(key, "userPresets") == 0) return parse_user_presets_array(r, a);
    if (ascii_icmp(key, "accentColor") == 0) return jr_parse_string_or_null_utf8(r, a->accent_color, sizeof(a->accent_color));
    if (ascii_icmp(key, "recentColors") == 0) return parse_ascii_string_array(r, a->recent_colors, 8, &a->recent_color_count);
    return jr_skip_value(r);
}

static void capture_unknown_root_field(AsConfig *cfg, const char *key, const char *val_raw, size_t val_len)
{
    if (!cfg || !key || !key[0] || !val_raw || val_len == 0) return;
    /* Trim trailing whitespace from val_raw */
    while (val_len > 0 && isspace((unsigned char)val_raw[val_len - 1])) val_len--;
    if (val_len == 0) return;

    size_t cur = strlen(cfg->extra_root_fields);
    size_t key_len = strlen(key);
    /* Format: ,\r\n  "<key>": <val_raw> */
    size_t needed = 6 + key_len + 3 + val_len + 1;
    if (cur + needed >= sizeof(cfg->extra_root_fields)) return;

    /* Skip keys containing quotes/backslashes to guarantee valid output */
    for (size_t i = 0; i < key_len; i++) {
        if ((unsigned char)key[i] < 0x20u || key[i] == '"' || key[i] == '\\') return;
    }

    int n = snprintf(cfg->extra_root_fields + cur, sizeof(cfg->extra_root_fields) - cur,
        ",\r\n  \"%s\": %.*s", key, (int)val_len, val_raw);
    if (n < 0) cfg->extra_root_fields[cur] = 0;
}

static BOOL parse_root_field(const char *key, JsonReader *r, void *ctx)
{
    AsConfig *cfg = (AsConfig *)ctx;
    if (ascii_icmp(key, "schemaVersion") == 0) return jr_parse_int_field(r, &cfg->schema_version);
    if (ascii_icmp(key, "general") == 0) return jr_parse_object(r, parse_general_field, &cfg->general);
    if (ascii_icmp(key, "appearance") == 0) return jr_parse_object(r, parse_appearance_field, &cfg->appearance);
    if (ascii_icmp(key, "dock") == 0) return jr_parse_object(r, parse_dock_field, &cfg->dock);
    if (ascii_icmp(key, "menuBar") == 0) return jr_parse_object(r, parse_menubar_field, &cfg->menu_bar);
    if (ascii_icmp(key, "launchpad") == 0) return jr_parse_object(r, parse_launchpad_field, &cfg->launchpad);
    if (ascii_icmp(key, "spotlight") == 0) return jr_parse_object(r, parse_spotlight_field, &cfg->spotlight);
    if (ascii_icmp(key, "notes") == 0) return jr_parse_object(r, parse_notes_field, &cfg->notes);
    if (ascii_icmp(key, "recent") == 0) return jr_parse_object(r, parse_recent_field, &cfg->recent);

    jr_skip_ws_and_comments(r);
    size_t val_start = r->pos;
    if (!jr_skip_value(r)) return FALSE;
    capture_unknown_root_field(cfg, key, r->src + val_start, r->pos - val_start);
    return TRUE;
}

BOOL as_config_parse_json(const char *json_utf8, size_t len, AsConfig *out_cfg)
{
    if (!json_utf8 || len == 0 || !out_cfg) return FALSE;

    /* Strip UTF-8 BOM if present */
    if (len >= 3 &&
        (unsigned char)json_utf8[0] == 0xEF &&
        (unsigned char)json_utf8[1] == 0xBB &&
        (unsigned char)json_utf8[2] == 0xBF) {
        json_utf8 += 3;
        len -= 3;
    }

    AsConfig *parsed = (AsConfig *)calloc(1, sizeof(AsConfig));
    if (!parsed) return FALSE;
    as_config_init_defaults(parsed);
    parsed->dock.notes_pin_migrated = FALSE;

    JsonReader r = { json_utf8, len, 0, 0 };
    jr_skip_ws_and_comments(&r);
    if (r.pos >= r.len || r.src[r.pos] != '{') {
        free(parsed);
        return FALSE;
    }

    if (!jr_parse_object(&r, parse_root_field, parsed)) {
        free(parsed);
        return FALSE;
    }
    jr_skip_ws_and_comments(&r);
    if (r.pos != r.len) {
        free(parsed);
        return FALSE;
    }

    as_config_normalize(parsed);
    *out_cfg = *parsed;
    free(parsed);
    return TRUE;
}

typedef struct {
    AsAppearancePreset preset;
    unsigned surfaces;
} ThemeReader;

static BOOL parse_theme_field(const char *key, JsonReader *r, void *ctx)
{
    ThemeReader *theme = (ThemeReader *)ctx;
    if (_stricmp(key, "menuBar") == 0) theme->surfaces |= 1;
    if (_stricmp(key, "dock") == 0) theme->surfaces |= 2;
    return parse_preset_field(key, r, &theme->preset);
}

BOOL as_aquatheme_parse(const char *json, size_t len, AsAppearancePreset *out)
{
    if (!json || !out || !len || len > 65536) return FALSE;
    if (len >= 3 && memcmp(json, "\xef\xbb\xbf", 3) == 0) { json += 3; len -= 3; }
    ThemeReader theme = {0};
    preset_size_defaults(&theme.preset);
    as_surface_style_defaults(&theme.preset.menu_bar, FALSE);
    as_surface_style_defaults(&theme.preset.dock, TRUE);
    JsonReader r = { json, len, 0, 0 };
    if (!jr_parse_object(&r, parse_theme_field, &theme)) return FALSE;
    jr_skip_ws_and_comments(&r);
    if (r.pos != r.len || theme.surfaces != 3 || !theme.preset.name[0]) return FALSE;
    theme.preset.id[0] = 0;
    normalize_preset(&theme.preset);
    *out = theme.preset;
    return TRUE;
}

BOOL as_aquatheme_load(const wchar_t *path, AsAppearancePreset *out)
{
    FILE *file = _wfopen(path, L"rb");
    if (!file) return FALSE;
    char *buf = (char *)malloc(65537);
    size_t n = buf ? fread(buf, 1, 65537, file) : 0;
    BOOL ok = n && !ferror(file) && as_aquatheme_parse(buf, n, out);
    free(buf);
    fclose(file);
    return ok;
}

/* --- UTF-8 Indented JSON Serializer --- */

typedef struct {
    char *buf;
    size_t cap;
    size_t len;
} JsonWriter;

static void jw_raw(JsonWriter *w, const char *s, size_t n)
{
    if (w->buf && w->len + n < w->cap) {
        memcpy(w->buf + w->len, s, n);
        w->buf[w->len + n] = 0;
    } else if (w->buf && w->len + 1 < w->cap) {
        size_t avail = w->cap - 1 - w->len;
        memcpy(w->buf + w->len, s, avail);
        w->buf[w->cap - 1] = 0;
    }
    w->len += n;
}

static void jw_cstr(JsonWriter *w, const char *s)
{
    if (s) jw_raw(w, s, strlen(s));
}

static void jw_fmt(JsonWriter *w, const char *fmt, ...)
{
    char tmp[256];
    va_list args;
    va_start(args, fmt);
    int n = vsnprintf(tmp, sizeof(tmp), fmt, args);
    va_end(args);
    if (n > 0) {
        size_t sn = (size_t)n < sizeof(tmp) ? (size_t)n : sizeof(tmp) - 1;
        jw_raw(w, tmp, sn);
    }
}

static void jw_escaped_utf8(JsonWriter *w, const char *utf8)
{
    jw_raw(w, "\"", 1);
    if (utf8) {
        for (const unsigned char *p = (const unsigned char *)utf8; *p; p++) {
            unsigned char c = *p;
            switch (c) {
            case '"':  jw_cstr(w, "\\\""); break;
            case '\\': jw_cstr(w, "\\\\"); break;
            case '\b': jw_cstr(w, "\\b"); break;
            case '\f': jw_cstr(w, "\\f"); break;
            case '\n': jw_cstr(w, "\\n"); break;
            case '\r': jw_cstr(w, "\\r"); break;
            case '\t': jw_cstr(w, "\\t"); break;
            default:
                if (c < 0x20u) jw_fmt(w, "\\u%04x", (unsigned)c);
                else jw_raw(w, (const char *)p, 1);
                break;
            }
        }
    }
    jw_raw(w, "\"", 1);
}

static void jw_escaped_wide(JsonWriter *w, const wchar_t *ws)
{
    if (!ws || !ws[0]) {
        jw_cstr(w, "\"\"");
        return;
    }
    char utf8[AS_PATH_CAP * 3];
    int n = WideCharToMultiByte(CP_UTF8, 0, ws, -1, utf8, sizeof(utf8), NULL, NULL);
    if (n <= 0) {
        jw_cstr(w, "\"\"");
        return;
    }
    jw_escaped_utf8(w, utf8);
}

static const char *theme_to_str(AsThemeMode t)
{
    if (t == AS_THEME_LIGHT) return "light";
    if (t == AS_THEME_DARK) return "dark";
    return "system";
}

static const char *monitor_to_str(AsMonitorMode m)
{
    return m == AS_MONITOR_CURSOR ? "cursor" : "primary";
}

static void jw_surface_style(JsonWriter *w, const AsSurfaceStyle *s)
{
    char tint[16];
    as_surface_format_tint(s->tint_mode, s->tint_custom, tint, sizeof(tint));
    jw_fmt(w, "{ \"material\": \"%s\", \"tint\": \"%s\", \"opacity\": %d, \"foreground\": \"%s\", ",
        as_surface_material_name(s->material), tint, s->opacity, as_surface_foreground_name(s->foreground));
    jw_fmt(w, "\"cornerRadius\": %d, \"border\": %s, \"borderOpacity\": %d, \"shadow\": %d, ",
        s->corner_radius, s->border ? "true" : "false", s->border_opacity, s->shadow);
    jw_fmt(w, "\"highlight\": %d, \"edgeThickness\": %d, \"cursorHighlight\": %s, \"noise\": %d, \"blurStrength\": %d }",
        s->highlight, s->edge_thickness, s->cursor_highlight ? "true" : "false", s->noise, s->blur_strength);
}

size_t as_aquatheme_serialize(const AsAppearancePreset *preset, char *out, size_t cap)
{
    if (!preset || !preset->name[0]) return 0;
    AsAppearancePreset p = *preset;
    normalize_preset(&p);
    JsonWriter w = {out, cap, 0};
    jw_cstr(&w, "{\n  \"name\": "); jw_escaped_wide(&w, p.name);
    jw_cstr(&w, ",\n  \"menuBar\": "); jw_surface_style(&w, &p.menu_bar);
    jw_cstr(&w, ",\n  \"dock\": "); jw_surface_style(&w, &p.dock);
    jw_fmt(&w, ",\n  \"dockSize\": { \"iconSize\": %d, \"magnificationMaxScale\": %.17g, \"padding\": ",
        p.dock_icon_size, p.dock_magnification_max_scale);
    jw_escaped_utf8(&w, p.dock_padding);
    jw_fmt(&w, " },\n  \"menuBarSize\": { \"height\": %d }\n}\n", p.menu_bar_height);
    if (out && w.len < cap) out[w.len] = 0;
    return w.len;
}

static BOOL atomic_write_json(const wchar_t *path, const char *data, DWORD len)
{
    if (!path || !path[0]) return FALSE;
    wchar_t tmp[AS_PATH_CAP];
    int n = swprintf(tmp, ARRAYSIZE(tmp), L"%ls.%lu.%lu.tmp", path,
        (unsigned long)GetCurrentProcessId(), (unsigned long)GetCurrentThreadId());
    if (n <= 0 || n >= (int)ARRAYSIZE(tmp)) return FALSE;
    HANDLE file = CreateFileW(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) return FALSE;
    DWORD written = 0;
    BOOL ok = WriteFile(file, data, len, &written, NULL) && written == len && FlushFileBuffers(file);
    CloseHandle(file);
    if (ok) ok = MoveFileExW(tmp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    if (!ok) DeleteFileW(tmp);
    return ok;
}

BOOL as_aquatheme_save(const wchar_t *path, const AsAppearancePreset *preset)
{
    char json[4096];
    size_t n = as_aquatheme_serialize(preset, json, sizeof(json));
    if (!n || n >= sizeof(json)) return FALSE;
    return atomic_write_json(path, json, (DWORD)n);
}

size_t as_config_serialize_json(const AsConfig *in_cfg, char *out_utf8, size_t out_cap)
{
    if (!in_cfg) return 0;
    AsConfig *cfg = (AsConfig *)calloc(1, sizeof(AsConfig));
    if (!cfg) return 0;
    *cfg = *in_cfg;
    as_config_normalize(cfg);

    JsonWriter w = { out_utf8, out_cap, 0 };
    if (out_utf8 && out_cap > 0) out_utf8[0] = 0;

    jw_cstr(&w, "{\r\n");
    jw_fmt(&w, "  \"schemaVersion\": %d,\r\n", cfg->schema_version);

    jw_cstr(&w, "  \"general\": {\r\n");
    jw_cstr(&w, "    \"language\": "); jw_escaped_utf8(&w, cfg->general.language); jw_cstr(&w, ",\r\n");
    jw_cstr(&w, "    \"theme\": "); jw_escaped_utf8(&w, theme_to_str(cfg->general.theme)); jw_cstr(&w, ",\r\n");
    jw_fmt(&w, "    \"startOnBoot\": %s,\r\n", cfg->general.start_on_boot ? "true" : "false");
    jw_fmt(&w, "    \"hideSystemTaskbar\": %s,\r\n", cfg->general.hide_system_taskbar ? "true" : "false");
    jw_fmt(&w, "    \"restoreTaskbarOnExit\": %s,\r\n", cfg->general.restore_taskbar_on_exit ? "true" : "false");
    jw_fmt(&w, "    \"disableAnimations\": %s,\r\n", cfg->general.disable_animations ? "true" : "false");
    jw_fmt(&w, "    \"quickLook\": %s,\r\n", cfg->general.quick_look ? "true" : "false");
    jw_fmt(&w, "    \"firstRunCompleted\": %s\r\n", cfg->general.first_run_completed ? "true" : "false");
    jw_cstr(&w, "  },\r\n");

    jw_cstr(&w, "  \"appearance\": {\r\n");
    jw_fmt(&w, "    \"linked\": %s,\r\n", cfg->appearance.linked ? "true" : "false");
    jw_cstr(&w, "    \"menuBar\": "); jw_surface_style(&w, &cfg->appearance.menu_bar); jw_cstr(&w, ",\r\n");
    jw_cstr(&w, "    \"dock\": "); jw_surface_style(&w, &cfg->appearance.dock); jw_cstr(&w, ",\r\n");
    jw_cstr(&w, "    \"preset\": "); jw_escaped_utf8(&w, cfg->appearance.preset); jw_cstr(&w, ",\r\n");
    jw_cstr(&w, "    \"userPresets\": [");
    for (int i = 0; i < cfg->appearance.user_preset_count; i++) {
        const AsAppearancePreset *p = &cfg->appearance.user_presets[i];
        jw_cstr(&w, i == 0 ? "\r\n      {\r\n" : ",\r\n      {\r\n");
        jw_cstr(&w, "        \"id\": "); jw_escaped_utf8(&w, p->id); jw_cstr(&w, ",\r\n");
        jw_cstr(&w, "        \"name\": "); jw_escaped_wide(&w, p->name); jw_cstr(&w, ",\r\n");
        jw_cstr(&w, "        \"menuBar\": "); jw_surface_style(&w, &p->menu_bar); jw_cstr(&w, ",\r\n");
        jw_cstr(&w, "        \"dock\": "); jw_surface_style(&w, &p->dock); jw_cstr(&w, ",\r\n");
        jw_fmt(&w, "        \"dockSize\": { \"iconSize\": %d, \"magnificationMaxScale\": %.2f, \"padding\": ",
            p->dock_icon_size, p->dock_magnification_max_scale);
        jw_escaped_utf8(&w, p->dock_padding);
        jw_cstr(&w, " },\r\n");
        jw_fmt(&w, "        \"menuBarSize\": { \"height\": %d }\r\n", p->menu_bar_height);
        jw_cstr(&w, "      }");
    }
    jw_cstr(&w, cfg->appearance.user_preset_count > 0 ? "\r\n    ],\r\n" : "],\r\n");
    jw_cstr(&w, "    \"accentColor\": "); jw_escaped_utf8(&w, cfg->appearance.accent_color); jw_cstr(&w, ",\r\n");
    jw_cstr(&w, "    \"recentColors\": [");
    for (int i = 0; i < cfg->appearance.recent_color_count; i++) {
        if (i > 0) jw_cstr(&w, ", ");
        jw_escaped_utf8(&w, cfg->appearance.recent_colors[i]);
    }
    jw_cstr(&w, "]\r\n");
    jw_cstr(&w, "  },\r\n");

    jw_cstr(&w, "  \"dock\": {\r\n");
    jw_fmt(&w, "    \"iconSize\": %d,\r\n", cfg->dock.icon_size);
    jw_fmt(&w, "    \"magnificationEnabled\": %s,\r\n", cfg->dock.magnification_enabled ? "true" : "false");
    jw_fmt(&w, "    \"magnificationMaxScale\": %.2f,\r\n", cfg->dock.magnification_max_scale);
    jw_fmt(&w, "    \"magnificationRange\": %d,\r\n", cfg->dock.magnification_range);
    jw_fmt(&w, "    \"padding\": \"%s\",\r\n", as_dock_padding_name(cfg->dock.padding));
    jw_fmt(&w, "    \"autoHide\": %s,\r\n", cfg->dock.auto_hide ? "true" : "false");
    jw_cstr(&w, "    \"position\": "); jw_escaped_utf8(&w, cfg->dock.position); jw_cstr(&w, ",\r\n");
    jw_fmt(&w, "    \"avoidDesktopIcons\": %s,\r\n", cfg->dock.avoid_desktop_icons ? "true" : "false");
    jw_fmt(&w, "    \"autoArrangeNewIconsRight\": %s,\r\n", cfg->dock.auto_arrange_new_icons_right ? "true" : "false");
    jw_cstr(&w, "    \"monitor\": "); jw_escaped_utf8(&w, monitor_to_str(cfg->dock.monitor)); jw_cstr(&w, ",\r\n");
    jw_fmt(&w, "    \"showRunningIndicator\": %s,\r\n", cfg->dock.show_running_indicator ? "true" : "false");
    jw_fmt(&w, "    \"jumpLists\": %s,\r\n", cfg->dock.jump_lists ? "true" : "false");
    jw_fmt(&w, "    \"jumpListMethod\": \"%s\",\r\n", cfg->dock.jump_list_method == AS_JUMP_LIST_COM ? "com" :
        (cfg->dock.jump_list_method == AS_JUMP_LIST_FILES ? "files" : "auto"));
    jw_fmt(&w, "    \"jumpListMaxPerCategory\": %d,\r\n", cfg->dock.jump_list_max_per_category);
    jw_fmt(&w, "    \"badges\": %s,\r\n", cfg->dock.badges ? "true" : "false");
    jw_fmt(&w, "    \"badgeStyle\": \"%s\",\r\n", k_badge_styles[cfg->dock.badge_style]);
    jw_fmt(&w, "    \"badgeBounce\": \"%s\",\r\n", k_badge_bounces[cfg->dock.badge_bounce]);
    jw_fmt(&w, "    \"showRecycleBin\": %s,\r\n", cfg->dock.show_recycle_bin ? "true" : "false");
    jw_fmt(&w, "    \"showUnpinnedRunningApps\": %s,\r\n", cfg->dock.show_unpinned_running_apps ? "true" : "false");
    jw_fmt(&w, "    \"clickMinimizesIfFrontmost\": %s,\r\n", cfg->dock.click_minimizes_if_frontmost ? "true" : "false");
    jw_fmt(&w, "    \"windowAnimation\": \"%s\",\r\n", k_dock_window_animations[cfg->dock.window_animation]);
    jw_fmt(&w, "    \"notesPinMigrated\": %s,\r\n", cfg->dock.notes_pin_migrated ? "true" : "false");
    jw_fmt(&w, "    \"badgeSources\": { \"tray\": %s, \"flash\": %s, \"overlay\": %s, \"title\": %s },\r\n",
        cfg->dock.badge_source_tray ? "true" : "false", cfg->dock.badge_source_flash ? "true" : "false",
        cfg->dock.badge_source_overlay ? "true" : "false", cfg->dock.badge_source_title ? "true" : "false");
    jw_cstr(&w, "    \"badgeTitleApps\": [");
    for (int i = 0; i < cfg->dock.badge_title_app_count; i++) {
        if (i > 0) jw_cstr(&w, ", ");
        jw_escaped_wide(&w, cfg->dock.badge_title_apps[i]);
    }
    jw_cstr(&w, "],\r\n");
    jw_cstr(&w, "    \"badgeAliases\": {");
    for (int i = 0; i < cfg->dock.badge_alias_count; i++) {
        jw_cstr(&w, i == 0 ? " " : ", ");
        jw_escaped_wide(&w, cfg->dock.badge_alias_from[i]);
        jw_cstr(&w, ": ");
        jw_escaped_wide(&w, cfg->dock.badge_alias_to[i]);
    }
    jw_cstr(&w, cfg->dock.badge_alias_count > 0 ? " },\r\n" : "},\r\n");
    jw_cstr(&w, "    \"pinned\": [");
    for (int i = 0; i < cfg->dock.pinned_count; i++) {
        const AsPinnedApp *p = &cfg->dock.pinned[i];
        jw_cstr(&w, i == 0 ? "\r\n      {\r\n" : ",\r\n      {\r\n");
        jw_cstr(&w, "        \"id\": "); jw_escaped_wide(&w, p->id); jw_cstr(&w, ",\r\n");
        jw_cstr(&w, "        \"name\": "); jw_escaped_wide(&w, p->name); jw_cstr(&w, ",\r\n");
        jw_cstr(&w, "        \"kind\": "); jw_escaped_wide(&w, p->kind); jw_cstr(&w, ",\r\n");
        jw_cstr(&w, "        \"target\": "); jw_escaped_wide(&w, p->target); jw_cstr(&w, ",\r\n");
        jw_cstr(&w, "        \"args\": "); jw_escaped_wide(&w, p->args); jw_cstr(&w, ",\r\n");
        jw_cstr(&w, "        \"workingDirectory\": "); jw_escaped_wide(&w, p->working_directory); jw_cstr(&w, ",\r\n");
        jw_cstr(&w, "        \"appUserModelId\": "); jw_escaped_wide(&w, p->app_user_model_id); jw_cstr(&w, ",\r\n");
        jw_cstr(&w, "        \"iconCacheKey\": "); jw_escaped_wide(&w, p->icon_cache_key); jw_cstr(&w, ",\r\n");
        jw_cstr(&w, "        \"zone\": "); jw_escaped_wide(&w, p->zone[0] ? p->zone : L"apps"); jw_cstr(&w, ",\r\n");
        if (p->folder_display[0]) {
            jw_cstr(&w, "        \"folderDisplay\": "); jw_escaped_wide(&w, p->folder_display); jw_cstr(&w, ",\r\n");
        }
        if (p->folder_sort[0]) {
            jw_cstr(&w, "        \"folderSort\": "); jw_escaped_wide(&w, p->folder_sort); jw_cstr(&w, ",\r\n");
        }
        if (p->folder_color[0]) {
            jw_cstr(&w, "        \"folderColor\": "); jw_escaped_wide(&w, p->folder_color); jw_cstr(&w, ",\r\n");
        }
        if (p->folder_click[0]) {
            jw_cstr(&w, "        \"folderClick\": "); jw_escaped_wide(&w, p->folder_click); jw_cstr(&w, ",\r\n");
        }
        jw_fmt(&w, "        \"showInLaunchpad\": %s\r\n", p->show_in_launchpad ? "true" : "false");
        jw_cstr(&w, "      }");
    }
    jw_cstr(&w, cfg->dock.pinned_count > 0 ? "\r\n    ]\r\n" : "]\r\n");
    jw_cstr(&w, "  },\r\n");

    jw_cstr(&w, "  \"menuBar\": {\r\n");
    jw_fmt(&w, "    \"enabled\": %s,\r\n", cfg->menu_bar.enabled ? "true" : "false");
    jw_fmt(&w, "    \"height\": %d,\r\n", cfg->menu_bar.height);
    jw_fmt(&w, "    \"style\": \"%s\",\r\n", cfg->menu_bar.floating ? "floating" : "attached");
    jw_cstr(&w, "    \"monitor\": "); jw_escaped_utf8(&w, monitor_to_str(cfg->menu_bar.monitor)); jw_cstr(&w, ",\r\n");
    jw_cstr(&w, "    \"clockFormat\": "); jw_escaped_wide(&w, cfg->menu_bar.clock_format); jw_cstr(&w, ",\r\n");
    jw_fmt(&w, "    \"showSeconds\": %s,\r\n", cfg->menu_bar.show_seconds ? "true" : "false");
    jw_fmt(&w, "    \"trayIcons\": %s,\r\n", cfg->menu_bar.tray_icons ? "true" : "false");
    jw_fmt(&w, "    \"trayAttentionStyle\": \"%s\",\r\n", k_tray_attention_styles[cfg->menu_bar.tray_attention_style]);
    jw_cstr(&w, "    \"trayNewIconPlacement\": "); jw_escaped_utf8(&w, cfg->menu_bar.tray_new_icon_placement); jw_cstr(&w, ",\r\n");
    jw_cstr(&w, "    \"trayAttentionIgnore\": [");
    for (int i = 0; i < cfg->menu_bar.tray_attention_ignore_count; i++) {
        if (i > 0) jw_cstr(&w, ", ");
        jw_escaped_wide(&w, cfg->menu_bar.tray_attention_ignore[i]);
    }
    jw_cstr(&w, "],\r\n");
    jw_cstr(&w, "    \"trayLayout\": [");
    for (int i = 0; i < cfg->menu_bar.tray_layout_count; i++) {
        const AsTrayLayoutItem *t = &cfg->menu_bar.tray_layout[i];
        jw_cstr(&w, i == 0 ? "\r\n      { " : ",\r\n      { ");
        jw_cstr(&w, "\"key\": "); jw_escaped_wide(&w, t->key);
        jw_cstr(&w, ", \"name\": "); jw_escaped_wide(&w, t->name);
        jw_cstr(&w, ", \"path\": "); jw_escaped_wide(&w, t->path);
        jw_fmt(&w, ", \"hidden\": %s", t->hidden ? "true" : "false");
        jw_cstr(&w, ", \"lastSeen\": "); jw_escaped_utf8(&w, t->last_seen);
        jw_cstr(&w, " }");
    }
    jw_cstr(&w, cfg->menu_bar.tray_layout_count > 0 ? "\r\n    ],\r\n" : "],\r\n");
    jw_cstr(&w, "    \"items\": [");
    for (int i = 0; i < cfg->menu_bar.item_count; i++) {
        if (i > 0) jw_cstr(&w, ", ");
        jw_escaped_utf8(&w, cfg->menu_bar.items[i]);
    }
    jw_cstr(&w, "],\r\n");
    jw_fmt(&w, "    \"itemsRevision\": %d,\r\n", cfg->menu_bar.items_revision);
    jw_cstr(&w, "    \"controlCenter\": [");
    for (int i = 0; i < cfg->menu_bar.cc_module_count; i++) {
        if (i > 0) jw_cstr(&w, ", ");
        jw_escaped_utf8(&w, cfg->menu_bar.cc_modules[i]);
    }
    jw_cstr(&w, "]\r\n");
    jw_cstr(&w, "  },\r\n");

    jw_cstr(&w, "  \"launchpad\": {\r\n");
    jw_fmt(&w, "    \"columns\": %d,\r\n", cfg->launchpad.columns);
    jw_fmt(&w, "    \"rows\": %d,\r\n", cfg->launchpad.rows);
    jw_cstr(&w, "    \"openWith\": "); jw_escaped_utf8(&w, cfg->launchpad.open_with); jw_cstr(&w, ",\r\n");
    jw_cstr(&w, "    \"hotkey\": "); jw_escaped_utf8(&w, cfg->launchpad.hotkey); jw_cstr(&w, ",\r\n");
    jw_cstr(&w, "    \"clickToOpen\": "); jw_escaped_utf8(&w, cfg->launchpad.click_to_open); jw_cstr(&w, ",\r\n");
    jw_fmt(&w, "    \"showAllShortcuts\": %s,\r\n", cfg->launchpad.show_all_shortcuts ? "true" : "false");
    jw_cstr(&w, "    \"storageDir\": "); jw_escaped_wide(&w, cfg->launchpad.storage_dir); jw_cstr(&w, "\r\n");
    jw_cstr(&w, "  },\r\n");

    jw_cstr(&w, "  \"spotlight\": {\r\n");
    jw_cstr(&w, "    \"hotkey\": "); jw_escaped_utf8(&w, cfg->spotlight.hotkey); jw_cstr(&w, ",\r\n");
    jw_fmt(&w, "    \"searchFiles\": %s,\r\n", cfg->spotlight.search_files ? "true" : "false");
    jw_fmt(&w, "    \"searchDepth\": %d,\r\n", cfg->spotlight.search_depth);
    jw_fmt(&w, "    \"maxIndexEntries\": %d,\r\n", cfg->spotlight.max_index_entries);
    jw_cstr(&w, "    \"paths\": [");
    for (int i = 0; i < cfg->spotlight.path_count; i++) {
        if (i > 0) jw_cstr(&w, ", ");
        jw_escaped_wide(&w, cfg->spotlight.paths[i]);
    }
    jw_cstr(&w, "],\r\n");
    jw_fmt(&w, "    \"enableCalculator\": %s,\r\n", cfg->spotlight.enable_calculator ? "true" : "false");
    jw_fmt(&w, "    \"disableInFullscreen\": %s\r\n", cfg->spotlight.disable_in_fullscreen ? "true" : "false");
    jw_cstr(&w, "  },\r\n");

    jw_cstr(&w, "  \"notes\": {\r\n");
    jw_cstr(&w, "    \"hotkey\": "); jw_escaped_utf8(&w, cfg->notes.hotkey); jw_cstr(&w, "\r\n");
    jw_cstr(&w, "  },\r\n");

    jw_cstr(&w, "  \"recent\": {\r\n");
    jw_cstr(&w, "    \"appIds\": [");
    for (int i = 0; i < cfg->recent.count; i++) {
        if (i > 0) jw_cstr(&w, ", ");
        jw_escaped_wide(&w, cfg->recent.app_ids[i]);
    }
    jw_cstr(&w, "]\r\n");
    jw_cstr(&w, "  }");

    if (cfg->extra_root_fields[0]) {
        jw_cstr(&w, cfg->extra_root_fields);
    }

    jw_cstr(&w, "\r\n}\r\n");
    free(cfg);
    return w.len;
}

/* --- Atomic File Persistence & Corrupt Backup --- */

static BOOL ensure_parent_dir(const wchar_t *file_path)
{
    wchar_t dir[AS_PATH_CAP];
    if (!file_path || wcslen(file_path) >= ARRAYSIZE(dir)) return FALSE;
    wcscpy(dir, file_path);
    wchar_t *sep = wcsrchr(dir, L'\\');
    if (!sep) sep = wcsrchr(dir, L'/');
    if (!sep) return TRUE;
    *sep = 0;
    for (wchar_t *p = dir + 3; *p; p++) {
        if (*p == L'\\' || *p == L'/') {
            wchar_t ch = *p;
            *p = 0;
            CreateDirectoryW(dir, NULL);
            *p = ch;
        }
    }
    return CreateDirectoryW(dir, NULL) || GetLastError() == ERROR_ALREADY_EXISTS;
}

BOOL as_config_save_to_path(const wchar_t *path, const AsConfig *cfg)
{
    if (!path || !path[0] || !cfg) return FALSE;
    if (!ensure_parent_dir(path)) return FALSE;

    size_t needed = as_config_serialize_json(cfg, NULL, 0);
    if (needed == 0 || needed > 2 * 1024 * 1024) return FALSE;

    char *buf = (char *)malloc(needed + 4);
    if (!buf) return FALSE;
    as_config_serialize_json(cfg, buf, needed + 4);

    BOOL ok = atomic_write_json(path, buf, (DWORD)needed);
    free(buf);
    return ok;
}

static void backup_corrupt_config(const wchar_t *path, wchar_t *out_backup, size_t backup_cap)
{
    if (out_backup && backup_cap > 0) out_backup[0] = 0;

    wchar_t dir[AS_PATH_CAP];
    if (wcslen(path) >= ARRAYSIZE(dir)) return;
    wcscpy(dir, path);
    wchar_t *sep = wcsrchr(dir, L'\\');
    if (!sep) sep = wcsrchr(dir, L'/');

    SYSTEMTIME st = {0};
    GetLocalTime(&st);

    wchar_t dst[AS_PATH_CAP];
    int n = -1;
    if (sep) {
        *sep = 0;
        n = swprintf(dst, ARRAYSIZE(dst), L"%ls\\config.corrupt.%04u%02u%02u%02u%02u%02u.json",
            dir,
            (unsigned)st.wYear, (unsigned)st.wMonth, (unsigned)st.wDay,
            (unsigned)st.wHour, (unsigned)st.wMinute, (unsigned)st.wSecond);
    } else {
        n = swprintf(dst, ARRAYSIZE(dst), L"%ls.corrupt.bak", path);
    }

    if (n > 0 && (size_t)n < ARRAYSIZE(dst) && CopyFileW(path, dst, FALSE)) {
        if (out_backup && backup_cap > 0) lstrcpynW(out_backup, dst, (int)backup_cap);
    }
}

BOOL as_config_load_from_path(const wchar_t *path, AsConfig *out_cfg,
    BOOL *out_created_fresh, wchar_t *out_corrupt_backup, size_t backup_cap)
{
    if (!path || !path[0] || !out_cfg) return FALSE;
    if (out_created_fresh) *out_created_fresh = FALSE;
    if (out_corrupt_backup && backup_cap > 0) out_corrupt_backup[0] = 0;

    DWORD attrs = GetFileAttributesW(path);
    if (attrs == INVALID_FILE_ATTRIBUTES) {
        as_config_init_defaults(out_cfg);
        if (out_created_fresh) *out_created_fresh = TRUE;
        as_config_save_to_path(path, out_cfg);
        return TRUE;
    }

    HANDLE h = CreateFileW(path, GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        as_config_init_defaults(out_cfg);
        return FALSE;
    }

    LARGE_INTEGER sz = {0};
    if (!GetFileSizeEx(h, &sz) || sz.QuadPart <= 0 || sz.QuadPart > 2 * 1024 * 1024) {
        CloseHandle(h);
        backup_corrupt_config(path, out_corrupt_backup, backup_cap);
        as_log_warn("config.json empty or oversized; backed up and restored defaults");
        as_config_init_defaults(out_cfg);
        as_config_save_to_path(path, out_cfg);
        return TRUE;
    }

    char *raw = (char *)malloc((size_t)sz.QuadPart + 1);
    if (!raw) {
        CloseHandle(h);
        as_config_init_defaults(out_cfg);
        return FALSE;
    }

    DWORD read_bytes = 0;
    BOOL read_ok = ReadFile(h, raw, (DWORD)sz.QuadPart, &read_bytes, NULL);
    CloseHandle(h);

    BOOL parsed_ok = FALSE;
    if (read_ok && read_bytes > 0) {
        raw[read_bytes] = 0;
        parsed_ok = as_config_parse_json(raw, read_bytes, out_cfg);
    }
    free(raw);

    if (!parsed_ok) {
        backup_corrupt_config(path, out_corrupt_backup, backup_cap);
        as_log_warn("config.json failed validation; backed up corrupt file and restored defaults");
        as_config_init_defaults(out_cfg);
        as_config_save_to_path(path, out_cfg);
    }
    return TRUE;
}

BOOL as_config_recent_push(AsConfig *cfg, const wchar_t *app_id)
{
    if (!cfg || !app_id || !app_id[0]) return FALSE;
    if (cfg->recent.count > 0 && _wcsicmp(cfg->recent.app_ids[0], app_id) == 0) {
        return FALSE; /* Already most recent — no disk write needed */
    }

    int existing = -1;
    for (int i = 0; i < cfg->recent.count; i++) {
        if (_wcsicmp(cfg->recent.app_ids[i], app_id) == 0) {
            existing = i;
            break;
        }
    }

    int shift_end = existing >= 0 ? existing : (cfg->recent.count < AS_MAX_RECENT_APPS ? cfg->recent.count : AS_MAX_RECENT_APPS - 1);
    for (int i = shift_end; i > 0; i--) {
        lstrcpynW(cfg->recent.app_ids[i], cfg->recent.app_ids[i - 1], ARRAYSIZE(cfg->recent.app_ids[i]));
    }
    lstrcpynW(cfg->recent.app_ids[0], app_id, ARRAYSIZE(cfg->recent.app_ids[0]));
    if (existing < 0 && cfg->recent.count < AS_MAX_RECENT_APPS) {
        cfg->recent.count++;
    }
    return TRUE;
}

/* --- Runtime Singleton Store with Write Debouncing & External Change Tracking --- */

static AsConfig g_store_cfg;
static BOOL g_store_ready = FALSE;
static BOOL g_store_read_only = FALSE;
static BOOL g_store_dirty = FALSE;
static BOOL g_store_created_fresh = FALSE;
static wchar_t g_store_corrupt_backup[AS_PATH_CAP];
static FILETIME g_last_known_write = {0};

static FILETIME query_file_write_time(const wchar_t *path)
{
    WIN32_FILE_ATTRIBUTE_DATA fad = {0};
    if (path && GetFileAttributesExW(path, GetFileExInfoStandard, &fad)) {
        return fad.ftLastWriteTime;
    }
    FILETIME zero = {0};
    return zero;
}

BOOL as_config_store_init(BOOL read_only_mode)
{
    g_store_read_only = read_only_mode;
    g_store_dirty = FALSE;
    as_config_init_defaults(&g_store_cfg);

    wchar_t path[AS_PATH_CAP];
    if (!as_paths_config_file_ensure(path, ARRAYSIZE(path), !read_only_mode)) {
        g_store_ready = TRUE;
        return TRUE;
    }

    if (read_only_mode && GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES) {
        g_store_ready = TRUE;
        return TRUE;
    }

    if (read_only_mode) {
        HANDLE h = CreateFileW(path, GENERIC_READ,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
        if (h != INVALID_HANDLE_VALUE) {
            LARGE_INTEGER sz = {0};
            if (GetFileSizeEx(h, &sz) && sz.QuadPart > 0 && sz.QuadPart < 2 * 1024 * 1024) {
                char *raw = (char *)malloc((size_t)sz.QuadPart + 1);
                if (raw) {
                    DWORD rd = 0;
                    if (ReadFile(h, raw, (DWORD)sz.QuadPart, &rd, NULL) && rd > 0) {
                        raw[rd] = 0;
                        as_config_parse_json(raw, rd, &g_store_cfg);
                    }
                    free(raw);
                }
            }
            CloseHandle(h);
        }
    } else {
        BOOL fresh = FALSE;
        g_store_corrupt_backup[0] = 0;
        as_config_load_from_path(path, &g_store_cfg, &fresh,
            g_store_corrupt_backup, ARRAYSIZE(g_store_corrupt_backup));
        g_store_created_fresh = fresh;
        g_last_known_write = query_file_write_time(path);
        if (fresh) {
            as_log_info("Created default config.json");
        }
    }

    g_store_ready = TRUE;
    return TRUE;
}

void as_config_store_shutdown(void)
{
    as_config_store_flush();
    g_store_ready = FALSE;
}

const AsConfig *as_config_store_get(void)
{
    if (!g_store_ready) {
        as_config_init_defaults(&g_store_cfg);
        g_store_ready = TRUE;
    }
    return &g_store_cfg;
}

AsConfig *as_config_store_begin_edit(void)
{
    (void)as_config_store_get();
    return &g_store_cfg;
}

BOOL as_config_store_commit_edit(BOOL immediate_flush)
{
    if (!g_store_ready) return FALSE;
    as_config_normalize(&g_store_cfg);
    if (g_store_read_only) return TRUE;
    g_store_dirty = TRUE;
    return immediate_flush ? as_config_store_flush() : TRUE;
}

BOOL as_config_store_was_created_fresh(void)
{
    return g_store_created_fresh;
}

const wchar_t *as_config_store_corrupt_backup(void)
{
    return g_store_corrupt_backup[0] ? g_store_corrupt_backup : NULL;
}

void as_config_store_record_recent(const wchar_t *app_id)
{
    if (!g_store_ready || g_store_read_only) return;
    if (as_config_recent_push(&g_store_cfg, app_id)) {
        g_store_dirty = TRUE;
    }
}

BOOL as_config_store_is_dirty(void)
{
    return g_store_dirty;
}

BOOL as_config_store_flush(void)
{
    if (!g_store_ready || !g_store_dirty || g_store_read_only) return TRUE;

    wchar_t path[AS_PATH_CAP];
    if (!as_paths_config_file_ensure(path, ARRAYSIZE(path), TRUE)) return FALSE;

    if (as_config_save_to_path(path, &g_store_cfg)) {
        g_last_known_write = query_file_write_time(path);
        g_store_dirty = FALSE;
        return TRUE;
    }
    as_log_error("Failed to atomically flush config.json");
    return FALSE;
}

BOOL as_config_store_reload_if_changed(void)
{
    if (!g_store_ready || g_store_read_only) return FALSE;
    wchar_t path[AS_PATH_CAP];
    if (!as_paths_config_file(path, ARRAYSIZE(path))) return FALSE;

    FILETIME current_ft = query_file_write_time(path);
    if (current_ft.dwLowDateTime == 0 && current_ft.dwHighDateTime == 0) return FALSE;
    if (CompareFileTime(&current_ft, &g_last_known_write) == 0) return FALSE;

    /* Flush any pending recent list only if file vanished; external edit wins on reload */
    g_store_dirty = FALSE;

    AsConfig *reloaded = (AsConfig *)calloc(1, sizeof(AsConfig));
    if (!reloaded) return FALSE;
    BOOL fresh = FALSE;
    wchar_t backup[AS_PATH_CAP] = {0};
    BOOL ok = as_config_load_from_path(path, reloaded, &fresh, backup, ARRAYSIZE(backup));
    if (ok) {
        g_store_cfg = *reloaded;
        g_last_known_write = query_file_write_time(path);
        as_log_info("Reloaded updated config.json");
    }
    free(reloaded);
    return ok;
}

BOOL as_config_load(const wchar_t *path_or_null, AsConfig *out_cfg)
{
    if (!out_cfg) return FALSE;
    wchar_t default_path[AS_PATH_CAP];
    const wchar_t *path = path_or_null;
    if (!path || !path[0]) {
        if (!as_paths_config_file(default_path, ARRAYSIZE(default_path))) {
            as_config_init_defaults(out_cfg);
            return FALSE;
        }
        path = default_path;
    }
    BOOL fresh = FALSE;
    wchar_t backup[AS_PATH_CAP] = {0};
    return as_config_load_from_path(path, out_cfg, &fresh, backup, ARRAYSIZE(backup));
}

BOOL as_config_save(const wchar_t *path_or_null, const AsConfig *cfg)
{
    if (!cfg) return FALSE;
    wchar_t default_path[AS_PATH_CAP];
    const wchar_t *path = path_or_null;
    if (!path || !path[0]) {
        if (!as_paths_config_file(default_path, ARRAYSIZE(default_path))) return FALSE;
        path = default_path;
    }
    return as_config_save_to_path(path, cfg);
}

BOOL as_theme_is_dark(AsThemeMode mode)
{
    if (mode == AS_THEME_DARK) return TRUE;
    if (mode == AS_THEME_LIGHT) return FALSE;
    DWORD light_theme = 1;
    DWORD bytes = sizeof(light_theme);
    RegGetValueW(HKEY_CURRENT_USER,
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
        L"AppsUseLightTheme", RRF_RT_REG_DWORD, NULL, &light_theme, &bytes);
    return !light_theme;
}
