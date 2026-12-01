#ifndef AQUASHELL_SHELL_FULLSCREEN_H
#define AQUASHELL_SHELL_FULLSCREEN_H

#include "../native/win32_common.h"

BOOL as_fullscreen_rect_covers_monitor(RECT window_rc, RECT monitor_rc);
BOOL as_fullscreen_classify_window(BOOL is_zoomed, DWORD style, DWORD ex_style,
    BOOL covers_monitor, BOOL is_quns_fullscreen, DWORD cloaked);
BOOL as_fullscreen_is_window_fullscreen(HWND window, HMONITOR target_monitor, BOOL check_quns);
BOOL as_fullscreen_detect_foreground(HMONITOR target_monitor);

#endif
