#ifndef AQUASHELL_UI_TRAY_OVERFLOW_H
#define AQUASHELL_UI_TRAY_OVERFLOW_H

#include "../native/win32_common.h"
#include "../shell/tray_host.h"
#include "tray_drag.h"

typedef struct {
    void (*get_bar_geom)(AsTrayDragGeom *out_geom, void *ctx);
    void (*on_drag_update)(const AsTrayDragState *state, void *ctx);
    void (*on_drag_finish)(const AsTrayDragResult *result, void *ctx);
    void (*on_alt_rclick)(AsTrayZone zone, int index, POINT screen_pt, void *ctx);
    void *ctx;
} AsTrayOverflowCallbacks;

void as_tray_ui_set_theme(BOOL dark, UINT dpi);
void as_tray_overflow_set_callbacks(const AsTrayOverflowCallbacks *cbs);

/* Lightweight tooltip below a tray icon (GDI, no activation) */
void as_tray_tip_show(const wchar_t *text, RECT anchor_screen);
void as_tray_tip_hide(void);

/* Floating drag hint pill ("隐藏到折叠区" / "隐藏"), non-activating & click-through */
void as_tray_drag_pill_show(const wchar_t *text, POINT anchor_screen, BOOL emphasize_hide);
void as_tray_drag_pill_hide(void);

/* Chevron popover holding width-squeezed bar icons + manually hidden tray icons */
void as_tray_overflow_toggle(HINSTANCE instance, RECT anchor_screen, int squeezed_count);
void as_tray_overflow_open_for_drag(HINSTANCE instance, RECT anchor_screen, int squeezed_count);
void as_tray_overflow_refresh(int squeezed_count);
void as_tray_overflow_close(void);
BOOL as_tray_overflow_is_open(void);
BOOL as_tray_overflow_is_dragging(void);
const wchar_t *as_tray_overflow_drag_key(void);
void as_tray_overflow_cancel_drag(void);

/* Drag-target hooks when dragging from the menu bar into the popover */
BOOL as_tray_overflow_get_geom(RECT *out_rect, RECT *out_cells, int max_cells,
    int *out_cell_count, int *out_cols);
void as_tray_overflow_drag_over(POINT screen_pt, const wchar_t *drag_key, int insert_idx);
void as_tray_overflow_drag_leave(void);
void as_tray_overflow_end_drag_host(BOOL close_if_opened_for_drag);

#endif
