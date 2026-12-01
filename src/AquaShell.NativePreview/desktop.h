#ifndef AQUASHELL_NATIVE_DESKTOP_H
#define AQUASHELL_NATIVE_DESKTOP_H

#include <windows.h>

BOOL desktop_start(void);
BOOL desktop_restore(void);
BOOL desktop_taskbar_is_hidden(void);
RECT desktop_reserve(HWND window, UINT notification, UINT edge, RECT rect, int thickness);
void desktop_unreserve_bars(void);
void desktop_remove_bars(void);
BOOL desktop_is_fullscreen(HMONITOR target_monitor);

#endif
