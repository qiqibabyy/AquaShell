#ifndef AQUASHELL_UI_SURFACE_STYLE_H
#define AQUASHELL_UI_SURFACE_STYLE_H

#include "../render/anim.h"
#include <stddef.h>

typedef enum {
    AS_MAT_SOLID = 0,
    AS_MAT_TRANSLUCENT,
    AS_MAT_BLUR,
    AS_MAT_ACRYLIC,
    AS_MAT_LIQUID_GLASS,
    AS_MAT_CLEAR,
    AS_MAT_COUNT
} AsMaterial;

typedef enum { AS_TINT_AUTO = 0, AS_TINT_ACCENT, AS_TINT_CUSTOM } AsTintMode;
typedef enum { AS_FG_AUTO = 0, AS_FG_LIGHT, AS_FG_DARK } AsForegroundMode;

typedef struct {
    AsMaterial material;
    AsTintMode tint_mode;
    AsColor tint_custom;        /* a ignored, opacity drives alpha */
    int opacity;                /* 0..100 */
    AsForegroundMode foreground;
    int corner_radius;          /* dp, 0..32 */
    BOOL border;
    int border_opacity;         /* 0..100 */
    int shadow;                 /* 0..100 */
    int highlight;              /* 0..100, liquid glass only */
    int edge_thickness;         /* 0..100, liquid glass only */
    BOOL cursor_highlight;      /* liquid glass only */
    int noise;                  /* 0..100, acrylic only */
    int blur_strength;          /* 0..100, composition plan B only; ignored by plan A */
} AsSurfaceStyle;

typedef struct {
    BOOL dark_theme;
    BOOL transparency_enabled;
    BOOL high_contrast;
    BOOL battery_saver;
    BOOL composition_failed;    /* SetWindowCompositionAttribute missing or rejected */
    AsColor system_accent;
    AsColor high_contrast_bg;   /* COLOR_WINDOW */
    AsColor high_contrast_text; /* COLOR_WINDOWTEXT */
    float backdrop_luma;        /* 0..1 estimated luminance behind the surface; < 0 = unknown */
} AsSurfaceEnv;

typedef struct {
    AsMaterial effective;
    int accent_state;           /* 0 / 3 / 4 for SetWindowCompositionAttribute */
    AsColor accent_gradient;
    AsColor fill;               /* DComp tint layer */
    AsColor border;
    AsColor text;
    AsColor text_shadow;        /* a == 0: no shadow */
    BOOL text_is_light;
    BOOL low_contrast;          /* best text colour still < 4.5:1 */
    float corner_px;
    float shadow_alpha;
    float highlight;
    float edge;
    float noise;
    const wchar_t *fallback_reason;
} AsSurfaceResolved;

void as_surface_style_defaults(AsSurfaceStyle *s, BOOL for_dock);
void as_surface_style_normalize(AsSurfaceStyle *s);
BOOL as_surface_style_equal(const AsSurfaceStyle *a, const AsSurfaceStyle *b);

void as_surface_env_defaults(AsSurfaceEnv *env, BOOL dark_theme);
void as_surface_resolve(const AsSurfaceStyle *s, const AsSurfaceEnv *env, BOOL for_dock, UINT dpi,
    AsSurfaceResolved *out);
float as_surface_luminance(AsColor c);

const char *as_surface_material_name(AsMaterial m);
AsMaterial as_surface_material_from_name(const char *name, AsMaterial fallback);
const char *as_surface_foreground_name(AsForegroundMode m);
AsForegroundMode as_surface_foreground_from_name(const char *name);
/* "auto" | "accent" | "#RRGGBB"; anything else yields auto and returns FALSE */
BOOL as_surface_parse_tint(const char *text, AsTintMode *out_mode, AsColor *out_custom);
void as_surface_format_tint(AsTintMode mode, AsColor custom, char *out, size_t cap);
BOOL as_surface_parse_hex_color(const char *text, AsColor *out);

/* Maps a monitor-relative region onto a wallpaper image shown with the given
   DESKTOP_WALLPAPER_POSITION (0 center, 1 tile, 2 stretch, 3 fit, 4 fill, 5 span; center and tile
   are treated as fill). Returns FALSE when the region lies outside the visible image. */
BOOL as_surface_wallpaper_region(int position, int mon_w, int mon_h, int img_w, int img_h,
    RECT region_in_monitor, RECT *out_img_rc);

#endif
