#ifndef AQUASHELL_SHELL_APPBAR_H
#define AQUASHELL_SHELL_APPBAR_H

#include "../native/win32_common.h"
#include <shellapi.h>

RECT as_appbar_reserve(HWND window, UINT notification_msg, UINT edge, RECT monitor_rc, int thickness, BOOL *out_ok);
void as_appbar_notify_activate(HWND window);
void as_appbar_notify_pos_changed(HWND window);
void as_appbar_remove_window(HWND window);
void as_appbar_remove_all(void);
BOOL as_appbar_is_registered(HWND window);

#endif
