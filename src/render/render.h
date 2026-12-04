#ifndef AQUASHELL_RENDER_RENDER_H
#define AQUASHELL_RENDER_RENDER_H

#include "../native/win32_common.h"
#include "anim.h"
#include "../apps/dock_folder.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct AsBitmap AsBitmap;
typedef struct AsVisual AsVisual;
typedef struct AsWindow AsWindow;
typedef struct AsCanvas AsCanvas;

typedef enum {
    AS_TEXT_ALIGN_LEFT = 0,
    AS_TEXT_ALIGN_CENTER = 1,
    AS_TEXT_ALIGN_RIGHT = 2
} AsTextAlign;

typedef enum {
    AS_CORNER_DEFAULT = 0,
    AS_CORNER_DO_NOT_ROUND = 1,
    AS_CORNER_ROUND = 2,
    AS_CORNER_ROUND_SMALL = 3
} AsCornerPreference;

typedef struct {
    const wchar_t *font_family;
    float font_size_px;
    int font_weight;
    AsColor color;
    AsTextAlign align;
    BOOL ellipsis;
} AsTextStyle;

typedef struct {
    int accent_state;           /* 0 off, 3 blur behind, 4 acrylic */
    AsColor gradient;           /* accent tint */
    BOOL dark_frame;
    AsCornerPreference corners;
} AsBackdropSpec;

typedef struct {
    float radius;
    AsColor fill;
    AsColor border;
    float border_px;
    float shadow_alpha;         /* 0..1 */
    float shadow_blur_px;
    float shadow_offset_y;
    float noise;                /* 0..1, tiled 64x64 noise generated once per process */
    float highlight;            /* 0..1, liquid glass */
    float edge;                 /* 0..1, liquid glass */
    float dp;                   /* physical px per dp */
    BOOL dark;
    BOOL bar;                   /* full-width bar: border and edge band on the bottom edge only */
} AsPlateSpec;

typedef struct {
    int live_windows;
    int live_visuals;
    int live_bitmaps;
    uint64_t window_commits;
    BOOL initialized;
    BOOL using_dcomp_clock;
    BOOL using_hardware_gpu;
} AsRenderStats;

void as_render_init_stats_reset(void);
BOOL as_render_init(void);
void as_render_shutdown(void);
void as_render_trim_memory(void);
void as_render_set_ui_accent(AsColor accent);
AsColor as_render_ui_accent(BOOL dark);
AsRenderStats as_render_get_stats(void);

double as_render_qpc_seconds(void);
void as_render_wait_frame(DWORD max_wait_ms);
BOOL as_render_get_gpu_handles(void **out_d3d_device, void **out_d3d_context,
    void **out_dxgi_device, void **out_dcomp_device);

/* WIC + Shell image decoding & PNG caching */
AsBitmap *as_bitmap_load_file(const wchar_t *path);
AsBitmap *as_bitmap_load_shell(const wchar_t *shell_or_exe, const wchar_t *fallback_icon_file, int icon_index, int target_px);
/* Prefers rich file thumbnail (photos/PDFs/videos) for Dock Stacks, falling back to Shell icon */
AsBitmap *as_bitmap_load_shell_thumb(const wchar_t *path, int target_px);
/* Renders a high-DPI macOS-style vector folder icon with semantic embossed glyph or monogram */
AsBitmap *as_bitmap_render_mac_folder(int size_px, const AsMacFolderStyle *style);
/* Renders a macOS-style Dock Stack (up to 3 layered cards) with folder-color accent badge */
AsBitmap *as_bitmap_render_folder_stack(int size_px, const AsBitmap *const *cards, int card_count,
    const AsMacFolderStyle *folder_style);
BOOL as_bitmap_save_png_file(const AsBitmap *bmp, const wchar_t *path);
/* Thread-safe STA worker variants (use thread-local IWICImagingFactory; safe on background STA threads) */
AsBitmap *as_bitmap_load_file_sta(const wchar_t *path);
AsBitmap *as_bitmap_load_shell_sta(const wchar_t *shell_or_exe, const wchar_t *fallback_icon_file, int icon_index, int target_px);
BOOL as_bitmap_save_png_file_sta(const AsBitmap *bmp, const wchar_t *path);
/* Snapshot an HICON (e.g. a tray icon) into a premultiplied bitmap; target_px <= 0 keeps native size */
AsBitmap *as_bitmap_from_hicon(HICON icon, int target_px);
AsBitmap *as_bitmap_from_hicon_sta(HICON icon, int target_px);
AsBitmap *as_bitmap_from_hbitmap_sta(HBITMAP bitmap, int target_px);
/* Anti-aliased filled circle with an optional ring (menu colour swatches); ring.a == 0 draws none */
AsBitmap *as_bitmap_create_dot(int diameter_px, AsColor fill, AsColor ring);
void as_bitmap_destroy(AsBitmap *bmp);
SIZE as_bitmap_size(const AsBitmap *bmp);
/* Alpha-blend a bitmap at its own size onto a GDI DC */
BOOL as_bitmap_draw_gdi(HDC dc, const AsBitmap *bmp, int x, int y);

/* DirectComposition HWND target + backdrop material */
AsWindow *as_window_attach(HWND hwnd);
void as_window_destroy(AsWindow *win);
HWND as_window_hwnd(const AsWindow *win);
void as_window_place_physical(AsWindow *win, RECT physical_rc, BOOL topmost);
void as_window_move_physical(AsWindow *win, RECT physical_rc);
void as_window_set_topmost(AsWindow *win, BOOL topmost, BOOL hide_when_not_topmost);
BOOL as_window_set_acrylic(AsWindow *win, AsColor tint, BOOL dark_frame, AsCornerPreference corners);
BOOL as_window_set_backdrop(AsWindow *win, const AsBackdropSpec *spec);
/* Same accent/DWM setup for a plain HWND without a composition target */
BOOL as_hwnd_set_backdrop(HWND hwnd, const AsBackdropSpec *spec);
/* Accent policy only: no frame extension or border attribute, both of which make DWM ignore the window region */
BOOL as_hwnd_set_accent(HWND hwnd, int accent_state, AsColor gradient);
BOOL as_window_has_acrylic(const AsWindow *win);
int as_window_backdrop_state(const AsWindow *win);
void as_window_set_root_transform(AsWindow *win, float opacity, float scale, float center_x, float center_y);
BOOL as_window_commit(AsWindow *win);
int as_window_hit_test(const AsWindow *win, POINT client_pt, RECT *out_hit_rect);

/* Retained visual layer nodes */
AsVisual *as_visual_create(AsWindow *win);
void as_visual_destroy(AsWindow *win, AsVisual *visual);
void as_visual_set_transform(AsVisual *visual, float x, float y, float scale_x, float scale_y);
void as_visual_set_opacity(AsVisual *visual, float alpha);
void as_visual_set_visible(AsVisual *visual, BOOL visible);
void as_visual_set_hit_box(AsVisual *visual, int hit_tag, RECT client_hit_rc);
/* Rounded clip in the visual's own coordinate space (offset applies to the clip too) */
void as_visual_set_clip_round(AsVisual *visual, BOOL enabled, float left, float top,
    float right, float bottom, float radius);

/* Retained surface painting operations (only invoked when visual content changes) */
BOOL as_visual_measure_text(const wchar_t *text, AsTextStyle style, float max_w, float max_h, SIZE *out_px);
BOOL as_visual_measure_wrapped_text(const wchar_t *text, AsTextStyle style, float max_w, float max_h, SIZE *out_px);
BOOL as_visual_render_solid_bar(AsVisual *visual, int w, int h, AsColor fill, AsColor bottom_border);
BOOL as_visual_render_round_rect_in_canvas(AsVisual *visual, int canvas_w, int canvas_h,
    float rx, float ry, float rw, float rh, float radius,
    AsColor fill, AsColor border, float border_px);
BOOL as_visual_render_circle(AsVisual *visual, int diameter_px, AsColor fill);
/* Material plate at (x, y, w, h) on a canvas_w x canvas_h surface; the shadow is drawn in the margin */
BOOL as_visual_render_plate(AsVisual *visual, int canvas_w, int canvas_h,
    float x, float y, float w, float h, const AsPlateSpec *spec);
/* Liquid-glass pointer highlight: radial white falloff, moved only via transform/opacity */
BOOL as_visual_render_specular_spot(AsVisual *visual, int diameter_px, float intensity);
BOOL as_visual_render_bitmap(AsVisual *visual, const AsBitmap *bmp, int target_w, int target_h);
BOOL as_visual_render_text(AsVisual *visual, int w, int h, const wchar_t *text, AsTextStyle style);
/* shadow.a == 0: none; otherwise the text is first drawn 1 px lower in the shadow colour */
BOOL as_visual_render_text_ex(AsVisual *visual, int w, int h, const wchar_t *text, AsTextStyle style,
    AsColor shadow);
BOOL as_visual_render_wrapped_text(AsVisual *visual, int w, int h, const wchar_t *text, AsTextStyle style);
BOOL as_visual_render_pill_label(AsVisual *visual, const wchar_t *text, AsTextStyle style,
    int pad_x, int min_width, int height_px, float radius, float border_px,
    AsColor bg_fill, AsColor border, SIZE *out_size);
BOOL as_visual_render_menu_row(AsVisual *visual, int w, int h, BOOL hovered, BOOL checked, BOOL enabled,
    const wchar_t *text, const wchar_t *hint, AsTextStyle style, AsColor hover_bg, AsColor check_color,
    AsColor hint_color, float radius, int pad_x, int check_col_w, int icon_col_w);
BOOL as_visual_render_round_button(AsVisual *visual, int w, int h, const wchar_t *text, AsTextStyle style,
    float radius, AsColor bg_fill, AsColor border);
BOOL as_visual_render_toggle_tile(AsVisual *visual, int w, int h,
    wchar_t glyph, const wchar_t *title, const wchar_t *subtitle,
    BOOL active, BOOL hovered, BOOL dark, UINT dpi);
/* Same tile with a "›" segment of more_w px on the right (hovered separately). */
BOOL as_visual_render_toggle_tile_split(AsVisual *visual, int w, int h,
    wchar_t glyph, const wchar_t *title, const wchar_t *subtitle,
    BOOL active, BOOL hovered, int more_w, BOOL more_hovered, BOOL dark, UINT dpi);
/* Network list row; the first row_h px hold the icon and text, the rest is the expanded area. */
BOOL as_visual_render_wifi_row(AsVisual *visual, int w, int h, int row_h,
    int bars, BOOL secured, const wchar_t *ssid, const wchar_t *status,
    BOOL connected, BOOL hovered, BOOL expanded, BOOL dark, UINT dpi);
BOOL as_visual_render_text_field(AsVisual *visual, int w, int h,
    const wchar_t *text, const wchar_t *placeholder, BOOL focused, BOOL show_caret,
    wchar_t trailing_glyph, BOOL trailing_hovered, BOOL dark, UINT dpi);
BOOL as_visual_render_switch(AsVisual *visual, int w, int h, BOOL on, BOOL hovered, BOOL dark, UINT dpi);
BOOL as_visual_render_checkbox(AsVisual *visual, int w, int h, BOOL checked, const wchar_t *label,
    BOOL hovered, BOOL dark, UINT dpi);
BOOL as_visual_render_slider(AsVisual *visual, int w, int h,
    float value_0_1, BOOL enabled, BOOL dark, UINT dpi);
BOOL as_visual_render_calendar_grid(AsVisual *visual, int w, int h,
    const int days[42], const BOOL in_month[42], const BOOL is_today[42],
    BOOL dark, UINT dpi);
BOOL as_visual_render_icon_and_text(AsVisual *visual, int w, int h,
    wchar_t glyph, float glyph_px, AsColor glyph_color, int glyph_box_w,
    const wchar_t *text, AsTextStyle text_style, int text_left_x, BOOL glyph_on_right);
BOOL as_visual_render_icon_and_text_ex(AsVisual *visual, int w, int h,
    wchar_t glyph, float glyph_px, AsColor glyph_color, int glyph_box_w,
    const wchar_t *text, AsTextStyle text_style, int text_left_x, BOOL glyph_on_right, AsColor shadow);
BOOL as_visual_render_launchpad_tile(AsVisual *visual, int w, int h,
    const AsBitmap *icon, int icon_px, const wchar_t *name,
    int hl_start, int hl_len, BOOL hovered, BOOL selected,
    BOOL show_remove, BOOL remove_hovered, UINT dpi);
BOOL as_visual_render_launchpad_add_tile(AsVisual *visual, int w, int h,
    int icon_px, const wchar_t *label, BOOL hovered, UINT dpi);
BOOL as_visual_render_search_box(AsVisual *visual, int w, int h,
    const wchar_t *text, const wchar_t *ime_comp, int caret_pos,
    const wchar_t *placeholder, BOOL show_caret, BOOL clear_hovered,
    UINT dpi, int *out_caret_x);
BOOL as_visual_render_spotlight_search(AsVisual *visual, int w, int h,
    const wchar_t *text, const wchar_t *ime_comp, int sel_start, int sel_end,
    int comp_start, int comp_end, const wchar_t *placeholder,
    BOOL show_caret, BOOL clear_hovered, BOOL dark, UINT dpi, int *out_caret_x);
BOOL as_visual_render_spotlight_row(AsVisual *visual, int w, int h,
    const AsBitmap *icon, wchar_t fallback_glyph,
    const wchar_t *title, const wchar_t *subtitle,
    int hl_start, int hl_len, BOOL is_calculator, BOOL selected, BOOL dark, UINT dpi);

/* Direct2D HWND Canvas (shared D2D/DWrite/WIC framework for normal resizable windows like Settings) */
AsCanvas *as_canvas_create(HWND hwnd);
/* transparent: premultiplied target whose cleared pixels show the DWM system backdrop; text uses grayscale AA */
AsCanvas *as_canvas_create_ex(HWND hwnd, BOOL transparent);
/* WIC-backed canvas for deterministic captures of the same drawing code. */
AsCanvas *as_canvas_create_offscreen(int width_px, int height_px);
BOOL      as_canvas_save_png(AsCanvas *canvas, const wchar_t *path);
/* Copy an opaque offscreen canvas into a Win32 paint or print DC. */
BOOL      as_canvas_blit(AsCanvas *canvas, HDC destination);
/* Push an offscreen canvas of exactly the window's size to a WS_EX_LAYERED window (per-pixel alpha) */
BOOL      as_canvas_present_layered(AsCanvas *canvas, HWND hwnd);
void      as_canvas_destroy(AsCanvas *canvas);
void      as_canvas_set_dark_frame(HWND hwnd, BOOL dark_frame);
/* Mica system backdrop behind the whole window (frame extended into the client); FALSE when unsupported */
BOOL      as_canvas_set_mica(HWND hwnd, BOOL enable);
BOOL      as_canvas_resize(AsCanvas *canvas, int width_px, int height_px);
BOOL      as_canvas_begin(AsCanvas *canvas, AsColor clear_color);
/* Offset later drawing (as_canvas_begin resets it) */
void      as_canvas_set_translation(AsCanvas *canvas, float dx, float dy);
BOOL      as_canvas_end(AsCanvas *canvas);
void      as_canvas_push_clip(AsCanvas *canvas, float x, float y, float w, float h);
void      as_canvas_pop_clip(AsCanvas *canvas);
BOOL      as_canvas_push_rounded_clip(AsCanvas *canvas, float x, float y, float w, float h, float radius);
void      as_canvas_push_opacity(AsCanvas *canvas, float opacity);
void      as_canvas_pop_opacity(AsCanvas *canvas);
/* Linear gradient from (x0,y0) to (x1,y1); stops may be NULL for even spacing; up to 16 colours */
void      as_canvas_gradient_round_rect(AsCanvas *canvas, float x, float y, float w, float h, float radius,
              const AsColor *colors, const float *stops, int count, float x0, float y0, float x1, float y1);
void      as_canvas_fill_rect(AsCanvas *canvas, float x, float y, float w, float h, AsColor fill);
void      as_canvas_round_rect(AsCanvas *canvas, float x, float y, float w, float h, float radius,
              AsColor fill, AsColor border, float border_px);
void      as_canvas_fill_ellipse(AsCanvas *canvas, float cx, float cy, float rx, float ry, AsColor fill);
void      as_canvas_line(AsCanvas *canvas, float x1, float y1, float x2, float y2, AsColor color, float stroke_px);
void      as_canvas_draw_text(AsCanvas *canvas, float x, float y, float w, float h,
              const wchar_t *text, AsTextStyle style, BOOL wrap);
AsBitmap *as_bitmap_blur(const AsBitmap *src, float sigma);
void      as_canvas_draw_plate(AsCanvas *canvas, float x, float y, float w, float h, const AsPlateSpec *spec);
void      as_canvas_draw_bitmap(AsCanvas *canvas, const AsBitmap *bmp, float x, float y, float w, float h);
void      as_canvas_draw_pbgra(AsCanvas *canvas, const BYTE *pixels, UINT width, UINT height, UINT stride,
              float x, float y, float w, float h);

#ifdef __cplusplus
}
#endif

#endif
