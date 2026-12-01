#ifndef AQUASHELL_PANELS_SP_WIDGETS_H
#define AQUASHELL_PANELS_SP_WIDGETS_H

/* Immediate-mode Settings controls. Every frame runs the page code once per pass (measure, paint, click,
   drag, release, key); widgets get sequential ids, so a page must emit the same widgets in every pass. */

#include "sp_internal.h"

static inline float S(const SpState *st, float v) { return v * (float)st->dpi / 96.0f; }
static inline AsColor rgb(uint32_t hex) { return as_rgba((uint8_t)(hex >> 16), (uint8_t)(hex >> 8), (uint8_t)hex, 255); }
static inline BOOL painting(const SpState *st) { return st->mode == UI_PAINT && st->canvas != NULL; }
static inline BOOL pt_in(POINT p, float x, float y, float w, float h)
{
    return (float)p.x >= x && (float)p.x < x + w && (float)p.y >= y && (float)p.y < y + h;
}
#define SP_NONE as_rgba(0, 0, 0, 0)

enum { SP_SLIDE_NONE = 0, SP_SLIDE_LIVE = 1, SP_SLIDE_COMMIT = 2 };
enum { SP_SWATCH_NONE = -1, SP_SWATCH_AUTO = -2, SP_SWATCH_ACCENT = -3, SP_SWATCH_CUSTOM = -4 };
enum { SP_SW_AUTO = 1u, SP_SW_ACCENT = 2u, SP_SW_CUSTOM = 4u };
enum { SP_INFO = 0, SP_INFO_WARN = 1, SP_INFO_ERROR = 2 };

typedef void (*SpFormatFn)(double value, wchar_t *out, size_t cap);
typedef void (*SpCardPaintFn)(SpState *st, int index, float x, float y, float w, float h, void *ctx);

typedef struct {
    const AsBitmap *icon;
    wchar_t glyph;
    AsColor tile;       /* glyph tile colour; a == 0 uses the neutral button colour */
    const wchar_t *title;
    const wchar_t *sub;
    AsColor sub_color;  /* a == 0 uses the secondary text colour */
    BOOL locked;
    BOOL warn;
    BOOL visibility_switch, visible, switch_enabled;
} SpListRowSpec;

typedef struct {
    int key;
    int count;
    int split;          /* first row of the second zone; == count for a single zone */
    const wchar_t *split_label;
    float top;
    float row_h;
    float section_h;
    int selected;
    BOOL selected_locked;
    /* results */
    int move_from, move_to;
    int remove, activate, switched;
    BOOL add, minus, extra, hide_footer;
    /* dragged row, painted last so it floats above the others */
    BOOL drag_valid;
    const AsBitmap *drag_icon;
    wchar_t drag_glyph;
    AsColor drag_tile;
    BOOL drag_warn, drag_locked;
    wchar_t drag_title[96];
    wchar_t drag_sub[160];
} SpList;

typedef struct {
    int key;
    float t;
    float y0;
    float saved_clip_bottom;
    BOOL clipped;
} SpReveal;

/* colour & text */
AsColor sp_alpha(AsColor c, float k);
AsColor sp_mix(AsColor a, AsColor b, float t);
AsColor sp_swatch_color(int index, BOOL dark);
AsTextStyle sp_style(const SpState *st, float size, int weight, AsColor color, AsTextAlign align);
float text_width(const SpState *st, const wchar_t *text, AsTextStyle style);
float wrapped_height(const SpState *st, const wchar_t *text, AsTextStyle style, float max_w);
void draw_text(SpState *st, float x, float y, float w, float h, const wchar_t *text, AsTextStyle style);
void draw_glyph(SpState *st, float x, float y, float w, float h, wchar_t glyph, float size, AsColor color);
void sp_draw_shadow(SpState *st, float x, float y, float w, float h, float radius, float spread);

/* interaction core */
BOOL ui_item(SpState *st, float x, float y, float w, float h, BOOL *hover);
void ui_focus_shape(SpState *st, float x, float y, float w, float h, float radius);
float ui_hover_t(SpState *st, int id, BOOL hover);
void sp_mark(SpState *st, const wchar_t *label, int id, float x, float y, float w, float h);
const SpMark *sp_find_mark(const SpState *st, const wchar_t *label);

/* layout */
void ui_title(SpState *st, const wchar_t *title);
void ui_caption(SpState *st, const wchar_t *text);
void ui_group_begin(SpState *st);
void ui_group_end(SpState *st);
float ui_row(SpState *st, float h);
void ui_label(SpState *st, float top, float h, const wchar_t *label, const wchar_t *sub, AsColor sub_color, float right_w);
float row_h(const SpState *st, const wchar_t *sub);
BOOL ui_reveal_begin(SpState *st, int key, BOOL shown, SpReveal *r);
void ui_reveal_end(SpState *st, SpReveal *r);

/* controls */
BOOL ui_toggle(SpState *st, const wchar_t *label, const wchar_t *sub, BOOL *value);
BOOL ui_segmented(SpState *st, const wchar_t *label, const wchar_t *sub, const wchar_t *const *opts, int n, int *cur);
int  ui_stepper(SpState *st, const wchar_t *label, const wchar_t *sub, const wchar_t *value_text, BOOL can_dec, BOOL can_inc);
void ui_value(SpState *st, const wchar_t *label, const wchar_t *sub, const wchar_t *value);
void ui_info(SpState *st, const wchar_t *text, AsColor color);
int  ui_buttons(SpState *st, const wchar_t *const *labels, int n, unsigned danger_mask, unsigned disabled_mask);
int  ui_list_row(SpState *st, wchar_t glyph, const wchar_t *title, const wchar_t *sub, AsColor sub_color,
         const wchar_t *const *btns, int n, unsigned disabled_mask);
int  ui_tray_row(SpState *st, wchar_t glyph, const wchar_t *title, AsColor title_color,
         const wchar_t *sub, AsColor sub_color, const wchar_t *const *btns, int n, unsigned disabled_mask);
/* Returns SP_SLIDE_LIVE while dragging and SP_SLIDE_COMMIT on release / keyboard step */
int  ui_slider(SpState *st, const wchar_t *label, const wchar_t *sub, double *value, double min, double max, double step,
         SpFormatFn fmt, wchar_t lo_glyph, wchar_t hi_glyph);
/* selected: 0..7 palette index or SP_SWATCH_*. Returns the new selection (SP_SWATCH_NONE when unchanged);
   custom colours arrive through *io_custom, *out_final is TRUE when the choice should be saved. */
int  ui_swatches(SpState *st, const wchar_t *label, const wchar_t *sub, int key, int selected, AsColor *io_custom,
         unsigned flags, BOOL *out_final);
int  ui_material_cards(SpState *st, const wchar_t *const *labels, int n, int selected, SpCardPaintFn paint, void *ctx);
/* Horizontally scrolling cards; returns the clicked index, n for the add card, -1 otherwise */
int  ui_preset_cards(SpState *st, int key, const wchar_t *const *names, int n, int selected, SpCardPaintFn paint, void *ctx,
         const wchar_t *add_label);
BOOL ui_popup(SpState *st, const wchar_t *label, const wchar_t *sub, const wchar_t *const *items, int n, int *cur);
BOOL ui_infobar(SpState *st, int kind, const wchar_t *text, const wchar_t *link);

/* icon list with drag reorder, hover remove and +/- footer */
void ui_list_begin(SpState *st, SpList *l, int key, int count, int split, const wchar_t *split_label);
void ui_list_row_ex(SpState *st, SpList *l, int index, const SpListRowSpec *row);
BOOL ui_list_end(SpState *st, SpList *l, const wchar_t *extra_label, BOOL can_add);

/* popup menu overlay used by ui_popup */
void sp_dropdown_paint(SpState *st);
BOOL sp_dropdown_mouse_down(SpState *st, POINT pt);
void sp_dropdown_mouse_move(SpState *st, POINT pt);
BOOL sp_dropdown_key(SpState *st, UINT vk);

/* horizontal scroll for preset rows; returns TRUE when a row under pt consumed the wheel */
BOOL sp_hscroll_wheel(SpState *st, POINT pt, float delta_px);

#endif
