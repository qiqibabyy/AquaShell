#ifndef AQUASHELL_SHELL_MENUBAR_OVERLAP_H
#define AQUASHELL_SHELL_MENUBAR_OVERLAP_H

#include "../native/win32_common.h"

/* Lowest visible application overlapping the bar, or a screen capture surface. */
HWND as_menubar_overlap_target(RECT bar, RECT monitor);

#endif
