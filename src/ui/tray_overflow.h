#ifndef AQUASHELL_UI_TRAY_OVERFLOW_H
#define AQUASHELL_UI_TRAY_OVERFLOW_H

#include "../native/win32_common.h"

void as_tray_ui_set_theme(BOOL dark, UINT dpi);

/* Lightweight tooltip below a tray icon (GDI, no activation) */
void as_tray_tip_show(const wchar_t *text, RECT anchor_screen);
void as_tray_tip_hide(void);

/* Chevron popover holding width-squeezed bar icons + manually hidden tray icons */
void as_tray_overflow_toggle(HINSTANCE instance, RECT anchor_screen, int squeezed_count);
void as_tray_overflow_refresh(int squeezed_count);
void as_tray_overflow_close(void);
BOOL as_tray_overflow_is_open(void);

#endif
