#ifndef AQUASHELL_PANELS_NOTES_QUICK_H
#define AQUASHELL_PANELS_NOTES_QUICK_H

#include "../native/win32_common.h"

BOOL as_notes_quick_open(HINSTANCE instance, BOOL dark);
void as_notes_quick_set_theme(BOOL dark);
BOOL as_notes_quick_flush(void);
void as_notes_quick_shutdown(void);
BOOL as_notes_quick_selftest(HINSTANCE instance, BOOL dark, const wchar_t *text);

#endif
