#ifndef AQUASHELL_SHELL_TASKBAND_RELAY_H
#define AQUASHELL_SHELL_TASKBAND_RELAY_H

#include "../native/win32_common.h"

/*
 * ITaskbarList relay.
 *
 * shell32 implements ITaskbarList* by finding the first "Shell_TrayWnd" and
 * sending WM_USER+n messages to the window stored in its "TaskbandHWND"
 * property.  While AquaShell owns the first Shell_TrayWnd that property must
 * exist, otherwise every app's taskbar progress / overlay / thumbnail-button
 * call is silently lost.  The relay records the overlay messages (new-message
 * badges) and forwards everything to Explorer's real taskband unchanged.
 */

typedef void (*AsTaskbandOverlayFn)(HWND app_window, BOOL icon_present);
typedef void (*AsTaskbandOverlayDescFn)(HWND app_window, const wchar_t *description);

void as_taskband_relay_set_handlers(AsTaskbandOverlayFn on_overlay, AsTaskbandOverlayDescFn on_desc);
/* Creates the relay and sets TaskbandHWND on our Shell_TrayWnd */
BOOL as_taskband_relay_start(HINSTANCE instance, HWND our_tray, HWND explorer_tray);
/* Explorer restarted / its tray window changed */
void as_taskband_relay_set_explorer_tray(HWND explorer_tray);
void as_taskband_relay_stop(HWND our_tray);
HWND as_taskband_relay_hwnd(void);

#endif
