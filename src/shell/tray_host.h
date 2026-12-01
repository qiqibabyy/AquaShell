#ifndef AQUASHELL_SHELL_TRAY_HOST_H
#define AQUASHELL_SHELL_TRAY_HOST_H

#include "../native/win32_common.h"
#include "../render/render.h"
#include "tray_layout.h"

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

typedef enum {
    AS_TRAY_ZONE_BAR = 0,
    AS_TRAY_ZONE_HIDDEN = 1
} AsTrayZone;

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
    wchar_t exe_path[AS_PATH_CAP];
    wchar_t key[160];      /* stable tray key: lower(exe)|g:{GUID} or |u:uid */
    wchar_t aumid[160];    /* owner window / packaged-process AUMID, may be empty */
    UINT32 icon_hash;      /* content hash of the current icon (attention blink detection) */
    BOOL icon_blank;
    HICON steady_icon;      /* Owned copy of the normal frame selected by the detector */
    UINT32 steady_hash;
    UINT steady_gen;
    RECT screen_rect;      /* last on-screen placement (menu bar / overflow) */
    AsBitmap *bmp;
    int bmp_px;
    UINT bmp_gen;
    HICON bmp_icon;         /* Cache identity only. Owned by this entry or the shared blank icon. */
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
void as_tray_host_set_attention_style(AsTrayAttentionStyle style);
void as_tray_host_refresh_attention(void);
BOOL as_tray_host_has_attention(const AsTrayIcon *icon);
HICON as_tray_host_display_icon(const AsTrayIcon *icon);

/* Apply persisted left-to-right layout and rebuild bar/hidden index tables */
void as_tray_host_apply_layout(const AsTrayLayoutItem *layout, int count,
    const char *new_icon_placement);

int  as_tray_host_visible_count(void); /* bar + hidden */
int  as_tray_host_bar_count(void);
int  as_tray_host_hidden_count(void);
int  as_tray_host_zone_count(AsTrayZone zone);
const AsTrayIcon *as_tray_host_zone_icon(AsTrayZone zone, int index);
const wchar_t    *as_tray_host_key(AsTrayZone zone, int index);
const AsBitmap   *as_tray_host_zone_bitmap(AsTrayZone zone, int index, int px);
void as_tray_host_zone_set_rect(AsTrayZone zone, int index, RECT screen_rc);

/* msg: WM_LBUTTONDOWN/UP, WM_RBUTTONDOWN/UP (delayed-down click synthesis on LBUTTON) */
void as_tray_host_zone_mouse(AsTrayZone zone, int index, UINT msg, POINT screen_pt);
void as_tray_host_zone_mouse_ex(AsTrayZone zone, int index, UINT msg, POINT screen_pt, BOOL alt_down);
/* index -1 = pointer left the icons */
void as_tray_host_zone_hover(AsTrayZone zone, int index, POINT screen_pt);
/* End active hover tooltip / NIN_POPUPOPEN and suppress pending delayed click (call on drag start) */
void as_tray_host_cancel_hover(void);
void as_tray_host_cancel_pending_click(void);

/* Lookup running icon by stable key (for drag preview & mid-drag NIM_DELETE detection) */
BOOL as_tray_host_find_by_key(const wchar_t *key, AsTrayZone *out_zone, int *out_index);
const AsTrayIcon *as_tray_host_icon_by_key(const wchar_t *key);
const AsBitmap   *as_tray_host_bitmap_by_key(const wchar_t *key, int px);

/* Snapshot of currently visible-eligible icons for layout merge & runtime status */
int  as_tray_host_collect_running(AsTrayRunningInfo *out, int cap);
void as_tray_host_format_running_keys(wchar_t *out, size_t cap);

void as_tray_host_log_icons(const char *reason);
BOOL as_tray_host_update_selftest(void);

#endif
