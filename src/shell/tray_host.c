#include "tray_host.h"
#include "monitors.h"
#include "taskband_relay.h"
#include "tray_import.h"
#include "../apps/attention.h"
#include "../apps/shortcut_reader.h"
#include "../apps/window_scan.h"
#include "../core/log.h"
#include "../ui/tray_drag.h"
#include "../ui/tray_overflow.h"
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

/* ---- Wire formats (Explorer <-> shell32 private protocol, 32-bit handles) ---- */

enum {
    k_tray_signature = 0x34753423,
    k_copydata_appbar = 0,
    k_copydata_notify = 1,
    k_copydata_icon_identifier = 3,
    k_timer_hover = 1,
    k_timer_log = 2,
    k_timer_rebroadcast = 3,
    k_timer_tray_popup = 4,
    k_hover_delay_ms = 450,
    k_tray_popup_timeout_ms = 1500,
    k_forward_timeout_ms = 1500
};

typedef struct {
    DWORD cbSize;
    DWORD hWnd;
    UINT uID;
    UINT uFlags;
    UINT uCallbackMessage;
    DWORD hIcon;
    WCHAR szTip[128];
    DWORD dwState;
    DWORD dwStateMask;
    WCHAR szInfo[256];
    UINT uVersion;          /* union { uTimeout; uVersion; } */
    WCHAR szInfoTitle[64];
    DWORD dwInfoFlags;
    GUID guidItem;
    DWORD hBalloonIcon;
} AsNotifyIconData32;

typedef struct {
    DWORD dwSignature;
    DWORD dwMessage;
    AsNotifyIconData32 nid;
} AsShellTrayData;

typedef struct {
    DWORD dwMagic;
    DWORD dwMessage;   /* 1 = top-left, 2 = bottom-right */
    DWORD cbSize;
    DWORD dwPadding;
    DWORD hWnd;
    UINT uID;
    GUID guidItem;
} AsNotifyIconIdentifier32;

#define AS_NID_GUID_END ((size_t)(offsetof(AsNotifyIconData32, guidItem) + sizeof(GUID)))

#ifndef NIN_SELECT
#define NIN_SELECT (WM_USER + 0)
#endif
#ifndef NIN_POPUPOPEN
#define NIN_POPUPOPEN (WM_USER + 6)
#endif
#ifndef NIN_POPUPCLOSE
#define NIN_POPUPCLOSE (WM_USER + 7)
#endif
#ifndef NIF_SHOWTIP
#define NIF_SHOWTIP 0x00000080
#endif

static const GUID k_guid_null = { 0, 0, 0, { 0, 0, 0, 0, 0, 0, 0, 0 } };
static const wchar_t k_tray_class[] = L"Shell_TrayWnd";
static const wchar_t k_notify_class[] = L"TrayNotifyWnd";

static HINSTANCE g_inst;
static HWND g_tray;
static HWND g_tray_notify;
static HWND g_notify_hwnd;
static UINT g_notify_msg;
static UINT g_wm_taskbar_created;
static ULONGLONG g_ignore_tbc_until;
static BOOL g_change_posted;
static RECT g_bar_rect;
static HWND g_last_explorer_tray;
static HWINEVENTHOOK g_show_hook;
static DWORD g_reassert_count;
static int g_startup_rounds;   /* extra TaskbarCreated rounds still to send */
static int g_bypass_depth;     /* >0 while AquaShell's own SHAppBarMessage must reach Explorer */
static volatile LONG g_import_busy;
static DWORD g_import_gen = 1; /* bumped on stop so a late scan result is dropped */
static const UINT k_msg_import_done = WM_APP + 0x51;

static AsTrayIcon g_icons[AS_TRAY_MAX_ICONS];
static int g_icon_count;
static DWORD g_next_serial = 1;

/* Ordered index tables into g_icons[] (visual left-to-right order) */
static int g_order_bar[AS_TRAY_MAX_ICONS];
static int g_order_bar_count;
static int g_order_hidden[AS_TRAY_MAX_ICONS];
static int g_order_hidden_count;

/* Cached layout so internal add/modify/delete immediately keeps order tables valid */
static AsTrayLayoutItem g_layout_cache[AS_MAX_TRAY_LAYOUT];
static int g_layout_cache_count;
static char g_new_placement_cache[16] = "visibleLeft";

/* hover / click state */
static DWORD g_hover_serial;
static BOOL g_hover_popup_sent;
static BOOL g_hover_tip_shown;
static POINT g_hover_last_pt = { -100000, -100000 };
static AsTrayClickSynth g_click_synth;
static AsTrayAttentionStyle g_attention_style;
static HWINEVENTHOOK g_tray_popup_hook;
static const wchar_t *g_tray_popup_class;
static RECT g_tray_popup_work;
static LONG g_tray_popup_anchor_y;

/* ---------------------------------------------------------------------- */

static HANDLE handle_from32(DWORD v)
{
    return (HANDLE)(LONG_PTR)(LONG)v;
}

static void to_utf8(const wchar_t *src, char *out, int cap)
{
    if (!out || cap <= 0) return;
    out[0] = 0;
    if (!src) return;
    int n = WideCharToMultiByte(CP_UTF8, 0, src, -1, out, cap, NULL, NULL);
    if (n <= 0) out[0] = 0;
    out[cap - 1] = 0;
    for (char *p = out; *p; p++) {
        if (*p == '\r' || *p == '\n') *p = ' ';
    }
}

static void exe_path_for_pid(DWORD pid, wchar_t *out, int cap)
{
    if (!out || cap <= 0) return;
    out[0] = 0;
    HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!proc) return;
    DWORD len = (DWORD)cap;
    if (!QueryFullProcessImageNameW(proc, 0, out, &len)) {
        out[0] = 0;
    }
    CloseHandle(proc);
}

static HWND find_explorer_tray(void)
{
    DWORD self = GetCurrentProcessId();
    HWND h = NULL;
    while ((h = FindWindowExW(NULL, h, k_tray_class, NULL)) != NULL) {
        DWORD pid = 0;
        GetWindowThreadProcessId(h, &pid);
        if (pid != self && !GetPropW(h, L"AquaShell.TrayHost")) return h;
    }
    return NULL;
}

static void post_changed(void)
{
    if (g_change_posted || !g_notify_hwnd || !g_notify_msg) return;
    g_change_posted = PostMessageW(g_notify_hwnd, g_notify_msg, 0, 0);
}

static BOOL is_visible_entry(const AsTrayIcon *e)
{
    if (!e || ((e->hidden || !e->icon) &&
        !(e->steady_icon && as_attention_tray_flashing(e->serial, NULL)))) return FALSE;
    /* Explorer's own legacy icons with no callback (e.g. the duplicate
       speaker icon) cannot be interacted with; the menu bar has its own. */
    if (e->callback_msg == 0 && !_wcsicmp(as_tray_exe_basename(e->exe_path), L"explorer.exe")) return FALSE;
    return TRUE;
}

static void rebuild_order_tables(void)
{
    int vis_raw[AS_TRAY_MAX_ICONS];
    const wchar_t *vis_keys[AS_TRAY_MAX_ICONS];
    int vis_n = 0;

    for (int i = 0; i < g_icon_count && vis_n < AS_TRAY_MAX_ICONS; i++) {
        if (!is_visible_entry(&g_icons[i])) continue;
        vis_raw[vis_n] = i;
        vis_keys[vis_n] = g_icons[i].key;
        vis_n++;
    }

    int bar_rel[AS_TRAY_MAX_ICONS];
    int hid_rel[AS_TRAY_MAX_ICONS];
    int bar_n = 0;
    int hid_n = 0;
    as_tray_layout_order_zones(g_layout_cache, g_layout_cache_count, g_new_placement_cache,
        vis_keys, vis_n, bar_rel, &bar_n, hid_rel, &hid_n);

    g_order_bar_count = 0;
    for (int i = 0; i < bar_n && i < AS_TRAY_MAX_ICONS; i++) {
        g_order_bar[g_order_bar_count++] = vis_raw[bar_rel[i]];
    }
    g_order_hidden_count = 0;
    for (int i = 0; i < hid_n && i < AS_TRAY_MAX_ICONS; i++) {
        g_order_hidden[g_order_hidden_count++] = vis_raw[hid_rel[i]];
    }
}

static AsTrayIcon *zone_entry(AsTrayZone zone, int index)
{
    if (!g_tray || index < 0) return NULL;
    int raw = -1;
    if (zone == AS_TRAY_ZONE_BAR) {
        if (index >= g_order_bar_count) return NULL;
        raw = g_order_bar[index];
    } else {
        if (index >= g_order_hidden_count) return NULL;
        raw = g_order_hidden[index];
    }
    if (raw < 0 || raw >= g_icon_count) return NULL;
    return &g_icons[raw];
}

static AsTrayIcon *entry_by_serial(DWORD serial)
{
    if (!serial) return NULL;
    for (int i = 0; i < g_icon_count; i++) {
        if (g_icons[i].serial == serial) return &g_icons[i];
    }
    return NULL;
}

static void free_entry(AsTrayIcon *e)
{
    if (e->icon) { DestroyIcon(e->icon); e->icon = NULL; }
    if (e->steady_icon) { DestroyIcon(e->steady_icon); e->steady_icon = NULL; }
    if (e->bmp) { as_bitmap_destroy(e->bmp); e->bmp = NULL; }
}

static void remove_at(int i)
{
    if (i < 0 || i >= g_icon_count) return;
    as_attention_on_tray_removed(g_icons[i].serial);
    as_tray_click_clear_serial(&g_click_synth, g_icons[i].serial);
    if (g_icons[i].serial == g_hover_serial) {
        g_hover_serial = 0;
        g_hover_popup_sent = FALSE;
        if (g_hover_tip_shown) { as_tray_tip_hide(); g_hover_tip_shown = FALSE; }
    }
    free_entry(&g_icons[i]);
    if (i + 1 < g_icon_count) {
        memmove(&g_icons[i], &g_icons[i + 1], (size_t)(g_icon_count - i - 1) * sizeof(AsTrayIcon));
    }
    g_icon_count--;
    memset(&g_icons[g_icon_count], 0, sizeof(AsTrayIcon));
}

static int find_entry(HWND owner, UINT uid, BOOL use_guid, const GUID *guid)
{
    for (int i = 0; i < g_icon_count; i++) {
        const AsTrayIcon *e = &g_icons[i];
        if (use_guid) {
            if (e->has_guid && IsEqualGUID(&e->guid, guid)) return i;
        } else if (!e->has_guid && e->owner == owner && e->uid == uid) {
            return i;
        }
    }
    return -1;
}

/* ---------------------------------------------------------------------- */
/* Forwarding to Explorer                                                  */

static LRESULT forward_to_explorer(UINT msg, WPARAM wp, LPARAM lp)
{
    HWND explorer = find_explorer_tray();
    if (!explorer) return 0;
    if (msg != WM_COPYDATA && !InSendMessage()) {
        PostMessageW(explorer, msg, wp, lp);
        return 0;
    }
    DWORD_PTR result = 0;
    if (!SendMessageTimeoutW(explorer, msg, wp, lp, SMTO_ABORTIFHUNG | SMTO_NORMAL,
            k_forward_timeout_ms, &result)) {
        return 0;
    }
    return (LRESULT)result;
}

static void broadcast_taskbar_created(void)
{
    if (!g_wm_taskbar_created) return;
    g_ignore_tbc_until = GetTickCount64() + 2500;
    SendNotifyMessageW(HWND_BROADCAST, g_wm_taskbar_created, 0, 0);
}

static void ensure_first_in_zorder(void)
{
    if (!g_tray || g_bypass_depth > 0) return;
    if (FindWindowW(k_tray_class, NULL) != g_tray) {
        SetWindowPos(g_tray, HWND_TOPMOST, 0, 0, 0, 0,
            SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
        g_reassert_count++;
    }
}

/* Explorer re-raises its (auto-hidden) taskbar whenever it is shown or
   repositioned; take the first Shell_TrayWnd slot back immediately. */
static void CALLBACK on_tray_event(HWINEVENTHOOK hook, DWORD event, HWND hwnd,
    LONG object, LONG child, DWORD thread, DWORD time)
{
    (void)hook; (void)event; (void)child; (void)thread; (void)time;
    if (!g_tray || !hwnd || object != OBJID_WINDOW) return;
    if (hwnd == g_tray) return;
    wchar_t cls[32];
    if (!GetClassNameW(hwnd, cls, ARRAYSIZE(cls)) || wcscmp(cls, k_tray_class) != 0) return;
    ensure_first_in_zorder();
}

static void install_explorer_hook(HWND explorer_tray)
{
    if (g_show_hook) { UnhookWinEvent(g_show_hook); g_show_hook = NULL; }
    DWORD pid = 0;
    if (!explorer_tray || !GetWindowThreadProcessId(explorer_tray, &pid) || !pid) return;
    /* Show / hide / reorder from Explorer's process only (no global event storm) */
    g_show_hook = SetWinEventHook(EVENT_OBJECT_SHOW, EVENT_OBJECT_REORDER, NULL, on_tray_event,
        pid, 0, WINEVENT_OUTOFCONTEXT);
}

/*
 * AquaShell's own appbar calls (ABM_NEW/QUERYPOS/SETPOS/REMOVE for the menu
 * bar and Dock) must go straight to Explorer.  When shell32 sees that the
 * Shell_TrayWnd it found lives in the calling process it passes the
 * QUERYPOS/SETPOS rectangle as an in-process pointer instead of a shared
 * memory handle, which is meaningless once forwarded to Explorer, so the
 * reservation silently never happened.  While bypassing, our window drops to
 * the bottom of the Z-order so FindWindow("Shell_TrayWnd") returns Explorer's.
 */
void as_tray_host_appbar_bypass_begin(void)
{
    if (!g_tray) return;
    if (g_bypass_depth++ == 0) {
        SetWindowPos(g_tray, HWND_BOTTOM, 0, 0, 0, 0,
            SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
    }
}

void as_tray_host_appbar_bypass_end(void)
{
    if (g_bypass_depth <= 0) { g_bypass_depth = 0; return; }
    if (--g_bypass_depth == 0 && g_tray) {
        SetWindowPos(g_tray, HWND_TOPMOST, 0, 0, 0, 0,
            SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
    }
}

BOOL as_tray_host_own_broadcast_active(void)
{
    return GetTickCount64() < g_ignore_tbc_until;
}

void as_tray_host_keep_first(void)
{
    ensure_first_in_zorder();
}

/* ---------------------------------------------------------------------- */
/* NOTIFYICON protocol                                                     */

static BOOL read_bitmap_bits(HDC dc, HBITMAP bmp, int w, int h, DWORD *px)
{
    BITMAPINFO bi;
    memset(&bi, 0, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    return GetDIBits(dc, bmp, 0, (UINT)h, px, &bi, DIB_RGB_COLORS) == h;
}

/* Content hash (FNV-1a over visible pixels) and "fully transparent" flag */
static void icon_signature(HICON icon, UINT32 *out_hash, BOOL *out_blank)
{
    *out_hash = 0;
    *out_blank = TRUE;
    if (!icon) return;
    ICONINFO ii;
    if (!GetIconInfo(icon, &ii)) return;
    BITMAP bm;
    memset(&bm, 0, sizeof(bm));
    HBITMAP probe = ii.hbmColor ? ii.hbmColor : ii.hbmMask;
    int w = 0, h = 0;
    if (probe && GetObjectW(probe, sizeof(bm), &bm)) {
        w = bm.bmWidth;
        h = ii.hbmColor ? bm.bmHeight : bm.bmHeight / 2;
    }
    if (w > 0 && h > 0 && w <= 256 && h <= 256) {
        DWORD *color = (DWORD *)calloc((size_t)w * (size_t)h, sizeof(DWORD));
        DWORD *mask = (DWORD *)calloc((size_t)w * (size_t)h * 2, sizeof(DWORD));
        HDC dc = GetDC(NULL);
        if (color && mask && dc) {
            BOOL have_color = ii.hbmColor && read_bitmap_bits(dc, ii.hbmColor, w, h, color);
            BOOL have_mask = ii.hbmMask && read_bitmap_bits(dc, ii.hbmMask, w, ii.hbmColor ? h : h * 2, mask);
            BOOL has_alpha = FALSE;
            if (have_color) {
                for (int i = 0; i < w * h; i++) if (color[i] >> 24) { has_alpha = TRUE; break; }
            }
            UINT32 hash = 2166136261u;
            BOOL any_visible = FALSE;
            for (int i = 0; i < w * h; i++) {
                DWORD v;
                BOOL visible;
                if (have_color && has_alpha) {
                    visible = (color[i] >> 24) > 16;
                    v = visible ? color[i] : 0;
                } else if (have_color) {
                    visible = !have_mask || (mask[i] & 0x00FFFFFF) != 0x00FFFFFF;
                    v = visible ? (color[i] & 0x00FFFFFF) : 0;
                } else {
                    /* Monochrome: AND mask on top, XOR mask below */
                    DWORD and_px = have_mask ? (mask[i] & 0x00FFFFFF) : 0x00FFFFFF;
                    DWORD xor_px = have_mask ? (mask[w * h + i] & 0x00FFFFFF) : 0;
                    visible = and_px != 0x00FFFFFF || xor_px != 0;
                    v = visible ? (and_px ^ xor_px) | 1u : 0;
                }
                if (visible) any_visible = TRUE;
                for (int b = 0; b < 4; b++) {
                    hash ^= (v >> (b * 8)) & 0xFFu;
                    hash *= 16777619u;
                }
            }
            *out_hash = hash ^ ((UINT32)w << 16) ^ (UINT32)h;
            *out_blank = !any_visible;
        }
        if (dc) ReleaseDC(NULL, dc);
        free(color);
        free(mask);
    }
    if (ii.hbmColor) DeleteObject(ii.hbmColor);
    if (ii.hbmMask) DeleteObject(ii.hbmMask);
}

static HICON g_blank_icon;

static HICON blank_icon(void)
{
    if (g_blank_icon) return g_blank_icon;
    BYTE and_bits[16 * 16 / 8];
    BYTE xor_bits[16 * 16 / 8];
    memset(and_bits, 0xFF, sizeof(and_bits));
    memset(xor_bits, 0, sizeof(xor_bits));
    g_blank_icon = CreateIcon(GetModuleHandleW(NULL), 16, 16, 1, 1, and_bits, xor_bits);
    return g_blank_icon;
}

static void feed_attention(AsTrayIcon *e)
{
    if (!e->key[0]) return;
    AsAppIdentity id;
    memset(&id, 0, sizeof(id));
    lstrcpynW(id.aumid, e->aumid, ARRAYSIZE(id.aumid));
    lstrcpynW(id.exe_path, e->exe_path, ARRAYSIZE(id.exe_path));
    id.pid = e->pid;
    /* An icon that hides itself counts as a blank frame (some apps blink via NIS_HIDDEN) */
    BOOL blank = e->hidden || e->icon_blank;
    as_attention_on_tray_icon(e->serial, e->key, &id, blank ? 0 : e->icon_hash, blank, GetTickCount64());
}

static BOOL apply_fields(AsTrayIcon *e, const AsNotifyIconData32 *nid, size_t nid_bytes)
{
    UINT flags = nid->uFlags;
    BOOL was_hidden = e->hidden;
    BOOL was_visible = is_visible_entry(e);
    BOOL icon_changed = FALSE;
    HICON old_icon = NULL;
    UINT32 old_hash = e->icon_hash;
    UINT old_gen = e->icon_gen;
    BOOL old_blank = e->icon_blank;
    if (flags & NIF_MESSAGE) e->callback_msg = nid->uCallbackMessage;
    if (flags & NIF_ICON) {
        HICON src = (HICON)handle_from32(nid->hIcon);
        /* Explorer keeps the slot when a shown icon is set to NULL (WeChat blinks this way) */
        HICON copy = src ? CopyIcon(src) : (e->icon && blank_icon() ? CopyIcon(g_blank_icon) : NULL);
        UINT32 hash;
        BOOL blank;
        icon_signature(copy, &hash, &blank);
        if (copy && e->icon && hash && hash == e->icon_hash && blank == e->icon_blank) {
            DestroyIcon(copy);
        } else if (copy || (!src && e->icon)) {
            old_icon = e->icon;
            e->icon = copy;
            e->icon_gen++;
            e->icon_hash = hash;
            e->icon_blank = blank;
            icon_changed = TRUE;
        }
    }
    if (flags & NIF_TIP) {
        size_t tip_chars = ARRAYSIZE(nid->szTip);
        if (nid->cbSize && nid->cbSize < offsetof(AsNotifyIconData32, dwState)) tip_chars = 64;
        size_t n = 0;
        while (n + 1 < tip_chars && n + 1 < ARRAYSIZE(e->tip) && nid->szTip[n]) {
            e->tip[n] = nid->szTip[n];
            n++;
        }
        e->tip[n] = 0;
        if (flags & NIF_SHOWTIP) e->show_tip = TRUE;
    }
    if ((flags & NIF_STATE) && nid_bytes >= offsetof(AsNotifyIconData32, szInfo)) {
        if (nid->dwStateMask & NIS_HIDDEN) e->hidden = (nid->dwState & NIS_HIDDEN) != 0;
    }
    if (flags & NIF_SHOWTIP) e->show_tip = TRUE;
    if (icon_changed || was_hidden != e->hidden) {
        feed_attention(e);
        UINT32 steady;
        if (as_attention_tray_steady_hash(e->serial, &steady) &&
            (!e->steady_icon || e->steady_hash != steady)) {
            HICON candidate = NULL;
            UINT candidate_gen = e->icon_gen;
            if (!e->icon_blank && e->icon_hash == steady) {
                candidate = e->icon;
            } else if (old_icon && !old_blank && old_hash == steady) {
                candidate = old_icon;
                candidate_gen = old_gen;
            }
            HICON copy = candidate ? CopyIcon(candidate) : NULL;
            if (copy) {
                if (e->steady_icon) DestroyIcon(e->steady_icon);
                e->steady_icon = copy;
                e->steady_hash = steady;
                e->steady_gen = candidate_gen;
            }
        }
    }
    if (old_icon) DestroyIcon(old_icon);
    /* Tooltips and click callbacks are read directly from the entry. A periodic
       tooltip update must not rebuild either shell bar when its icon is unchanged. */
    return icon_changed || was_hidden != e->hidden || was_visible != is_visible_entry(e);
}

BOOL as_tray_host_update_selftest(void)
{
    AsTrayIcon icon = {0};
    AsNotifyIconData32 data = {0};
    data.uFlags = NIF_ICON;
    HICON shared = LoadIconW(NULL, IDI_APPLICATION);
    if (!shared) return FALSE;
    data.hIcon = (DWORD)(ULONG_PTR)shared;
    BOOL first_changed = apply_fields(&icon, &data, sizeof(data));
    UINT generation = icon.icon_gen;
    BOOL duplicate_changed = apply_fields(&icon, &data, sizeof(data));
    data.uFlags = NIF_TIP;
    lstrcpynW(data.szTip, L"New tooltip", ARRAYSIZE(data.szTip));
    BOOL tip_changed = apply_fields(&icon, &data, sizeof(data));
    BOOL ok = first_changed && !duplicate_changed && !tip_changed && icon.icon_gen == generation &&
        wcscmp(icon.tip, L"New tooltip") == 0;
    data.uFlags = NIF_STATE;
    data.dwStateMask = NIS_HIDDEN;
    data.dwState = NIS_HIDDEN;
    ok = apply_fields(&icon, &data, sizeof(data)) && ok;
    if (icon.icon) DestroyIcon(icon.icon);
    return ok;
}


static AsTrayIcon *create_entry(HWND owner, UINT uid, BOOL use_guid, const GUID *guid,
    const wchar_t *exe_hint)
{
    if (g_icon_count >= AS_TRAY_MAX_ICONS) return NULL;
    AsTrayIcon *e = &g_icons[g_icon_count++];
    memset(e, 0, sizeof(*e));
    e->serial = g_next_serial++;
    e->owner = owner;
    e->uid = uid;
    e->has_guid = use_guid;
    if (use_guid && guid) e->guid = *guid;
    GetWindowThreadProcessId(owner, &e->pid);
    exe_path_for_pid(e->pid, e->exe_path, ARRAYSIZE(e->exe_path));
    /* Elevated or protected owners cannot be queried; Explorer knew the path */
    if (!e->exe_path[0] && exe_hint && exe_hint[0]) {
        wcsncpy(e->exe_path, exe_hint, ARRAYSIZE(e->exe_path) - 1);
        e->exe_path[ARRAYSIZE(e->exe_path) - 1] = 0;
    }
    as_apps_tray_owner_aumid(owner, e->pid, e->aumid, ARRAYSIZE(e->aumid));
    const wchar_t *existing[AS_TRAY_MAX_ICONS];
    int existing_n = g_icon_count - 1;
    for (int k = 0; k < existing_n; k++) existing[k] = g_icons[k].key;
    wchar_t base_key[160];
    as_tray_make_base_key(e->exe_path, e->has_guid, &e->guid, e->uid,
        base_key, ARRAYSIZE(base_key));
    as_tray_disambiguate_key(base_key, existing, existing_n,
        e->key, ARRAYSIZE(e->key));
    return e;
}

static LRESULT handle_notify_copydata(const COPYDATASTRUCT *cds)
{
    if (!cds->lpData || cds->cbData < 8 + offsetof(AsNotifyIconData32, szTip)) return FALSE;
    const BYTE *bytes = (const BYTE *)cds->lpData;
    DWORD signature = 0, message = 0;
    memcpy(&signature, bytes, sizeof(DWORD));
    memcpy(&message, bytes + 4, sizeof(DWORD));
    if (signature != k_tray_signature) return FALSE;

    AsNotifyIconData32 nid;
    memset(&nid, 0, sizeof(nid));
    size_t nid_bytes = cds->cbData - 8;
    if (nid_bytes > sizeof(nid)) nid_bytes = sizeof(nid);
    memcpy(&nid, bytes + 8, nid_bytes);
    nid.szTip[ARRAYSIZE(nid.szTip) - 1] = 0;

    HWND owner = (HWND)handle_from32(nid.hWnd);
    BOOL use_guid = (nid.uFlags & NIF_GUID) && nid_bytes >= AS_NID_GUID_END &&
        !IsEqualGUID(&nid.guidItem, &k_guid_null);
    int idx = find_entry(owner, nid.uID, use_guid, &nid.guidItem);
    BOOL ok = FALSE;
    BOOL changed = FALSE;

    switch (message) {
    case NIM_ADD: {
        if (idx < 0) {
            AsTrayIcon *e = create_entry(owner, nid.uID, use_guid, &nid.guidItem, NULL);
            if (!e) break;
            apply_fields(e, &nid, nid_bytes);
            char tip8[192];
            char exe8[96];
            char key8[192];
            to_utf8(e->tip, tip8, sizeof(tip8));
            to_utf8(as_tray_exe_basename(e->exe_path), exe8, sizeof(exe8));
            to_utf8(e->key, key8, sizeof(key8));
            as_log_info("tray: add #%lu key=%s exe=%s pid=%lu uid=%u hidden=%d icon=%d tip=\"%s\"",
                (unsigned long)e->serial, key8, exe8, (unsigned long)e->pid, e->uid,
                e->hidden ? 1 : 0, e->icon ? 1 : 0, tip8);
        } else {
            AsTrayIcon *e = &g_icons[idx];
            if (owner && IsWindow(owner)) { e->owner = owner; e->uid = nid.uID; }
            apply_fields(e, &nid, nid_bytes);
        }
        ok = TRUE;
        changed = TRUE;
        break;
    }
    case NIM_MODIFY:
        if (idx >= 0) {
            AsTrayIcon *e = &g_icons[idx];
            BOOL owner_changed = FALSE;
            if (use_guid && owner && IsWindow(owner)) {
                owner_changed = e->owner != owner || e->uid != nid.uID;
                e->owner = owner;
                e->uid = nid.uID;
            }
            changed = apply_fields(e, &nid, nid_bytes) || owner_changed;
            ok = TRUE;
        }
        break;
    case NIM_DELETE:
        if (idx >= 0) {
            char exe8[96];
            char key8[192];
            to_utf8(as_tray_exe_basename(g_icons[idx].exe_path), exe8, sizeof(exe8));
            to_utf8(g_icons[idx].key, key8, sizeof(key8));
            as_log_info("tray: delete #%lu key=%s exe=%s", (unsigned long)g_icons[idx].serial, key8, exe8);
            remove_at(idx);
            ok = TRUE;
            changed = TRUE;
        }
        break;
    case NIM_SETFOCUS:
        ok = TRUE;
        break;
    case NIM_SETVERSION:
        if (idx >= 0) {
            g_icons[idx].version = nid.uVersion;
            ok = TRUE;
        }
        break;
    default:
        break;
    }

    if (changed) {
        rebuild_order_tables();
        post_changed();
    }
    return ok;
}

static LRESULT handle_icon_identifier(const COPYDATASTRUCT *cds, WPARAM wp, LPARAM lp)
{
    if (!cds->lpData || cds->cbData < sizeof(AsNotifyIconIdentifier32)) return forward_to_explorer(WM_COPYDATA, wp, lp);
    AsNotifyIconIdentifier32 id;
    memcpy(&id, cds->lpData, sizeof(id));
    if (id.dwMagic != k_tray_signature) return forward_to_explorer(WM_COPYDATA, wp, lp);
    BOOL use_guid = !IsEqualGUID(&id.guidItem, &k_guid_null);
    int idx = find_entry((HWND)handle_from32(id.hWnd), id.uID, use_guid, &id.guidItem);
    if (idx < 0) return forward_to_explorer(WM_COPYDATA, wp, lp);
    RECT rc = g_icons[idx].screen_rect;
    if (IsRectEmpty(&rc)) return forward_to_explorer(WM_COPYDATA, wp, lp);
    if (id.dwMessage == 1) return MAKELRESULT((WORD)(SHORT)rc.left, (WORD)(SHORT)rc.top);
    /* Shell_NotifyIconGetRect adds the extent to the origin returned by part 1. */
    if (id.dwMessage == 2) return MAKELRESULT((WORD)(rc.right - rc.left), (WORD)(rc.bottom - rc.top));
    return 0;
}

/* ---------------------------------------------------------------------- */
/* Callbacks to owning apps                                                */

static void stop_tray_popup_watch(void)
{
    if (g_tray_popup_hook) UnhookWinEvent(g_tray_popup_hook);
    g_tray_popup_hook = NULL;
    if (g_tray) KillTimer(g_tray, k_timer_tray_popup);
}

static BOOL tray_popup_target(RECT popup, RECT work, LONG anchor_y, RECT *target)
{
    LONG height = popup.bottom - popup.top;
    LONG width = popup.right - popup.left;
    if (height <= 0 || width <= 0 || width > work.right - work.left ||
        height > work.bottom - anchor_y) return FALSE;

    BOOL opens_above = popup.top < anchor_y;
    BOOL opens_at_bottom = popup.top > anchor_y + height && popup.bottom >= work.bottom;
    if (!opens_above && !opens_at_bottom) return FALSE;

    OffsetRect(&popup, 0, anchor_y - popup.top);
    *target = as_monitor_clamp_rect(popup, work);
    return TRUE;
}

static void CALLBACK on_tray_popup_show(HWINEVENTHOOK hook, DWORD event, HWND hwnd,
    LONG object, LONG child, DWORD thread, DWORD time)
{
    (void)event;
    (void)thread;
    (void)time;
    if (!g_tray_popup_hook || hook != g_tray_popup_hook || !hwnd || child != CHILDID_SELF ||
        (object != OBJID_WINDOW && object != OBJID_CLIENT) || GetAncestor(hwnd, GA_ROOT) != hwnd) return;

    wchar_t cls[96];
    if (!IsWindowVisible(hwnd) || !GetClassNameW(hwnd, cls, ARRAYSIZE(cls)) ||
        wcscmp(cls, g_tray_popup_class) != 0) return;

    RECT rc, target;
    if (GetWindowRect(hwnd, &rc) && tray_popup_target(rc, g_tray_popup_work, g_tray_popup_anchor_y, &target)) {
        if (SetWindowPos(hwnd, NULL, target.left, target.top, 0, 0,
                SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS)) {
            as_log_info("tray: requested %ls popup move from (%ld,%ld) to (%ld,%ld)",
                cls, rc.left, rc.top, target.left, target.top);
        } else {
            as_log_warn("tray: %ls popup move failed (%lu)", cls, GetLastError());
        }
    }
    stop_tray_popup_watch();
}

static void watch_tray_popup(const AsTrayIcon *e, POINT pt)
{
    stop_tray_popup_watch();
    if (!g_tray || !e->pid) return;
    const wchar_t *exe = as_tray_exe_basename(e->exe_path);
    /* These custom menus place themselves as if the tray were at the bottom. */
    if (!_wcsicmp(exe, L"douyin_tray.exe")) g_tray_popup_class = L"LynxContextMenu";
    else if (!_wcsicmp(exe, L"weixin.exe")) g_tray_popup_class = L"Qt51514QWindowPopupSaveBits";
    else return;

    MONITORINFO monitor = {0};
    monitor.cbSize = sizeof(monitor);
    if (!GetMonitorInfoW(MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST), &monitor)) return;
    g_tray_popup_work = monitor.rcWork;
    g_tray_popup_anchor_y = max(monitor.rcWork.top, max(g_bar_rect.bottom, e->screen_rect.bottom));

    g_tray_popup_hook = SetWinEventHook(EVENT_OBJECT_SHOW, EVENT_OBJECT_SHOW, NULL, on_tray_popup_show,
        e->pid, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    if (!g_tray_popup_hook || !SetTimer(g_tray, k_timer_tray_popup, k_tray_popup_timeout_ms, NULL)) {
        stop_tray_popup_watch();
    }
}

static void send_callback(const AsTrayIcon *e, UINT event, POINT pt)
{
    if (!e || !e->callback_msg || !IsWindow(e->owner)) return;
    WPARAM wp;
    LPARAM lp;
    if (e->version >= 4) {
        wp = MAKEWPARAM((WORD)(SHORT)pt.x, (WORD)(SHORT)pt.y);
        lp = MAKELPARAM((WORD)event, (WORD)e->uid);
    } else {
        wp = (WPARAM)e->uid;
        lp = (LPARAM)event;
    }
    BOOL sent = SendNotifyMessageW(e->owner, e->callback_msg, wp, lp);
    if (event != WM_MOUSEMOVE) {
        char exe8[96];
        to_utf8(as_tray_exe_basename(e->exe_path), exe8, sizeof(exe8));
        as_log_info("tray: callback exe=%s owner=%p msg=0x%X event=0x%X ver=%u wp=0x%llX lp=0x%llX sent=%d err=%lu",
            exe8, (void *)e->owner, e->callback_msg, event, e->version,
            (unsigned long long)wp, (unsigned long long)lp, sent ? 1 : 0, sent ? 0UL : GetLastError());
    }
}

static void end_hover(void)
{
    AsTrayIcon *e = entry_by_serial(g_hover_serial);
    if (e && g_hover_popup_sent) {
        POINT pt;
        GetCursorPos(&pt);
        send_callback(e, NIN_POPUPCLOSE, pt);
    }
    if (g_hover_tip_shown) as_tray_tip_hide();
    if (g_tray) KillTimer(g_tray, k_timer_hover);
    g_hover_serial = 0;
    g_hover_popup_sent = FALSE;
    g_hover_tip_shown = FALSE;
    g_hover_last_pt.x = g_hover_last_pt.y = -100000;
}

void as_tray_host_zone_hover(AsTrayZone zone, int index, POINT screen_pt)
{
    if (!g_tray) return;
    AsTrayIcon *e = zone_entry(zone, index);
    DWORD serial = e ? e->serial : 0;
    if (serial != g_hover_serial) {
        end_hover();
        g_hover_serial = serial;
        if (serial) SetTimer(g_tray, k_timer_hover, k_hover_delay_ms, NULL);
    }
    if (e && (screen_pt.x != g_hover_last_pt.x || screen_pt.y != g_hover_last_pt.y)) {
        g_hover_last_pt = screen_pt;
        send_callback(e, WM_MOUSEMOVE, screen_pt);
    }
}

static void on_hover_timer(void)
{
    KillTimer(g_tray, k_timer_hover);
    AsTrayIcon *e = entry_by_serial(g_hover_serial);
    if (!e) return;
    if (e->version >= 4 && !e->show_tip) {
        POINT pt;
        GetCursorPos(&pt);
        send_callback(e, NIN_POPUPOPEN, pt);
        g_hover_popup_sent = TRUE;
    } else if (e->tip[0]) {
        as_tray_tip_show(e->tip, e->screen_rect);
        g_hover_tip_shown = TRUE;
    }
}

void as_tray_host_cancel_hover(void)
{
    end_hover();
}

void as_tray_host_cancel_pending_click(void)
{
    as_tray_click_suppress(&g_click_synth);
}

void as_tray_host_zone_mouse(AsTrayZone zone, int index, UINT msg, POINT pt)
{
    as_tray_host_zone_mouse_ex(zone, index, msg, pt, FALSE);
}

void as_tray_host_zone_mouse_ex(AsTrayZone zone, int index, UINT msg, POINT pt, BOOL alt_down)
{
    AsTrayIcon *e = zone_entry(zone, index);
    if (!e) return;
    if (g_hover_tip_shown) { as_tray_tip_hide(); g_hover_tip_shown = FALSE; }
    if (g_hover_popup_sent) {
        send_callback(e, NIN_POPUPCLOSE, pt);
        g_hover_popup_sent = FALSE;
    }
    if (g_tray) KillTimer(g_tray, k_timer_hover);

    switch (msg) {
    case WM_LBUTTONDOWN:
        /* Delayed-down: record press only; do NOT forward until WM_LBUTTONUP without drag */
        as_tray_click_lbutton_down(&g_click_synth, e->serial, e->version, alt_down, pt, GetTickCount64());
        break;
    case WM_LBUTTONUP: {
        LARGE_INTEGER freq, t0, t1;
        QueryPerformanceFrequency(&freq);
        QueryPerformanceCounter(&t0);

        AsTrayClickSeq seq;
        as_tray_click_lbutton_up(&g_click_synth, e->serial, e->version, pt, GetTickCount64(),
            GetDoubleClickTime(), GetSystemMetrics(SM_CXDOUBLECLK), GetSystemMetrics(SM_CYDOUBLECLK),
            &seq);
        if (seq.count > 0) {
            if (e->pid) AllowSetForegroundWindow(e->pid);
            for (int i = 0; i < seq.count; i++) {
                send_callback(e, seq.events[i], pt);
            }
            QueryPerformanceCounter(&t1);
            double elapsed_ms = freq.QuadPart > 0
                ? ((double)(t1.QuadPart - t0.QuadPart) * 1000.0 / (double)freq.QuadPart)
                : 0.0;
            char exe8[96];
            to_utf8(as_tray_exe_basename(e->exe_path), exe8, sizeof(exe8));
            as_log_info("tray: click-synth exe=%s dbl=%d events=%d latency_ms=%.2f tick=%llu",
                exe8, seq.is_double_click ? 1 : 0, seq.count, elapsed_ms,
                (unsigned long long)GetTickCount64());
        }
        break;
    }
    case WM_RBUTTONDOWN:
        watch_tray_popup(e, pt);
        if (e->pid) AllowSetForegroundWindow(e->pid);
        send_callback(e, WM_RBUTTONDOWN, pt);
        break;
    case WM_RBUTTONUP:
        if (!g_tray_popup_hook) watch_tray_popup(e, pt);
        if (e->pid) AllowSetForegroundWindow(e->pid);
        send_callback(e, WM_RBUTTONUP, pt);
        if (e->version >= 3) send_callback(e, WM_CONTEXTMENU, pt);
        break;
    case WM_MBUTTONDOWN:
    case WM_MBUTTONUP:
        if (e->pid) AllowSetForegroundWindow(e->pid);
        send_callback(e, msg, pt);
        break;
    default:
        break;
    }
}

/* ---------------------------------------------------------------------- */

static void purge_dead_owners(void)
{
    BOOL changed = FALSE;
    for (int i = g_icon_count - 1; i >= 0; i--) {
        if (!IsWindow(g_icons[i].owner)) {
            char exe8[96];
            char key8[192];
            to_utf8(as_tray_exe_basename(g_icons[i].exe_path), exe8, sizeof(exe8));
            to_utf8(g_icons[i].key, key8, sizeof(key8));
            as_log_info("tray: purge dead owner #%lu key=%s exe=%s",
                (unsigned long)g_icons[i].serial, key8, exe8);
            remove_at(i);
            changed = TRUE;
        }
    }
    if (changed) {
        rebuild_order_tables();
        post_changed();
    }
}

void as_tray_host_log_icons(const char *reason)
{
    int visible = as_tray_host_visible_count();
    as_log_info("tray: icon list (%s): total=%d visible=%d bar=%d hidden=%d first_tray=%s reasserts=%lu",
        reason ? reason : "-", g_icon_count, visible, g_order_bar_count, g_order_hidden_count,
        (g_tray && FindWindowW(k_tray_class, NULL) == g_tray) ? "aquashell" : "explorer",
        (unsigned long)g_reassert_count);
    for (int i = 0; i < g_icon_count; i++) {
        const AsTrayIcon *e = &g_icons[i];
        char tip8[192];
        char exe8[96];
        char key8[192];
        to_utf8(e->tip, tip8, sizeof(tip8));
        to_utf8(as_tray_exe_basename(e->exe_path), exe8, sizeof(exe8));
        to_utf8(e->key, key8, sizeof(key8));
        as_log_info("tray:   [%d] #%lu key=%s exe=%s pid=%lu owner=%p uid=%u ver=%u cb=0x%X hidden=%d icon=%d rect=%ld,%ld,%ld,%ld tip=\"%s\"",
            i, (unsigned long)e->serial, key8, exe8, (unsigned long)e->pid, (void *)e->owner, e->uid, e->version,
            e->callback_msg, e->hidden ? 1 : 0, e->icon ? 1 : 0,
            e->screen_rect.left, e->screen_rect.top, e->screen_rect.right, e->screen_rect.bottom, tip8);
    }
}

/* ---------------------------------------------------------------------- */
/* Icons Explorer already holds (registered before AquaShell started)      */

typedef struct {
    HWND tray;
    DWORD gen;
    DWORD explorer_pid;
    int anchor_count;
    AsTrayImportAnchor anchors[AS_TRAY_MAX_ICONS];
    int count;
    AsTrayImportRecord records[AS_TRAY_IMPORT_MAX];
    ULONGLONG ms;
} AsTrayImportJob;

static DWORD WINAPI import_thread(LPVOID param)
{
    AsTrayImportJob *job = (AsTrayImportJob *)param;
    ULONGLONG t0 = GetTickCount64();
    job->count = as_tray_import_scan(job->explorer_pid, job->anchors, job->anchor_count,
        job->records, AS_TRAY_IMPORT_MAX);
    job->ms = GetTickCount64() - t0;
    if (!PostMessageW(job->tray, k_msg_import_done, (WPARAM)job->gen, (LPARAM)job)) {
        free(job);
        InterlockedExchange(&g_import_busy, 0);
    }
    return 0;
}

static void start_import(void)
{
    if (!g_tray || InterlockedCompareExchange(&g_import_busy, 1, 0) != 0) return;
    HWND explorer = find_explorer_tray();
    DWORD explorer_pid = 0;
    if (explorer) GetWindowThreadProcessId(explorer, &explorer_pid);
    AsTrayImportJob *job = explorer_pid ? (AsTrayImportJob *)calloc(1, sizeof(*job)) : NULL;
    if (!job) { InterlockedExchange(&g_import_busy, 0); return; }
    job->tray = g_tray;
    job->gen = g_import_gen;
    job->explorer_pid = explorer_pid;
    for (int i = 0; i < g_icon_count && job->anchor_count < AS_TRAY_MAX_ICONS; i++) {
        const AsTrayIcon *e = &g_icons[i];
        if (!e->callback_msg || !IsWindow(e->owner) || e->pid == explorer_pid) continue;
        AsTrayImportAnchor *a = &job->anchors[job->anchor_count++];
        a->hwnd = (UINT64)(UINT_PTR)e->owner;
        a->uid = e->uid;
        a->has_guid = e->has_guid;
        a->guid = e->guid;
        a->version = e->version;
        a->callback = e->callback_msg;
    }
    HANDLE th = job->anchor_count ? CreateThread(NULL, 0, import_thread, job, 0, NULL) : NULL;
    if (!th) {
        free(job);
        InterlockedExchange(&g_import_busy, 0);
        return;
    }
    SetThreadPriority(th, THREAD_PRIORITY_BELOW_NORMAL);
    CloseHandle(th);
}

static void on_import_done(DWORD gen, AsTrayImportJob *job)
{
    InterlockedExchange(&g_import_busy, 0);
    if (!job) return;
    if (!g_tray || gen != g_import_gen) { free(job); return; }
    if (job->count < 0) {
        as_log_warn("tray: import from Explorer unavailable (%s, anchors=%d, %llu ms)",
            job->count == -1 ? "cannot open Explorer" : "record layout not recognised",
            job->anchor_count, (unsigned long long)job->ms);
        free(job);
        return;
    }
    int added = 0;
    for (int i = 0; i < job->count; i++) {
        const AsTrayImportRecord *r = &job->records[i];
        HWND owner = (HWND)(UINT_PTR)r->hwnd;
        if (!IsWindow(owner) || find_entry(owner, r->uid, r->has_guid, &r->guid) >= 0) continue;
        AsTrayIcon *e = create_entry(owner, r->uid, r->has_guid, &r->guid, r->exe);
        if (!e) break;
        e->version = r->version;
        HICON fallback = NULL;
        HICON probe = r->icon && r->icon <= 0xFFFFFFFFull ? CopyIcon((HICON)(UINT_PTR)r->icon) : NULL;
        if (probe) DestroyIcon(probe);
        if (!probe && e->exe_path[0]) ExtractIconExW(e->exe_path, 0, NULL, &fallback, 1);
        AsNotifyIconData32 nid;
        memset(&nid, 0, sizeof(nid));
        nid.cbSize = sizeof(nid);
        nid.hWnd = (DWORD)r->hwnd;
        nid.uID = r->uid;
        nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | (r->has_guid ? NIF_GUID : 0);
        nid.uCallbackMessage = r->callback;
        nid.hIcon = (DWORD)(probe ? r->icon : (UINT64)(UINT_PTR)fallback);
        nid.guidItem = r->guid;
        if (e->exe_path[0]) as_shortcut_friendly_exe_name(e->exe_path, nid.szTip, ARRAYSIZE(nid.szTip));
        apply_fields(e, &nid, sizeof(nid));
        if (fallback) DestroyIcon(fallback);
        char exe8[96];
        char key8[192];
        to_utf8(as_tray_exe_basename(e->exe_path), exe8, sizeof(exe8));
        to_utf8(e->key, key8, sizeof(key8));
        as_log_info("tray: import #%lu key=%s exe=%s pid=%lu uid=%u ver=%u cb=0x%X icon=%d",
            (unsigned long)e->serial, key8, exe8, (unsigned long)e->pid, e->uid, e->version,
            e->callback_msg, e->icon ? 1 : 0);
        added++;
    }
    as_log_info("tray: import from Explorer: found=%d added=%d anchors=%d in %llu ms",
        job->count, added, job->anchor_count, (unsigned long long)job->ms);
    free(job);
    if (added) {
        rebuild_order_tables();
        post_changed();
    }
}

static LRESULT CALLBACK tray_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == k_msg_import_done) {
        on_import_done((DWORD)wp, (AsTrayImportJob *)lp);
        return 0;
    }
    if (g_wm_taskbar_created && msg == g_wm_taskbar_created) {
        if (GetTickCount64() >= g_ignore_tbc_until) {
            /* Explorer restarted: its new tray may now be first in Z-order. */
            as_log_info("tray: TaskbarCreated from Explorer; re-asserting tray ownership");
            ensure_first_in_zorder();
            SetTimer(hwnd, k_timer_rebroadcast, 2000, NULL);
        }
        return 0;
    }

    switch (msg) {
    case WM_COPYDATA: {
        const COPYDATASTRUCT *cds = (const COPYDATASTRUCT *)lp;
        if (!cds) return 0;
        if (cds->dwData == k_copydata_notify) {
            LRESULT ours = handle_notify_copydata(cds);
            forward_to_explorer(WM_COPYDATA, wp, lp);
            return ours;
        }
        if (cds->dwData == k_copydata_icon_identifier) return handle_icon_identifier(cds, wp, lp);
        /* AppBar (0) and anything else: Explorer stays the authority */
        return forward_to_explorer(WM_COPYDATA, wp, lp);
    }
    case WM_TIMER:
        if (wp == k_timer_tray_popup) {
            stop_tray_popup_watch();
            return 0;
        }
        if (wp == k_timer_hover) { on_hover_timer(); return 0; }
        if (wp == k_timer_log) {
            /* Some apps ignore a TaskbarCreated that arrives soon after a previous
               one (e.g. right after an AquaShell restart), so ask a few times. */
            purge_dead_owners();
            /* Pick up icons Explorer holds that never came to us: apps that
               registered before AquaShell started and ignore TaskbarCreated. */
            start_import();
            if (g_startup_rounds > 0) {
                g_startup_rounds--;
                ensure_first_in_zorder();
                broadcast_taskbar_created();
                SetTimer(hwnd, k_timer_log, g_startup_rounds > 0 ? 6000 : 4000, NULL);
                return 0;
            }
            KillTimer(hwnd, k_timer_log);
            as_tray_host_log_icons("startup");
            return 0;
        }
        if (wp == k_timer_rebroadcast) {
            KillTimer(hwnd, k_timer_rebroadcast);
            ensure_first_in_zorder();
            if (FindWindowW(k_tray_class, NULL) == g_tray) broadcast_taskbar_created();
            return 0;
        }
        return 0;
    case WM_CLOSE:
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(hwnd, &ps);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_COMMAND:
        return forward_to_explorer(msg, wp, lp);
    default:
        if (msg >= WM_USER && msg < WM_APP) return forward_to_explorer(msg, wp, lp);
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static BOOL register_classes(HINSTANCE inst)
{
    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    if (!GetClassInfoExW(inst, k_tray_class, &wc)) {
        memset(&wc, 0, sizeof(wc));
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = tray_wnd_proc;
        wc.hInstance = inst;
        wc.lpszClassName = k_tray_class;
        if (!RegisterClassExW(&wc)) return FALSE;
    }
    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    if (!GetClassInfoExW(inst, k_notify_class, &wc)) {
        memset(&wc, 0, sizeof(wc));
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = DefWindowProcW;
        wc.hInstance = inst;
        wc.lpszClassName = k_notify_class;
        if (!RegisterClassExW(&wc)) return FALSE;
    }
    return TRUE;
}

BOOL as_tray_host_start(HINSTANCE instance, HWND notify_hwnd, UINT notify_msg)
{
    if (g_tray) return TRUE;
    g_inst = instance;
    g_notify_hwnd = notify_hwnd;
    g_notify_msg = notify_msg;
    g_change_posted = FALSE;
    if (!g_wm_taskbar_created) g_wm_taskbar_created = RegisterWindowMessageW(L"TaskbarCreated");
    if (!register_classes(instance)) {
        as_log_warn("tray: RegisterClass(Shell_TrayWnd) failed (%lu)", GetLastError());
        return FALSE;
    }

    int x = g_bar_rect.left, y = g_bar_rect.top;
    int w = g_bar_rect.right - g_bar_rect.left, h = g_bar_rect.bottom - g_bar_rect.top;
    g_tray = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, k_tray_class, L"",
        WS_POPUP | WS_CLIPCHILDREN | WS_CLIPSIBLINGS, x, y, w, h, NULL, NULL, instance, NULL);
    if (!g_tray) {
        as_log_warn("tray: CreateWindow(Shell_TrayWnd) failed (%lu)", GetLastError());
        return FALSE;
    }
    g_tray_notify = CreateWindowExW(0, k_notify_class, L"", WS_CHILD, 0, 0, w, h,
        g_tray, NULL, instance, NULL);

    SetPropW(g_tray, L"AquaShell.TrayHost", (HANDLE)(INT_PTR)1);
    ChangeWindowMessageFilterEx(g_tray, WM_COPYDATA, MSGFLT_ALLOW, NULL);
    if (g_wm_taskbar_created) ChangeWindowMessageFilterEx(g_tray, g_wm_taskbar_created, MSGFLT_ALLOW, NULL);

    SetWindowPos(g_tray, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    g_last_explorer_tray = find_explorer_tray();
    BOOL first = FindWindowW(k_tray_class, NULL) == g_tray;
    as_log_info("tray: host started (first_in_zorder=%d explorer_tray=%p)", first ? 1 : 0, (void *)g_last_explorer_tray);

    install_explorer_hook(g_last_explorer_tray);
    as_taskband_relay_start(instance, g_tray, g_last_explorer_tray);

    broadcast_taskbar_created();
    g_startup_rounds = 2;
    SetTimer(g_tray, k_timer_log, 3000, NULL);
    post_changed();
    return TRUE;
}

void as_tray_host_stop(void)
{
    if (!g_tray) return;
    stop_tray_popup_watch();
    end_hover();
    as_tray_click_reset(&g_click_synth);
    as_tray_overflow_close();
    as_tray_tip_hide();
    if (g_show_hook) { UnhookWinEvent(g_show_hook); g_show_hook = NULL; }
    HWND tray = g_tray;
    g_tray = NULL;
    g_import_gen++;
    g_tray_notify = NULL;
    RemovePropW(tray, L"AquaShell.TrayHost");
    as_taskband_relay_stop(tray);
    DestroyWindow(tray);
    for (int i = 0; i < g_icon_count; i++) {
        as_attention_on_tray_removed(g_icons[i].serial);
        free_entry(&g_icons[i]);
    }
    memset(g_icons, 0, sizeof(g_icons));
    g_icon_count = 0;
    g_order_bar_count = 0;
    g_order_hidden_count = 0;
    if (g_blank_icon) { DestroyIcon(g_blank_icon); g_blank_icon = NULL; }
    /* Ask apps to (re-)register with Explorer's tray; it already mirrors
       everything we received, so this only repairs anything missed. */
    broadcast_taskbar_created();
    as_log_info("tray: host stopped; icons returned to Explorer");
    if (g_notify_hwnd && IsWindow(g_notify_hwnd) && g_notify_msg) {
        g_change_posted = FALSE;
        post_changed();
    }
}

void as_tray_host_ack_changed(void)
{
    g_change_posted = FALSE;
}

BOOL as_tray_host_is_running(void)
{
    return g_tray != NULL;
}

void as_tray_host_tick(void)
{
    if (!g_tray) return;
    purge_dead_owners();
    ensure_first_in_zorder();
    HWND explorer = find_explorer_tray();
    if (explorer && explorer != g_last_explorer_tray) {
        as_log_info("tray: Explorer tray window changed (%p -> %p)", (void *)g_last_explorer_tray, (void *)explorer);
        g_last_explorer_tray = explorer;
        install_explorer_hook(explorer);
        SetTimer(g_tray, k_timer_rebroadcast, 2000, NULL);
    } else if (!explorer) {
        g_last_explorer_tray = NULL;
    }
    /* Explorer's taskband can appear after its tray window (Explorer restart) */
    as_taskband_relay_set_explorer_tray(explorer);
}

void as_tray_host_set_bar_rect(RECT physical_rc)
{
    g_bar_rect = physical_rc;
    if (g_tray) {
        SetWindowPos(g_tray, NULL, physical_rc.left, physical_rc.top,
            physical_rc.right - physical_rc.left, physical_rc.bottom - physical_rc.top,
            SWP_NOZORDER | SWP_NOACTIVATE);
        if (g_tray_notify) {
            SetWindowPos(g_tray_notify, NULL, 0, 0,
                physical_rc.right - physical_rc.left, physical_rc.bottom - physical_rc.top,
                SWP_NOZORDER | SWP_NOACTIVATE);
        }
    }
}

void as_tray_host_apply_layout(const AsTrayLayoutItem *layout, int count,
    const char *new_icon_placement)
{
    if (count < 0) count = 0;
    if (count > AS_MAX_TRAY_LAYOUT) count = AS_MAX_TRAY_LAYOUT;
    if (layout && count > 0) {
        memcpy(g_layout_cache, layout, (size_t)count * sizeof(AsTrayLayoutItem));
        g_layout_cache_count = count;
    } else {
        g_layout_cache_count = 0;
    }
    if (new_icon_placement && new_icon_placement[0]) {
        strncpy(g_new_placement_cache, new_icon_placement, sizeof(g_new_placement_cache) - 1);
        g_new_placement_cache[sizeof(g_new_placement_cache) - 1] = 0;
    } else {
        strcpy(g_new_placement_cache, "visibleLeft");
    }
    rebuild_order_tables();
}

int as_tray_host_visible_count(void)
{
    if (!g_tray) return 0;
    return g_order_bar_count + g_order_hidden_count;
}

int as_tray_host_bar_count(void)
{
    return g_tray ? g_order_bar_count : 0;
}

int as_tray_host_hidden_count(void)
{
    return g_tray ? g_order_hidden_count : 0;
}

int as_tray_host_zone_count(AsTrayZone zone)
{
    if (!g_tray) return 0;
    return zone == AS_TRAY_ZONE_BAR ? g_order_bar_count : g_order_hidden_count;
}

const AsTrayIcon *as_tray_host_zone_icon(AsTrayZone zone, int index)
{
    return zone_entry(zone, index);
}

const wchar_t *as_tray_host_key(AsTrayZone zone, int index)
{
    const AsTrayIcon *e = zone_entry(zone, index);
    return e ? e->key : NULL;
}

void as_tray_host_set_attention_style(AsTrayAttentionStyle style)
{
    g_attention_style = style;
}

void as_tray_host_refresh_attention(void)
{
    rebuild_order_tables();
}

BOOL as_tray_host_has_attention(const AsTrayIcon *e)
{
    if (!e || (g_attention_style != AS_TRAY_ATTENTION_DOT && g_attention_style != AS_TRAY_ATTENTION_BOTH)) {
        return FALSE;
    }
    AsAttentionState state;
    return as_attention_get_for_tray(e->serial, &state);
}

HICON as_tray_host_display_icon(const AsTrayIcon *e)
{
    if (!e) return NULL;
    BOOL blinking = as_attention_tray_flashing(e->serial, NULL);
    BOOL steady = g_attention_style == AS_TRAY_ATTENTION_DOT || g_attention_style == AS_TRAY_ATTENTION_OFF;
    if (blinking && steady && e->steady_icon) return e->steady_icon;
    if (blinking && (e->hidden || !e->icon)) return blank_icon();
    return e->icon;
}

const AsBitmap *as_tray_host_zone_bitmap(AsTrayZone zone, int index, int px)
{
    AsTrayIcon *e = zone_entry(zone, index);
    HICON icon = as_tray_host_display_icon(e);
    if (!icon || px <= 0) return NULL;
    UINT gen = icon == e->steady_icon ? e->steady_gen : e->icon_gen;
    if (e->bmp && e->bmp_px == px && e->bmp_icon == icon && e->bmp_gen == gen) return e->bmp;
    if (e->bmp) { as_bitmap_destroy(e->bmp); e->bmp = NULL; }
    e->bmp = as_bitmap_from_hicon(icon, px);
    e->bmp_px = px;
    e->bmp_gen = gen;
    e->bmp_icon = icon;
    return e->bmp;
}

void as_tray_host_zone_set_rect(AsTrayZone zone, int index, RECT screen_rc)
{
    AsTrayIcon *e = zone_entry(zone, index);
    if (e) e->screen_rect = screen_rc;
}

BOOL as_tray_host_find_by_key(const wchar_t *key, AsTrayZone *out_zone, int *out_index)
{
    if (!g_tray || !key || !key[0]) return FALSE;
    for (int i = 0; i < g_order_bar_count; i++) {
        int raw = g_order_bar[i];
        if (raw >= 0 && raw < g_icon_count && _wcsicmp(g_icons[raw].key, key) == 0) {
            if (out_zone) *out_zone = AS_TRAY_ZONE_BAR;
            if (out_index) *out_index = i;
            return TRUE;
        }
    }
    for (int i = 0; i < g_order_hidden_count; i++) {
        int raw = g_order_hidden[i];
        if (raw >= 0 && raw < g_icon_count && _wcsicmp(g_icons[raw].key, key) == 0) {
            if (out_zone) *out_zone = AS_TRAY_ZONE_HIDDEN;
            if (out_index) *out_index = i;
            return TRUE;
        }
    }
    return FALSE;
}

const AsTrayIcon *as_tray_host_icon_by_key(const wchar_t *key)
{
    AsTrayZone zone;
    int idx;
    if (!as_tray_host_find_by_key(key, &zone, &idx)) return NULL;
    return zone_entry(zone, idx);
}

const AsBitmap *as_tray_host_bitmap_by_key(const wchar_t *key, int px)
{
    AsTrayZone zone;
    int idx;
    if (!as_tray_host_find_by_key(key, &zone, &idx)) return NULL;
    return as_tray_host_zone_bitmap(zone, idx, px);
}

int as_tray_host_collect_running(AsTrayRunningInfo *out, int cap)
{
    if (!g_tray || !out || cap <= 0) return 0;
    int n = 0;
    for (int i = 0; i < g_icon_count && n < cap; i++) {
        const AsTrayIcon *e = &g_icons[i];
        if (!is_visible_entry(e) || !e->key[0]) continue;
        memset(&out[n], 0, sizeof(out[n]));
        lstrcpynW(out[n].key, e->key, ARRAYSIZE(out[n].key));
        as_tray_display_name(e->tip, e->exe_path, out[n].name, ARRAYSIZE(out[n].name));
        lstrcpynW(out[n].path, e->exe_path, ARRAYSIZE(out[n].path));
        n++;
    }
    return n;
}

void as_tray_host_format_running_keys(wchar_t *out, size_t cap)
{
    if (!out || cap == 0) return;
    out[0] = 0;
    if (!g_tray) return;
    size_t pos = 0;
    for (int i = 0; i < g_icon_count; i++) {
        const AsTrayIcon *e = &g_icons[i];
        if (!is_visible_entry(e) || !e->key[0]) continue;
        size_t klen = wcslen(e->key);
        size_t need = (pos > 0 ? 1 : 0) + klen;
        if (pos + need + 1 >= cap) break;
        if (pos > 0) out[pos++] = L'\t';
        wmemcpy(out + pos, e->key, klen);
        pos += klen;
        out[pos] = 0;
    }
}
