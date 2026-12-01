#ifndef AQUASHELL_SHELL_TRAY_HOST_H
#define AQUASHELL_SHELL_TRAY_HOST_H

#include "../native/win32_common.h"
#include "../render/render.h"

/*
 * System tray (notification area) host.
 *
 * While enabled, AquaShell owns a hidden top-level window of class
 * "Shell_TrayWnd" that sits above Explorer's in Z-order, so FindWindow()
 * (used by Shell_NotifyIcon / SHAppBarMessage) resolves to us.  Every
 * notify-icon message is recorded for the menu bar and then forwarded to
 * Explorer's real tray, so Explorer stays in sync (toasts/balloons keep
 * working and nothing is lost if AquaShell exits or crashes).  AppBar and all
 * other messages are forwarded to Explorer unchanged.
 */

enum { AS_TRAY_MAX_ICONS = 64 };

typedef struct {
    DWORD serial;          /* unique, monotonically increasing per added icon */
    HWND owner;
    UINT uid;
    UINT callback_msg;
    UINT version;
    BOOL has_guid;
    GUID guid;
    HICON icon;            /* owned copy (CopyIcon) */
    UINT icon_gen;
    BOOL hidden;           /* NIS_HIDDEN */
    BOOL show_tip;         /* NIF_SHOWTIP (v4) */
    DWORD pid;
    wchar_t tip[128];
    wchar_t exe[64];
    RECT screen_rect;      /* last on-screen placement (menu bar / overflow) */
    AsBitmap *bmp;
    int bmp_px;
    UINT bmp_gen;
} AsTrayIcon;

BOOL as_tray_host_start(HINSTANCE instance, HWND notify_hwnd, UINT notify_msg);
void as_tray_host_stop(void);
BOOL as_tray_host_is_running(void);
void as_tray_host_tick(void);
void as_tray_host_keep_first(void); /* cheap Z-order guard, safe to call often */
/* Bracket AquaShell's own SHAppBarMessage calls so they reach Explorer directly */
void as_tray_host_appbar_bypass_begin(void);
void as_tray_host_appbar_bypass_end(void);
/* TRUE for ~2.5 s after AquaShell itself broadcast TaskbarCreated */
BOOL as_tray_host_own_broadcast_active(void);
void as_tray_host_ack_changed(void); /* call when handling notify_msg */
void as_tray_host_set_bar_rect(RECT physical_rc);

int  as_tray_host_visible_count(void);
const AsTrayIcon *as_tray_host_visible_icon(int index);
const AsBitmap *as_tray_host_bitmap(int index, int px);
void as_tray_host_set_icon_rect(int index, RECT screen_rc);

/* msg: WM_LBUTTONDOWN/UP, WM_RBUTTONDOWN/UP (double-click detected internally) */
void as_tray_host_mouse(int index, UINT msg, POINT screen_pt);
/* index -1 = pointer left the icons */
void as_tray_host_hover(int index, POINT screen_pt);
void as_tray_host_log_icons(const char *reason);

#endif
