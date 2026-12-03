#ifndef AQUASHELL_PANELS_NOTES_PANEL_H
#define AQUASHELL_PANELS_NOTES_PANEL_H

#include "../native/win32_common.h"

#define AS_NOTES_OPEN_COPYDATA 0x41534E54u

BOOL as_notes_panel_open(HINSTANCE instance, BOOL dark, const char *selected_id);
HWND as_notes_panel_window(void);
BOOL as_notes_capture_text(const wchar_t *text);
void as_notes_panel_restore(HINSTANCE instance, BOOL dark);
void as_notes_panel_set_theme(BOOL dark);
BOOL as_notes_panel_flush(void);
BOOL as_notes_panel_route_tab(const MSG *message);
void as_notes_panel_shutdown(void);
BOOL as_notes_panel_selftest(HINSTANCE instance, BOOL dark);

#endif
