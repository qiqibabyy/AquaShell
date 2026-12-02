#ifndef AQUASHELL_PANELS_NOTES_CHROME_H
#define AQUASHELL_PANELS_NOTES_CHROME_H

/* macOS-style window chrome shared by the Notes window, desktop stickies and the quick note:
   theme colours, traffic lights, text/icon helpers and the caption-less resizable frame. */

#include "../render/render.h"

#define NC_FONT L"Microsoft YaHei UI"
#define NC_ICON_FONT L"Segoe Fluent Icons"

typedef struct {
    AsColor sidebar;      /* opaque sidebar when Mica is unavailable */
    AsColor sidebar_tint; /* wash over Mica */
    AsColor side_select;  /* selected sidebar row */
    AsColor list;         /* note list column */
    AsColor separator;
    AsColor text, sub, faint;
    AsColor accent;       /* Notes yellow for icons */
    AsColor select;       /* selected note row, active window */
    AsColor select_idle;  /* selected note row, inactive window */
    AsColor select_text;
    AsColor hover, press; /* translucent overlays */
    AsColor field;        /* opaque search field over `list` */
    AsColor warn;
    BOOL dark, high_contrast;
} NcTheme;

BOOL nc_high_contrast(void);
void nc_theme(BOOL dark, NcTheme *out);

AsColor nc_alpha(AsColor c, float k);
AsColor nc_mix(AsColor a, AsColor b, float t);
/* Composite a translucent colour over an opaque one */
AsColor nc_over(AsColor top, AsColor bottom);
COLORREF nc_ref(AsColor c);
/* Black or white, whichever reads better on `bg` */
AsColor nc_ink_on(AsColor bg);

AsTextStyle nc_text(float size_px, int weight, AsColor color, AsTextAlign align);
void nc_label(AsCanvas *c, float x, float y, float w, float h, const wchar_t *text, AsTextStyle style);
void nc_glyph(AsCanvas *c, float x, float y, float w, float h, wchar_t glyph, float size_px, AsColor color);
float nc_text_width(const wchar_t *text, AsTextStyle style);

/* Traffic lights. x: left edge of the close light, cy: centre line, s: physical px per dp. */
enum { NC_LIGHT_CLOSE = 0, NC_LIGHT_MIN = 1, NC_LIGHT_ZOOM = 2 };
int  nc_traffic_hit(float x, float cy, float s, POINT pt);
void nc_traffic_bounds(float x, float cy, float s, RECT *out);
void nc_traffic_paint(AsCanvas *c, float x, float cy, float s, BOOL active, BOOL hover, int pressed, BOOL dark);

/* Stickies close box: a small rounded square, with a cross while hovered */
void nc_close_box(AsCanvas *c, float x, float y, float size, float s, AsColor line, BOOL hover);

/* Caption-less resizable frame (same scheme as Settings): side and bottom borders stay non-client */
int nc_frame(UINT dpi);
LRESULT nc_calc_size(HWND hwnd, WPARAM wp, LPARAM lp, UINT dpi);
/* DefWindowProc codes pass through; inside the client, a top band of top_band px resizes. */
LRESULT nc_hit_frame(HWND hwnd, LPARAM lp, int top_band, POINT *out_client);
/* corner: DWMWCP_* value; border.a == 0 keeps the system border colour */
void nc_set_frame(HWND hwnd, BOOL dark, int corner, AsColor border);
/* Mica behind the leftmost glass_px client pixels; FALSE when unavailable */
BOOL nc_set_mica(HWND hwnd, BOOL enable, int glass_px);

#endif
