#include "menubar_view.h"
#include "../core/paths.h"
#include "../render/render.h"
#include "../status/menu_status.h"
#include "../shell/tray_host.h"
#include <stdio.h>
#include <string.h>
#include <wchar.h>

static AsWindow *g_win;
static AsVisual *g_bg_visual;
static AsVisual *g_hover_visual;
static AsVisual *g_slot_visuals[AS_BAR_COUNT];
static RECT g_slot_rects[AS_BAR_COUNT];
static AsBitmap *g_logo_bmp;
static AsBitmap *g_control_bmp;
static AsVisual *g_tray_visuals[AS_BAR_TRAY_MAX_SHOWN];
static RECT g_tray_rects[AS_BAR_TRAY_MAX_SHOWN];
static int g_tray_slot_bar_idx[AS_BAR_TRAY_MAX_SHOWN];
static AsVisual *g_chevron_visual;
static RECT g_chevron_rect;
static int g_tray_shown;
static int g_tray_squeezed;
static BOOL g_tray_has_overflow;

static UINT g_dpi = USER_DEFAULT_SCREEN_DPI;
static BOOL g_dark;
static BOOL g_show_seconds;
static BOOL g_theme_loaded;
static int g_bar_w;
static int g_bar_h;
static int g_hovered_slot = -1;

/* Ordered right-side items (left-to-right order in config; laid out right-to-left) */
static AsMenuBarSlot g_right_order[AS_MAX_MENUBAR_ITEMS] = {
    AS_BAR_FOCUS, AS_BAR_VOLUME, AS_BAR_NETWORK, AS_BAR_BATTERY, AS_BAR_CONTROL, AS_BAR_CLOCK
};
static int g_right_count = 6;

static wchar_t g_active_app[128] = L"\x684C\x9762";
static wchar_t g_clock_text[80];
static int g_battery_percent = -1;
static BOOL g_charging;
static wchar_t g_volume_icon = 0xE74F;
static wchar_t g_network_icon = 0xEB5E;
static wchar_t g_network_name[64];

static int px(int logical)
{
    return as_dpi_scale(logical, g_dpi);
}

static AsColor text_color_for_theme(BOOL dark)
{
    return dark ? as_rgba(238, 238, 240, 255) : as_rgba(20, 20, 22, 255);
}

static AsColor fallback_bg_for_theme(BOOL dark)
{
    return dark ? as_rgba(29, 29, 31, 240) : as_rgba(245, 245, 247, 244);
}

static AsColor acrylic_tint_for_theme(BOOL dark)
{
    return dark ? as_rgba(29, 29, 31, 186) : as_rgba(245, 245, 247, 198);
}

static AsBitmap *load_bar_asset(const wchar_t *name)
{
    wchar_t path[AS_PATH_CAP];
    if (!as_paths_asset_file(name, path, ARRAYSIZE(path))) return NULL;
    return as_bitmap_load_file(path);
}

static void reload_theme_bitmaps(void)
{
    if (g_logo_bmp) { as_bitmap_destroy(g_logo_bmp); g_logo_bmp = NULL; }
    if (g_control_bmp) { as_bitmap_destroy(g_control_bmp); g_control_bmp = NULL; }

    g_logo_bmp = load_bar_asset(g_dark ? L"menu-logo-dark.png" : L"menu-logo-light.png");
    g_control_bmp = load_bar_asset(g_dark ? L"menu-controls-dark.png" : L"menu-controls-light.png");
}

static void update_hover_pill(void)
{
    if (!g_hover_visual) return;
    RECT rc = {0};
    if (g_hovered_slot >= 0 && g_hovered_slot < AS_BAR_COUNT) {
        rc = g_slot_rects[g_hovered_slot];
    } else if (g_hovered_slot == AS_BAR_TRAY_CHEVRON && g_tray_has_overflow) {
        rc = g_chevron_rect;
    } else if (g_hovered_slot >= AS_BAR_TRAY_BASE && g_hovered_slot - AS_BAR_TRAY_BASE < g_tray_shown) {
        rc = g_tray_rects[g_hovered_slot - AS_BAR_TRAY_BASE];
    } else {
        as_visual_set_visible(g_hover_visual, FALSE);
        return;
    }
    int w = rc.right - rc.left;
    int h = g_bar_h - px(4);
    if (w <= 4 || h <= 4) {
        as_visual_set_visible(g_hover_visual, FALSE);
        return;
    }
    AsColor fill = g_dark ? as_rgba(255, 255, 255, 30) : as_rgba(0, 0, 0, 20);
    as_visual_render_round_rect_in_canvas(
        g_hover_visual, w, h, 0.0f, 0.0f, (float)w, (float)h,
        (float)px(5), fill, as_rgba(0, 0, 0, 0), 0.0f);
    as_visual_set_transform(g_hover_visual, (float)rc.left, (float)px(2), 1.0f, 1.0f);
    as_visual_set_visible(g_hover_visual, TRUE);
}

BOOL as_menubar_init(HWND hwnd)
{
    if (!hwnd || !as_render_init()) return FALSE;

    g_win = as_window_attach(hwnd);
    if (!g_win) return FALSE;

    g_bg_visual = as_visual_create(g_win);
    if (!g_bg_visual) return FALSE;

    g_hover_visual = as_visual_create(g_win);
    if (!g_hover_visual) return FALSE;
    as_visual_set_visible(g_hover_visual, FALSE);

    for (int i = 0; i < AS_BAR_COUNT; i++) {
        g_slot_visuals[i] = as_visual_create(g_win);
        if (!g_slot_visuals[i]) return FALSE;
    }

    for (int i = 0; i < AS_BAR_TRAY_MAX_SHOWN; i++) {
        g_tray_visuals[i] = as_visual_create(g_win);
        if (!g_tray_visuals[i]) return FALSE;
        as_visual_set_visible(g_tray_visuals[i], FALSE);
    }
    g_chevron_visual = as_visual_create(g_win);
    if (!g_chevron_visual) return FALSE;
    as_visual_set_visible(g_chevron_visual, FALSE);

    return TRUE;
}

void as_menubar_configure(BOOL show_seconds)
{
    g_show_seconds = show_seconds;
}

static BOOL parse_item_slot(const char *name, AsMenuBarSlot *out_slot)
{
    if (!name || !out_slot) return FALSE;
    if (!_stricmp(name, "focus") || !_stricmp(name, "dnd")) { *out_slot = AS_BAR_FOCUS; return TRUE; }
    if (!_stricmp(name, "volume") || !_stricmp(name, "audio")) { *out_slot = AS_BAR_VOLUME; return TRUE; }
    if (!_stricmp(name, "network") || !_stricmp(name, "wifi")) { *out_slot = AS_BAR_NETWORK; return TRUE; }
    if (!_stricmp(name, "battery")) { *out_slot = AS_BAR_BATTERY; return TRUE; }
    if (!_stricmp(name, "control") || !_stricmp(name, "controlCenter")) { *out_slot = AS_BAR_CONTROL; return TRUE; }
    if (!_stricmp(name, "clock") || !_stricmp(name, "time")) { *out_slot = AS_BAR_CLOCK; return TRUE; }
    return FALSE;
}

void as_menubar_configure_from_config(const AsMenuBarConfig *cfg)
{
    if (!cfg) return;
    g_show_seconds = cfg->show_seconds;

    AsMenuBarSlot parsed[AS_MAX_MENUBAR_ITEMS];
    int count = 0;
    BOOL seen[AS_BAR_COUNT] = {0};

    for (int i = 0; i < cfg->item_count && count < AS_MAX_MENUBAR_ITEMS; i++) {
        AsMenuBarSlot slot;
        if (parse_item_slot(cfg->items[i], &slot) && !seen[slot]) {
            seen[slot] = TRUE;
            parsed[count++] = slot;
        }
    }

    if (count > 0) {
        memcpy(g_right_order, parsed, (size_t)count * sizeof(AsMenuBarSlot));
        g_right_count = count;
    } else {
        static const AsMenuBarSlot k_def[6] = {
            AS_BAR_FOCUS, AS_BAR_VOLUME, AS_BAR_NETWORK, AS_BAR_BATTERY, AS_BAR_CONTROL, AS_BAR_CLOCK
        };
        memcpy(g_right_order, k_def, sizeof(k_def));
        g_right_count = 6;
    }
}

static RECT place_right_slot(int slot_id, int *right_edge, int height, int content_w)
{
    int pad = px(8);
    int total = content_w + 2 * pad;
    RECT hit = { *right_edge - total, 0, *right_edge, height };
    *right_edge -= total;

    g_slot_rects[slot_id] = hit;
    as_visual_set_hit_box(g_slot_visuals[slot_id], slot_id, hit);
    as_visual_set_transform(g_slot_visuals[slot_id], (float)(hit.left + pad), 0.0f, 1.0f, 1.0f);
    as_visual_set_visible(g_slot_visuals[slot_id], TRUE);
    return (RECT){ hit.left + pad, 0, hit.right - pad, height };
}

static void hide_tray_visuals(void)
{
    for (int i = 0; i < AS_BAR_TRAY_MAX_SHOWN; i++) {
        if (!g_tray_visuals[i]) continue;
        as_visual_set_visible(g_tray_visuals[i], FALSE);
        as_visual_set_hit_box(g_tray_visuals[i], -1, (RECT){0});
    }
    if (g_chevron_visual) {
        as_visual_set_visible(g_chevron_visual, FALSE);
        as_visual_set_hit_box(g_chevron_visual, -1, (RECT){0});
    }
    memset(g_tray_rects, 0, sizeof(g_tray_rects));
    for (int i = 0; i < AS_BAR_TRAY_MAX_SHOWN; i++) g_tray_slot_bar_idx[i] = -1;
    memset(&g_chevron_rect, 0, sizeof(g_chevron_rect));
    g_tray_shown = 0;
    g_tray_squeezed = 0;
    g_tray_has_overflow = FALSE;
}

static void layout_tray_icons(int *right, int brand_w, AsColor fg, AsTextStyle label_style)
{
    hide_tray_visuals();
    int bar_count = as_tray_host_bar_count();
    int hidden_count = as_tray_host_hidden_count();
    if ((bar_count <= 0 && hidden_count <= 0) || !g_win) return;

    int slot_w = px(26);
    int icon_px = px(16);
    int chev_w = px(22);
    int brand_keep = brand_w < px(120) ? brand_w : px(120);
    int min_left = px(49) + brand_keep + px(12);
    int avail = *right - px(4) - min_left;

    int shown = 0;
    int squeezed = 0;
    BOOL overflow = FALSE;

    if (hidden_count == 0) {
        int max_no_chev = avail > 0 ? avail / slot_w : 0;
        if (max_no_chev > AS_BAR_TRAY_MAX_SHOWN) max_no_chev = AS_BAR_TRAY_MAX_SHOWN;
        if (bar_count <= max_no_chev) {
            shown = bar_count;
            squeezed = 0;
            overflow = FALSE;
        } else {
            int rem = avail - chev_w;
            int max_with_chev = rem > 0 ? rem / slot_w : 0;
            if (max_with_chev > AS_BAR_TRAY_MAX_SHOWN) max_with_chev = AS_BAR_TRAY_MAX_SHOWN;
            shown = bar_count < max_with_chev ? bar_count : max_with_chev;
            squeezed = bar_count - shown;
            overflow = (avail >= chev_w) && (squeezed > 0);
        }
    } else {
        int rem = avail - chev_w;
        int max_with_chev = rem > 0 ? rem / slot_w : 0;
        if (max_with_chev > AS_BAR_TRAY_MAX_SHOWN) max_with_chev = AS_BAR_TRAY_MAX_SHOWN;
        shown = bar_count < max_with_chev ? bar_count : max_with_chev;
        squeezed = bar_count - shown;
        overflow = (avail >= chev_w);
    }

    RECT win_rc = {0};
    GetWindowRect(as_window_hwnd(g_win), &win_rc);

    *right -= px(4);
    /* Place visual left-to-right order [squeezed .. bar_count-1] by stepping right-to-left:
       slot 0 (rightmost) = bar_count - 1, ..., slot shown-1 (leftmost) = squeezed. */
    for (int s = 0; s < shown; s++) {
        int bar_idx = bar_count - 1 - s;
        RECT hit = { *right - slot_w, 0, *right, g_bar_h };
        *right -= slot_w;
        g_tray_rects[s] = hit;
        g_tray_slot_bar_idx[s] = bar_idx;
        const AsBitmap *bmp = as_tray_host_zone_bitmap(AS_TRAY_ZONE_BAR, bar_idx, icon_px);
        if (bmp) {
            as_visual_render_bitmap(g_tray_visuals[s], bmp, icon_px, icon_px);
        } else {
            as_visual_render_icon_and_text(g_tray_visuals[s], icon_px, g_bar_h,
                0xE946, (float)px(14), fg, icon_px, NULL, label_style, 0, FALSE);
        }
        float y = bmp ? (float)((g_bar_h - icon_px) / 2) : 0.0f;
        as_visual_set_transform(g_tray_visuals[s], (float)(hit.left + (slot_w - icon_px) / 2), y, 1.0f, 1.0f);
        as_visual_set_hit_box(g_tray_visuals[s], AS_BAR_TRAY_BASE + s, hit);
        as_visual_set_visible(g_tray_visuals[s], TRUE);
        RECT scr = { win_rc.left + hit.left, win_rc.top + hit.top, win_rc.left + hit.right, win_rc.top + hit.bottom };
        as_tray_host_zone_set_rect(AS_TRAY_ZONE_BAR, bar_idx, scr);
    }

    if (overflow) {
        RECT hit = { *right - chev_w, 0, *right, g_bar_h };
        *right -= chev_w;
        g_chevron_rect = hit;
        as_visual_render_icon_and_text(g_chevron_visual, px(12), g_bar_h,
            0xE70D, (float)px(10), fg, px(12), NULL, label_style, 0, FALSE);
        as_visual_set_transform(g_chevron_visual, (float)(hit.left + (chev_w - px(12)) / 2), 0.0f, 1.0f, 1.0f);
        as_visual_set_hit_box(g_chevron_visual, AS_BAR_TRAY_CHEVRON, hit);
        as_visual_set_visible(g_chevron_visual, TRUE);
        RECT scr = { win_rc.left + hit.left, win_rc.top + hit.top, win_rc.left + hit.right, win_rc.top + hit.bottom };
        for (int i = 0; i < squeezed; i++) {
            as_tray_host_zone_set_rect(AS_TRAY_ZONE_BAR, i, scr);
        }
        for (int i = 0; i < hidden_count; i++) {
            as_tray_host_zone_set_rect(AS_TRAY_ZONE_HIDDEN, i, scr);
        }
    }
    *right -= px(4);

    g_tray_shown = shown;
    g_tray_squeezed = squeezed;
    g_tray_has_overflow = overflow;
}

int as_menubar_tray_squeezed_count(void)
{
    return g_tray_squeezed;
}

int as_menubar_tray_bar_index(int hit_id)
{
    if (hit_id < AS_BAR_TRAY_BASE) return -1;
    int slot = hit_id - AS_BAR_TRAY_BASE;
    if (slot < 0 || slot >= g_tray_shown || slot >= AS_BAR_TRAY_MAX_SHOWN) return -1;
    return g_tray_slot_bar_idx[slot];
}

BOOL as_menubar_tray_has_overflow(void)
{
    return g_tray_has_overflow;
}

static void rebuild_menubar_visuals(void)
{
    if (!g_win || g_bar_w <= 0 || g_bar_h <= 0) return;

    memset(g_slot_rects, 0, sizeof(g_slot_rects));
    for (int i = AS_BAR_FOCUS; i < AS_BAR_COUNT; i++) {
        as_visual_set_visible(g_slot_visuals[i], FALSE);
        as_visual_set_hit_box(g_slot_visuals[i], -1, (RECT){0});
    }

    AsColor fg = text_color_for_theme(g_dark);
    AsColor hairline = g_dark ? as_rgba(255, 255, 255, 34) : as_rgba(0, 0, 0, 28);
    AsColor bg_fill = as_window_has_acrylic(g_win)
        ? as_rgba(0, 0, 0, 0)
        : fallback_bg_for_theme(g_dark);

    as_visual_render_solid_bar(g_bg_visual, g_bar_w, g_bar_h, bg_fill, hairline);
    as_visual_set_transform(g_bg_visual, 0.0f, 0.0f, 1.0f, 1.0f);

    AsTextStyle label_style = {
        L"Segoe UI",
        (float)px(13),
        400,
        fg,
        AS_TEXT_ALIGN_LEFT,
        FALSE
    };
    AsTextStyle brand_style = {
        L"Segoe UI",
        (float)px(13),
        700,
        fg,
        AS_TEXT_ALIGN_LEFT,
        TRUE
    };

    /* 1. Left Logo */
    int logo_sz = px(15);
    RECT logo_hit = { px(8), 0, px(41), g_bar_h };
    g_slot_rects[AS_BAR_LOGO] = logo_hit;
    as_visual_set_hit_box(g_slot_visuals[AS_BAR_LOGO], AS_BAR_LOGO, logo_hit);
    if (g_logo_bmp) {
        as_visual_render_bitmap(g_slot_visuals[AS_BAR_LOGO], g_logo_bmp, logo_sz, logo_sz);
        as_visual_set_transform(g_slot_visuals[AS_BAR_LOGO],
            (float)px(17), (float)((g_bar_h - logo_sz) / 2), 1.0f, 1.0f);
    } else {
        as_visual_render_icon_and_text(g_slot_visuals[AS_BAR_LOGO], px(33), g_bar_h,
            0xEA90, (float)px(15), fg, px(33), NULL, label_style, 0, FALSE);
        as_visual_set_transform(g_slot_visuals[AS_BAR_LOGO], (float)px(8), 0.0f, 1.0f, 1.0f);
    }
    as_visual_set_visible(g_slot_visuals[AS_BAR_LOGO], TRUE);

    /* 2. Configurable Right Status Items (laid out right-to-left) */
    int right = g_bar_w - px(8);
    for (int i = g_right_count - 1; i >= 0; i--) {
        AsMenuBarSlot slot = g_right_order[i];
        switch (slot) {
        case AS_BAR_CLOCK: {
            SIZE clock_sz = {0, 0};
            as_visual_measure_text(g_clock_text, label_style, 400.0f, (float)g_bar_h, &clock_sz);
            int clock_w = clock_sz.cx + 2;
            place_right_slot(AS_BAR_CLOCK, &right, g_bar_h, clock_w);
            as_visual_render_text(g_slot_visuals[AS_BAR_CLOCK], clock_w, g_bar_h, g_clock_text, label_style);
            break;
        }
        case AS_BAR_CONTROL: {
            int ctrl_sz = px(15);
            int ctrl_pad = px(8);
            RECT ctrl_hit = { right - (ctrl_sz + 2 * ctrl_pad), 0, right, g_bar_h };
            right -= (ctrl_sz + 2 * ctrl_pad);
            g_slot_rects[AS_BAR_CONTROL] = ctrl_hit;
            as_visual_set_hit_box(g_slot_visuals[AS_BAR_CONTROL], AS_BAR_CONTROL, ctrl_hit);
            if (g_control_bmp) {
                as_visual_render_bitmap(g_slot_visuals[AS_BAR_CONTROL], g_control_bmp, ctrl_sz, ctrl_sz);
                as_visual_set_transform(g_slot_visuals[AS_BAR_CONTROL],
                    (float)(ctrl_hit.left + ctrl_pad), (float)((g_bar_h - ctrl_sz) / 2), 1.0f, 1.0f);
            } else {
                as_visual_render_icon_and_text(g_slot_visuals[AS_BAR_CONTROL], ctrl_sz, g_bar_h,
                    0xE9E9, (float)px(15), fg, ctrl_sz, NULL, label_style, 0, FALSE);
                as_visual_set_transform(g_slot_visuals[AS_BAR_CONTROL], (float)(ctrl_hit.left + ctrl_pad), 0.0f, 1.0f, 1.0f);
            }
            as_visual_set_visible(g_slot_visuals[AS_BAR_CONTROL], TRUE);
            break;
        }
        case AS_BAR_BATTERY: {
            if (g_battery_percent >= 0) {
                wchar_t bat_text[16];
                swprintf(bat_text, ARRAYSIZE(bat_text), L"%d%%", g_battery_percent);
                SIZE bat_sz = {0, 0};
                as_visual_measure_text(bat_text, label_style, 120.0f, (float)g_bar_h, &bat_sz);
                int bat_w = bat_sz.cx + px(23);
                wchar_t bat_glyph = as_status_battery_glyph(g_battery_percent, g_charging);

                place_right_slot(AS_BAR_BATTERY, &right, g_bar_h, bat_w);
                as_visual_render_icon_and_text(g_slot_visuals[AS_BAR_BATTERY], bat_w, g_bar_h,
                    bat_glyph, (float)px(15), fg, px(18), bat_text, label_style, 0, TRUE);
            }
            break;
        }
        case AS_BAR_NETWORK: {
            int net_text_w = 0;
            if (g_network_name[0]) {
                SIZE net_sz = {0, 0};
                as_visual_measure_text(g_network_name, label_style, (float)px(200), (float)g_bar_h, &net_sz);
                int cap = px(140);
                net_text_w = (net_sz.cx < cap ? net_sz.cx : cap) + px(6) + 2;
            }
            int net_total_w = px(16) + net_text_w;
            AsTextStyle net_style = label_style;
            net_style.ellipsis = TRUE;
            place_right_slot(AS_BAR_NETWORK, &right, g_bar_h, net_total_w);
            as_visual_render_icon_and_text(g_slot_visuals[AS_BAR_NETWORK], net_total_w, g_bar_h,
                g_network_icon, (float)px(15), fg, px(16),
                net_text_w ? g_network_name : NULL, net_style, px(22), FALSE);
            break;
        }
        case AS_BAR_VOLUME: {
            place_right_slot(AS_BAR_VOLUME, &right, g_bar_h, px(16));
            as_visual_render_icon_and_text(g_slot_visuals[AS_BAR_VOLUME], px(16), g_bar_h,
                g_volume_icon, (float)px(15), fg, px(16), NULL, label_style, 0, FALSE);
            break;
        }
        case AS_BAR_FOCUS: {
            place_right_slot(AS_BAR_FOCUS, &right, g_bar_h, px(16));
            as_visual_render_icon_and_text(g_slot_visuals[AS_BAR_FOCUS], px(16), g_bar_h,
                0xE708, (float)px(15), fg, px(16), NULL, label_style, 0, FALSE);
            break;
        }
        default:
            break;
        }
    }

    /* 2b. Hosted system-tray icons (macOS menu extras), right-to-left, left of status items */
    SIZE brand_sz = {0, 0};
    as_visual_measure_text(g_active_app, brand_style, (float)px(400), (float)g_bar_h, &brand_sz);
    int max_brand = px(360);
    int brand_w = (brand_sz.cx < max_brand ? brand_sz.cx : max_brand) + 4;
    layout_tray_icons(&right, brand_w, fg, label_style);

    /* 3. Active Application Name */
    int desired_right = px(49) + brand_w + px(8);
    int app_right = right < desired_right ? right : desired_right;
    if (app_right < px(55)) app_right = px(55);

    RECT app_hit = { px(41), 0, app_right, g_bar_h };
    int app_draw_w = app_right - px(49);
    if (app_draw_w < 8) app_draw_w = 8;

    g_slot_rects[AS_BAR_APP] = app_hit;
    as_visual_set_hit_box(g_slot_visuals[AS_BAR_APP], AS_BAR_APP, app_hit);
    as_visual_set_transform(g_slot_visuals[AS_BAR_APP], (float)px(49), 0.0f, 1.0f, 1.0f);
    as_visual_render_text(g_slot_visuals[AS_BAR_APP], app_draw_w, g_bar_h, g_active_app, brand_style);
    as_visual_set_visible(g_slot_visuals[AS_BAR_APP], TRUE);

    update_hover_pill();
    as_window_commit(g_win);
}

void as_menubar_layout(RECT physical_rc, UINT dpi, BOOL dark, BOOL topmost)
{
    if (!g_win) return;
    UINT effective_dpi = dpi ? dpi : USER_DEFAULT_SCREEN_DPI;
    BOOL theme_changed = !g_theme_loaded || (g_dark != dark);

    g_dpi = effective_dpi;
    g_dark = dark;
    g_bar_w = physical_rc.right - physical_rc.left;
    g_bar_h = physical_rc.bottom - physical_rc.top;

    if (theme_changed) {
        g_theme_loaded = TRUE;
        reload_theme_bitmaps();
        as_window_set_acrylic(g_win, acrylic_tint_for_theme(g_dark), g_dark, AS_CORNER_DO_NOT_ROUND);
    }

    as_window_place_physical(g_win, physical_rc, topmost);
    rebuild_menubar_visuals();
}

void as_menubar_set_topmost(BOOL topmost, BOOL hide_when_not_topmost)
{
    if (g_win) {
        as_window_set_topmost(g_win, topmost, hide_when_not_topmost);
    }
}

void as_menubar_set_active_app(const wchar_t *name)
{
    if (!name || !name[0]) return;
    if (!wcscmp(g_active_app, name)) return;
    lstrcpynW(g_active_app, name, ARRAYSIZE(g_active_app));
    rebuild_menubar_visuals();
}

const wchar_t *as_menubar_active_app(void)
{
    return g_active_app;
}

void as_menubar_set_hovered(int slot_id)
{
    if (slot_id == g_hovered_slot) return;
    g_hovered_slot = slot_id;
    update_hover_pill();
    if (g_win) as_window_commit(g_win);
}

BOOL as_menubar_refresh_clock_and_battery(void)
{
    SYSTEMTIME local;
    GetLocalTime(&local);
    static const wchar_t *days[] = { L"\x65E5", L"\x4E00", L"\x4E8C", L"\x4E09", L"\x56DB", L"\x4E94", L"\x516D" };
    wchar_t next[ARRAYSIZE(g_clock_text)];
    if (g_show_seconds) {
        swprintf(next, ARRAYSIZE(next), L"\x5468%ls %u\x6708%u\x65E5 %02u:%02u:%02u", days[local.wDayOfWeek],
            (unsigned)local.wMonth, (unsigned)local.wDay,
            (unsigned)local.wHour, (unsigned)local.wMinute, (unsigned)local.wSecond);
    } else {
        swprintf(next, ARRAYSIZE(next), L"\x5468%ls %u\x6708%u\x65E5 %02u:%02u", days[local.wDayOfWeek],
            (unsigned)local.wMonth, (unsigned)local.wDay,
            (unsigned)local.wHour, (unsigned)local.wMinute);
    }

    SYSTEM_POWER_STATUS power;
    BOOL has_battery = GetSystemPowerStatus(&power) &&
        power.BatteryFlag != 255 && !(power.BatteryFlag & 128) && power.BatteryLifePercent != 255;
    int percent = has_battery ? power.BatteryLifePercent : -1;
    BOOL is_charging = has_battery && power.ACLineStatus == 1;

    if (wcscmp(g_clock_text, next) || percent != g_battery_percent || is_charging != g_charging) {
        wcscpy(g_clock_text, next);
        g_battery_percent = percent;
        g_charging = is_charging;
        return TRUE;
    }
    return FALSE;
}

BOOL as_menubar_refresh_status(BOOL include_network)
{
    wchar_t volume = as_status_volume_glyph();
    BOOL changed = volume != g_volume_icon;
    g_volume_icon = volume;

    if (include_network) {
        wchar_t value[ARRAYSIZE(g_network_name)];
        wchar_t icon = as_status_network_glyph(value, ARRAYSIZE(value));
        if (icon != g_network_icon || wcscmp(value, g_network_name)) changed = TRUE;
        g_network_icon = icon;
        lstrcpynW(g_network_name, value, ARRAYSIZE(g_network_name));
    }
    return changed;
}

void as_menubar_commit_updates(void)
{
    rebuild_menubar_visuals();
}

int as_menubar_hit(POINT client_pt, RECT *out_slot_rect)
{
    if (!g_win) return -1;
    return as_window_hit_test(g_win, client_pt, out_slot_rect);
}

BOOL as_menubar_verify_contrast(void)
{
    float dark_ratio = as_color_contrast_ratio(text_color_for_theme(TRUE), fallback_bg_for_theme(TRUE));
    float light_ratio = as_color_contrast_ratio(text_color_for_theme(FALSE), fallback_bg_for_theme(FALSE));
    return dark_ratio >= 4.5f && light_ratio >= 4.5f;
}

void as_menubar_shutdown(void)
{
    if (g_logo_bmp) { as_bitmap_destroy(g_logo_bmp); g_logo_bmp = NULL; }
    if (g_control_bmp) { as_bitmap_destroy(g_control_bmp); g_control_bmp = NULL; }
    if (g_win) {
        as_window_destroy(g_win);
        g_win = NULL;
    }
    g_bg_visual = NULL;
    g_hover_visual = NULL;
    for (int i = 0; i < AS_BAR_COUNT; i++) g_slot_visuals[i] = NULL;
    for (int i = 0; i < AS_BAR_TRAY_MAX_SHOWN; i++) g_tray_visuals[i] = NULL;
    g_chevron_visual = NULL;
    g_tray_shown = 0;
    g_tray_has_overflow = FALSE;
    g_hovered_slot = -1;
    g_theme_loaded = FALSE;
}
