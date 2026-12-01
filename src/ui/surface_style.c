#include "surface_style.h"
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

static const char *const k_material_names[AS_MAT_COUNT] = {
    "solid", "translucent", "blur", "acrylic", "liquidGlass", "clear"
};
static const char *const k_foreground_names[] = { "auto", "light", "dark" };

static const AsColor k_text_light = { 238, 238, 240, 255 };
static const AsColor k_text_dark = { 20, 20, 22, 255 };

static int name_icmp(const char *a, const char *b)
{
    while (*a && *b) {
        int d = tolower((unsigned char)*a) - tolower((unsigned char)*b);
        if (d) return d;
        a++;
        b++;
    }
    return tolower((unsigned char)*a) - tolower((unsigned char)*b);
}

static int clampi(int v, int lo, int hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

static float clampf01(float v)
{
    return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
}

static AsColor with_alpha(AsColor c, int a)
{
    c.a = (uint8_t)clampi(a, 0, 255);
    return c;
}

void as_surface_style_defaults(AsSurfaceStyle *s, BOOL for_dock)
{
    if (!s) return;
    memset(s, 0, sizeof(*s));
    s->material = for_dock ? AS_MAT_TRANSLUCENT : AS_MAT_ACRYLIC;
    s->tint_mode = AS_TINT_AUTO;
    s->tint_custom = as_rgba(0, 122, 255, 255);
    s->opacity = 75;
    s->foreground = AS_FG_AUTO;
    s->corner_radius = for_dock ? 20 : 0;
    s->border = TRUE;
    s->border_opacity = 30;
    s->shadow = 0;
    s->highlight = 0;
    s->edge_thickness = 0;
    s->cursor_highlight = FALSE;
    s->noise = 0;
    s->blur_strength = 50;
}

void as_surface_style_normalize(AsSurfaceStyle *s)
{
    if (!s) return;
    if ((unsigned)s->material >= AS_MAT_COUNT) s->material = AS_MAT_TRANSLUCENT;
    if ((unsigned)s->tint_mode > AS_TINT_CUSTOM) s->tint_mode = AS_TINT_AUTO;
    if ((unsigned)s->foreground > AS_FG_DARK) s->foreground = AS_FG_AUTO;
    s->tint_custom.a = 255;
    s->opacity = clampi(s->opacity, 0, 100);
    s->corner_radius = clampi(s->corner_radius, 0, 32);
    s->border = s->border ? TRUE : FALSE;
    s->border_opacity = clampi(s->border_opacity, 0, 100);
    s->shadow = clampi(s->shadow, 0, 100);
    s->highlight = clampi(s->highlight, 0, 100);
    s->edge_thickness = clampi(s->edge_thickness, 0, 100);
    s->cursor_highlight = s->cursor_highlight ? TRUE : FALSE;
    s->noise = clampi(s->noise, 0, 100);
    s->blur_strength = clampi(s->blur_strength, 0, 100);
}

BOOL as_surface_style_equal(const AsSurfaceStyle *a, const AsSurfaceStyle *b)
{
    if (!a || !b) return a == b;
    AsSurfaceStyle x = *a, y = *b;
    as_surface_style_normalize(&x);
    as_surface_style_normalize(&y);
    return x.material == y.material && x.tint_mode == y.tint_mode &&
        x.tint_custom.r == y.tint_custom.r && x.tint_custom.g == y.tint_custom.g &&
        x.tint_custom.b == y.tint_custom.b && x.opacity == y.opacity &&
        x.foreground == y.foreground && x.corner_radius == y.corner_radius &&
        x.border == y.border && x.border_opacity == y.border_opacity && x.shadow == y.shadow &&
        x.highlight == y.highlight && x.edge_thickness == y.edge_thickness &&
        x.cursor_highlight == y.cursor_highlight && x.noise == y.noise &&
        x.blur_strength == y.blur_strength;
}

void as_surface_env_defaults(AsSurfaceEnv *env, BOOL dark_theme)
{
    if (!env) return;
    memset(env, 0, sizeof(*env));
    env->dark_theme = dark_theme ? TRUE : FALSE;
    env->transparency_enabled = TRUE;
    env->system_accent = as_rgba(0, 120, 212, 255);
    env->high_contrast_bg = as_rgba(0, 0, 0, 255);
    env->high_contrast_text = as_rgba(255, 255, 255, 255);
    env->backdrop_luma = -1.0f;
}

static float srgb_to_linear(uint8_t channel)
{
    float c = (float)channel / 255.0f;
    return c <= 0.04045f ? (c / 12.92f) : powf((c + 0.055f) / 1.055f, 2.4f);
}

float as_surface_luminance(AsColor c)
{
    return 0.2126f * srgb_to_linear(c.r) + 0.7152f * srgb_to_linear(c.g) + 0.0722f * srgb_to_linear(c.b);
}

static float contrast_of(float l1, float l2)
{
    float hi = l1 > l2 ? l1 : l2;
    float lo = l1 > l2 ? l2 : l1;
    return (hi + 0.05f) / (lo + 0.05f);
}

/* The pre-appearance colours, so default settings render exactly as before. */
static AsColor legacy_tint(BOOL for_dock, BOOL dark)
{
    if (for_dock) return dark ? as_rgba(30, 30, 30, 192) : as_rgba(245, 245, 247, 199);
    return dark ? as_rgba(29, 29, 31, 186) : as_rgba(245, 245, 247, 198);
}

static AsColor legacy_border(BOOL for_dock, BOOL dark)
{
    if (for_dock) return dark ? as_rgba(255, 255, 255, 56) : as_rgba(0, 0, 0, 28);
    return dark ? as_rgba(255, 255, 255, 34) : as_rgba(0, 0, 0, 28);
}

/* Piecewise-linear percent -> alpha that passes through legacy_alpha at pivot_pct. */
static int percent_to_alpha(int pct, int pivot_pct, int legacy_alpha)
{
    pct = clampi(pct, 0, 100);
    if (pct <= pivot_pct) return (int)lroundf((float)legacy_alpha * (float)pct / (float)pivot_pct);
    return (int)lroundf((float)legacy_alpha +
        (255.0f - (float)legacy_alpha) * (float)(pct - pivot_pct) / (float)(100 - pivot_pct));
}

static BOOL is_blur_material(AsMaterial m)
{
    return m == AS_MAT_BLUR || m == AS_MAT_ACRYLIC || m == AS_MAT_LIQUID_GLASS;
}

void as_surface_resolve(const AsSurfaceStyle *in_style, const AsSurfaceEnv *in_env, BOOL for_dock, UINT dpi,
    AsSurfaceResolved *out)
{
    if (!out) return;
    memset(out, 0, sizeof(*out));

    AsSurfaceStyle s;
    if (in_style) s = *in_style;
    else as_surface_style_defaults(&s, for_dock);
    as_surface_style_normalize(&s);
    AsSurfaceEnv env;
    if (in_env) env = *in_env;
    else as_surface_env_defaults(&env, FALSE);
    if (!dpi) dpi = 96;

    BOOL dark = env.dark_theme;
    AsMaterial m = s.material;
    int opacity = s.opacity;
    const wchar_t *reason = NULL;
    int min_alpha = 0;

    if (env.high_contrast) {
        m = AS_MAT_SOLID;
        reason = L"\x9AD8\x5BF9\x6BD4\x5EA6\x6A21\x5F0F"; /* 高对比度模式 */
    } else if (!env.transparency_enabled) {
        m = AS_MAT_SOLID;
        opacity = 100;
        reason = L"Windows \x5DF2\x5173\x95ED\x900F\x660E\x6548\x679C"; /* Windows 已关闭透明效果 */
    } else if (env.battery_saver && is_blur_material(m)) {
        m = AS_MAT_TRANSLUCENT;
        reason = L"\x7701\x7535\x6A21\x5F0F"; /* 省电模式 */
    } else if (env.composition_failed && is_blur_material(m)) {
        m = AS_MAT_TRANSLUCENT;
        min_alpha = 217; /* >= 85% keeps text contrast (PRD R-AC5) without blur */
        reason = L"\x65E0\x6CD5\x542F\x7528\x80CC\x666F\x6A21\x7CCA"; /* 无法启用背景模糊 */
    }
    out->effective = m;
    out->fallback_reason = reason;

    AsColor legacy = legacy_tint(for_dock, dark);
    AsColor tint;
    int alpha;
    if (s.tint_mode == AS_TINT_ACCENT) {
        tint = env.system_accent;
        alpha = percent_to_alpha(opacity, 50, 128);
    } else if (s.tint_mode == AS_TINT_CUSTOM) {
        tint = s.tint_custom;
        alpha = percent_to_alpha(opacity, 50, 128);
    } else {
        tint = legacy;
        alpha = percent_to_alpha(opacity, 75, legacy.a);
    }
    if (alpha < min_alpha) alpha = min_alpha;
    tint = with_alpha(tint, alpha);

    float dp = (float)dpi / 96.0f;
    out->corner_px = (float)s.corner_radius * dp;
    out->shadow_alpha = (float)s.shadow / 100.0f;

    AsColor lb = legacy_border(for_dock, dark);
    out->border = s.border ? with_alpha(lb, percent_to_alpha(s.border_opacity, 30, lb.a)) : with_alpha(lb, 0);

    switch (m) {
    case AS_MAT_SOLID:
    case AS_MAT_TRANSLUCENT:
        out->accent_state = 0;
        out->fill = tint;
        break;
    case AS_MAT_BLUR:
        out->accent_state = 3;
        out->accent_gradient = with_alpha(tint, 0);
        out->fill = tint;
        break;
    case AS_MAT_ACRYLIC:
        out->accent_state = 4;
        out->accent_gradient = tint;
        out->fill = with_alpha(tint, 0);
        out->noise = (float)s.noise / 100.0f;
        break;
    case AS_MAT_LIQUID_GLASS:
        out->accent_state = 3;
        out->accent_gradient = with_alpha(tint, 0);
        out->fill = tint;
        out->highlight = (float)s.highlight / 100.0f;
        out->edge = (float)s.edge_thickness / 100.0f;
        break;
    case AS_MAT_CLEAR:
    default:
        out->accent_state = 0;
        out->fill = with_alpha(tint, 0);
        out->border = with_alpha(out->border, 0);
        out->shadow_alpha = 0.0f;
        break;
    }

    if (env.high_contrast) {
        out->fill = with_alpha(env.high_contrast_bg, 255);
        out->border = with_alpha(env.high_contrast_text, 255);
        out->text = with_alpha(env.high_contrast_text, 255);
        out->text_is_light = as_surface_luminance(out->text) > 0.5f;
        out->noise = 0.0f;
        out->highlight = 0.0f;
        out->edge = 0.0f;
        return;
    }

    /* Effective background = tint layer composited over the estimated backdrop */
    BOOL sees_backdrop = (m == AS_MAT_CLEAR || m == AS_MAT_TRANSLUCENT || m == AS_MAT_BLUR ||
        m == AS_MAT_LIQUID_GLASS || m == AS_MAT_SOLID);
    BOOL luma_known = env.backdrop_luma >= 0.0f;
    float backdrop = (sees_backdrop && luma_known) ? clampf01(env.backdrop_luma) : (dark ? 0.15f : 0.9f);
    float a = (float)(m == AS_MAT_ACRYLIC ? out->accent_gradient.a : out->fill.a) / 255.0f;
    float bg_l = a * as_surface_luminance(tint) + (1.0f - a) * backdrop;

    float l_light = as_surface_luminance(k_text_light);
    float l_dark = as_surface_luminance(k_text_dark);
    float c_light = contrast_of(l_light, bg_l);
    float c_dark = contrast_of(l_dark, bg_l);

    BOOL light;
    if (s.foreground == AS_FG_LIGHT) light = TRUE;
    else if (s.foreground == AS_FG_DARK) light = FALSE;
    else if (m == AS_MAT_CLEAR && !luma_known) light = dark;
    else light = c_light >= c_dark;

    out->text = light ? k_text_light : k_text_dark;
    out->text_is_light = light;
    float best = light ? c_light : c_dark;
    out->low_contrast = best < 4.5f;
    if (m == AS_MAT_CLEAR || out->low_contrast) {
        out->text_shadow = light ? as_rgba(0, 0, 0, 110) : as_rgba(255, 255, 255, 120);
    }
}

const char *as_surface_material_name(AsMaterial m)
{
    return (unsigned)m < AS_MAT_COUNT ? k_material_names[m] : k_material_names[AS_MAT_TRANSLUCENT];
}

AsMaterial as_surface_material_from_name(const char *name, AsMaterial fallback)
{
    if (name) {
        for (int i = 0; i < AS_MAT_COUNT; i++) {
            if (name_icmp(name, k_material_names[i]) == 0) return (AsMaterial)i;
        }
    }
    return fallback;
}

const char *as_surface_foreground_name(AsForegroundMode m)
{
    return (unsigned)m <= AS_FG_DARK ? k_foreground_names[m] : k_foreground_names[0];
}

AsForegroundMode as_surface_foreground_from_name(const char *name)
{
    if (name) {
        for (int i = 0; i <= AS_FG_DARK; i++) {
            if (name_icmp(name, k_foreground_names[i]) == 0) return (AsForegroundMode)i;
        }
    }
    return AS_FG_AUTO;
}

static int hex_val(char ch)
{
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
    return -1;
}

BOOL as_surface_parse_hex_color(const char *text, AsColor *out)
{
    if (!text || text[0] != '#' || strlen(text) != 7) return FALSE;
    int v[6];
    for (int i = 0; i < 6; i++) {
        v[i] = hex_val(text[i + 1]);
        if (v[i] < 0) return FALSE;
    }
    if (out) *out = as_rgba((uint8_t)(v[0] * 16 + v[1]), (uint8_t)(v[2] * 16 + v[3]), (uint8_t)(v[4] * 16 + v[5]), 255);
    return TRUE;
}

BOOL as_surface_parse_tint(const char *text, AsTintMode *out_mode, AsColor *out_custom)
{
    AsTintMode mode = AS_TINT_AUTO;
    BOOL ok = FALSE;
    AsColor color;
    if (text && name_icmp(text, "auto") == 0) {
        ok = TRUE;
    } else if (text && name_icmp(text, "accent") == 0) {
        mode = AS_TINT_ACCENT;
        ok = TRUE;
    } else if (as_surface_parse_hex_color(text, &color)) {
        mode = AS_TINT_CUSTOM;
        if (out_custom) *out_custom = color;
        ok = TRUE;
    }
    if (out_mode) *out_mode = mode;
    return ok;
}

BOOL as_surface_wallpaper_region(int position, int mon_w, int mon_h, int img_w, int img_h,
    RECT region_in_monitor, RECT *out_img_rc)
{
    if (mon_w <= 0 || mon_h <= 0 || img_w <= 0 || img_h <= 0 || !out_img_rc) return FALSE;
    float sx, sy, ox = 0.0f, oy = 0.0f;
    if (position == 2) {
        sx = (float)mon_w / (float)img_w;
        sy = (float)mon_h / (float)img_h;
    } else {
        float fx = (float)mon_w / (float)img_w;
        float fy = (float)mon_h / (float)img_h;
        float s = position == 3 ? (fx < fy ? fx : fy) : (fx > fy ? fx : fy);
        sx = sy = s;
        ox = ((float)mon_w - (float)img_w * s) * 0.5f;
        oy = ((float)mon_h - (float)img_h * s) * 0.5f;
    }
    float l = ((float)region_in_monitor.left - ox) / sx;
    float t = ((float)region_in_monitor.top - oy) / sy;
    float r = ((float)region_in_monitor.right - ox) / sx;
    float b = ((float)region_in_monitor.bottom - oy) / sy;
    if (r <= 0.0f || b <= 0.0f || l >= (float)img_w || t >= (float)img_h || r <= l || b <= t) return FALSE;

    int il = clampi((int)floorf(l), 0, img_w - 1);
    int it = clampi((int)floorf(t), 0, img_h - 1);
    int ir = clampi((int)ceilf(r), il + 1, img_w);
    int ib = clampi((int)ceilf(b), it + 1, img_h);
    out_img_rc->left = il;
    out_img_rc->top = it;
    out_img_rc->right = ir;
    out_img_rc->bottom = ib;
    return TRUE;
}

void as_surface_format_tint(AsTintMode mode, AsColor custom, char *out, size_t cap)
{
    if (!out || cap == 0) return;
    if (mode == AS_TINT_ACCENT) snprintf(out, cap, "accent");
    else if (mode == AS_TINT_CUSTOM) snprintf(out, cap, "#%02X%02X%02X", custom.r, custom.g, custom.b);
    else snprintf(out, cap, "auto");
}
