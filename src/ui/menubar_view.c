#include "menubar_view.h"
#include "dock_backdrop.h"
#include "../core/paths.h"
#include "../render/render.h"
#include "../status/menu_status.h"
#include "../shell/tray_host.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

typedef struct {
    DWORD serial;
    float cur_x;
    float start_x;
    float target_x;
    float y;
    float elapsed;
    BOOL active;
    BOOL valid;
} TraySlotAnim;

typedef struct {
    AsVisual *visual;
    int size;
    BOOL dark;
} TrayDot;

static const float k_tray_shift_duration_sec = 0.150f;

static AsWindow *g_win;
static AsRoundedBackdrop g_backdrop;
static RECT g_bar_rect;
static BOOL g_floating;
static BOOL g_backdrop_visible;
static int g_region_radius;
static AsWindow *g_shadow;
static AsVisual *g_shadow_visual;
static RECT g_shadow_rect;
static int g_shadow_w, g_shadow_h, g_shadow_radius, g_shadow_pad;
static float g_shadow_alpha;
static AsVisual *g_bg_visual;
static AsVisual *g_hover_visual;
static AsVisual *g_slot_visuals[AS_BAR_COUNT];
static RECT g_slot_rects[AS_BAR_COUNT];
static AsBitmap *g_logo_bmp;
static AsBitmap *g_control_bmp;
static AsVisual *g_tray_visuals[AS_BAR_TRAY_MAX_SHOWN];
static TrayDot g_tray_dots[AS_BAR_TRAY_MAX_SHOWN];
static TrayDot g_chevron_dot;
static TrayDot g_drag_dot;
static RECT g_tray_rects[AS_BAR_TRAY_MAX_SHOWN];
static int g_tray_slot_bar_idx[AS_BAR_TRAY_MAX_SHOWN];
static DWORD g_tray_slot_serial[AS_BAR_TRAY_MAX_SHOWN];
static float g_tray_slot_y[AS_BAR_TRAY_MAX_SHOWN];
static AsVisual *g_chevron_visual;
static AsVisual *g_drag_visual;
static RECT g_chevron_rect;
static RECT g_base_tray_rects_ltr[AS_BAR_TRAY_MAX_SHOWN];
static RECT g_base_chevron_rect;
static BOOL g_base_has_chevron;
static int g_tray_shown;
static int g_tray_squeezed;
static BOOL g_tray_has_overflow;
static BOOL g_chevron_temp_for_drag;
static AsMenubarTrayDragVisual g_tray_drag;
static TraySlotAnim g_tray_anims[AS_BAR_TRAY_MAX_SHOWN];
static BOOL g_tray_animating;
static BOOL g_animations_enabled = TRUE;
static int g_last_anim_bar_w;
static UINT g_last_anim_dpi;

static UINT g_dpi = USER_DEFAULT_SCREEN_DPI;
static BOOL g_dark;
static BOOL g_show_seconds;
static BOOL g_theme_loaded;
static HWND g_overlap_target;
static int g_bar_w;
static int g_bar_h;
static int g_hovered_slot = -1;

static AsSurfaceStyle g_style;
static AsSurfaceEnv g_env;
static BOOL g_style_set;
static BOOL g_composition_failed;
static AsSurfaceResolved g_res;
static BOOL g_fg_light;
static BOOL g_assets_loaded;
static BOOL g_assets_fg_light;
static int g_applied_state = -1;
static AsColor g_applied_gradient;
static BOOL g_applied_dark;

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
static int g_focus_state;     /* AsRadioState */
static int g_bluetooth_state; /* AsRadioState */
static wchar_t g_input_label[8] = L"\u4e2d";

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

    /* The "-dark" assets are the light glyphs drawn for dark backgrounds */
    g_logo_bmp = load_bar_asset(g_fg_light ? L"menu-logo-dark.png" : L"menu-logo-light.png");
    g_control_bmp = load_bar_asset(g_fg_light ? L"menu-controls-dark.png" : L"menu-controls-light.png");
    g_assets_loaded = TRUE;
    g_assets_fg_light = g_fg_light;
}

static BOOL colors_equal(AsColor a, AsColor b)
{
    return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a;
}

static void sync_floating_region(int radius)
{
    /* No window region: GDI regions are aliased and would cut the floating plate's anti-aliased
       corners, which the plate already draws as transparent. */
    g_region_radius = g_floating ? radius : 0;
}

static LRESULT CALLBACK shadow_proc(HWND hwnd, UINT message, WPARAM wp, LPARAM lp)
{
    if (message == WM_NCHITTEST) return HTTRANSPARENT;
    if (message == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    return DefWindowProcW(hwnd, message, wp, lp);
}

static void destroy_shadow(void)
{
    if (!g_shadow) return;
    HWND hwnd = as_window_hwnd(g_shadow);
    as_window_destroy(g_shadow);
    DestroyWindow(hwnd);
    g_shadow = NULL;
    g_shadow_visual = NULL;
    g_shadow_w = g_shadow_h = 0;
    SetRectEmpty(&g_shadow_rect);
}

static BOOL ensure_shadow(void)
{
    if (g_shadow) return TRUE;
    static const wchar_t name[] = L"AquaShell.MenuBarShadow";
    HINSTANCE instance = GetModuleHandleW(NULL);
    WNDCLASSW cls = {0};
    cls.lpszClassName = name;
    cls.lpfnWndProc = shadow_proc;
    cls.hInstance = instance;
    if (!RegisterClassW(&cls) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return FALSE;
    HWND hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST |
        WS_EX_NOREDIRECTIONBITMAP | WS_EX_TRANSPARENT, name, L"", WS_POPUP, 0, 0, 1, 1, NULL, NULL, instance, NULL);
    if (!hwnd) return FALSE;
    g_shadow = as_window_attach(hwnd);
    if (!g_shadow) {
        DestroyWindow(hwnd);
        return FALSE;
    }
    g_shadow_visual = as_visual_create(g_shadow);
    if (!g_shadow_visual) {
        destroy_shadow();
        return FALSE;
    }
    return TRUE;
}

static void sync_shadow(BOOL visible, int radius, float alpha)
{
    if (!visible || alpha <= 0.001f) {
        destroy_shadow();
        return;
    }
    if (!ensure_shadow()) return;
    int pad = px(30);
    if (g_shadow_w != g_bar_w || g_shadow_h != g_bar_h || g_shadow_radius != radius ||
        g_shadow_pad != pad || g_shadow_alpha != alpha) {
        AsPlateSpec plate = {0};
        plate.radius = (float)radius;
        plate.shadow_alpha = alpha;
        plate.shadow_blur_px = (float)px(24);
        plate.shadow_offset_y = (float)px(6);
        plate.dp = (float)g_dpi / 96;
        if (!as_visual_render_plate(g_shadow_visual, g_bar_w + pad * 2, g_bar_h + pad * 2,
                (float)pad, (float)pad, (float)g_bar_w, (float)g_bar_h, &plate)) {
            destroy_shadow();
            return;
        }
        as_window_commit(g_shadow);
        g_shadow_w = g_bar_w;
        g_shadow_h = g_bar_h;
        g_shadow_radius = radius;
        g_shadow_pad = pad;
        g_shadow_alpha = alpha;
    }
    RECT bounds = g_bar_rect;
    InflateRect(&bounds, pad, pad);
    HWND hwnd = as_window_hwnd(g_shadow);
    if (!EqualRect(&bounds, &g_shadow_rect) || !IsWindowVisible(hwnd)) {
        HWND front = as_rounded_backdrop_rect(&g_backdrop, NULL) ? g_backdrop.hwnd : as_window_hwnd(g_win);
        if (SetWindowPos(hwnd, front, bounds.left, bounds.top, bounds.right - bounds.left, bounds.bottom - bounds.top,
                SWP_NOACTIVATE | SWP_SHOWWINDOW)) g_shadow_rect = bounds;
    }
}

static void sync_surface(void)
{
    if (!g_win) return;
    if (!g_style_set) {
        as_surface_style_defaults(&g_style, FALSE);
        as_surface_env_defaults(&g_env, g_dark);
        g_style_set = TRUE;
    }
    AsSurfaceEnv env = g_env;
    env.dark_theme = g_dark;
    if (g_composition_failed) env.composition_failed = TRUE;

    AsSurfaceResolved res;
    as_surface_resolve(&g_style, &env, FALSE, g_dpi, &res);
    int radius = g_floating ? (int)fminf(res.corner_px, (float)g_bar_h / 2.0f) : 0;
    sync_floating_region(radius);
    if (g_floating) {
        if (g_applied_state != 0 || g_applied_dark != g_dark) {
            AsBackdropSpec none = {0, {0}, g_dark, AS_CORNER_DO_NOT_ROUND};
            as_window_set_backdrop(g_win, &none);
            g_applied_state = 0;
            g_applied_dark = g_dark;
        }
        AsBackdropSpec spec = {res.accent_state, res.accent_gradient, g_dark, AS_CORNER_DO_NOT_ROUND};
        BOOL visible = g_backdrop_visible && IsWindowVisible(as_window_hwnd(g_win));
        if (!as_rounded_backdrop_sync(&g_backdrop, as_window_hwnd(g_win), res.accent_state != 0,
                visible, g_bar_rect, radius, &spec)) {
            as_rounded_backdrop_destroy(&g_backdrop);
            g_composition_failed = TRUE;
            env.composition_failed = TRUE;
            as_surface_resolve(&g_style, &env, FALSE, g_dpi, &res);
        }
        if (res.effective == AS_MAT_ACRYLIC) res.fill = res.accent_gradient;
        sync_shadow(visible, radius, res.shadow_alpha);
    } else if (res.accent_state != g_applied_state || g_applied_dark != g_dark ||
        !colors_equal(res.accent_gradient, g_applied_gradient)) {
        AsBackdropSpec spec = { res.accent_state, res.accent_gradient, g_dark, AS_CORNER_DO_NOT_ROUND };
        if (!as_window_set_backdrop(g_win, &spec) && res.accent_state != 0) {
            g_composition_failed = TRUE;
            env.composition_failed = TRUE;
            as_surface_resolve(&g_style, &env, FALSE, g_dpi, &res);
            spec.accent_state = res.accent_state;
            spec.gradient = res.accent_gradient;
            as_window_set_backdrop(g_win, &spec);
        }
        g_applied_state = res.accent_state;
        g_applied_gradient = res.accent_gradient;
        g_applied_dark = g_dark;
    }
    g_res = res;
    g_fg_light = res.text_is_light;
    if (!g_assets_loaded || g_assets_fg_light != g_fg_light) reload_theme_bitmaps();
}

static BOOL bar_text(AsVisual *visual, int w, int h, const wchar_t *text, AsTextStyle style)
{
    return as_visual_render_text_ex(visual, w, h, text, style, g_res.text_shadow);
}

static BOOL bar_glyph(AsVisual *visual, int w, int h, wchar_t glyph, float glyph_px, AsColor glyph_color,
    int glyph_box_w, const wchar_t *text, AsTextStyle text_style, int text_left_x, BOOL glyph_on_right)
{
    return as_visual_render_icon_and_text_ex(visual, w, h, glyph, glyph_px, glyph_color, glyph_box_w,
        text, text_style, text_left_x, glyph_on_right, g_res.text_shadow);
}

static void update_hover_pill(void)
{
    if (!g_hover_visual) return;
    RECT rc = {0};
    BOOL drag_chev_hl = FALSE;
    if (g_tray_drag.active) {
        if (g_tray_drag.drop_target == AS_TRAY_DROP_CHEVRON &&
            (g_tray_has_overflow || g_chevron_temp_for_drag)) {
            rc = g_chevron_rect;
            drag_chev_hl = TRUE;
        } else {
            as_visual_set_visible(g_hover_visual, FALSE);
            return;
        }
    } else if (g_hovered_slot >= 0 && g_hovered_slot < AS_BAR_COUNT) {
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
    AsColor fill = drag_chev_hl
        ? (g_dark ? as_rgba(10, 132, 255, 115) : as_rgba(0, 122, 255, 72))
        : (g_fg_light ? as_rgba(255, 255, 255, 30) : as_rgba(0, 0, 0, 20));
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

    /* Created last so the dragged icon always renders above all tray icons */
    g_drag_visual = as_visual_create(g_win);
    if (!g_drag_visual) return FALSE;
    as_visual_set_visible(g_drag_visual, FALSE);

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
    if (!_stricmp(name, "input") || !_stricmp(name, "ime")) { *out_slot = AS_BAR_INPUT; return TRUE; }
    if (!_stricmp(name, "bluetooth")) { *out_slot = AS_BAR_BLUETOOTH; return TRUE; }
    if (!_stricmp(name, "settings")) { *out_slot = AS_BAR_SETTINGS; return TRUE; }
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

static void position_tray_dot(TrayDot *dot, float x, float y)
{
    as_visual_set_transform(dot->visual, x - dot->size / 2, y - dot->size / 2, 1.0f, 1.0f);
}

static void show_tray_dot(TrayDot *dot, float x, float y, float opacity)
{
    if (!dot->visual) dot->visual = as_visual_create(g_win);
    if (!dot->visual) return;
    int size = px(6);
    if (dot->size != size || dot->dark != g_dark) {
        if (!as_visual_render_round_rect_in_canvas(dot->visual, size, size, 0, 0, (float)size,
                (float)size, size * 0.5f, as_rgba(255, 59, 48, 255), fallback_bg_for_theme(g_dark),
                (float)px(1))) return;
        dot->size = size;
        dot->dark = g_dark;
    }
    position_tray_dot(dot, x, y);
    as_visual_set_opacity(dot->visual, opacity);
    as_visual_set_visible(dot->visual, TRUE);
}

static BOOL overflow_has_attention(int squeezed, int hidden)
{
    for (int i = 0; i < squeezed; i++) {
        if (as_tray_host_has_attention(as_tray_host_zone_icon(AS_TRAY_ZONE_BAR, i))) return TRUE;
    }
    for (int i = 0; i < hidden; i++) {
        if (as_tray_host_has_attention(as_tray_host_zone_icon(AS_TRAY_ZONE_HIDDEN, i))) return TRUE;
    }
    return FALSE;
}

static void hide_tray_visuals(void)
{
    for (int i = 0; i < AS_BAR_TRAY_MAX_SHOWN; i++) {
        if (!g_tray_visuals[i]) continue;
        as_visual_set_visible(g_tray_visuals[i], FALSE);
        as_visual_set_visible(g_tray_dots[i].visual, FALSE);
        as_visual_set_hit_box(g_tray_visuals[i], -1, (RECT){0});
        g_tray_slot_bar_idx[i] = -1;
        g_tray_slot_serial[i] = 0;
    }
    if (g_chevron_visual) {
        as_visual_set_visible(g_chevron_visual, FALSE);
        as_visual_set_hit_box(g_chevron_visual, -1, (RECT){0});
    }
    as_visual_set_visible(g_chevron_dot.visual, FALSE);
    as_visual_set_visible(g_drag_dot.visual, FALSE);
    if (g_drag_visual) {
        as_visual_set_visible(g_drag_visual, FALSE);
        as_visual_set_hit_box(g_drag_visual, -1, (RECT){0});
    }
    memset(g_tray_rects, 0, sizeof(g_tray_rects));
    memset(g_base_tray_rects_ltr, 0, sizeof(g_base_tray_rects_ltr));
    memset(&g_chevron_rect, 0, sizeof(g_chevron_rect));
    memset(&g_base_chevron_rect, 0, sizeof(g_base_chevron_rect));
    g_base_has_chevron = FALSE;
    g_tray_shown = 0;
    g_tray_squeezed = 0;
    g_tray_has_overflow = FALSE;
    g_chevron_temp_for_drag = FALSE;
}

static const TraySlotAnim *find_prev_anim(const TraySlotAnim *prev, int count, DWORD serial)
{
    if (!serial) return NULL;
    for (int i = 0; i < count; i++) {
        if (prev[i].valid && prev[i].serial == serial) return &prev[i];
    }
    return NULL;
}

static void layout_tray_icons(int *right, int brand_w, AsColor fg, AsTextStyle label_style)
{
    TraySlotAnim prev_anims[AS_BAR_TRAY_MAX_SHOWN];
    memcpy(prev_anims, g_tray_anims, sizeof(prev_anims));
    memset(g_tray_anims, 0, sizeof(g_tray_anims));
    g_tray_animating = FALSE;

    BOOL snap_all = (!g_animations_enabled) ||
        (g_last_anim_bar_w != g_bar_w) || (g_last_anim_dpi != g_dpi);
    g_last_anim_bar_w = g_bar_w;
    g_last_anim_dpi = g_dpi;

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

    int base_right = *right - px(4);
    int base_left_of_slots = base_right - shown * slot_w;

    /* Compute stable base left-to-right rects (used for drag geometry & hit testing) */
    for (int i = 0; i < shown; i++) {
        int left = base_left_of_slots + i * slot_w;
        g_base_tray_rects_ltr[i] = (RECT){ left, 0, left + slot_w, g_bar_h };
    }
    BOOL can_temp_chev = (!overflow && avail >= shown * slot_w + chev_w);
    if (overflow || can_temp_chev) {
        g_base_chevron_rect = (RECT){ base_left_of_slots - chev_w, 0, base_left_of_slots, g_bar_h };
        g_base_has_chevron = TRUE;
    }

    /* Compute drag-time visual X target for each shown bar icon (L->R index i -> slot s = shown-1-i) */
    int drag_ltr = -1;
    if (g_tray_drag.active && g_tray_drag.from_bar && g_tray_drag.drag_key[0]) {
        for (int i = 0; i < shown; i++) {
            int bar_idx = squeezed + i;
            const wchar_t *k = as_tray_host_key(AS_TRAY_ZONE_BAR, bar_idx);
            if (k && _wcsicmp(k, g_tray_drag.drag_key) == 0) {
                drag_ltr = i;
                break;
            }
        }
    }

    int target_left_ltr[AS_BAR_TRAY_MAX_SHOWN];
    for (int i = 0; i < shown; i++) {
        target_left_ltr[i] = g_base_tray_rects_ltr[i].left;
    }

    if (g_tray_drag.active) {
        if (g_tray_drag.from_bar && drag_ltr >= 0) {
            int rem_count = shown - 1;
            int ins = g_tray_drag.bar_insert_idx;
            if (ins < 0) ins = 0;
            if (ins > rem_count) ins = rem_count;
            int r = 0;
            for (int i = 0; i < shown; i++) {
                if (i == drag_ltr) continue;
                int dest_slot;
                if (g_tray_drag.drop_target == AS_TRAY_DROP_BAR) {
                    dest_slot = (r < ins) ? r : (r + 1);
                } else {
                    /* Dragged icon left the bar -> close gap, keep right edge flush */
                    dest_slot = r + 1;
                }
                target_left_ltr[i] = base_left_of_slots + dest_slot * slot_w;
                r++;
            }
        } else if (!g_tray_drag.from_bar && g_tray_drag.drop_target == AS_TRAY_DROP_BAR) {
            int ins = g_tray_drag.bar_insert_idx;
            if (ins < 0) ins = 0;
            if (ins > shown) ins = shown;
            for (int i = 0; i < shown; i++) {
                if (i < ins) {
                    target_left_ltr[i] = g_base_tray_rects_ltr[i].left - slot_w;
                }
            }
        }
    }

    *right = base_right;
    /* Place visual left-to-right order [squeezed .. bar_count-1] by stepping right-to-left:
       slot 0 (rightmost) = bar_count - 1, ..., slot shown-1 (leftmost) = squeezed. */
    for (int s = 0; s < shown; s++) {
        int bar_idx = bar_count - 1 - s;
        int ltr = shown - 1 - s;
        RECT hit = { *right - slot_w, 0, *right, g_bar_h };
        *right -= slot_w;
        g_tray_rects[s] = hit;
        g_tray_slot_bar_idx[s] = bar_idx;

        const AsTrayIcon *icon_entry = as_tray_host_zone_icon(AS_TRAY_ZONE_BAR, bar_idx);
        DWORD serial = icon_entry ? icon_entry->serial : 0;
        g_tray_slot_serial[s] = serial;

        if (g_tray_drag.active && g_tray_drag.from_bar && ltr == drag_ltr) {
            /* Dragged icon is rendered on g_drag_visual instead */
            as_visual_set_visible(g_tray_visuals[s], FALSE);
            as_visual_set_hit_box(g_tray_visuals[s], -1, (RECT){0});
            continue;
        }

        const AsBitmap *bmp = as_tray_host_zone_bitmap(AS_TRAY_ZONE_BAR, bar_idx, icon_px);
        if (bmp) {
            as_visual_render_bitmap(g_tray_visuals[s], bmp, icon_px, icon_px);
        } else {
            bar_glyph(g_tray_visuals[s], icon_px, g_bar_h,
                0xE946, (float)px(14), fg, icon_px, NULL, label_style, 0, FALSE);
        }

        float target_x = (float)(target_left_ltr[ltr] + (slot_w - icon_px) / 2);
        float y = bmp ? (float)((g_bar_h - icon_px) / 2) : 0.0f;
        g_tray_slot_y[s] = y;

        float draw_x = target_x;
        const TraySlotAnim *prev = find_prev_anim(prev_anims, AS_BAR_TRAY_MAX_SHOWN, serial);
        if (!snap_all && prev && fabsf(target_x - prev->cur_x) > 0.5f) {
            if (prev->active && fabsf(prev->target_x - target_x) <= 0.5f) {
                g_tray_anims[s] = *prev;
                draw_x = prev->cur_x;
                g_tray_animating = TRUE;
            } else {
                g_tray_anims[s].serial = serial;
                g_tray_anims[s].cur_x = prev->cur_x;
                g_tray_anims[s].start_x = prev->cur_x;
                g_tray_anims[s].target_x = target_x;
                g_tray_anims[s].y = y;
                g_tray_anims[s].elapsed = 0.0f;
                g_tray_anims[s].active = TRUE;
                g_tray_anims[s].valid = TRUE;
                draw_x = prev->cur_x;
                g_tray_animating = TRUE;
            }
        } else {
            g_tray_anims[s].serial = serial;
            g_tray_anims[s].cur_x = target_x;
            g_tray_anims[s].start_x = target_x;
            g_tray_anims[s].target_x = target_x;
            g_tray_anims[s].y = y;
            g_tray_anims[s].elapsed = k_tray_shift_duration_sec;
            g_tray_anims[s].active = FALSE;
            g_tray_anims[s].valid = TRUE;
        }

        as_visual_set_opacity(g_tray_visuals[s], 1.0f);
        as_visual_set_transform(g_tray_visuals[s], roundf(draw_x), y, 1.0f, 1.0f);
        as_visual_set_hit_box(g_tray_visuals[s], AS_BAR_TRAY_BASE + s, hit);
        as_visual_set_visible(g_tray_visuals[s], TRUE);
        if (as_tray_host_has_attention(icon_entry)) {
            show_tray_dot(&g_tray_dots[s], roundf(draw_x) + icon_px, (float)((g_bar_h - icon_px) / 2), 1.0f);
        }
        RECT scr = { win_rc.left + hit.left, win_rc.top + hit.top, win_rc.left + hit.right, win_rc.top + hit.bottom };
        as_tray_host_zone_set_rect(AS_TRAY_ZONE_BAR, bar_idx, scr);
    }

    BOOL show_temp_chev = (g_tray_drag.active && g_tray_drag.from_bar && can_temp_chev);
    int chev_shift_x = 0;
    if (g_tray_drag.active && !g_tray_drag.from_bar && g_tray_drag.drop_target == AS_TRAY_DROP_BAR) {
        chev_shift_x = -slot_w;
    }

    if (overflow || show_temp_chev) {
        RECT hit = { *right - chev_w + chev_shift_x, 0, *right + chev_shift_x, g_bar_h };
        if (hit.left < min_left) {
            int dx = min_left - hit.left;
            hit.left += dx;
            hit.right += dx;
        }
        *right -= chev_w;
        g_chevron_rect = hit;
        g_chevron_temp_for_drag = show_temp_chev;
        AsColor chev_fg = show_temp_chev
            ? (g_fg_light ? as_rgba(238, 238, 240, 175) : as_rgba(20, 20, 22, 165))
            : fg;
        bar_glyph(g_chevron_visual, px(12), g_bar_h,
            0xE70D, (float)px(10), chev_fg, px(12), NULL, label_style, 0, FALSE);
        as_visual_set_transform(g_chevron_visual, (float)(hit.left + (chev_w - px(12)) / 2), 0.0f, 1.0f, 1.0f);
        as_visual_set_hit_box(g_chevron_visual, overflow ? AS_BAR_TRAY_CHEVRON : -1, hit);
        as_visual_set_visible(g_chevron_visual, TRUE);
        if (overflow) {
            if (overflow_has_attention(squeezed, hidden_count)) {
                show_tray_dot(&g_chevron_dot, (float)(hit.right - px(4)), (float)(g_bar_h / 2 - px(5)), 1.0f);
            }
            RECT scr = { win_rc.left + hit.left, win_rc.top + hit.top, win_rc.left + hit.right, win_rc.top + hit.bottom };
            for (int i = 0; i < squeezed; i++) {
                as_tray_host_zone_set_rect(AS_TRAY_ZONE_BAR, i, scr);
            }
            for (int i = 0; i < hidden_count; i++) {
                as_tray_host_zone_set_rect(AS_TRAY_ZONE_HIDDEN, i, scr);
            }
        }
    }

    /* Dragged icon overlay visual: horizontal follow clamped to [chevron .. rightmost slot], opacity 0.6 */
    if (g_tray_drag.active && g_tray_drag.show_drag_visual && g_drag_visual && g_tray_drag.drag_key[0]) {
        const AsBitmap *dbmp = as_tray_host_bitmap_by_key(g_tray_drag.drag_key, icon_px);
        if (dbmp) {
            as_visual_render_bitmap(g_drag_visual, dbmp, icon_px, icon_px);
        } else {
            bar_glyph(g_drag_visual, icon_px, g_bar_h,
                0xE946, (float)px(14), fg, icon_px, NULL, label_style, 0, FALSE);
        }
        int clamp_left = (overflow || show_temp_chev) ? g_chevron_rect.left : base_left_of_slots;
        if (!g_tray_drag.from_bar && shown == 0) clamp_left = base_right - slot_w;
        int clamp_right = base_right - icon_px;
        if (clamp_right < clamp_left) clamp_right = clamp_left;
        int draw_x = g_tray_drag.pointer_client_x - icon_px / 2;
        if (draw_x < clamp_left) draw_x = clamp_left;
        if (draw_x > clamp_right) draw_x = clamp_right;
        float dy = dbmp ? (float)((g_bar_h - icon_px) / 2) : 0.0f;
        as_visual_set_opacity(g_drag_visual, 0.6f);
        as_visual_set_transform(g_drag_visual, (float)draw_x, dy, 1.0f, 1.0f);
        as_visual_set_visible(g_drag_visual, TRUE);
        if (as_tray_host_has_attention(as_tray_host_icon_by_key(g_tray_drag.drag_key))) {
            show_tray_dot(&g_drag_dot, (float)(draw_x + icon_px), (float)((g_bar_h - icon_px) / 2), 0.6f);
        }
    }

    *right -= px(4);

    g_tray_shown = shown;
    g_tray_squeezed = squeezed;
    g_tray_has_overflow = overflow;
}

void as_menubar_set_animations_enabled(BOOL enabled)
{
    g_animations_enabled = enabled ? TRUE : FALSE;
}

BOOL as_menubar_is_animating(void)
{
    return g_tray_animating;
}

void as_menubar_step(double dt_sec)
{
    if (!g_win || !g_tray_animating) return;
    if (dt_sec < 0.0) dt_sec = 0.0;
    if (dt_sec > 0.05) dt_sec = 0.05;

    BOOL still_moving = FALSE;
    for (int s = 0; s < g_tray_shown && s < AS_BAR_TRAY_MAX_SHOWN; s++) {
        TraySlotAnim *a = &g_tray_anims[s];
        if (!a->valid || !a->active) continue;
        a->elapsed += (float)dt_sec;
        float t = k_tray_shift_duration_sec > 0.0f ? (a->elapsed / k_tray_shift_duration_sec) : 1.0f;
        if (t >= 1.0f || !g_animations_enabled) {
            a->cur_x = a->target_x;
            a->active = FALSE;
        } else {
            float e = as_anim_shell_ease(t);
            a->cur_x = a->start_x + (a->target_x - a->start_x) * e;
            still_moving = TRUE;
        }
        if (g_tray_visuals[s]) {
            as_visual_set_transform(g_tray_visuals[s], roundf(a->cur_x), a->y, 1.0f, 1.0f);
        }
        position_tray_dot(&g_tray_dots[s], roundf(a->cur_x) + px(16), (float)((g_bar_h - px(16)) / 2));
    }
    g_tray_animating = still_moving;
    as_window_commit(g_win);
}

static void rebuild_menubar_visuals(void);

void as_menubar_set_tray_drag(const AsMenubarTrayDragVisual *drag)
{
    if (drag) {
        g_tray_drag = *drag;
    } else {
        memset(&g_tray_drag, 0, sizeof(g_tray_drag));
    }
    rebuild_menubar_visuals();
}

void as_menubar_get_tray_drag_geom(AsTrayDragGeom *out_geom)
{
    if (!out_geom) return;
    memset(out_geom, 0, sizeof(*out_geom));
    if (!g_win) return;

    HWND hwnd = as_window_hwnd(g_win);
    RECT win_rc = {0};
    GetWindowRect(hwnd, &win_rc);
    out_geom->bar_rect = win_rc;
    out_geom->dpi = g_dpi ? g_dpi : USER_DEFAULT_SCREEN_DPI;

    int shown = g_tray_shown;
    if (shown > AS_TRAY_DRAG_MAX_BAR_SLOTS) shown = AS_TRAY_DRAG_MAX_BAR_SLOTS;
    out_geom->bar_slot_count = shown;
    for (int i = 0; i < shown; i++) {
        RECT r = g_base_tray_rects_ltr[i];
        OffsetRect(&r, win_rc.left, win_rc.top);
        out_geom->bar_slot_rects[i] = r;
    }

    out_geom->has_chevron = g_base_has_chevron;
    if (g_base_has_chevron) {
        RECT cr = g_base_chevron_rect;
        OffsetRect(&cr, win_rc.left, win_rc.top);
        out_geom->chevron_rect = cr;
    }

    if (shown > 0) {
        out_geom->tray_band_rect.left = g_base_has_chevron
            ? out_geom->chevron_rect.left
            : out_geom->bar_slot_rects[0].left;
        out_geom->tray_band_rect.top = win_rc.top;
        out_geom->tray_band_rect.right = out_geom->bar_slot_rects[shown - 1].right;
        out_geom->tray_band_rect.bottom = win_rc.bottom;
    } else if (g_base_has_chevron) {
        out_geom->tray_band_rect = out_geom->chevron_rect;
    }
}

void as_menubar_get_chevron_screen_rect(RECT *out_rc)
{
    if (!out_rc) return;
    memset(out_rc, 0, sizeof(*out_rc));
    if (!g_win || (!g_tray_has_overflow && !g_chevron_temp_for_drag && !g_base_has_chevron)) return;
    RECT win_rc = {0};
    GetWindowRect(as_window_hwnd(g_win), &win_rc);
    RECT r = (g_tray_has_overflow || g_chevron_temp_for_drag) ? g_chevron_rect : g_base_chevron_rect;
    OffsetRect(&r, win_rc.left, win_rc.top);
    *out_rc = r;
}

int as_menubar_tray_shown_count(void)
{
    return g_tray_shown;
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

int as_menubar_tray_ltr_slot(int hit_id)
{
    if (hit_id < AS_BAR_TRAY_BASE) return -1;
    int slot = hit_id - AS_BAR_TRAY_BASE;
    if (slot < 0 || slot >= g_tray_shown || slot >= AS_BAR_TRAY_MAX_SHOWN) return -1;
    return g_tray_shown - 1 - slot;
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

    sync_surface();
    AsColor fg = g_res.text;
    AsColor dim = fg;
    dim.a = (uint8_t)(fg.a * 45 / 100);

    AsPlateSpec plate;
    memset(&plate, 0, sizeof(plate));
    plate.radius = g_floating ? (float)g_region_radius : 0.0f;
    plate.fill = g_res.fill;
    plate.border = g_res.border;
    plate.border_px = (g_floating && g_res.accent_state != 0) ? 1.5f : 1.0f;
    if (g_floating && g_res.accent_state && !plate.border.a) {
        plate.border = g_res.fill;
        plate.border.a = 40;
    }
    plate.noise = g_res.noise;
    plate.highlight = g_res.highlight;
    plate.edge = g_res.edge;
    plate.dp = (float)g_dpi / 96.0f;
    plate.dark = g_dark;
    plate.bar = !g_floating;
    as_visual_render_plate(g_bg_visual, g_bar_w, g_bar_h, 0.0f, 0.0f, (float)g_bar_w, (float)g_bar_h, &plate);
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
        bar_glyph(g_slot_visuals[AS_BAR_LOGO], px(33), g_bar_h,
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
            bar_text(g_slot_visuals[AS_BAR_CLOCK], clock_w, g_bar_h, g_clock_text, label_style);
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
                bar_glyph(g_slot_visuals[AS_BAR_CONTROL], ctrl_sz, g_bar_h,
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
                bar_glyph(g_slot_visuals[AS_BAR_BATTERY], bat_w, g_bar_h,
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
            bar_glyph(g_slot_visuals[AS_BAR_NETWORK], net_total_w, g_bar_h,
                g_network_icon, (float)px(15), fg, px(16),
                net_text_w ? g_network_name : NULL, net_style, px(22), FALSE);
            break;
        }
        case AS_BAR_VOLUME: {
            place_right_slot(AS_BAR_VOLUME, &right, g_bar_h, px(16));
            bar_glyph(g_slot_visuals[AS_BAR_VOLUME], px(16), g_bar_h,
                g_volume_icon, (float)px(15), fg, px(16), NULL, label_style, 0, FALSE);
            break;
        }
        case AS_BAR_FOCUS: {
            place_right_slot(AS_BAR_FOCUS, &right, g_bar_h, px(16));
            bar_glyph(g_slot_visuals[AS_BAR_FOCUS], px(16), g_bar_h,
                0xE708, (float)px(15), g_focus_state == 1 ? fg : dim, px(16), NULL, label_style, 0, FALSE);
            break;
        }
        case AS_BAR_BLUETOOTH: {
            place_right_slot(AS_BAR_BLUETOOTH, &right, g_bar_h, px(16));
            bar_glyph(g_slot_visuals[AS_BAR_BLUETOOTH], px(16), g_bar_h,
                0xE702, (float)px(15), g_bluetooth_state == 1 ? fg : dim, px(16), NULL, label_style, 0, FALSE);
            break;
        }
        case AS_BAR_SETTINGS: {
            place_right_slot(AS_BAR_SETTINGS, &right, g_bar_h, px(16));
            bar_glyph(g_slot_visuals[AS_BAR_SETTINGS], px(16), g_bar_h,
                0xE713, (float)px(15), fg, px(16), NULL, label_style, 0, FALSE);
            break;
        }
        case AS_BAR_INPUT: {
            AsTextStyle input_style = label_style;
            input_style.font_weight = 600;
            input_style.align = AS_TEXT_ALIGN_CENTER;
            SIZE in_sz = {0, 0};
            as_visual_measure_text(g_input_label, input_style, (float)px(60), (float)g_bar_h, &in_sz);
            int in_w = in_sz.cx + 2 < px(16) ? px(16) : in_sz.cx + 2;
            place_right_slot(AS_BAR_INPUT, &right, g_bar_h, in_w);
            bar_text(g_slot_visuals[AS_BAR_INPUT], in_w, g_bar_h, g_input_label, input_style);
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
    bar_text(g_slot_visuals[AS_BAR_APP], app_draw_w, g_bar_h, g_active_app, brand_style);
    as_visual_set_visible(g_slot_visuals[AS_BAR_APP], TRUE);

    update_hover_pill();
    as_window_commit(g_win);
}

void as_menubar_set_floating(BOOL floating)
{
    if (g_floating == floating) return;
    g_floating = floating;
    g_applied_state = -1;
    g_composition_failed = FALSE;
    if (!floating) as_menubar_hide_backdrop();
}

void as_menubar_hide_backdrop(void)
{
    g_backdrop_visible = FALSE;
    as_rounded_backdrop_destroy(&g_backdrop);
    destroy_shadow();
}

BOOL as_menubar_backdrop_rect(RECT *out_screen_rect)
{
    return as_rounded_backdrop_rect(&g_backdrop, out_screen_rect);
}

static BOOL window_topmost(HWND window)
{
    return (GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
}

static void stack_layer_behind(HWND layer, HWND front, BOOL topmost)
{
    if (!layer || !front) return;
    const UINT flags = SWP_NOACTIVATE | SWP_NOSIZE | SWP_NOMOVE;
    if (window_topmost(layer) != topmost) {
        SetWindowPos(layer, topmost ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0, flags);
    }
    if (GetWindow(layer, GW_HWNDPREV) != front) SetWindowPos(layer, front, 0, 0, 0, 0, flags);
}

static void restack_menu_layers(HWND bar)
{
    BOOL topmost = window_topmost(bar);
    HWND front = bar;
    if (as_rounded_backdrop_rect(&g_backdrop, NULL)) {
        stack_layer_behind(g_backdrop.hwnd, front, topmost);
        front = g_backdrop.hwnd;
    }
    if (g_shadow) stack_layer_behind(as_window_hwnd(g_shadow), front, topmost);
}

void as_menubar_yield_to(HWND window)
{
    if (!g_win) return;
    HWND bar = as_window_hwnd(g_win);
    if (window == bar || (window && !IsWindow(window))) window = NULL;
    g_overlap_target = window;
    BOOL topmost = window == NULL;
    if (window_topmost(bar) != topmost) as_window_set_topmost(g_win, topmost, FALSE);
    if (window && !window_topmost(window)) stack_layer_behind(bar, window, FALSE);
    restack_menu_layers(bar);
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
    g_bar_rect = physical_rc;
    g_backdrop_visible = topmost;

    if (theme_changed) {
        g_theme_loaded = TRUE;
        g_composition_failed = FALSE;
    }

    if (topmost) {
        as_window_move_physical(g_win, physical_rc);
        as_menubar_yield_to(g_overlap_target);
    } else {
        as_window_place_physical(g_win, physical_rc, FALSE);
    }
    rebuild_menubar_visuals();
    if (topmost) restack_menu_layers(as_window_hwnd(g_win));
}

void as_menubar_set_topmost(BOOL topmost, BOOL hide_when_not_topmost)
{
    if (g_win) {
        if (!topmost) {
            g_overlap_target = NULL;
            as_menubar_hide_backdrop();
        }
        as_window_set_topmost(g_win, topmost, hide_when_not_topmost);
        if (topmost) as_rounded_backdrop_restack(&g_backdrop, as_window_hwnd(g_win));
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

BOOL as_menubar_set_focus_state(int radio_state)
{
    if (radio_state == g_focus_state) return FALSE;
    g_focus_state = radio_state;
    return TRUE;
}

BOOL as_menubar_set_bluetooth_state(int radio_state)
{
    if (radio_state == g_bluetooth_state) return FALSE;
    g_bluetooth_state = radio_state;
    return TRUE;
}

BOOL as_menubar_set_input_label(const wchar_t *label)
{
    if (!label || !label[0] || !wcscmp(label, g_input_label)) return FALSE;
    lstrcpynW(g_input_label, label, ARRAYSIZE(g_input_label));
    return TRUE;
}

BOOL as_menubar_shows(AsMenuBarSlot slot)
{
    for (int i = 0; i < g_right_count; i++) {
        if (g_right_order[i] == slot) return TRUE;
    }
    return FALSE;
}

BOOL as_menubar_slot_rect(AsMenuBarSlot slot, RECT *out_rc)
{
    if ((int)slot < 0 || slot >= AS_BAR_COUNT || !out_rc) return FALSE;
    *out_rc = g_slot_rects[slot];
    return out_rc->right > out_rc->left;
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

BOOL as_menubar_set_surface(const AsSurfaceStyle *style, const AsSurfaceEnv *env)
{
    AsSurfaceStyle s;
    if (style) s = *style;
    else as_surface_style_defaults(&s, FALSE);
    as_surface_style_normalize(&s);
    AsSurfaceEnv e;
    if (env) e = *env;
    else as_surface_env_defaults(&e, g_dark);

    BOOL changed = !g_style_set || !as_surface_style_equal(&s, &g_style) ||
        memcmp(&e, &g_env, sizeof(e)) != 0;
    if (!changed) return FALSE;
    g_style = s;
    g_env = e;
    g_style_set = TRUE;
    g_composition_failed = FALSE;
    g_applied_state = -1;
    return TRUE;
}

void as_menubar_get_surface(AsSurfaceResolved *out_resolved, int *out_backdrop_state)
{
    if (out_resolved) *out_resolved = g_res;
    if (out_backdrop_state) *out_backdrop_state = g_floating ?
        (as_menubar_backdrop_rect(NULL) ? g_res.accent_state : 0) : as_window_backdrop_state(g_win);
}

void as_menubar_shutdown(void)
{
    as_menubar_hide_backdrop();
    g_floating = FALSE;
    g_region_radius = 0;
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
    memset(g_tray_dots, 0, sizeof(g_tray_dots));
    g_chevron_dot = (TrayDot){0};
    g_drag_dot = (TrayDot){0};
    g_chevron_visual = NULL;
    g_drag_visual = NULL;
    g_tray_shown = 0;
    g_tray_has_overflow = FALSE;
    g_chevron_temp_for_drag = FALSE;
    g_tray_animating = FALSE;
    memset(&g_tray_drag, 0, sizeof(g_tray_drag));
    memset(g_tray_anims, 0, sizeof(g_tray_anims));
    g_hovered_slot = -1;
    g_theme_loaded = FALSE;
    g_assets_loaded = FALSE;
    g_applied_state = -1;
    g_composition_failed = FALSE;
}
