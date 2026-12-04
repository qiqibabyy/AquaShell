#include "dock_view.h"
#include "dock_backdrop.h"
#include "dock_metrics.h"
#include "surface_style.h"
#include "../apps/icon_cache.h"
#include "../core/log.h"
#include "../core/paths.h"
#include "../render/render.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

enum {
    k_max_items = AS_MAX_DOCK_ITEMS,
    k_max_separators = 3,
    k_max_leaving = 6,
    k_max_fx = 16,
    k_spacing = 8,
    k_trash_gap = 13,
    k_drag_threshold_dp = 6,
    k_remove_distance_dp = 80
};

typedef struct {
    BOOL active;
    float alpha;
    RECT rc;
} LeavingGhost;

typedef enum {
    FX_NONE = 0,
    FX_BOUNCING,
    FX_BADGE_BOUNCING,
    FX_BOUNCE_LANDING,
    FX_SHAKING,
    FX_BOUNCE_ONCE
} ItemFxKind;

typedef struct {
    wchar_t key[AS_PATH_CAP];
    ItemFxKind kind;
    float elapsed;
    float land_start_y;
    float land_duration;
    float land_elapsed;
    float offset_x;
    float offset_y;
} ItemFx;

typedef struct {
    AsVisual *visual;
    SIZE size;
    int rendered_count;
    int rendered_icon_size;
    UINT rendered_dpi;
    BOOL active;
    float x, y, icon_size, opacity;
} DockBadge;

static AsRoundedBackdrop g_backdrop;
static AsWindow *g_win;
static AsVisual *g_tray_visual;
static AsVisual *g_sep_visuals[k_max_separators];
static AsVisual *g_icon_visuals[k_max_items];
static AsVisual *g_dot_visuals[k_max_items];
static DockBadge g_badges[k_max_items];
static AsVisual *g_leaving_visuals[k_max_leaving];
static LeavingGhost g_leaving[k_max_leaving];
static AsVisual *g_tooltip_visual;
static BOOL g_pin_limit_notice;
static RECT g_pin_tray_rect;
static int g_fixed_zone_right;
static int g_files_zone_left;

/* Make-way gap while something is dragged over the Dock, per visual slot */
static float g_gap_amt[k_max_items + 1];
static float g_gap_target[k_max_items + 1];
static BOOL g_gap_after_sep[k_max_items + 1];
static BOOL g_external_drag;
static int g_open_with_hint = -1;
static AsDockDropHighlight g_open_with_style = AS_DOCK_HL_BLUE;
static AsVisual *g_open_with_visual;
static int g_open_with_size;
static AsDockDropHighlight g_open_with_rendered_style = AS_DOCK_HL_BLUE;
static wchar_t g_drop_notice[64];
static AsBitmap *g_bitmaps[k_max_items];
static wchar_t g_bitmap_keys[k_max_items][AS_PATH_CAP];
static wchar_t g_item_keys[k_max_items][AS_PATH_CAP];

static const AsDockItem *g_items;
static int g_item_count;
static int g_order[k_max_items]; /* visual slot order -> index into g_items */
static float g_fade_alpha[k_max_items];
static BOOL g_initial_items_loaded;

static UINT g_dpi = USER_DEFAULT_SCREEN_DPI;
static BOOL g_dark;
static BOOL g_animate = TRUE;
static BOOL g_animating;
static BOOL g_theme_dirty = TRUE;
static SIZE g_dimensions;
static POINT g_origin;

static int g_configured_icon_size = 48;
static int g_icon_size = 48;
static BOOL g_mag_enabled = TRUE;
static double g_mag_max_scale = 1.8;
static int g_mag_range = 2;
static BOOL g_show_dots = TRUE;
static BOOL g_show_badges = TRUE;
static AsBadgeStyle g_badge_style;
static AsBadgeBounce g_badge_bounce;
static BOOL g_auto_hide = FALSE;
static int g_icon_tex_px;
static int g_dot_pad_px;
static int g_last_tray_w;
static int g_last_tray_h;

/* Dock size and material (A3) */
static AsDockPosition g_position = AS_DOCK_POS_BOTTOM;
static AsDockPadding g_padding = AS_DOCK_PADDING_STANDARD;
static AsDockMetrics g_metrics = { 10, 8, 68, 12, 4, 72, 168 };
static AsSurfaceStyle g_style;
static AsSurfaceEnv g_env;
static BOOL g_style_set;
static BOOL g_composition_failed;
static AsSurfaceResolved g_res;
static BOOL g_plate_dirty = TRUE;
static int g_plate_margin_x;
static int g_plate_margin_y;
static BOOL g_topmost_hidden;

/* Liquid-glass pointer highlight */
static AsVisual *g_spot_visual;
static int g_spot_d;
static float g_spot_rendered_hl = -1.0f;
static float g_spot_x;
static float g_spot_alpha;
static BOOL g_spot_enabled;

static float g_scale[k_max_items];
static float g_target[k_max_items];
static int g_hovered = -1; /* item index into g_items */
static BOOL g_hovering_separator;
static BOOL g_hovering;
static BOOL g_menu_open;
static double g_pointer_base;
static double g_pointer_x;
static double g_layout_left;

/* Tooltip caching */
static wchar_t g_rendered_tooltip_text[160];
static SIZE g_tooltip_size;
static BOOL g_tooltip_on;
static RECT g_tooltip_rc;

/* Drag state (PRD A8) */
static int g_press_item = -1;
static POINT g_press_pt;
static BOOL g_dragging;
static BOOL g_drag_removing;
static int g_drag_item = -1; /* index into g_items */

/* Auto-hide state (PRD A9) */
static BOOL g_hidden_target;
static float g_hide_t;      /* 0.0 = visible, 1.0 = hidden */
static float g_hide_linear; /* raw linear progress 0..1 */

/* Launch bounce & failure shake state (PRD A6) */
static ItemFx g_fx[k_max_fx];
static int g_fx_count;

/* Cached per-item drawn rects (indexed by item index) */
static RECT g_item_icon_rc[k_max_items];

static BOOL is_left(void)
{
    return g_position == AS_DOCK_POS_LEFT;
}

static BOOL is_right(void)
{
    return g_position == AS_DOCK_POS_RIGHT;
}

static BOOL is_vertical(void)
{
    return as_dock_position_is_vertical(g_position) != 0;
}

static int px(int n)
{
    return as_dpi_scale(n, g_dpi);
}

static int inset_px(void)
{
    return px(g_metrics.inset);
}

static void refresh_metrics(void)
{
    as_dock_metrics(g_icon_size, g_padding, g_mag_max_scale, &g_metrics);
}

static void resolve_surface(void)
{
    if (!g_style_set) {
        as_surface_style_defaults(&g_style, TRUE);
        as_surface_env_defaults(&g_env, g_dark);
        g_style_set = TRUE;
    }
    AsSurfaceEnv env = g_env;
    env.dark_theme = g_dark;
    if (g_composition_failed) env.composition_failed = TRUE;
    as_surface_resolve(&g_style, &env, TRUE, g_dpi, &g_res);
    /* The backdrop window can only clip a plain blur to the rounded plate, so the acrylic tint moves onto the plate */
    if (g_res.effective == AS_MAT_ACRYLIC && g_res.accent_state != 0) g_res.fill = g_res.accent_gradient;
    g_spot_enabled = g_res.effective == AS_MAT_LIQUID_GLASS && g_style.cursor_highlight && g_res.highlight > 0.0f;
}

static int plate_radius_px(void)
{
    return (int)lroundf(g_res.corner_px);
}

static AsBitmap *load_asset_bitmap(const wchar_t *name)
{
    wchar_t path[AS_PATH_CAP];
    if (!as_paths_asset_file(name, path, ARRAYSIZE(path))) return NULL;
    return as_bitmap_load_file(path);
}

static void release_item_bitmaps(void)
{
    for (int i = 0; i < k_max_items; i++) {
        if (g_bitmaps[i]) {
            as_bitmap_destroy(g_bitmaps[i]);
            g_bitmaps[i] = NULL;
        }
        g_bitmap_keys[i][0] = 0;
    }
}

static const wchar_t *effective_item_key(const AsDockItem *it)
{
    if (!it) return L"";
    if (it->key && it->key[0]) return it->key;
    if (it->pin_id && it->pin_id[0]) return it->pin_id;
    if (it->target && it->target[0]) return it->target;
    return it->label ? it->label : L"";
}

static BOOL in_zone(const AsDockItem *it, BOOL files_zone)
{
    return it->is_pinned && !it->is_trash && (it->is_file_zone ? TRUE : FALSE) == (files_zone ? TRUE : FALSE);
}

static ItemFx *find_fx(const wchar_t *key)
{
    if (!key || !key[0]) return NULL;
    for (int i = 0; i < g_fx_count; i++) {
        if (_wcsicmp(g_fx[i].key, key) == 0) {
            return &g_fx[i];
        }
    }
    return NULL;
}

static ItemFx *find_or_add_fx(const wchar_t *key)
{
    ItemFx *ex = find_fx(key);
    if (ex) return ex;
    if (g_fx_count >= k_max_fx) {
        /* Evict oldest */
        for (int i = 1; i < g_fx_count; i++) g_fx[i - 1] = g_fx[i];
        g_fx_count--;
    }
    ItemFx *fx = &g_fx[g_fx_count++];
    memset(fx, 0, sizeof(*fx));
    lstrcpynW(fx->key, key, ARRAYSIZE(fx->key));
    return fx;
}

static void remove_fx_at(int idx)
{
    if (idx < 0 || idx >= g_fx_count) return;
    for (int i = idx; i < g_fx_count - 1; i++) g_fx[i] = g_fx[i + 1];
    g_fx_count--;
}

static void rebake_static_surfaces(void)
{
    if (!g_win) return;
    resolve_surface();
    g_plate_dirty = TRUE;

    int sep_len = px(g_icon_size - 8);
    if (sep_len < 12) sep_len = 12;
    AsColor sep_col = g_dark ? as_rgba(255, 255, 255, 38) : as_rgba(0, 0, 0, 34);
    for (int i = 0; i < k_max_separators; i++) {
        if (g_sep_visuals[i]) {
            if (is_vertical()) {
                as_visual_render_solid_bar(g_sep_visuals[i], sep_len, 1, sep_col, as_rgba(0, 0, 0, 0));
            } else {
                as_visual_render_solid_bar(g_sep_visuals[i], 1, sep_len, sep_col, as_rgba(0, 0, 0, 0));
            }
        }
    }

    int dot_d = px(4);
    if (dot_d < 3) dot_d = 3;
    g_dot_pad_px = dot_d + 2;
    AsColor dot_col = g_res.text_is_light ? as_rgba(255, 255, 255, 208) : as_rgba(0, 0, 0, 184);
    for (int i = 0; i < g_item_count; i++) {
        if (g_dot_visuals[i]) {
            as_visual_render_circle(g_dot_visuals[i], dot_d, dot_col);
        }
    }

    int desired_tex = px(g_icon_size) * 2;
    if (desired_tex < 64) desired_tex = 64;
    if (desired_tex > 256) desired_tex = 256;
    g_icon_tex_px = desired_tex;

    for (int i = 0; i < g_item_count; i++) {
        if (g_icon_visuals[i] && g_bitmaps[i]) {
            as_visual_render_bitmap(g_icon_visuals[i], g_bitmaps[i], g_icon_tex_px, g_icon_tex_px);
        }
    }

    g_rendered_tooltip_text[0] = 0;
    g_last_tray_w = 0;
    g_last_tray_h = 0;
    g_theme_dirty = FALSE;
}

static double width_at_slot(int slot, BOOL base)
{
    int idx = g_order[slot];
    return (double)px(g_icon_size) * (base ? 1.0 : (double)g_scale[idx]) + (double)px(k_spacing);
}

static double gap_px(int slot)
{
    if (slot < 0 || slot > g_item_count) return 0.0;
    return (double)g_gap_amt[slot] * ((double)px(g_icon_size) + (double)px(k_spacing));
}

static double total_width(BOOL base)
{
    double width = 2.0 * (double)inset_px();
    for (int slot = 0; slot < g_item_count; slot++) {
        int idx = g_order[slot];
        if (g_items[idx].separator_before) width += (double)px(k_trash_gap);
        width += width_at_slot(slot, base);
    }
    if (!base) {
        for (int slot = 0; slot <= g_item_count; slot++) width += gap_px(slot);
    }
    return width;
}

static void clear_hover(void)
{
    g_hovered = -1;
    g_hovering_separator = FALSE;
}

static BOOL has_hover_anchor(void)
{
    return g_hovered >= 0 || g_hovering_separator;
}

/* Translate between the resting and drawn layouts. A separator keeps its
 * width while the cells on both sides scale with the pointer. */
static double map_hover_position(double position, BOOL to_base, BOOL *on_separator)
{
    double logical = (double)inset_px();
    double rendered = logical;
    double separator_width = (double)px(k_trash_gap);
    if (on_separator) *on_separator = FALSE;
    for (int slot = 0; slot < g_item_count; ++slot) {
        int idx = g_order[slot];
        BOOL separator = g_items[idx].separator_before;
        BOOL gap_after_sep = separator && g_gap_after_sep[slot];
        if (!gap_after_sep) rendered += gap_px(slot);
        if (separator) {
            double offset = position - (to_base ? rendered : logical);
            if (offset < separator_width) {
                if (on_separator) *on_separator = offset >= 0.0;
                return (to_base ? logical : rendered) + fmax(0.0, offset);
            }
            logical += separator_width;
            rendered += separator_width;
        }
        if (gap_after_sep) rendered += gap_px(slot);

        double base_width = width_at_slot(slot, TRUE);
        double current_width = width_at_slot(slot, FALSE);
        double from_width = to_base ? current_width : base_width;
        double offset = position - (to_base ? rendered : logical);
        if (offset < from_width) {
            double to_width = to_base ? base_width : current_width;
            return (to_base ? logical : rendered) + fmax(0.0, offset) * to_width / from_width;
        }
        logical += base_width;
        rendered += current_width;
    }
    return to_base ? logical : rendered;
}

static void update_tooltip_visual(const wchar_t *text, int anchor_main, int anchor_cross)
{
    if (!g_tooltip_visual) return;
    if (!text || !text[0] || g_hide_t > 0.05f || g_menu_open) {
        as_visual_set_visible(g_tooltip_visual, FALSE);
        g_tooltip_on = FALSE;
        g_tooltip_rc = (RECT){0};
        return;
    }

    if (wcscmp(g_rendered_tooltip_text, text) != 0) {
        AsTextStyle style = {
            L"Microsoft YaHei UI",
            (float)px(12),
            400,
            g_dark ? as_rgba(245, 245, 247, 245) : as_rgba(20, 20, 22, 235),
            AS_TEXT_ALIGN_CENTER,
            FALSE
        };
        AsColor bg = g_dark ? as_rgba(46, 46, 49, 232) : as_rgba(246, 246, 248, 238);
        AsColor bd = g_dark ? as_rgba(255, 255, 255, 54) : as_rgba(0, 0, 0, 28);
        as_visual_render_pill_label(
            g_tooltip_visual,
            text,
            style,
            px(10) + 2, 0, px(25), (float)px(7), 1.0f,
            bg, bd, &g_tooltip_size);
        lstrcpynW(g_rendered_tooltip_text, text, ARRAYSIZE(g_rendered_tooltip_text));
    }

    int left, top;
    int max_left = g_dimensions.cx - g_tooltip_size.cx - 1;
    int max_top = g_dimensions.cy - g_tooltip_size.cy - 1;
    if (is_vertical()) {
        left = is_right() ? (anchor_cross - g_tooltip_size.cx - px(10)) : (anchor_cross + px(10));
        top = anchor_main - g_tooltip_size.cy / 2;
        if (left < 1) left = 1;
        if (left > max_left) left = max_left;
        if (top < 1) top = 1;
        if (top > max_top) top = max_top;
    } else {
        left = anchor_main - g_tooltip_size.cx / 2;
        if (left < 1) left = 1;
        if (left > max_left) left = max_left;
        top = anchor_cross - g_tooltip_size.cy - px(8);
        if (top < 1) top = 1;
    }

    as_visual_set_transform(g_tooltip_visual, (float)left, (float)top, 1.0f, 1.0f);
    as_visual_set_visible(g_tooltip_visual, TRUE);
    g_tooltip_on = TRUE;
    g_tooltip_rc = (RECT){ left, top, left + g_tooltip_size.cx, top + g_tooltip_size.cy };
}


/* HTTRANSPARENT only forwards input to windows on the same thread, so the
 * oversized dock HWND (padding for magnification, bounce and tooltips) would
 * otherwise swallow clicks into other apps. A window region is honored
 * cross-process by WindowFromPoint. */
static void rgn_or_rect(HRGN dest, RECT rc, int inflate)
{
    if (inflate > 0) InflateRect(&rc, inflate, inflate);
    if (rc.right <= rc.left || rc.bottom <= rc.top) return;
    HRGN part = CreateRectRgn(rc.left, rc.top, rc.right, rc.bottom);
    if (!part) return;
    CombineRgn(dest, dest, part, RGN_OR);
    DeleteObject(part);
}

static void rgn_or_round_rect(HRGN dest, RECT rc, int radius)
{
    if (rc.right <= rc.left || rc.bottom <= rc.top) return;
    if (radius < 1) {
        rgn_or_rect(dest, rc, 0);
        return;
    }
    int dia = radius * 2;
    HRGN part = CreateRoundRectRgn(rc.left, rc.top, rc.right + 1, rc.bottom + 1, dia, dia);
    if (!part) return;
    CombineRgn(dest, dest, part, RGN_OR);
    DeleteObject(part);
}

static void offset_region_to_window(HWND hwnd, HRGN rgn)
{
    RECT wr;
    POINT origin = {0, 0};
    if (!GetWindowRect(hwnd, &wr) || !ClientToScreen(hwnd, &origin)) return;
    int ox = origin.x - wr.left;
    int oy = origin.y - wr.top;
    if (ox != 0 || oy != 0) OffsetRgn(rgn, ox, oy);
}

static void sync_input_region(const RECT *tray_rc, int hide_shift_px)
{
    HWND hwnd = as_window_hwnd(g_win);
    if (!hwnd) return;

    HRGN rgn = CreateRectRgn(0, 0, 0, 0);
    if (!rgn) return;

    if (g_hide_t > 0.5f) {
        int hot_t = px(3);
        if (hot_t < 3) hot_t = 3;
        double bspan = total_width(TRUE) + (double)px(48);
        RECT hot;
        if (is_vertical()) {
            double btop = ((double)g_dimensions.cy - bspan) * 0.5;
            hot = is_right()
                ? (RECT){ g_dimensions.cx - hot_t, (LONG)floor(btop), g_dimensions.cx, (LONG)ceil(btop + bspan) }
                : (RECT){ 0, (LONG)floor(btop), hot_t, (LONG)ceil(btop + bspan) };
        } else {
            double bleft = ((double)g_dimensions.cx - bspan) * 0.5;
            hot = (RECT){ (LONG)floor(bleft), g_dimensions.cy - hot_t, (LONG)ceil(bleft + bspan), g_dimensions.cy };
        }
        rgn_or_rect(rgn, hot, 0);
    } else {
        if (tray_rc) {
            /* GDI regions are aliased: keep the plate's anti-aliased edge inside the region. */
            RECT plate = *tray_rc;
            int aa = px(2);
            InflateRect(&plate, aa, aa);
            rgn_or_round_rect(rgn, plate, plate_radius_px() + aa);
        }
        for (int i = 0; i < g_item_count; i++) {
            rgn_or_rect(rgn, g_item_icon_rc[i], 2);
        }
        for (int l = 0; l < k_max_leaving; l++) {
            if (!g_leaving[l].active) continue;
            RECT rc = g_leaving[l].rc;
            int ldx = is_left() ? -hide_shift_px : (is_right() ? hide_shift_px : 0);
            int ldy = is_vertical() ? 0 : hide_shift_px;
            OffsetRect(&rc, ldx, ldy);
            rgn_or_rect(rgn, rc, 2);
        }
        if (g_tooltip_on) rgn_or_rect(rgn, g_tooltip_rc, 2);
        if (g_external_drag && tray_rc) {
            RECT drag_rc = *tray_rc;
            if (is_vertical()) {
                InflateRect(&drag_rc, px(24), px(48));
                if (is_right()) drag_rc.right = g_dimensions.cx;
                else drag_rc.left = 0;
            } else {
                InflateRect(&drag_rc, px(48), px(24));
                drag_rc.bottom = g_dimensions.cy;
            }
            rgn_or_rect(rgn, drag_rc, 0);
        }
    }

    offset_region_to_window(hwnd, rgn);

    HRGN cur = CreateRectRgn(0, 0, 0, 0);
    int kind = cur ? GetWindowRgn(hwnd, cur) : ERROR;
    BOOL same = (cur && kind != ERROR && EqualRgn(cur, rgn));
    if (cur) DeleteObject(cur);
    if (same) {
        DeleteObject(rgn);
        return;
    }
    /* SetWindowRgn takes ownership of rgn. */
    if (!SetWindowRgn(hwnd, rgn, FALSE)) {
        DeleteObject(rgn);
    }
}

static void update_badge_visual(int idx)
{
    DockBadge *badge = &g_badges[idx];
    const AsDockItem *item = &g_items[idx];
    int count = item->badge_count;
    BOOL active = g_show_badges && (count > 0 || item->badge_dot);
    const wchar_t *key = effective_item_key(item);
    ItemFx *fx = find_fx(key);
    if (!active) {
        if (fx && fx->kind == FX_BADGE_BOUNCING) fx->kind = FX_NONE;
        badge->active = FALSE;
        as_visual_set_visible(badge->visual, FALSE);
        return;
    }

    if (!badge->active && !fx && g_badge_bounce != AS_BADGE_BOUNCE_OFF &&
        g_animate && !g_hidden_target && g_hide_t < 0.05f && !g_dragging &&
        IsWindowVisible(as_window_hwnd(g_win))) {
        fx = find_or_add_fx(key);
        fx->kind = FX_BADGE_BOUNCING;
        g_animating = TRUE;
    }
    badge->active = TRUE;
    if (badge->icon_size <= 0) return;

    if (!badge->visual) badge->visual = as_visual_create(g_win);
    if (!badge->visual) return;
    if (g_badge_style == AS_BADGE_DOT_ONLY) count = 0;
    if (count > 99) count = 100;
    if (badge->rendered_dpi != g_dpi || badge->rendered_count != count ||
        badge->rendered_icon_size != g_icon_size) {
        int diameter = count > 0
            ? max(px(18), (int)roundf(px(g_icon_size) * 0.36f))
            : max(px(10), (int)roundf(px(g_icon_size) * 0.22f));
        AsColor red = as_rgba(255, 59, 48, 255);
        AsColor outline = as_rgba(255, 245, 245, 240);
        if (count > 0) {
            wchar_t text[5];
            if (count == 100) lstrcpynW(text, L"99+", ARRAYSIZE(text));
            else swprintf(text, ARRAYSIZE(text), L"%d", count);
            AsTextStyle style = { L"Segoe UI", max((float)px(10), diameter * 0.6f),
                700, as_rgba(255, 255, 255, 255), AS_TEXT_ALIGN_CENTER, FALSE };
            if (!as_visual_render_pill_label(badge->visual, text, style, px(5), diameter, diameter,
                    diameter * 0.5f, (float)px(1), red, outline, &badge->size)) return;
        } else {
            if (!as_visual_render_round_rect_in_canvas(badge->visual, diameter, diameter, 0, 0,
                    (float)diameter, (float)diameter, diameter * 0.5f, red, outline, (float)px(1))) return;
            badge->size = (SIZE){ diameter, diameter };
        }
        badge->rendered_dpi = g_dpi;
        badge->rendered_count = count;
        badge->rendered_icon_size = g_icon_size;
    }

    float scale = badge->icon_size / px(g_icon_size);
    float w = badge->size.cx * scale;
    float h = badge->size.cy * scale;
    /* Stay within the icon's existing window region, including its 2 px margin. */
    float x = fminf(badge->x + badge->icon_size * 0.88f - w * 0.5f,
        badge->x + badge->icon_size + 1.0f - w);
    float y = fmaxf(badge->y + badge->icon_size * 0.12f - h * 0.5f, badge->y - 1.0f);
    as_visual_set_transform(badge->visual, roundf(x), roundf(y), scale, scale);
    as_visual_set_opacity(badge->visual, badge->opacity);
    as_visual_set_visible(badge->visual, TRUE);
}

static void render_plate(int tray_w, int tray_h)
{
    if (!g_plate_dirty && tray_w == g_last_tray_w && tray_h == g_last_tray_h) return;
    BOOL backdrop = g_res.accent_state != 0;
    int shadow_pad = g_res.shadow_alpha > 0.001f ? px(30) : 0;
    g_plate_margin_x = 2 + shadow_pad;
    g_plate_margin_y = shadow_pad;
    int canvas_w = (tray_w + 2 * g_plate_margin_x + 31) & ~31;
    int canvas_h = tray_h + 2 * g_plate_margin_y;

    AsPlateSpec plate;
    memset(&plate, 0, sizeof(plate));
    plate.radius = g_res.corner_px;
    plate.fill = g_res.fill;
    plate.border = g_res.border;
    plate.border_px = 1.0f;
    if (backdrop) {
        /* Anti-aliased edge over the backdrop window's stair-stepped region */
        plate.border_px = 1.5f;
        if (plate.border.a == 0) {
            plate.border = g_res.fill.a ? g_res.fill : g_res.accent_gradient;
            plate.border.a = 40;
        }
    }
    plate.shadow_alpha = g_res.shadow_alpha;
    plate.shadow_blur_px = (float)px(24);
    plate.shadow_offset_y = (float)px(6);
    plate.noise = g_res.noise;
    plate.highlight = g_res.highlight;
    plate.edge = g_res.edge;
    plate.dp = (float)g_dpi / 96.0f;
    plate.dark = g_dark;
    as_visual_render_plate(g_tray_visual, canvas_w, canvas_h, (float)g_plate_margin_x, (float)g_plate_margin_y,
        (float)tray_w, (float)tray_h, &plate);
    g_last_tray_w = tray_w;
    g_last_tray_h = tray_h;
    g_plate_dirty = FALSE;
}

static void sync_backdrop(RECT plate_rc)
{
    HWND dock = as_window_hwnd(g_win);
    BOOL want = g_res.accent_state != 0;
    BOOL visible = want && !g_topmost_hidden && IsWindowVisible(dock) && g_hide_t < 0.999f;
    OffsetRect(&plate_rc, g_origin.x, g_origin.y);
    AsBackdropSpec spec = { g_res.accent_state, g_res.accent_gradient, g_dark, AS_CORNER_DO_NOT_ROUND };
    if (as_rounded_backdrop_sync(&g_backdrop, dock, want, visible, plate_rc, plate_radius_px(), &spec)) return;
    as_log_warn("Dock backdrop accent rejected; falling back to translucent");
    g_composition_failed = TRUE;
    resolve_surface();
    g_plate_dirty = TRUE;
    as_rounded_backdrop_destroy(&g_backdrop);
}

static void layout_spot(RECT plate_rc)
{
    if (!g_spot_visual) return;
    if (!g_spot_enabled || g_spot_alpha <= 0.001f || g_hide_t > 0.05f) {
        as_visual_set_visible(g_spot_visual, FALSE);
        return;
    }
    int plate_thick = is_vertical() ? (plate_rc.right - plate_rc.left) : (plate_rc.bottom - plate_rc.top);
    int d = (int)lroundf((float)plate_thick * 1.6f);
    if (d != g_spot_d || g_spot_rendered_hl != g_res.highlight) {
        if (!as_visual_render_specular_spot(g_spot_visual, d, g_res.highlight)) return;
        g_spot_d = d;
        g_spot_rendered_hl = g_res.highlight;
    }
    float sx, sy;
    if (is_vertical()) {
        float cy = fminf(fmaxf(g_spot_x, (float)plate_rc.top), (float)plate_rc.bottom);
        sx = roundf((float)(plate_rc.left + plate_rc.right) * 0.5f - (float)d * 0.5f);
        sy = roundf(cy - (float)d * 0.5f);
    } else {
        float cx = fminf(fmaxf(g_spot_x, (float)plate_rc.left), (float)plate_rc.right);
        sx = roundf(cx - (float)d * 0.5f);
        sy = roundf((float)(plate_rc.top + plate_rc.bottom) * 0.5f - (float)d * 0.5f);
    }
    as_visual_set_transform(g_spot_visual, sx, sy, 1.0f, 1.0f);
    as_visual_set_clip_round(g_spot_visual, TRUE, (float)plate_rc.left - sx, (float)plate_rc.top - sy,
        (float)plate_rc.right - sx, (float)plate_rc.bottom - sy, g_res.corner_px);
    as_visual_set_opacity(g_spot_visual, g_spot_alpha);
    as_visual_set_visible(g_spot_visual, TRUE);
}

static BOOL spot_wanted(void)
{
    return g_spot_enabled && g_hovering && !g_dragging && !g_menu_open && !g_external_drag && g_hide_t < 0.05f;
}

static BOOL spot_settled(void)
{
    float goal = spot_wanted() ? 1.0f : 0.0f;
    if (fabsf(g_spot_alpha - goal) > 0.001f) return FALSE;
    return goal == 0.0f || fabsf(g_spot_x - (float)g_pointer_x) < 0.5f;
}

static void step_spot(float dt, BOOL *inout_moving)
{
    if (!g_spot_enabled) {
        g_spot_alpha = 0.0f;
        return;
    }
    float target = (float)g_pointer_x;
    float goal = spot_wanted() ? 1.0f : 0.0f;
    if (g_spot_alpha <= 0.001f && goal > 0.0f) g_spot_x = target;
    if (!g_animate) {
        g_spot_x = target;
        g_spot_alpha = goal;
        return;
    }
    float diff = target - g_spot_x;
    if (fabsf(diff) < 0.5f) {
        g_spot_x = target;
    } else {
        g_spot_x += diff * (1.0f - expf(-dt / 0.04f));
        *inout_moving = TRUE;
    }
    if (g_spot_alpha < goal) {
        g_spot_alpha += dt / 0.12f;
        if (g_spot_alpha >= goal) g_spot_alpha = goal;
        else *inout_moving = TRUE;
    } else if (g_spot_alpha > goal) {
        g_spot_alpha -= dt / 0.30f;
        if (g_spot_alpha <= goal) g_spot_alpha = goal;
        else *inout_moving = TRUE;
    }
}

static void commit_visual_layout(void)
{
    if (!g_win || g_dimensions.cx <= 0 || g_dimensions.cy <= 0) return;
    if (g_theme_dirty) rebake_static_surfaces();

    BOOL vert = is_vertical();
    BOOL left_mode = is_left();
    BOOL right_mode = is_right();
    int dim_main = vert ? g_dimensions.cy : g_dimensions.cx;
    double span = total_width(FALSE);
    double start = ((double)dim_main - span) * 0.5;
    if (has_hover_anchor() && !g_dragging && g_animate && g_hide_t < 0.05f) {
        double candidate = g_pointer_x - map_hover_position(g_pointer_base, FALSE, NULL);
        double limit = (double)dim_main - span - 1.0;
        start = candidate < 1.0 ? 1.0 : (candidate > limit ? limit : candidate);
    }
    g_layout_left = start;

    int plate_thick = px(g_metrics.plate_h);
    int edge_gap = px(g_metrics.bottom_gap);
    float hide_shift = g_hide_t * (float)(plate_thick + edge_gap + px(8));
    float plate_shift = roundf(hide_shift);
    float hide_dx = left_mode ? -hide_shift : (right_mode ? hide_shift : 0.0f);
    float hide_dy = vert ? 0.0f : hide_shift;
    float plate_dx = left_mode ? -plate_shift : (right_mode ? plate_shift : 0.0f);
    float plate_dy = vert ? 0.0f : plate_shift;

    int tray_left, tray_top, tray_w, tray_h, tray_right, tray_bottom;
    int icon_floor;
    if (vert) {
        tray_w = plate_thick;
        tray_h = (int)ceil(span);
        if (tray_h < 16) tray_h = 16;
        tray_top = (int)floor(start);
        tray_bottom = tray_top + tray_h;
        if (right_mode) {
            tray_right = g_dimensions.cx - edge_gap;
            tray_left = tray_right - tray_w;
            icon_floor = tray_right - px(g_metrics.icon_floor);
        } else {
            tray_left = edge_gap;
            tray_right = tray_left + tray_w;
            icon_floor = tray_left + px(g_metrics.icon_floor);
        }
    } else {
        tray_bottom = g_dimensions.cy - edge_gap;
        tray_top = tray_bottom - plate_thick;
        tray_left = (int)floor(start);
        tray_w = (int)ceil(span);
        if (tray_w < 16) tray_w = 16;
        tray_h = plate_thick;
        tray_right = tray_left + tray_w;
        icon_floor = tray_bottom - px(g_metrics.icon_floor);
    }
    RECT plate_rc = {
        tray_left + (int)plate_dx, tray_top + (int)plate_dy,
        tray_right + (int)plate_dx, tray_bottom + (int)plate_dy
    };
    float tray_draw_x = (float)(tray_left - g_plate_margin_x) + plate_dx;
    float tray_draw_y = (float)(tray_top - g_plate_margin_y) + plate_dy;

    sync_backdrop(plate_rc);
    render_plate(tray_w, tray_h);
    as_visual_set_transform(g_tray_visual, tray_draw_x, tray_draw_y, 1.0f, 1.0f);
    layout_spot(plate_rc);
    if (g_hide_t > 0.5f) {
        as_visual_set_hit_box(g_tray_visual, -1, (RECT){0});
    } else {
        as_visual_set_hit_box(g_tray_visual, AS_DOCK_HIT_TRAY,
            (RECT){ tray_left, tray_top, tray_right, tray_bottom });
    }

    double pos = start + (double)inset_px();
    g_pin_tray_rect = (RECT){ tray_left, tray_top, tray_right, tray_bottom };
    g_fixed_zone_right = (int)round(pos);
    g_files_zone_left = vert ? tray_bottom : tray_right;
    BOOL files_left_set = FALSE;
    BOOL apps_done = FALSE;
    int sep_used = 0;

    const wchar_t *tooltip_text = NULL;
    wchar_t badge_tooltip[160];
    int tooltip_main = 0, tooltip_cross = 0;

    for (int i = g_item_count; i < k_max_items; i++) {
        as_visual_set_visible(g_icon_visuals[i], FALSE);
        as_visual_set_hit_box(g_icon_visuals[i], -1, (RECT){0});
        as_visual_set_visible(g_dot_visuals[i], FALSE);
        as_visual_set_visible(g_badges[i].visual, FALSE);
    }

    for (int slot = 0; slot < g_item_count; slot++) {
        int idx = g_order[slot];
        const AsDockItem *it = &g_items[idx];

        if (!files_left_set && (it->is_file_zone || it->is_trash)) {
            g_files_zone_left = (int)round(pos);
            files_left_set = TRUE;
        }
        BOOL gap_after_sep = it->separator_before && g_gap_after_sep[slot];
        if (!gap_after_sep) pos += gap_px(slot);
        if (!apps_done && !in_zone(it, FALSE)) {
            apps_done = TRUE;
            g_fixed_zone_right = (int)round(pos);
        }

        if (it->separator_before && sep_used < k_max_separators) {
            int sep_len = px(g_icon_size - 8);
            if (sep_len < 12) sep_len = 12;
            float sep_x, sep_y;
            if (vert) {
                float base_x = right_mode ? (float)(icon_floor - px(g_icon_size)) : (float)icon_floor;
                sep_x = base_x + (float)(px(g_icon_size) - sep_len) * 0.5f + hide_dx;
                sep_y = (float)round(pos + (double)px(k_trash_gap) * 0.5);
            } else {
                sep_x = (float)round(pos + (double)px(k_trash_gap) * 0.5);
                sep_y = (float)(icon_floor - px(g_icon_size)) + (float)(px(g_icon_size) - sep_len) * 0.5f + hide_dy;
            }
            as_visual_set_transform(g_sep_visuals[sep_used], sep_x, sep_y, 1.0f, 1.0f);
            as_visual_set_visible(g_sep_visuals[sep_used], TRUE);
            sep_used++;
            pos += (double)px(k_trash_gap);
        } else if (it->separator_before) {
            pos += (double)px(k_trash_gap);
        }
        if (gap_after_sep) pos += gap_px(slot);

        double cell = width_at_slot(slot, FALSE);
        float size_f = (float)px(g_icon_size) * g_scale[idx];
        int size_i = (int)roundf(size_f);
        float fx_x = 0.0f, fx_y = 0.0f;
        const ItemFx *fx = find_fx(effective_item_key(it));
        if (fx) {
            fx_x = fx->offset_x;
            fx_y = fx->offset_y;
        }

        float icon_x, icon_y;
        if (vert) {
            icon_x = (right_mode ? ((float)icon_floor - size_f) : (float)icon_floor) + fx_x + hide_dx;
            icon_y = (float)round(pos + (cell - (double)size_f) * 0.5) + fx_y;
        } else {
            icon_x = (float)round(pos + (cell - (double)size_f) * 0.5) + fx_x;
            icon_y = (float)icon_floor - size_f + fx_y + hide_dy;
        }
        float tex_scale = g_icon_tex_px > 0 ? (size_f / (float)g_icon_tex_px) : 1.0f;

        /* Opacity: drag removing (0.35), dragging (0.60), broken pin (0.55), fade-in */
        float opacity = g_fade_alpha[idx];
        if (g_dragging && idx == g_drag_item) {
            opacity *= g_drag_removing ? 0.35f : 0.60f;
        } else if (it->is_broken) {
            opacity *= 0.55f;
        }

        as_visual_set_opacity(g_icon_visuals[idx], opacity);
        as_visual_set_transform(g_icon_visuals[idx], icon_x, icon_y, tex_scale, tex_scale);
        as_visual_set_visible(g_icon_visuals[idx], TRUE);
        DockBadge *badge = &g_badges[idx];
        badge->x = icon_x;
        badge->y = icon_y;
        badge->icon_size = size_f;
        badge->opacity = opacity;
        update_badge_visual(idx);

        g_item_icon_rc[idx] = (RECT){
            (LONG)floorf(icon_x),
            (LONG)floorf(icon_y),
            (LONG)ceilf(icon_x + size_f),
            (LONG)ceilf(icon_y + size_f)
        };

        if (g_hide_t > 0.5f) {
            as_visual_set_hit_box(g_icon_visuals[idx], -1, (RECT){0});
        } else {
            RECT hit_rc;
            if (right_mode) {
                hit_rc = (RECT){ (LONG)floorf(icon_x), (LONG)floor(pos), tray_right, (LONG)ceil(pos + cell) };
            } else if (left_mode) {
                hit_rc = (RECT){ tray_left, (LONG)floor(pos), (LONG)ceilf(icon_x + size_f), (LONG)ceil(pos + cell) };
            } else {
                hit_rc = (RECT){ (LONG)floor(pos), (LONG)floorf(icon_y), (LONG)ceil(pos + cell), tray_bottom };
            }
            as_visual_set_hit_box(g_icon_visuals[idx], idx, hit_rc);
        }

        if (g_show_dots && it->window != NULL) {
            float dot_x, dot_y;
            if (vert) {
                float edge_off = ((float)px(g_metrics.icon_floor) - (float)g_dot_pad_px) * 0.5f;
                dot_x = (right_mode ? ((float)icon_floor + edge_off) : ((float)tray_left + edge_off)) + hide_dx;
                dot_y = icon_y - fx_y + (size_f - (float)g_dot_pad_px) * 0.5f;
            } else {
                dot_x = icon_x - fx_x + (size_f - (float)g_dot_pad_px) * 0.5f;
                dot_y = (float)(tray_bottom - px(g_metrics.icon_floor - 4) - 1) + hide_dy;
            }
            as_visual_set_opacity(g_dot_visuals[idx], g_fade_alpha[idx]);
            as_visual_set_transform(g_dot_visuals[idx], dot_x, dot_y, 1.0f, 1.0f);
            as_visual_set_visible(g_dot_visuals[idx], TRUE);
        } else {
            as_visual_set_visible(g_dot_visuals[idx], FALSE);
        }

        if (g_dragging && idx == g_drag_item && g_drag_removing) {
            tooltip_text = L"\x79FB\x9664"; /* 移除 */
            tooltip_main = vert ? ((int)roundf(icon_y) + size_i / 2) : ((int)roundf(icon_x) + size_i / 2);
            tooltip_cross = right_mode ? (int)floorf(icon_x) : (left_mode ? (int)ceilf(icon_x + size_f) : (int)floorf(icon_y));
        } else if (!g_dragging && g_hovered == idx) {
            tooltip_text = it->label;
            if (tooltip_text && badge->active) {
                if (it->badge_count > 0 && g_badge_style == AS_BADGE_AUTO) {
                    swprintf(badge_tooltip, ARRAYSIZE(badge_tooltip),
                        L"%.120ls\uFF0C%d \u6761\u65B0\u6D88\u606F", tooltip_text, it->badge_count);
                } else {
                    swprintf(badge_tooltip, ARRAYSIZE(badge_tooltip),
                        L"%.120ls\uFF0C\u6709\u65B0\u6D88\u606F", tooltip_text);
                }
                tooltip_text = badge_tooltip;
            }
            tooltip_main = vert ? ((int)roundf(icon_y) + size_i / 2) : ((int)roundf(icon_x) + size_i / 2);
            tooltip_cross = right_mode ? (int)floorf(icon_x) : (left_mode ? (int)ceilf(icon_x + size_f) : (int)floorf(icon_y));
        }

        pos += cell;
        if (!apps_done) g_fixed_zone_right = (int)round(pos);
    }
    if (!apps_done) g_fixed_zone_right = (int)round(pos + gap_px(g_item_count));

    for (int s = sep_used; s < k_max_separators; s++) {
        as_visual_set_visible(g_sep_visuals[s], FALSE);
    }

    /* Leaving unpinned app icons fade out over 150 ms (PRD A2) */
    for (int l = 0; l < k_max_leaving; l++) {
        if (g_leaving[l].active && g_leaving_visuals[l]) {
            float lw = (float)(g_leaving[l].rc.right - g_leaving[l].rc.left);
            float ts = g_icon_tex_px > 0 ? (lw / (float)g_icon_tex_px) : 1.0f;
            as_visual_set_opacity(g_leaving_visuals[l], g_leaving[l].alpha);
            as_visual_set_transform(g_leaving_visuals[l],
                (float)g_leaving[l].rc.left + hide_dx,
                (float)g_leaving[l].rc.top + hide_dy, ts, ts);
            as_visual_set_visible(g_leaving_visuals[l], TRUE);
        } else if (g_leaving_visuals[l]) {
            as_visual_set_visible(g_leaving_visuals[l], FALSE);
        }
    }

    if (g_open_with_hint >= 0 && g_open_with_hint < g_item_count && g_hide_t < 0.05f) {
        if (!g_open_with_visual) g_open_with_visual = as_visual_create(g_win);
        RECT irc = g_item_icon_rc[g_open_with_hint];
        int ring = (int)(irc.right - irc.left) + px(8);
        if (g_open_with_visual && ring > 0) {
            if (g_open_with_size != ring || g_open_with_rendered_style != g_open_with_style) {
                AsColor ring_fill = as_rgba(10, 132, 255, 46);
                AsColor ring_edge = as_rgba(10, 132, 255, 230);
                if (g_open_with_style == AS_DOCK_HL_GREEN) {
                    ring_fill = as_rgba(48, 209, 88, 48);
                    ring_edge = as_rgba(48, 209, 88, 235);
                } else if (g_open_with_style == AS_DOCK_HL_TRASH) {
                    ring_fill = as_rgba(255, 69, 58, 52);
                    ring_edge = as_rgba(255, 69, 58, 235);
                }
                if (as_visual_render_round_rect_in_canvas(g_open_with_visual, ring + 4, ring + 4, 2.0f, 2.0f,
                        (float)ring, (float)ring, (float)ring * 0.24f,
                        ring_fill, ring_edge, (float)px(2))) {
                    g_open_with_size = ring;
                    g_open_with_rendered_style = g_open_with_style;
                }
            }
            as_visual_set_transform(g_open_with_visual,
                (float)(irc.left - px(4) - 2), (float)(irc.top - px(4) - 2), 1.0f, 1.0f);
            as_visual_set_visible(g_open_with_visual, TRUE);
        }
    } else if (g_open_with_visual) {
        as_visual_set_visible(g_open_with_visual, FALSE);
    }
    if (g_drop_notice[0] && g_hide_t < 0.5f) {
        tooltip_text = g_drop_notice;
        tooltip_main = dim_main / 2;
        tooltip_cross = left_mode ? (icon_floor + px(g_icon_size)) : (icon_floor - px(g_icon_size));
    }
    if (g_pin_limit_notice && g_hide_t < 0.5f) {
        tooltip_text = L"Dock \u5DF2\u6EE1\uFF0848 \u4E2A\uFF09";
        tooltip_main = dim_main / 2;
        tooltip_cross = left_mode ? (icon_floor + px(g_icon_size)) : (icon_floor - px(g_icon_size));
    }
    update_tooltip_visual(tooltip_text, tooltip_main, tooltip_cross);
    {
        RECT tray_rc = { tray_left, tray_top, tray_right, tray_bottom };
        sync_input_region(&tray_rc, (int)hide_shift);
    }
    as_window_commit(g_win);
}

BOOL as_dock_view_init(HWND hwnd, const AsDockItem *dock_items, int count)
{
    if (!hwnd || count < 1 || count > k_max_items) return FALSE;
    if (!as_render_init()) return FALSE;

    g_win = as_window_attach(hwnd);
    if (!g_win) return FALSE;

    g_tray_visual = as_visual_create(g_win);
    if (!g_tray_visual) return FALSE;
    /* Created right after the plate so it composites above the plate and below the icons */
    g_spot_visual = as_visual_create(g_win);
    if (!g_spot_visual) return FALSE;
    as_visual_set_visible(g_spot_visual, FALSE);

    for (int s = 0; s < k_max_separators; s++) {
        g_sep_visuals[s] = as_visual_create(g_win);
        if (!g_sep_visuals[s]) return FALSE;
        as_visual_set_visible(g_sep_visuals[s], FALSE);
    }

    for (int i = 0; i < k_max_items; i++) {
        g_icon_visuals[i] = as_visual_create(g_win);
        g_dot_visuals[i] = as_visual_create(g_win);
        if (!g_icon_visuals[i] || !g_dot_visuals[i]) return FALSE;
        as_visual_set_visible(g_icon_visuals[i], FALSE);
        as_visual_set_visible(g_dot_visuals[i], FALSE);
        g_scale[i] = g_target[i] = 1.0f;
        g_fade_alpha[i] = 1.0f;
        g_order[i] = i;
    }

    for (int i = 0; i < k_max_leaving; i++) {
        g_leaving_visuals[i] = as_visual_create(g_win);
        if (!g_leaving_visuals[i]) return FALSE;
        as_visual_set_visible(g_leaving_visuals[i], FALSE);
        g_leaving[i].active = FALSE;
    }

    g_tooltip_visual = as_visual_create(g_win);
    if (!g_tooltip_visual) return FALSE;
    as_visual_set_visible(g_tooltip_visual, FALSE);

    g_initial_items_loaded = FALSE;
    g_fx_count = 0;
    as_dock_view_set_items(dock_items, count);
    g_initial_items_loaded = TRUE;
    return TRUE;
}

void as_dock_view_configure(int icon_size, BOOL mag_enabled, double mag_max_scale, int mag_range,
    AsDockPadding padding, BOOL show_dots, BOOL auto_hide, BOOL badges, AsBadgeStyle badge_style,
    AsBadgeBounce badge_bounce)
{
    int clamped_icon = as_dock_icon_size_normalize(icon_size);
    double clamped_scale = as_dock_mag_scale_normalize(mag_max_scale);
    int clamped_range = mag_range < 1 ? 1 : (mag_range > 3 ? 3 : mag_range);
    if ((unsigned)padding > AS_DOCK_PADDING_ROOMY) padding = AS_DOCK_PADDING_STANDARD;

    if (g_configured_icon_size != clamped_icon || g_padding != padding) {
        g_configured_icon_size = clamped_icon;
        g_icon_size = clamped_icon;
        g_padding = padding;
        g_theme_dirty = TRUE;
    }
    g_mag_enabled = mag_enabled;
    g_mag_max_scale = clamped_scale;
    refresh_metrics();
    g_mag_range = clamped_range;
    g_show_dots = show_dots;
    g_show_badges = badges;
    g_badge_style = badge_style;
    g_badge_bounce = badge_bounce;
    g_auto_hide = auto_hide;

    if (!g_auto_hide && (g_hidden_target || g_hide_t > 0.0f)) {
        as_dock_view_set_hidden(FALSE);
    }
}

void as_dock_view_set_position(AsDockPosition position)
{
    AsDockPosition next = (position == AS_DOCK_POS_LEFT || position == AS_DOCK_POS_RIGHT)
        ? position : AS_DOCK_POS_BOTTOM;
    if (g_position == next) return;
    g_position = next;
    g_theme_dirty = TRUE;
    g_plate_dirty = TRUE;
    g_spot_d = 0;
    g_hovering = FALSE;
    clear_hover();
    for (int i = 0; i < g_item_count; i++) {
        g_scale[i] = 1.0f;
        g_target[i] = 1.0f;
    }
    for (int l = 0; l < k_max_leaving; l++) g_leaving[l].active = FALSE;
}

AsDockPosition as_dock_view_get_position(void)
{
    return g_position;
}

static void build_item_bitmap_key(const AsDockItem *it, wchar_t *out_key, size_t cap)
{
    if (it->asset && it->asset[0]) {
        swprintf(out_key, cap, L"asset:%ls", it->asset);
        return;
    }
    if (it->is_folder && it->folder_path && it->folder_path[0] &&
        !(it->folder_color == AS_FOLDER_COLOR_SYSTEM && it->folder_display == AS_FOLDER_DISPLAY_FOLDER)) {
        swprintf(out_key, cap, L"folder:%d|%d|%d|%llx|%ls",
            (int)it->folder_display, (int)it->folder_sort, (int)it->folder_color,
            (unsigned long long)it->folder_stamp, it->folder_path);
        return;
    }
    const wchar_t *src = it->cache_key ? it->cache_key : it->target;
    if (src && src[0]) {
        swprintf(out_key, cap, L"icon:%ls|%d", src, it->icon_index);
        return;
    }
    out_key[0] = 0;
}

static AsBitmap *load_folder_dock_bitmap(const AsDockItem *it)
{
    if (!it || !it->is_folder || !it->folder_path || !it->folder_path[0]) return NULL;
    if (it->folder_color == AS_FOLDER_COLOR_SYSTEM && it->folder_display == AS_FOLDER_DISPLAY_FOLDER) {
        return NULL; /* Use Windows native Shell / desktop.ini icon */
    }

    AsMacFolderStyle style;
    as_dock_folder_build_style(it->folder_path, it->label, it->folder_color, &style);
    if (it->folder_display == AS_FOLDER_DISPLAY_FOLDER) {
        return as_bitmap_render_mac_folder(256, &style);
    }

    AsFolderChildEntry children[3];
    int found = as_dock_folder_list_items(it->folder_path, it->folder_sort, children, 3, NULL);
    if (found <= 0) {
        return as_bitmap_render_mac_folder(256, &style);
    }

    AsBitmap *cards[3] = { NULL, NULL, NULL };
    int card_count = 0;
    for (int i = 0; i < found && card_count < 3; i++) {
        AsBitmap *bmp = NULL;
        if (children[i].is_dir) {
            AsMacFolderStyle child_style;
            as_dock_folder_build_style(children[i].path, children[i].name, AS_FOLDER_COLOR_AUTO, &child_style);
            bmp = as_bitmap_render_mac_folder(160, &child_style);
        } else {
            bmp = as_bitmap_load_shell_thumb(children[i].path, 160);
        }
        if (bmp) cards[card_count++] = bmp;
    }

    AsBitmap *stack = as_bitmap_render_folder_stack(256, (const AsBitmap *const *)cards, card_count, &style);
    for (int i = 0; i < card_count; i++) as_bitmap_destroy(cards[i]);
    return stack;
}

static BOOL check_any_animation_active(void)
{
    if (g_fx_count > 0) return TRUE;
    if (g_spot_enabled && !spot_settled()) return TRUE;
    for (int i = 0; i < k_max_leaving; i++) {
        if (g_leaving[i].active) return TRUE;
    }
    float target_hide = g_hidden_target ? 1.0f : 0.0f;
    if (fabsf(g_hide_linear - target_hide) > 0.002f) return TRUE;
    for (int s = 0; s <= g_item_count; s++) {
        if (fabsf(g_gap_amt[s] - g_gap_target[s]) > 0.002f) return TRUE;
    }
    for (int i = 0; i < g_item_count; i++) {
        if (fabsf(g_scale[i] - g_target[i]) > 0.002f) return TRUE;
        if (g_fade_alpha[i] < 0.998f) return TRUE;
    }
    return FALSE;
}

void as_dock_view_set_items(const AsDockItem *dock_items, int count)
{
    if (count < 1 || count > k_max_items) return;
    if (g_dragging) return; /* Never reshuffle icons under pointer while dragging */

    static wchar_t prev_bmp_keys[k_max_items][AS_PATH_CAP];
    static wchar_t prev_item_keys[k_max_items][AS_PATH_CAP];
    int prev_count = g_item_count;
    BOOL prev_badge_active[k_max_items];
    AsBitmap *prev_bitmaps[k_max_items];
    for (int i = 0; i < k_max_items; i++) {
        prev_bitmaps[i] = g_bitmaps[i];
        prev_badge_active[i] = g_badges[i].active;
        g_badges[i].active = FALSE;
        lstrcpynW(prev_bmp_keys[i], g_bitmap_keys[i], AS_PATH_CAP);
        lstrcpynW(prev_item_keys[i], g_item_keys[i], AS_PATH_CAP);
        g_bitmaps[i] = NULL;
        g_bitmap_keys[i][0] = 0;
        g_item_keys[i][0] = 0;
    }

    g_items = dock_items;
    if (count != g_item_count) {
        for (int s = 0; s <= k_max_items; s++) g_gap_amt[s] = g_gap_target[s] = 0.0f;
        g_open_with_hint = -1;
    }
    g_item_count = count;
    clear_hover();
    g_press_item = -1;

    for (int i = 0; i < count; i++) {
        g_order[i] = i;
        g_scale[i] = g_target[i] = 1.0f;

        const wchar_t *ikey = effective_item_key(&g_items[i]);
        lstrcpynW(g_item_keys[i], ikey, AS_PATH_CAP);

        BOOL existed_before = !g_initial_items_loaded;
        if (g_initial_items_loaded && ikey[0]) {
            for (int p = 0; p < prev_count; p++) {
                if (_wcsicmp(prev_item_keys[p], ikey) == 0) {
                    existed_before = TRUE;
                    g_badges[i].active = prev_badge_active[p];
                    break;
                }
            }
        }
        g_fade_alpha[i] = (existed_before || !g_animate) ? 1.0f : 0.0f;

        wchar_t bkey[AS_PATH_CAP] = {0};
        build_item_bitmap_key(&g_items[i], bkey, ARRAYSIZE(bkey));
        lstrcpynW(g_bitmap_keys[i], bkey, AS_PATH_CAP);

        if (bkey[0]) {
            for (int j = 0; j < k_max_items; j++) {
                if (prev_bitmaps[j] && _wcsicmp(prev_bmp_keys[j], bkey) == 0) {
                    g_bitmaps[i] = prev_bitmaps[j];
                    prev_bitmaps[j] = NULL;
                    break;
                }
            }
        }

        if (!g_bitmaps[i] && g_items[i].asset) {
            g_bitmaps[i] = load_asset_bitmap(g_items[i].asset);
        }
        if (!g_bitmaps[i] && g_items[i].is_folder) {
            g_bitmaps[i] = load_folder_dock_bitmap(&g_items[i]);
        }
        if (!g_bitmaps[i]) {
            const wchar_t *src = g_items[i].cache_key ? g_items[i].cache_key : g_items[i].target;
            g_bitmaps[i] = as_icon_cache_load(src, g_items[i].icon_file, g_items[i].icon_index, 256);
        }
    }

    for (int j = 0; j < k_max_items; j++) {
        if (prev_bitmaps[j]) {
            /* PRD A2: Unpinned running app closed -> 150 ms fade-out ghost */
            if (g_initial_items_loaded && g_animate && j < prev_count &&
                _wcsnicmp(prev_item_keys[j], L"run:", 4) == 0 &&
                g_item_icon_rc[j].right > g_item_icon_rc[j].left &&
                g_icon_tex_px > 0) {
                for (int l = 0; l < k_max_leaving; l++) {
                    if (!g_leaving[l].active && g_leaving_visuals[l]) {
                        as_visual_render_bitmap(g_leaving_visuals[l], prev_bitmaps[j], g_icon_tex_px, g_icon_tex_px);
                        g_leaving[l].active = TRUE;
                        g_leaving[l].alpha = 1.0f;
                        g_leaving[l].rc = g_item_icon_rc[j];
                        break;
                    }
                }
            }
            as_bitmap_destroy(prev_bitmaps[j]);
        }
    }

    g_theme_dirty = TRUE;
    g_animating = check_any_animation_active();
    if (g_dimensions.cx > 0 && g_dimensions.cy > 0) {
        commit_visual_layout();
    }
}

void as_dock_view_refresh_indicators(const AsDockItem *dock_items, int count)
{
    if (!g_win || count != g_item_count) return;
    g_items = dock_items;
    commit_visual_layout();
}

void as_dock_view_refresh_badges(const AsDockItem *dock_items, int count)
{
    if (!g_win || count != g_item_count) return;
    g_items = dock_items;
    for (int i = 0; i < count; i++) update_badge_visual(i);
    as_window_commit(g_win);
}

void as_dock_view_acknowledge_badge(const AsAppIdentity *app)
{
    for (int i = 0; i < g_item_count; i++) {
        ItemFx *fx = find_fx(effective_item_key(&g_items[i]));
        if (!fx || fx->kind != FX_BADGE_BOUNCING || g_badge_bounce != AS_BADGE_BOUNCE_UNTIL_ACTIVE) continue;
        AsAppIdentity item;
        as_apps_dock_item_identity(&g_items[i], &item);
        if (as_attention_match(&item, app)) fx->kind = FX_NONE;
    }
}

void as_dock_view_layout(HWND window, const RECT *work, UINT new_dpi, BOOL new_dark, BOOL animations)
{
    (void)window;
    if (!g_win || !work) return;

    UINT effective_dpi = new_dpi ? new_dpi : USER_DEFAULT_SCREEN_DPI;
    if (g_dpi != effective_dpi || g_dark != new_dark) {
        g_theme_dirty = TRUE;
    }
    g_dpi = effective_dpi;
    g_dark = new_dark;
    g_animate = animations;
    g_topmost_hidden = FALSE;

    BOOL vert = is_vertical();
    int avail = vert ? (work->bottom - work->top) : (work->right - work->left);
    int fitted_icon = g_configured_icon_size;
    while (fitted_icon > 20) {
        g_icon_size = fitted_icon;
        refresh_metrics();
        if ((int)total_width(TRUE) <= avail - px(24)) break;
        fitted_icon -= 2;
    }
    if (g_icon_size != fitted_icon) {
        g_icon_size = fitted_icon;
        g_theme_dirty = TRUE;
    }
    refresh_metrics();
    if (px(g_icon_size) * 2 != g_icon_tex_px && g_icon_tex_px != 256) {
        g_theme_dirty = TRUE;
    }

    int width, height;
    if (vert) {
        int desired_h = (int)total_width(TRUE) + px(360);
        height = avail < desired_h ? avail : desired_h;
        int avail_w = work->right - work->left;
        int desired_w = px(as_dock_window_depth(g_configured_icon_size, g_padding, g_mag_max_scale, g_position));
        width = (avail_w > 0 && avail_w < desired_w) ? avail_w : desired_w;
        g_origin = is_right()
            ? (POINT){ work->right - width, work->top + (avail - height) / 2 }
            : (POINT){ work->left, work->top + (avail - height) / 2 };
    } else {
        int desired = (int)total_width(TRUE) + px(360);
        width = avail < desired ? avail : desired;
        /* Room for magnified icon + 40% launch bounce + tooltip pill above */
        AsDockMetrics configured;
        as_dock_metrics(g_configured_icon_size, g_padding, g_mag_max_scale, &configured);
        height = px(configured.window_h);
        g_origin = (POINT){ work->left + (avail - width) / 2, work->bottom - height };
    }
    g_dimensions = (SIZE){ width, height };

    RECT place_rc = { g_origin.x, g_origin.y, g_origin.x + width, g_origin.y + height };
    as_window_place_physical(g_win, place_rc, TRUE);
    commit_visual_layout();
    as_rounded_backdrop_restack(&g_backdrop, as_window_hwnd(g_win));
}

int as_dock_view_hit(int x, int y)
{
    if (!g_win || g_hide_t > 0.5f) return -1;
    int tag = as_window_hit_test(g_win, (POINT){ x, y }, NULL);
    return (tag >= 0 && tag < g_item_count) ? tag : -1;
}

BOOL as_dock_view_nchit(int client_x, int client_y)
{
    if (!g_win) return FALSE;
    if (g_dragging) return TRUE;
    if (g_external_drag && as_dock_view_external_drag_hit((POINT){ client_x, client_y })) return TRUE;

    /* When auto-hidden, only a 3 logical px hot strip along the docked edge accepts pointer entry */
    if (g_hide_t > 0.5f) {
        int hot_t = px(3);
        if (hot_t < 3) hot_t = 3;
        double bspan = total_width(TRUE) + (double)px(48);
        if (is_vertical()) {
            if (is_right()) {
                if (client_x < g_dimensions.cx - hot_t || client_x > g_dimensions.cx) return FALSE;
            } else {
                if (client_x < 0 || client_x > hot_t) return FALSE;
            }
            double btop = ((double)g_dimensions.cy - bspan) * 0.5;
            return (double)client_y >= btop && (double)client_y <= btop + bspan;
        }
        if (client_y < g_dimensions.cy - hot_t || client_y > g_dimensions.cy) return FALSE;
        double bleft = ((double)g_dimensions.cx - bspan) * 0.5;
        return (double)client_x >= bleft && (double)client_x <= bleft + bspan;
    }
    return as_window_hit_test(g_win, (POINT){ client_x, client_y }, NULL) >= 0;
}

/* First visual slot of a zone and its pinned item count; an empty files zone sits before the trash */
static void zone_range(BOOL files_zone, int *out_first, int *out_count)
{
    int first = -1;
    int count = 0;
    for (int slot = 0; slot < g_item_count; slot++) {
        if (!in_zone(&g_items[g_order[slot]], files_zone)) continue;
        if (first < 0) first = slot;
        count++;
    }
    if (first < 0) {
        first = 0;
        if (files_zone) {
            first = g_item_count;
            for (int slot = 0; slot < g_item_count; slot++) {
                if (g_items[g_order[slot]].is_trash) {
                    first = slot;
                    break;
                }
            }
        }
    }
    *out_first = first;
    *out_count = count;
}

static int zone_index_at_base(int client_main, BOOL files_zone)
{
    double bw = total_width(TRUE);
    int dim_main = is_vertical() ? g_dimensions.cy : g_dimensions.cx;
    double pos = ((double)dim_main - bw) * 0.5 + (double)inset_px();
    int zone_idx = 0;

    for (int slot = 0; slot < g_item_count; slot++) {
        int idx = g_order[slot];
        if (g_items[idx].separator_before) pos += (double)px(k_trash_gap);
        double cell = width_at_slot(slot, TRUE);
        if (in_zone(&g_items[idx], files_zone) && !(g_dragging && idx == g_drag_item) &&
            pos + cell * 0.5 < (double)client_main) {
            zone_idx++;
        }
        pos += cell;
    }
    return zone_idx;
}

static int rendered_zone_index(int client_main, BOOL files_zone)
{
    int index = 0;
    BOOL vert = is_vertical();
    for (int slot = 0; slot < g_item_count; slot++) {
        int idx = g_order[slot];
        if (!in_zone(&g_items[idx], files_zone) || (g_dragging && idx == g_drag_item)) continue;
        const RECT *icon = &g_item_icon_rc[idx];
        int center = vert ? ((icon->top + icon->bottom) / 2) : ((icon->left + icon->right) / 2);
        if (client_main < center) break;
        index++;
    }
    return index;
}

int as_dock_view_pin_index_at(int client_x)
{
    return zone_index_at_base(client_x, FALSE);
}

int as_dock_view_pin_drop_index(POINT pt, BOOL fixed_only)
{
    int main_pt = is_vertical() ? pt.y : pt.x;
    if (!g_win || g_hide_t > 0.5f || !PtInRect(&g_pin_tray_rect, pt) ||
        (fixed_only && main_pt > g_fixed_zone_right)) return -1;
    return rendered_zone_index(main_pt, FALSE);
}

int as_dock_view_zone_drop_index(POINT pt, BOOL files_zone, BOOL *out_outside)
{
    int main_pt = is_vertical() ? pt.y : pt.x;
    if (out_outside) *out_outside = FALSE;
    if (!g_win || g_item_count <= 0) return -1;
    if (out_outside) *out_outside = files_zone ? main_pt < g_files_zone_left : main_pt > g_fixed_zone_right;
    return rendered_zone_index(main_pt, files_zone);
}

static void apply_gap_targets(void)
{
    if (!g_animate) {
        for (int s = 0; s <= k_max_items; s++) g_gap_amt[s] = g_gap_target[s];
        g_animating = check_any_animation_active();
        commit_visual_layout();
    } else {
        g_animating = TRUE;
    }
}

void as_dock_view_set_drop_gap(BOOL files_zone, int zone_index)
{
    int slot = -1;
    if (zone_index >= 0) {
        int first = 0, count = 0;
        zone_range(files_zone, &first, &count);
        slot = first + (zone_index > count ? count : zone_index);
    }
    BOOL changed = slot >= 0 && g_gap_after_sep[slot] != (files_zone ? TRUE : FALSE);
    for (int s = 0; s <= k_max_items; s++) {
        float t = s == slot ? 1.0f : 0.0f;
        if (g_gap_target[s] != t) changed = TRUE;
        g_gap_target[s] = t;
    }
    if (slot >= 0) g_gap_after_sep[slot] = files_zone ? TRUE : FALSE;
    if (changed) apply_gap_targets();
}

void as_dock_view_set_pin_drop_hint(int index)
{
    as_dock_view_set_drop_gap(FALSE, index);
}

void as_dock_view_set_drop_highlight(int index, AsDockDropHighlight style)
{
    if (index >= g_item_count) index = -1;
    if (g_open_with_hint == index && g_open_with_style == style) return;
    g_open_with_hint = index;
    g_open_with_style = style;
    commit_visual_layout();
}

void as_dock_view_set_open_with_hint(int index)
{
    as_dock_view_set_drop_highlight(index, AS_DOCK_HL_BLUE);
}

int as_dock_view_open_with_target(POINT pt)
{
    if (!g_win || g_hide_t > 0.5f) return -1;
    for (int i = 0; i < g_item_count; i++) {
        const AsDockItem *it = &g_items[i];
        if (it->is_internal || it->is_trash || it->is_file_zone || it->is_broken) continue;
        RECT rc = g_item_icon_rc[i];
        int w = rc.right - rc.left;
        int h = rc.bottom - rc.top;
        if (w <= 0 || h <= 0) continue;
        RECT inner = { rc.left + w / 5, rc.top + h / 5, rc.right - w / 5, rc.bottom - h / 5 };
        if (PtInRect(&inner, pt)) return i;
    }
    return -1;
}

int as_dock_view_trash_drop_target(POINT pt)
{
    if (!g_win || g_hide_t > 0.5f) return -1;
    int pad = px(4);
    for (int i = 0; i < g_item_count; i++) {
        if (!g_items[i].is_trash) continue;
        RECT rc = g_item_icon_rc[i];
        if (rc.right <= rc.left || rc.bottom <= rc.top) continue;
        InflateRect(&rc, pad, pad);
        if (PtInRect(&rc, pt)) return i;
    }
    return -1;
}

int as_dock_view_folder_drop_target(POINT pt)
{
    if (!g_win || g_hide_t > 0.5f) return -1;
    for (int i = 0; i < g_item_count; i++) {
        const AsDockItem *it = &g_items[i];
        if (!it->is_folder || it->is_broken || !it->folder_path || !it->folder_path[0]) continue;
        RECT rc = g_item_icon_rc[i];
        int w = rc.right - rc.left;
        int h = rc.bottom - rc.top;
        if (w <= 0 || h <= 0) continue;
        /* Center 68% drops directly INTO the folder; outer edges open a gap to pin beside it */
        RECT inner = { rc.left + w / 6, rc.top + h / 6, rc.right - w / 6, rc.bottom - h / 6 };
        if (PtInRect(&inner, pt)) return i;
    }
    return -1;
}

void as_dock_view_set_drop_notice(const wchar_t *text)
{
    const wchar_t *next = text ? text : L"";
    if (wcscmp(g_drop_notice, next) == 0) return;
    lstrcpynW(g_drop_notice, next, ARRAYSIZE(g_drop_notice));
    commit_visual_layout();
}

BOOL as_dock_view_external_drag_hit(POINT pt)
{
    if (!g_win) return FALSE;
    int hot_t = px(3);
    if (hot_t < 3) hot_t = 3;
    double bspan = total_width(TRUE) + (double)px(48);
    if (is_vertical()) {
        double btop = ((double)g_dimensions.cy - bspan) * 0.5;
        BOOL in_hot_x = is_right() ? (pt.x >= g_dimensions.cx - hot_t && pt.x <= g_dimensions.cx) : (pt.x >= 0 && pt.x <= hot_t);
        if (in_hot_x && (double)pt.y >= btop && (double)pt.y <= btop + bspan) return TRUE;
        if (g_hide_t > 0.5f) return FALSE;
        RECT rc = g_pin_tray_rect;
        InflateRect(&rc, px(24), px(48));
        if (is_right()) rc.right = g_dimensions.cx;
        else rc.left = 0;
        return PtInRect(&rc, pt);
    }
    double bleft = ((double)g_dimensions.cx - bspan) * 0.5;
    if (pt.y >= g_dimensions.cy - hot_t && pt.y <= g_dimensions.cy &&
        (double)pt.x >= bleft && (double)pt.x <= bleft + bspan) return TRUE;
    if (g_hide_t > 0.5f) return FALSE;
    RECT rc = g_pin_tray_rect;
    InflateRect(&rc, px(48), px(24));
    rc.bottom = g_dimensions.cy;
    return PtInRect(&rc, pt);
}

void as_dock_view_set_external_drag(BOOL active)
{
    BOOL next = active ? TRUE : FALSE;
    if (g_external_drag == next) return;
    g_external_drag = next;
    if (next) {
        as_dock_view_reveal();
    } else {
        for (int s = 0; s <= k_max_items; s++) g_gap_target[s] = 0.0f;
        g_open_with_hint = -1;
        g_drop_notice[0] = 0;
        g_hovering = FALSE;
        clear_hover();
        for (int i = 0; i < g_item_count; i++) g_target[i] = 1.0f;
        if (!g_animate) {
            for (int i = 0; i < g_item_count; i++) g_scale[i] = 1.0f;
        }
        apply_gap_targets();
    }
    commit_visual_layout();
}

BOOL as_dock_view_is_external_drag(void)
{
    return g_external_drag;
}

void as_dock_view_set_pin_limit_notice(BOOL show)
{
    g_pin_limit_notice = show;
    commit_visual_layout();
}

static void reset_mag_targets(void)
{
    for (int i = 0; i < g_item_count; i++) g_target[i] = 1.0f;
    if (!g_animate) {
        for (int i = 0; i < g_item_count; i++) g_scale[i] = 1.0f;
        commit_visual_layout();
    } else {
        g_animating = TRUE;
    }
}

void as_dock_view_lbutton_down(HWND window, int x, int y)
{
    (void)window;
    if (!g_win || g_hide_t > 0.5f) return;
    int hit = as_dock_view_hit(x, y);
    g_press_item = hit;
    g_press_pt = (POINT){ x, y };
}

void as_dock_view_move(HWND window, int x, int y)
{
    if (!g_win) return;

    g_hovering = TRUE;
    if (g_hidden_target) {
        as_dock_view_set_hidden(FALSE);
    }

    /* Pinned items reorder or leave the Dock. Running apps can enter the fixed area. */
    if (!g_dragging && g_press_item >= 0 && g_press_item < g_item_count &&
        (g_items[g_press_item].is_pinned || (!g_items[g_press_item].is_internal &&
            !g_items[g_press_item].is_trash)) && (GetKeyState(VK_LBUTTON) & 0x8000) != 0) {
        int dx = x - g_press_pt.x;
        int dy = y - g_press_pt.y;
        int thresh = px(k_drag_threshold_dp);
        if (dx * dx + dy * dy >= thresh * thresh) {
            g_dragging = TRUE;
            g_drag_item = g_press_item;
            g_drag_removing = FALSE;
            clear_hover();
            if (window) SetCapture(window);
            reset_mag_targets();
        }
    }

    if (g_dragging && g_drag_item >= 0) {
        if (!g_items[g_drag_item].is_pinned) {
            as_dock_view_set_pin_drop_hint(as_dock_view_pin_drop_index((POINT){ x, y }, TRUE));
            return;
        }
        if (is_right()) {
            int tray_left = g_dimensions.cx - px(g_metrics.bottom_gap) - px(g_metrics.plate_h);
            g_drag_removing = (x < tray_left - px(k_remove_distance_dp));
        } else if (is_left()) {
            int tray_right = px(g_metrics.bottom_gap) + px(g_metrics.plate_h);
            g_drag_removing = (x > tray_right + px(k_remove_distance_dp));
        } else {
            int tray_h = px(g_metrics.plate_h);
            int tray_top = g_dimensions.cy - px(g_metrics.bottom_gap) - tray_h;
            g_drag_removing = (y < tray_top - px(k_remove_distance_dp));
        }

        if (!g_drag_removing) {
            /* Live reorder stays inside the dragged item's own zone */
            BOOL files_zone = g_items[g_drag_item].is_file_zone;
            int current_slot = -1;
            for (int slot = 0; slot < g_item_count; slot++) {
                if (g_order[slot] == g_drag_item) current_slot = slot;
            }
            int zone_first = 0, zone_count = 0;
            zone_range(files_zone, &zone_first, &zone_count);
            int rel = zone_index_at_base(is_vertical() ? y : x, files_zone);
            if (rel >= zone_count) rel = zone_count - 1;
            if (rel < 0) rel = 0;
            int target_slot = zone_first + rel;

            if (current_slot >= 0 && target_slot != current_slot) {
                int moving_idx = g_order[current_slot];
                if (target_slot < current_slot) {
                    for (int s = current_slot; s > target_slot; s--) g_order[s] = g_order[s - 1];
                } else {
                    for (int s = current_slot; s < target_slot; s++) g_order[s] = g_order[s + 1];
                }
                g_order[target_slot] = moving_idx;
            }
        }
        commit_visual_layout();
        return;
    }

    /* Normal hover magnification (PRD A5) */
    int hit = g_hide_t > 0.5f ? -1 : as_window_hit_test(g_win, (POINT){ x, y }, NULL);
    g_hovered = (hit >= 0 && hit < g_item_count) ? hit : -1;
    g_hovering_separator = FALSE;
    g_pointer_x = (double)(is_vertical() ? y : x);
    if (g_spot_enabled && !g_animate) step_spot(0.0f, NULL);

    if (g_hovered >= 0 || (g_mag_enabled && !g_external_drag && hit == AS_DOCK_HIT_TRAY)) {
        BOOL on_separator;
        g_pointer_base = map_hover_position(g_pointer_x - g_layout_left, TRUE, &on_separator);
        g_hovering_separator = hit == AS_DOCK_HIT_TRAY && on_separator;
    }

    double span = (double)(g_mag_range + 1);
    double half_amp = (g_mag_max_scale - 1.0) * 0.5;

    double base = (double)inset_px();
    for (int slot = 0; slot < g_item_count; slot++) {
        int idx = g_order[slot];
        if (g_items[idx].separator_before) base += (double)px(k_trash_gap);
        double bw = width_at_slot(slot, TRUE);
        if (has_hover_anchor() && g_mag_enabled && half_amp > 0.001) {
            double distance = fabs(g_pointer_base - base - bw * 0.5) /
                              (double)px(g_icon_size + k_spacing);
            g_target[idx] = distance < span
                ? (float)(1.0 + half_amp * (1.0 + cos(3.141592653589793 * distance / span)))
                : 1.0f;
        } else if (g_hovered >= 0 && !g_mag_enabled) {
            /* PRD A5: When magnification is disabled, only 1.08x highlight on hovered icon */
            g_target[idx] = (idx == g_hovered) ? 1.08f : 1.0f;
        } else {
            g_target[idx] = 1.0f;
        }
        base += bw;
    }

    if (!g_animate) {
        for (int i = 0; i < g_item_count; i++) g_scale[i] = g_target[i];
        g_animating = check_any_animation_active();
        commit_visual_layout();
    } else {
        g_animating = TRUE;
    }
}

void as_dock_view_lbutton_up(HWND window, int x, int y, AsDockMouseResult *out_result)
{
    if (out_result) memset(out_result, 0, sizeof(*out_result));

    if (g_dragging) {
        int dragged = g_drag_item;
        int pin_index = as_dock_view_pin_drop_index((POINT){ x, y }, TRUE);
        BOOL removing = g_drag_removing;
        g_dragging = FALSE;
        g_drag_removing = FALSE;
        g_drag_item = -1;
        g_press_item = -1;
        for (int s = 0; s <= k_max_items; s++) g_gap_target[s] = 0.0f;
        apply_gap_targets();
        if (window && GetCapture() == window) ReleaseCapture();

        if (out_result && dragged >= 0 && dragged < g_item_count) {
            if (!g_items[dragged].is_pinned) {
                if (pin_index >= 0) {
                    out_result->kind = AS_DOCK_ACTION_PIN;
                    out_result->clicked_index = dragged;
                    out_result->pin_index = pin_index;
                }
            } else if (removing && g_items[dragged].pin_id && g_items[dragged].pin_id[0]) {
                out_result->kind = AS_DOCK_ACTION_UNPIN;
                lstrcpynW(out_result->unpin_id, g_items[dragged].pin_id, ARRAYSIZE(out_result->unpin_id));
            } else {
                out_result->kind = AS_DOCK_ACTION_REORDER;
                int out_c = 0;
                for (int slot = 0; slot < g_item_count && out_c < AS_MAX_PINNED_APPS; slot++) {
                    int idx = g_order[slot];
                    if (g_items[idx].is_pinned && g_items[idx].pin_id && g_items[idx].pin_id[0]) {
                        lstrcpynW(out_result->reordered_ids[out_c], g_items[idx].pin_id, 260);
                        out_c++;
                    }
                }
                out_result->reordered_count = out_c;
            }
        }
        commit_visual_layout();
        if (!as_dock_view_nchit(x, y)) {
            g_hovering = FALSE;
            clear_hover();
        }
        return;
    }

    int pressed = g_press_item;
    g_press_item = -1;
    if (pressed >= 0 && pressed < g_item_count) {
        int dx = x - g_press_pt.x;
        int dy = y - g_press_pt.y;
        int thresh = px(k_drag_threshold_dp);
        if (dx * dx + dy * dy < thresh * thresh || as_dock_view_hit(x, y) == pressed) {
            if (out_result) {
                out_result->kind = AS_DOCK_ACTION_CLICK;
                out_result->clicked_index = pressed;
            }
        }
    }
}

void as_dock_view_cancel_drag(HWND window)
{
    if (!g_dragging) {
        g_press_item = -1;
        return;
    }
    g_dragging = FALSE;
    for (int s = 0; s <= k_max_items; s++) g_gap_target[s] = 0.0f;
    apply_gap_targets();
    g_drag_removing = FALSE;
    g_drag_item = -1;
    g_press_item = -1;
    if (window && GetCapture() == window) ReleaseCapture();
    for (int i = 0; i < g_item_count; i++) g_order[i] = i;
    g_hovering = FALSE;
    clear_hover();
    commit_visual_layout();
}

void as_dock_view_leave(HWND window)
{
    (void)window;
    if (!g_win || g_dragging) return;
    g_hovering = FALSE;
    clear_hover();
    for (int i = 0; i < g_item_count; i++) g_target[i] = 1.0f;

    if (!g_animate) {
        for (int i = 0; i < g_item_count; i++) g_scale[i] = 1.0f;
        step_spot(0.0f, NULL);
        g_animating = check_any_animation_active();
        commit_visual_layout();
    } else {
        g_animating = TRUE;
    }
}

BOOL as_dock_view_is_dragging(void)
{
    return g_dragging;
}

BOOL as_dock_view_is_hovering(void)
{
    return g_hovering;
}

/* --- Launch Bounce & Failure Shake (PRD A6) --- */

void as_dock_view_start_bounce(const wchar_t *key)
{
    if (!key || !key[0]) return;
    as_dock_view_reveal();

    ItemFx *fx = find_or_add_fx(key);
    if (!fx) return;
    fx->kind = FX_BOUNCING;
    fx->elapsed = 0.0f;
    fx->offset_x = 0.0f;
    fx->offset_y = 0.0f;
    g_animating = TRUE;
}

void as_dock_view_stop_bounce(const wchar_t *key)
{
    ItemFx *fx = find_fx(key);
    if (!fx || fx->kind != FX_BOUNCING) return;

    if (!g_animate) {
        fx->offset_x = 0.0f;
        fx->offset_y = 0.0f;
        for (int i = 0; i < g_fx_count; i++) {
            if (&g_fx[i] == fx) { remove_fx_at(i); break; }
        }
        commit_visual_layout();
        return;
    }

    /* Finish at least one 500ms bounce cycle so fast launches still visibly bounce */
    float period = 0.50f;
    float rem = period - fmodf(fx->elapsed, period);
    if (fx->elapsed < period) rem = period - fx->elapsed;
    if (rem < 0.06f) rem = 0.06f;

    fx->kind = FX_BOUNCE_LANDING;
    fx->land_start_y = is_vertical() ? fx->offset_x : fx->offset_y;
    fx->land_duration = rem;
    fx->land_elapsed = 0.0f;
    g_animating = TRUE;
}

void as_dock_view_bounce_once(const wchar_t *key)
{
    if (!key || !key[0] || !g_animate) return;
    ItemFx *fx = find_fx(key);
    if (fx && fx->kind != FX_BADGE_BOUNCING) return;
    fx = find_or_add_fx(key);
    if (!fx) return;
    fx->kind = FX_BOUNCE_ONCE;
    fx->elapsed = 0.0f;
    fx->offset_x = 0.0f;
    fx->offset_y = 0.0f;
    g_animating = TRUE;
}

void as_dock_view_shake(const wchar_t *key)
{
    if (!key || !key[0]) return;
    as_dock_view_reveal();

    ItemFx *fx = find_or_add_fx(key);
    if (!fx) return;
    fx->kind = FX_SHAKING;
    fx->elapsed = 0.0f;
    fx->offset_x = 0.0f;
    fx->offset_y = 0.0f;
    if (!g_animate) {
        for (int i = 0; i < g_fx_count; i++) {
            if (&g_fx[i] == fx) { remove_fx_at(i); break; }
        }
        commit_visual_layout();
        return;
    }
    g_animating = TRUE;
}

BOOL as_dock_view_is_bouncing(void)
{
    for (int i = 0; i < g_fx_count; i++) {
        if (g_fx[i].kind == FX_BOUNCING || g_fx[i].kind == FX_BOUNCE_LANDING) return TRUE;
    }
    return FALSE;
}

BOOL as_dock_view_is_key_bouncing(const wchar_t *key)
{
    const ItemFx *fx = find_fx(key);
    return fx && (fx->kind == FX_BOUNCING || fx->kind == FX_BOUNCE_LANDING);
}

/* --- Auto-hide & Context Menu Anchor (PRD A7, A9) --- */

void as_dock_view_set_menu_open(BOOL open)
{
    g_menu_open = open ? TRUE : FALSE;
    if (g_menu_open) {
        clear_hover();
        reset_mag_targets();
    }
    commit_visual_layout();
}

void as_dock_view_set_hidden(BOOL hidden)
{
    BOOL next = hidden ? TRUE : FALSE;
    if (g_hidden_target == next && fabsf(g_hide_linear - (next ? 1.0f : 0.0f)) < 0.002f) {
        return;
    }
    g_hidden_target = next;
    if (next) {
        clear_hover();
        for (int i = 0; i < g_item_count; i++) g_target[i] = 1.0f;
    }

    if (!g_animate) {
        g_hide_linear = next ? 1.0f : 0.0f;
        g_hide_t = g_hide_linear;
        if (next) {
            for (int i = 0; i < g_item_count; i++) g_scale[i] = 1.0f;
        }
        g_animating = check_any_animation_active();
        commit_visual_layout();
    } else {
        g_animating = TRUE;
    }
}

void as_dock_view_reveal(void)
{
    if (g_hidden_target || g_hide_t > 0.0f) {
        as_dock_view_set_hidden(FALSE);
    }
}

BOOL as_dock_view_is_hidden(void)
{
    return g_hidden_target;
}

BOOL as_dock_view_can_autohide(void)
{
    return g_auto_hide && !g_hovering && !g_dragging && !g_external_drag && !g_menu_open &&
        !g_pin_limit_notice && !as_dock_view_is_bouncing();
}

BOOL as_dock_view_item_screen_rect(HWND window, int item_index, RECT *out_rect)
{
    if (!g_win || !window || window != as_window_hwnd(g_win) || !out_rect ||
        item_index < 0 || item_index >= g_item_count || g_hide_t > 0.5f || g_topmost_hidden ||
        g_dimensions.cx <= 0 || g_dimensions.cy <= 0) {
        return FALSE;
    }

    RECT rect = g_item_icon_rc[item_index];
    RECT client = { 0, 0, g_dimensions.cx, g_dimensions.cy };
    RECT visible;
    if (!IntersectRect(&visible, &rect, &client)) return FALSE;

    POINT origin = {0};
    if (!ClientToScreen(window, &origin)) return FALSE;
    OffsetRect(&rect, origin.x, origin.y);
    *out_rect = rect;
    return TRUE;
}

BOOL as_dock_view_item_menu_anchor(HWND window, int item_index, POINT *out_screen_pt)
{
    if (!window || !out_screen_pt || item_index < 0 || item_index >= g_item_count) return FALSE;
    RECT rc = g_item_icon_rc[item_index];
    if (rc.right <= rc.left) return FALSE;
    POINT pt;
    if (is_left()) {
        pt = (POINT){ rc.right + px(8), rc.top };
    } else if (is_right()) {
        pt = (POINT){ rc.left - px(8), rc.top };
    } else {
        pt = (POINT){ (rc.left + rc.right) / 2, rc.top - px(6) };
        if (pt.y < 0) pt.y = 0;
    }
    ClientToScreen(window, &pt);
    *out_screen_pt = pt;
    return TRUE;
}

/* --- Animation Step (Compositor Clock Driven) --- */

static void step_fx(float dt, BOOL *inout_moving)
{
    static const float k_shake_dp[7] = { 0.0f, -7.0f, 7.0f, -5.0f, 5.0f, -2.0f, 0.0f };
    BOOL vert = is_vertical();
    float bounce_amp = (is_left() ? 1.0f : -1.0f) * (float)px(g_icon_size) * 0.40f;

    int i = 0;
    while (i < g_fx_count) {
        ItemFx *fx = &g_fx[i];
        if (fx->kind == FX_BOUNCING || fx->kind == FX_BADGE_BOUNCING || fx->kind == FX_BOUNCE_ONCE) {
            fx->elapsed += dt;
            if (fx->kind == FX_BOUNCE_ONCE && (!g_animate || fx->elapsed >= 0.50f)) {
                remove_fx_at(i);
                continue;
            }
            if (fx->kind == FX_BADGE_BOUNCING && (!g_animate || !g_show_badges ||
                    g_hidden_target || g_badge_bounce == AS_BADGE_BOUNCE_OFF ||
                    fx->elapsed >= (g_badge_bounce == AS_BADGE_BOUNCE_ONCE ? 0.50f : 10.0f))) {
                remove_fx_at(i);
                continue;
            }
            if (fx->kind == FX_BOUNCING && fx->elapsed >= 8.0f) {
                /* PRD A6: hard stop at 8 s */
                fx->kind = FX_BOUNCE_LANDING;
                fx->land_start_y = vert ? fx->offset_x : fx->offset_y;
                fx->land_duration = 0.14f;
                fx->land_elapsed = 0.0f;
            } else {
                float disp = 0.0f;
                if (g_animate) {
                    float phase = fmodf(fx->elapsed, 0.50f);
                    if (phase < 0.25f) {
                        float u = phase / 0.25f;
                        float ease_out = 1.0f - (1.0f - u) * (1.0f - u);
                        disp = bounce_amp * ease_out;
                    } else {
                        float u = (phase - 0.25f) / 0.25f;
                        float ease_in = 1.0f - u * u;
                        disp = bounce_amp * ease_in;
                    }
                }
                fx->offset_x = vert ? disp : 0.0f;
                fx->offset_y = vert ? 0.0f : disp;
            }
            *inout_moving = TRUE;
            i++;
        } else if (fx->kind == FX_BOUNCE_LANDING) {
            fx->land_elapsed += dt;
            if (fx->land_elapsed >= fx->land_duration || !g_animate) {
                remove_fx_at(i);
            } else {
                float u = fx->land_elapsed / fx->land_duration;
                float ease = 1.0f - u * u;
                float disp = fx->land_start_y * ease;
                fx->offset_x = vert ? disp : 0.0f;
                fx->offset_y = vert ? 0.0f : disp;
                *inout_moving = TRUE;
                i++;
            }
        } else if (fx->kind == FX_SHAKING) {
            fx->elapsed += dt;
            float seg_dur = 0.06f;
            int seg = (int)(fx->elapsed / seg_dur);
            if (seg >= 6 || !g_animate) {
                remove_fx_at(i);
            } else {
                float frac = (fx->elapsed - (float)seg * seg_dur) / seg_dur;
                float dp = k_shake_dp[seg] + (k_shake_dp[seg + 1] - k_shake_dp[seg]) * frac;
                float disp = dp * ((float)g_dpi / 96.0f);
                fx->offset_x = vert ? 0.0f : disp;
                fx->offset_y = vert ? disp : 0.0f;
                *inout_moving = TRUE;
                i++;
            }
        } else {
            remove_fx_at(i);
        }
    }
}

BOOL as_dock_view_step(double dt_sec)
{
    if (!g_win || !g_animating) return FALSE;

    float dt = (float)dt_sec;
    if (dt < 0.0005f) dt = 0.0005f;
    if (dt > 0.05f) dt = 0.05f;

    BOOL moving = FALSE;

    /* 1. Hover magnification */
    float tau = has_hover_anchor() ? 0.026f : 0.030f;
    for (int i = 0; i < g_item_count; i++) {
        g_scale[i] = as_anim_exp_follow(g_scale[i], g_target[i], dt, tau, g_animate, &moving);
    }

    /* 1b. Make-way gap for drops (about 160 ms to settle) */
    for (int s = 0; s <= g_item_count; s++) {
        g_gap_amt[s] = as_anim_exp_follow(g_gap_amt[s], g_gap_target[s], dt, 0.035f, g_animate, &moving);
    }

    /* 2. Fade-in for newly appearing unpinned items (150 ms) */
    for (int i = 0; i < g_item_count; i++) {
        if (g_fade_alpha[i] < 1.0f) {
            if (!g_animate) {
                g_fade_alpha[i] = 1.0f;
            } else {
                g_fade_alpha[i] += dt / 0.15f;
                if (g_fade_alpha[i] >= 1.0f) g_fade_alpha[i] = 1.0f;
                else moving = TRUE;
            }
        }
    }

    /* 2b. Fade-out leaving unpinned running apps over 150 ms (PRD A2) */
    for (int l = 0; l < k_max_leaving; l++) {
        if (g_leaving[l].active) {
            if (!g_animate) {
                g_leaving[l].active = FALSE;
                g_leaving[l].alpha = 0.0f;
            } else {
                g_leaving[l].alpha -= dt / 0.15f;
                if (g_leaving[l].alpha <= 0.002f) {
                    g_leaving[l].active = FALSE;
                    g_leaving[l].alpha = 0.0f;
                } else {
                    moving = TRUE;
                }
            }
        }
    }

    /* 3. Auto-hide slide using cubic-bezier(0.22, 1, 0.36, 1) over 180 ms (PRD A9) */
    float hide_goal = g_hidden_target ? 1.0f : 0.0f;
    if (fabsf(g_hide_linear - hide_goal) > 0.001f) {
        if (!g_animate) {
            g_hide_linear = hide_goal;
        } else {
            float delta = dt / 0.18f;
            if (hide_goal > g_hide_linear) {
                g_hide_linear += delta;
                if (g_hide_linear >= 1.0f) g_hide_linear = 1.0f;
                else moving = TRUE;
            } else {
                g_hide_linear -= delta;
                if (g_hide_linear <= 0.0f) g_hide_linear = 0.0f;
                else moving = TRUE;
            }
        }
        g_hide_t = g_hidden_target
            ? as_anim_shell_ease(g_hide_linear)
            : (1.0f - as_anim_shell_ease(1.0f - g_hide_linear));
    } else {
        g_hide_t = hide_goal;
    }

    /* 4. Launch bounce & failure shake (PRD A6) */
    step_fx(dt, &moving);

    /* 5. Liquid-glass pointer highlight: 120 ms follow, 300 ms fade-out (A3) */
    step_spot(dt, &moving);

    commit_visual_layout();
    g_animating = moving;
    return moving;
}

BOOL as_dock_view_is_animating(void)
{
    return g_animating;
}

void as_dock_view_set_topmost(BOOL topmost, BOOL hide_when_not_topmost)
{
    if (!topmost && hide_when_not_topmost) {
        for (int i = 0; i < g_fx_count; i++) {
            if (g_fx[i].kind == FX_BADGE_BOUNCING) g_fx[i].kind = FX_NONE;
        }
    }
    if (g_win) {
        as_window_set_topmost(g_win, topmost, hide_when_not_topmost);
        g_topmost_hidden = !topmost && hide_when_not_topmost;
        commit_visual_layout();
        if (topmost) as_rounded_backdrop_restack(&g_backdrop, as_window_hwnd(g_win));
    }
}

BOOL as_dock_view_set_surface(const AsSurfaceStyle *style, const AsSurfaceEnv *env)
{
    AsSurfaceStyle s;
    if (style) s = *style;
    else as_surface_style_defaults(&s, TRUE);
    as_surface_style_normalize(&s);
    AsSurfaceEnv e;
    if (env) e = *env;
    else as_surface_env_defaults(&e, g_dark);

    BOOL changed = !g_style_set || !as_surface_style_equal(&s, &g_style) || memcmp(&e, &g_env, sizeof(e)) != 0;
    if (!changed) return FALSE;
    g_style = s;
    g_env = e;
    g_style_set = TRUE;
    g_composition_failed = FALSE;
    resolve_surface();
    g_plate_dirty = TRUE;
    g_spot_d = 0;
    g_theme_dirty = TRUE;
    return TRUE;
}

void as_dock_view_get_surface(AsSurfaceResolved *out_resolved, int *out_backdrop_state)
{
    if (out_resolved) *out_resolved = g_res;
    if (out_backdrop_state) {
        RECT rc;
        HWND bd = g_backdrop.hwnd;
        *out_backdrop_state = (bd && as_rounded_backdrop_rect(&g_backdrop, &rc)) ? g_res.accent_state : 0;
    }
}

void as_dock_view_commit_surface(void)
{
    if (!g_win) return;
    commit_visual_layout();
    as_rounded_backdrop_restack(&g_backdrop, as_window_hwnd(g_win));
}

static BOOL selftest_badges(HWND window)
{
    const AsDockItem *original = g_items;
    AsDockItem *items = (AsDockItem *)malloc((size_t)g_item_count * sizeof(*items));
    HRGN before = CreateRectRgn(0, 0, 0, 0);
    HRGN after = CreateRectRgn(0, 0, 0, 0);
    BOOL ok = items && before && after && GetWindowRgn(window, before) != ERROR;
    if (ok) {
        BOOL badges = g_show_badges;
        AsBadgeStyle style = g_badge_style;
        g_show_badges = TRUE;
        g_badge_style = AS_BADGE_AUTO;
        memcpy(items, original, (size_t)g_item_count * sizeof(*items));
        items[0].badge_count = 120;
        items[0].badge_dot = FALSE;
        items[1].badge_count = 0;
        items[1].badge_dot = TRUE;
        as_dock_view_refresh_badges(items, g_item_count);
        ok = g_badges[0].visual && g_badges[0].rendered_count == 100 &&
            g_badges[0].size.cx > g_badges[0].size.cy &&
            g_badges[1].visual && g_badges[1].rendered_count == 0 &&
            g_badges[1].size.cx == g_badges[1].size.cy &&
            as_dock_view_hit(g_item_icon_rc[0].left + 2, g_item_icon_rc[0].top + 2) == 0 &&
            GetWindowRgn(window, after) != ERROR && EqualRgn(before, after);
        g_badge_style = AS_BADGE_DOT_ONLY;
        as_dock_view_refresh_badges(items, g_item_count);
        ok = ok && g_badges[0].rendered_count == 0 && g_badges[0].size.cx == g_badges[0].size.cy;
        g_show_badges = FALSE;
        as_dock_view_refresh_badges(items, g_item_count);
        ok = ok && !g_badges[0].active && !g_badges[1].active;
        g_show_badges = badges;
        g_badge_style = style;
        as_dock_view_refresh_badges(original, g_item_count);
    }
    free(items);
    if (before) DeleteObject(before);
    if (after) DeleteObject(after);
    return ok;
}

static BOOL selftest_running_pin_drop(void)
{
    const AsDockItem *original = g_items;
    AsDockItem *items = (AsDockItem *)malloc((size_t)g_item_count * sizeof(*items));
    if (!items) return FALSE;
    memcpy(items, original, (size_t)g_item_count * sizeof(*items));
    int running = g_order[g_item_count - 1];
    for (int i = 0; i < g_item_count; i++) items[i].is_pinned = i != running;
    items[running].separator_before = TRUE;
    g_items = items;
    commit_visual_layout();
    int y = (g_pin_tray_rect.top + g_pin_tray_rect.bottom) / 2;
    AsDockMouseResult result;
    g_dragging = TRUE;
    g_drag_item = running;
    as_dock_view_lbutton_up(NULL, g_pin_tray_rect.left + px(3), y, &result);
    BOOL inserted = result.kind == AS_DOCK_ACTION_PIN && result.pin_index == 0 && result.clicked_index == running;
    g_dragging = TRUE;
    g_drag_item = running;
    as_dock_view_lbutton_up(NULL, g_item_icon_rc[running].left + 2, y, &result);
    BOOL rejected = result.kind == AS_DOCK_ACTION_NONE;
    g_items = original;
    commit_visual_layout();
    free(items);
    return inserted && rejected;
}

static BOOL selftest_separator_hover(HWND window)
{
    if (g_item_count < 3) return FALSE;
    AsDockItem *items = malloc(sizeof(*items) * (size_t)g_item_count);
    if (!items) return FALSE;
    const AsDockItem *original = g_items;
    memcpy(items, original, sizeof(*items) * (size_t)g_item_count);
    int next_slots[] = {1, g_item_count - 1};
    for (size_t i = 0; i < ARRAYSIZE(next_slots); i++) {
        items[g_order[next_slots[i]]].separator_before = TRUE;
    }
    g_items = items;
    commit_visual_layout();

    BOOL ok = TRUE;
    int y = g_dimensions.cy - px(24);
    for (size_t i = 0; i < ARRAYSIZE(next_slots) && ok; i++) {
        int previous = g_order[next_slots[i] - 1];
        int next = g_order[next_slots[i]];
        int sides[] = {previous, next};
        for (size_t d = 0; d < ARRAYSIZE(sides) && ok; d++) {
            RECT icon = g_item_icon_rc[sides[d]];
            int icon_x = (icon.left + icon.right) / 2;
            ok = as_dock_view_hit(icon_x, y) == sides[d];
            as_dock_view_move(window, icon_x, y);
            for (int frame = 0; frame < 20 && g_animating; frame++) as_dock_view_step(0.016);

            int gap_x = (g_item_icon_rc[previous].right + g_item_icon_rc[next].left) / 2;
            as_dock_view_move(window, gap_x, y);
            for (int frame = 0; frame < 20 && g_animating; frame++) as_dock_view_step(0.016);
            ok = ok && as_dock_view_nchit(gap_x, y) && as_dock_view_hit(gap_x, y) < 0 && !g_tooltip_on &&
                g_scale[previous] > 1.1f && g_scale[next] > 1.1f;

            as_dock_view_leave(window);
            for (int frame = 0; frame < 30 && g_animating; frame++) as_dock_view_step(0.016);
            ok = ok && !g_animating && g_scale[previous] == 1.0f && g_scale[next] == 1.0f;
        }
    }
    g_items = original;
    free(items);
    commit_visual_layout();
    return ok;
}

BOOL as_dock_view_selftest(HWND window, const RECT *work)
{
    if (!g_win || g_item_count < 2 || !work) return FALSE;

    UINT orig_dpi = g_dpi;
    BOOL orig_dark = g_dark;
    BOOL orig_anim = g_animate;
    BOOL orig_auto_hide = g_auto_hide;
    BOOL orig_mag = g_mag_enabled;
    AsDockPosition orig_pos = g_position;
    as_dock_view_set_position(AS_DOCK_POS_BOTTOM);

    /* 1. R-AC4 & A-AC9: Verify 100% DPI & 150% DPI layout + hit-testing + click-through */
    UINT test_dpis[2] = { 96, 144 };
    for (int d = 0; d < 2; d++) {
        as_dock_view_layout(window, work, test_dpis[d], TRUE, TRUE);
        if (as_dock_view_nchit(4, 4)) return FALSE;

        int probe_y = g_dimensions.cy - as_dpi_scale(24, test_dpis[d]);
        int found_first = -1;
        int hit_x = 0;
        for (int x = 0; x < g_dimensions.cx; x += 4) {
            int h = as_dock_view_hit(x, probe_y);
            if (h == 0) {
                found_first = h;
                hit_x = x + as_dpi_scale(16, test_dpis[d]);
                break;
            }
        }
        if (found_first != 0) return FALSE;
        if (!as_dock_view_nchit(hit_x, probe_y)) return FALSE;
        if (!selftest_badges(window)) return FALSE;
        if (!selftest_running_pin_drop()) return FALSE;
        if (!selftest_separator_hover(window)) {
            as_log_warn("SelfTest Dock separator hover failed at %u DPI", test_dpis[d]);
            return FALSE;
        }
    }

    /* 2. R-AC2 & A-AC5: Compositor-clock driven magnification & return to rest */
    as_dock_view_layout(window, work, orig_dpi, orig_dark, TRUE);
    int probe_y = g_dimensions.cy - px(24);
    int first_cx = -1;
    for (int x = 0; x < g_dimensions.cx; x += 2) {
        if (as_dock_view_hit(x, probe_y) == 0) {
            first_cx = x + px(20);
            break;
        }
    }
    if (first_cx < 0) return FALSE;

    as_dock_view_move(window, first_cx, probe_y);
    if (!as_dock_view_is_animating()) return FALSE;

    double prev = as_render_qpc_seconds();
    for (int frame = 0; frame < 30 && as_dock_view_is_animating(); frame++) {
        as_render_wait_frame(20);
        double now = as_render_qpc_seconds();
        double dt = now - prev;
        prev = now;
        as_dock_view_step(dt > 0.001 ? dt : 0.0083);
    }
    BOOL magnified_ok = (g_hovered == 0 && g_scale[0] > 1.7f && g_scale[1] > 1.0f && g_scale[1] < g_scale[0]);
    if (!magnified_ok) return FALSE;

    as_dock_view_leave(window);
    for (int frame = 0; frame < 30 && as_dock_view_is_animating(); frame++) {
        as_dock_view_step(0.016);
    }
    if (g_scale[0] != 1.0f || g_scale[1] != 1.0f || as_dock_view_is_animating()) return FALSE;

    /* 3. A5: Disabled magnification gives 1.08x highlight on hovered icon only */
    g_mag_enabled = FALSE;
    as_dock_view_layout(window, work, orig_dpi, orig_dark, FALSE);
    as_dock_view_move(window, first_cx, probe_y);
    BOOL hl_ok = (fabsf(g_scale[0] - 1.08f) < 0.01f && g_scale[1] == 1.0f);
    as_dock_view_leave(window);
    g_mag_enabled = orig_mag;
    if (!hl_ok) return FALSE;

    /* 4. A6: Launch bounce moves icon upward (~40% height) & stop_bounce lands cleanly; shake oscillates X */
    as_dock_view_layout(window, work, orig_dpi, orig_dark, TRUE);
    const wchar_t *k0 = effective_item_key(&g_items[0]);
    as_dock_view_start_bounce(k0);
    if (!as_dock_view_is_bouncing()) return FALSE;
    for (int f = 0; f < 15; f++) as_dock_view_step(0.016);
    const ItemFx *fx0 = find_fx(k0);
    BOOL bounce_ok = (fx0 != NULL && fx0->offset_y < -(float)px(g_icon_size) * 0.25f);
    as_dock_view_stop_bounce(k0);
    for (int f = 0; f < 40 && as_dock_view_is_animating(); f++) as_dock_view_step(0.016);
    BOOL landed_ok = !as_dock_view_is_bouncing();

    as_dock_view_shake(k0);
    as_dock_view_step(0.04);
    const ItemFx *fx_shake = find_fx(k0);
    BOOL shake_ok = (fx_shake != NULL && fabsf(fx_shake->offset_x) > 1.0f);
    for (int f = 0; f < 30 && as_dock_view_is_animating(); f++) as_dock_view_step(0.016);
    if (!bounce_ok || !landed_ok || !shake_ok || as_dock_view_is_animating()) return FALSE;

    /* 5. A9 / A-AC8: Auto-hide slides out, disables tray hit-test, keeps bottom 3px hot strip */
    g_auto_hide = TRUE;
    as_dock_view_set_hidden(TRUE);
    for (int f = 0; f < 25 && as_dock_view_is_animating(); f++) as_dock_view_step(0.016);
    BOOL hidden_ok = as_dock_view_is_hidden() &&
                     !as_dock_view_nchit(first_cx, probe_y) &&
                     as_dock_view_nchit(g_dimensions.cx / 2, g_dimensions.cy - 1);
    as_dock_view_set_hidden(FALSE);
    for (int f = 0; f < 25 && as_dock_view_is_animating(); f++) as_dock_view_step(0.016);
    BOOL revealed_ok = !as_dock_view_is_hidden() && as_dock_view_nchit(first_cx, probe_y);
    g_auto_hide = orig_auto_hide;
    if (!hidden_ok || !revealed_ok) return FALSE;

    /* 6. R-AC3: Reduced/disabled animations -> zero-duration immediate snap */
    as_dock_view_layout(window, work, orig_dpi, orig_dark, FALSE);
    as_dock_view_move(window, first_cx, probe_y);
    if (as_dock_view_is_animating() || g_scale[0] <= 1.7f) return FALSE;
    as_dock_view_leave(window);
    if (as_dock_view_is_animating() || g_scale[0] != 1.0f) return FALSE;

    /* 7. Left-side Dock: vertical layout, right-ward magnification/tooltip/bounce & left-edge hot strip */
    as_dock_view_set_position(AS_DOCK_POS_LEFT);
    as_dock_view_layout(window, work, orig_dpi, orig_dark, TRUE);
    if (g_origin.x != work->left) return FALSE;
    if ((g_pin_tray_rect.bottom - g_pin_tray_rect.top) <= (g_pin_tray_rect.right - g_pin_tray_rect.left)) return FALSE;
    if (as_dock_view_nchit(g_dimensions.cx - 4, 4)) return FALSE;

    int probe_x = px(g_metrics.bottom_gap + g_metrics.icon_floor) + px(g_icon_size) / 2;
    int first_cy = -1;
    for (int y = 0; y < g_dimensions.cy; y += 2) {
        if (as_dock_view_hit(probe_x, y) == 0) {
            first_cy = y + px(g_icon_size) / 2;
            break;
        }
    }
    if (first_cy < 0 || !as_dock_view_nchit(probe_x, first_cy)) return FALSE;

    RECT left_item_rc = {0};
    POINT left_menu_pt = {0};
    if (!as_dock_view_item_screen_rect(window, 0, &left_item_rc) ||
        !as_dock_view_item_menu_anchor(window, 0, &left_menu_pt) ||
        left_menu_pt.x <= left_item_rc.right) return FALSE;

    as_dock_view_move(window, probe_x, first_cy);
    for (int frame = 0; frame < 30 && as_dock_view_is_animating(); frame++) as_dock_view_step(0.016);
    BOOL left_mag_ok = (g_hovered == 0 && g_scale[0] > 1.7f && g_scale[1] > 1.0f && g_scale[1] < g_scale[0] &&
        g_tooltip_on && g_tooltip_rc.left > g_item_icon_rc[0].right);
    as_dock_view_leave(window);
    for (int frame = 0; frame < 30 && as_dock_view_is_animating(); frame++) as_dock_view_step(0.016);
    if (!left_mag_ok || g_scale[0] != 1.0f) return FALSE;

    as_dock_view_start_bounce(k0);
    for (int f = 0; f < 15; f++) as_dock_view_step(0.016);
    const ItemFx *fx_left = find_fx(k0);
    BOOL left_bounce_ok = (fx_left != NULL && fx_left->offset_x > (float)px(g_icon_size) * 0.25f &&
        fabsf(fx_left->offset_y) < 0.01f);
    as_dock_view_stop_bounce(k0);
    for (int f = 0; f < 40 && as_dock_view_is_animating(); f++) as_dock_view_step(0.016);
    if (!left_bounce_ok || as_dock_view_is_bouncing()) return FALSE;

    g_auto_hide = TRUE;
    as_dock_view_set_hidden(TRUE);
    for (int f = 0; f < 25 && as_dock_view_is_animating(); f++) as_dock_view_step(0.016);
    BOOL left_hidden_ok = as_dock_view_is_hidden() &&
        !as_dock_view_nchit(probe_x, first_cy) &&
        as_dock_view_nchit(0, g_dimensions.cy / 2);
    as_dock_view_set_hidden(FALSE);
    for (int f = 0; f < 25 && as_dock_view_is_animating(); f++) as_dock_view_step(0.016);
    BOOL left_revealed_ok = !as_dock_view_is_hidden() && as_dock_view_nchit(probe_x, first_cy);
    g_auto_hide = orig_auto_hide;
    if (!left_hidden_ok || !left_revealed_ok) return FALSE;

    /* 8. Right-side Dock: vertical layout, left-ward magnification/tooltip/bounce & right-edge hot strip */
    as_dock_view_set_position(AS_DOCK_POS_RIGHT);
    as_dock_view_layout(window, work, orig_dpi, orig_dark, TRUE);
    if (g_origin.x + g_dimensions.cx != work->right) return FALSE;
    if ((g_pin_tray_rect.bottom - g_pin_tray_rect.top) <= (g_pin_tray_rect.right - g_pin_tray_rect.left)) return FALSE;
    if (as_dock_view_nchit(4, 4)) return FALSE;

    int rprobe_x = g_dimensions.cx - px(g_metrics.bottom_gap + g_metrics.icon_floor) - px(g_icon_size) / 2;
    int rfirst_cy = -1;
    for (int y = 0; y < g_dimensions.cy; y += 2) {
        if (as_dock_view_hit(rprobe_x, y) == 0) {
            rfirst_cy = y + px(g_icon_size) / 2;
            break;
        }
    }
    if (rfirst_cy < 0 || !as_dock_view_nchit(rprobe_x, rfirst_cy)) return FALSE;

    RECT right_item_rc = {0};
    POINT right_menu_pt = {0};
    if (!as_dock_view_item_screen_rect(window, 0, &right_item_rc) ||
        !as_dock_view_item_menu_anchor(window, 0, &right_menu_pt) ||
        right_menu_pt.x >= right_item_rc.left) return FALSE;

    as_dock_view_move(window, rprobe_x, rfirst_cy);
    for (int frame = 0; frame < 30 && as_dock_view_is_animating(); frame++) as_dock_view_step(0.016);
    BOOL right_mag_ok = (g_hovered == 0 && g_scale[0] > 1.7f && g_scale[1] > 1.0f && g_scale[1] < g_scale[0] &&
        g_tooltip_on && g_tooltip_rc.right < g_item_icon_rc[0].left);
    as_dock_view_leave(window);
    for (int frame = 0; frame < 30 && as_dock_view_is_animating(); frame++) as_dock_view_step(0.016);
    if (!right_mag_ok || g_scale[0] != 1.0f) return FALSE;

    as_dock_view_start_bounce(k0);
    for (int f = 0; f < 15; f++) as_dock_view_step(0.016);
    const ItemFx *fx_right = find_fx(k0);
    BOOL right_bounce_ok = (fx_right != NULL && fx_right->offset_x < -(float)px(g_icon_size) * 0.25f &&
        fabsf(fx_right->offset_y) < 0.01f);
    as_dock_view_stop_bounce(k0);
    for (int f = 0; f < 40 && as_dock_view_is_animating(); f++) as_dock_view_step(0.016);
    if (!right_bounce_ok || as_dock_view_is_bouncing()) return FALSE;

    g_auto_hide = TRUE;
    as_dock_view_set_hidden(TRUE);
    for (int f = 0; f < 25 && as_dock_view_is_animating(); f++) as_dock_view_step(0.016);
    BOOL right_hidden_ok = as_dock_view_is_hidden() &&
        !as_dock_view_nchit(rprobe_x, rfirst_cy) &&
        as_dock_view_nchit(g_dimensions.cx - 1, g_dimensions.cy / 2);
    as_dock_view_set_hidden(FALSE);
    for (int f = 0; f < 25 && as_dock_view_is_animating(); f++) as_dock_view_step(0.016);
    BOOL right_revealed_ok = !as_dock_view_is_hidden() && as_dock_view_nchit(rprobe_x, rfirst_cy);
    g_auto_hide = orig_auto_hide;
    if (!right_hidden_ok || !right_revealed_ok) return FALSE;

    as_dock_view_set_position(orig_pos);
    as_dock_view_layout(window, work, orig_dpi, orig_dark, orig_anim);
    return TRUE;
}

static BOOL selftest_backdrop_matches_plate(void)
{
    RECT brc;
    if (!as_rounded_backdrop_rect(&g_backdrop, &brc)) return FALSE;
    RECT want = g_pin_tray_rect;
    OffsetRect(&want, g_origin.x, g_origin.y);
    return EqualRect(&brc, &want);
}

static BOOL selftest_region_equals(HWND hwnd, HRGN expected)
{
    HRGN cur = CreateRectRgn(0, 0, 0, 0);
    BOOL same = cur && GetWindowRgn(hwnd, cur) != ERROR && EqualRgn(cur, expected);
    if (cur) DeleteObject(cur);
    return same;
}

static int selftest_first_icon_x(int probe_y)
{
    for (int x = 0; x < g_dimensions.cx; x += 2) {
        if (as_dock_view_hit(x, probe_y) == 0) return x + px(g_icon_size) / 2;
    }
    return -1;
}

/* A3: six Dock materials, backdrop window tracks the plate, fallback, size ranges, pointer highlight */
int as_dock_view_surface_selftest(HWND window, const RECT *work)
{
    static const AsMaterial k_mats[AS_MAT_COUNT] = {
        AS_MAT_SOLID, AS_MAT_TRANSLUCENT, AS_MAT_BLUR, AS_MAT_ACRYLIC, AS_MAT_LIQUID_GLASS, AS_MAT_CLEAR
    };
    static const int k_states[AS_MAT_COUNT] = { 0, 0, 3, 4, 3, 0 };
    if (!g_win || !work || g_item_count < 2) return 180;
    HWND dock = as_window_hwnd(g_win);
    BOOL was_visible = IsWindowVisible(dock);
    if (!was_visible) ShowWindow(dock, SW_SHOWNOACTIVATE);

    AsSurfaceStyle orig_style = g_style;
    AsSurfaceEnv orig_env = g_env;
    BOOL orig_style_set = g_style_set;
    AsDockPosition orig_pos = g_position;
    int orig_icon = g_configured_icon_size;
    double orig_mag = g_mag_max_scale;
    AsDockPadding orig_pad = g_padding;
    UINT dpi = g_dpi;
    BOOL dark = g_dark;
    BOOL orig_anim = g_animate;
    int rc = 0;

    as_dock_view_set_position(AS_DOCK_POS_BOTTOM);
    AsSurfaceEnv env;
    as_surface_env_defaults(&env, dark);
    AsSurfaceStyle base_style;
    as_surface_style_defaults(&base_style, TRUE);
    as_dock_view_set_surface(&base_style, &env);
    as_dock_view_layout(window, work, dpi, dark, FALSE);
    HRGN base_rgn = CreateRectRgn(0, 0, 0, 0);
    if (!base_rgn || GetWindowRgn(dock, base_rgn) == ERROR) rc = 181;

    for (int i = 0; i < AS_MAT_COUNT && !rc; i++) {
        AsSurfaceStyle s;
        as_surface_style_defaults(&s, TRUE);
        s.material = k_mats[i];
        as_dock_view_set_surface(&s, &env);
        as_dock_view_commit_surface();
        int state = -1;
        as_dock_view_get_surface(NULL, &state);
        BOOL fell_back = g_res.fallback_reason != NULL && g_res.accent_state == 0;
        int expected = fell_back ? 0 : k_states[i];
        if (g_res.effective != k_mats[i] && !fell_back) rc = 182;
        else if (state != expected) rc = 183;
        else if (expected != 0 && !selftest_backdrop_matches_plate()) rc = 184;
        else if (expected == 0 && g_backdrop.hwnd != NULL) rc = 185;
        else if (!selftest_region_equals(dock, base_rgn)) rc = 186;
        if (rc) as_log_warn("SelfTest A3 material %d: effective=%d state=%d expected=%d",
            i, (int)g_res.effective, state, expected);
    }

    if (!rc) {
        AsSurfaceStyle s;
        as_surface_style_defaults(&s, TRUE);
        s.material = AS_MAT_ACRYLIC;
        AsSurfaceEnv off = env;
        off.transparency_enabled = FALSE;
        as_dock_view_set_surface(&s, &off);
        as_dock_view_commit_surface();
        int state = -1;
        as_dock_view_get_surface(NULL, &state);
        if (g_res.effective != AS_MAT_SOLID || state != 0 || g_res.fill.a != 255 || !g_res.fallback_reason ||
            g_backdrop.hwnd != NULL) rc = 187;
    }

    if (!rc) {
        static const struct { int icon; double mag; AsDockPadding pad; } k_sizes[] = {
            { 32, 1.0, AS_DOCK_PADDING_COMPACT },
            { 96, 2.5, AS_DOCK_PADDING_ROOMY },
        };
        for (size_t k = 0; k < ARRAYSIZE(k_sizes) && !rc; k++) {
            as_dock_view_configure(k_sizes[k].icon, g_mag_enabled, k_sizes[k].mag, g_mag_range, k_sizes[k].pad,
                g_show_dots, g_auto_hide, g_show_badges, g_badge_style, g_badge_bounce);
            as_dock_view_layout(window, work, dpi, dark, FALSE);
            AsDockMetrics m;
            as_dock_metrics(k_sizes[k].icon, k_sizes[k].pad, k_sizes[k].mag, &m);
            int magnified = px(g_metrics.icon_floor) + (int)ceil(px(g_icon_size) * (k_sizes[k].mag + 0.4));
            if (g_dimensions.cy != px(m.window_h) || g_dimensions.cy < magnified) rc = 188;
            else if (g_pin_tray_rect.bottom - g_pin_tray_rect.top != px(g_metrics.plate_h)) rc = 189;
            else if (selftest_first_icon_x(g_dimensions.cy - px(g_metrics.icon_floor) - px(g_icon_size) / 2) < 0) rc = 190;
            if (rc) as_log_warn("SelfTest A3 size %d@%.1f: height=%d want=%d plate=%ld",
                k_sizes[k].icon, k_sizes[k].mag, (int)g_dimensions.cy, px(m.window_h),
                (long)(g_pin_tray_rect.bottom - g_pin_tray_rect.top));
        }
        as_dock_view_configure(orig_icon, g_mag_enabled, orig_mag, g_mag_range, orig_pad,
            g_show_dots, g_auto_hide, g_show_badges, g_badge_style, g_badge_bounce);
    }

    if (!rc) {
        AsSurfaceStyle s;
        as_surface_style_defaults(&s, TRUE);
        s.material = AS_MAT_LIQUID_GLASS;
        s.cursor_highlight = TRUE;
        s.highlight = 70;
        as_dock_view_set_surface(&s, &env);
        as_dock_view_layout(window, work, dpi, dark, TRUE);
        int probe_y = g_dimensions.cy - px(g_metrics.icon_floor) - px(g_icon_size) / 2;
        int x0 = selftest_first_icon_x(probe_y);
        if (!g_spot_enabled || x0 < 0) rc = 191;
        if (!rc) {
            as_dock_view_move(window, x0, probe_y);
            for (int f = 0; f < 60 && as_dock_view_is_animating(); f++) as_dock_view_step(0.016);
            if (fabsf(g_spot_alpha - 1.0f) > 0.001f || fabsf(g_spot_x - (float)g_pointer_x) > 0.5f) rc = 192;
        }
        if (!rc) {
            as_dock_view_leave(window);
            for (int f = 0; f < 60 && as_dock_view_is_animating(); f++) as_dock_view_step(0.016);
            if (g_spot_alpha > 0.001f || as_dock_view_is_animating()) rc = 193;
        }
        if (!rc) {
            s.cursor_highlight = FALSE;
            as_dock_view_set_surface(&s, &env);
            as_dock_view_commit_surface();
            if (g_spot_enabled) rc = 194;
        }
    }

    if (base_rgn) DeleteObject(base_rgn);
    g_style_set = FALSE;
    as_dock_view_set_position(orig_pos);
    as_dock_view_set_surface(orig_style_set ? &orig_style : NULL, orig_style_set ? &orig_env : NULL);
    as_dock_view_layout(window, work, dpi, dark, orig_anim);
    if (!was_visible) {
        ShowWindow(dock, SW_HIDE);
        as_dock_view_commit_surface();
    }
    if (rc) as_log_warn("SelfTest A3 dock surface failed rc=%d", rc);
    return rc;
}

void as_dock_view_shutdown(void)
{
    release_item_bitmaps();
    as_rounded_backdrop_destroy(&g_backdrop);
    if (g_win) {
        as_window_destroy(g_win);
        g_win = NULL;
    }
    g_tray_visual = NULL;
    g_spot_visual = NULL;
    g_spot_d = 0;
    g_spot_alpha = 0.0f;
    g_plate_dirty = TRUE;
    g_topmost_hidden = FALSE;
    g_tooltip_visual = NULL;
    g_open_with_visual = NULL;
    g_open_with_size = 0;
    g_open_with_hint = -1;
    g_external_drag = FALSE;
    g_drop_notice[0] = 0;
    for (int s = 0; s <= k_max_items; s++) g_gap_amt[s] = g_gap_target[s] = 0.0f;
    g_pin_limit_notice = FALSE;
    for (int s = 0; s < k_max_separators; s++) g_sep_visuals[s] = NULL;
    for (int l = 0; l < k_max_leaving; l++) {
        g_leaving_visuals[l] = NULL;
        g_leaving[l].active = FALSE;
    }
    for (int i = 0; i < k_max_items; i++) {
        g_icon_visuals[i] = NULL;
        g_dot_visuals[i] = NULL;
        g_badges[i] = (DockBadge){0};
    }
    g_animating = FALSE;
    g_fx_count = 0;
    g_dragging = FALSE;
    g_dimensions = (SIZE){0};
    g_position = AS_DOCK_POS_BOTTOM;
    clear_hover();
}
