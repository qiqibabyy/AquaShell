#ifndef AQUASHELL_UI_TRAY_OVERFLOW_H
#define AQUASHELL_UI_TRAY_OVERFLOW_H

#include "../native/win32_common.h"

void as_tray_ui_set_theme(BOOL dark, UINT dpi);

/* Lightweight tooltip below a tray icon (GDI, no activation) */
void as_tray_tip_show(const wchar_t *text, RECT anchor_screen);
void as_tray_tip_hide(void);

/* Chevron popover holding the tray icons that did not fit in the menu bar */
void as_tray_overflow_toggle(HINSTANCE instance, RECT anchor_screen, int first_index);
void as_tray_overflow_refresh(int first_index);
void as_tray_overflow_close(void);
BOOL as_tray_overflow_is_open(void);

#endif
