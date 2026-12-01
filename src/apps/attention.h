#ifndef AQUASHELL_APPS_ATTENTION_H
#define AQUASHELL_APPS_ATTENTION_H

#include "../native/win32_common.h"

/*
 * Attention service ("new message" state shared by the menu-bar tray and the
 * Dock).  Pure logic: callers resolve windows / processes into AsAppIdentity
 * and feed signals in; nothing here touches other processes.  UI thread only.
 *
 * Signals: tray icon blinking (NIM_MODIFY icon alternation), FlashWindowEx
 * (HSHELL_FLASH), ITaskbarList3::SetOverlayIcon (taskband relay) and a number
 * at the start / end of a window title (allow-listed apps).
 */

typedef enum {
    AS_ATT_SRC_TRAY = 1,
    AS_ATT_SRC_FLASH = 2,
    AS_ATT_SRC_OVERLAY = 4,
    AS_ATT_SRC_TITLE = 8,
    AS_ATT_SRC_ALL = 15
} AsAttentionSource;

enum {
    AS_ATT_PATH_CAP = 520,
    AS_ATT_MAX_RECORDS = 128,
    AS_ATT_MAX_ALIASES = 16,
    AS_ATT_MAX_IGNORE = 32,
    AS_ATT_BLINK_HISTORY = 16
};

typedef struct {
    wchar_t aumid[160];                /* may be empty */
    wchar_t exe_path[AS_ATT_PATH_CAP]; /* full path, any case, may be empty */
    DWORD pid;                         /* 0 = unknown */
} AsAppIdentity;

typedef struct {
    wchar_t app_key[AS_ATT_PATH_CAP + 8];
    UINT sources;          /* AsAttentionSource bits, already filtered by badgeSources */
    int count;             /* -1 = dot only, no number */
    BOOL tray_seen;        /* a blinking tray icon of this app was acknowledged by activation */
    ULONGLONG since_ms;    /* earliest moment the current attention began (bounce trigger) */
    UINT generation;       /* service-wide change counter */
} AsAttentionState;

typedef struct {
    AsAppIdentity id;
    UINT source;
    int count;
    ULONGLONG since_ms;
} AsAttentionEntryInfo;

/* ---- Pure helpers ---- */
void as_attention_make_app_key(const AsAppIdentity *id, wchar_t *out, size_t cap);
/* Install root used for helper-process matching ("program files\vendor\product"); FALSE if none */
BOOL as_attention_app_root(const wchar_t *exe_path, wchar_t *out, size_t cap);
/* Loose match (AUMID, full path, alias, shared install root, pid) used for tray icons */
BOOL as_attention_match(const AsAppIdentity *a, const AsAppIdentity *b);
/* Strict match (AUMID, full path, alias, pid) used for window-sourced signals */
BOOL as_attention_match_strict(const AsAppIdentity *a, const AsAppIdentity *b);
/* "(3) Inbox", "微信(3)", "[12] Chat" -> number; -1 when absent or year-like */
int as_attention_parse_title_count(const wchar_t *title);
/* First number in an overlay description ("3 unread", "3 条未读"); -1 when none */
int as_attention_parse_desc_count(const wchar_t *desc);

/* ---- Tray blink detector (pure state machine) ---- */
typedef struct {
    UINT32 from_hash;
    UINT32 hash;
    BOOL blank;
    ULONGLONG at;
} AsTrayBlinkChange;

typedef struct {
    AsTrayBlinkChange hist[AS_ATT_BLINK_HISTORY];
    int hist_count;
    BOOL has_cur;
    UINT32 cur_hash;
    BOOL cur_blank;
    ULONGLONG cur_since;
    BOOL has_steady;
    UINT32 steady_hash;    /* "normal" frame shown instead of blinking ("dot" style) */
    BOOL active;
    BOOL dynamic;          /* status icon that changes on its own (memreduct etc.) */
    ULONGLONG last_change;
} AsTrayBlink;

void as_tray_blink_reset(AsTrayBlink *b);
/* Feed one NIF_ICON update; returns TRUE when `active` changed */
BOOL as_tray_blink_feed(AsTrayBlink *b, UINT32 hash, BOOL blank, ULONGLONG now);
/* Periodic timeout handling; returns TRUE when `active` changed */
BOOL as_tray_blink_tick(AsTrayBlink *b, ULONGLONG now);
/* TRUE while history or an active state still needs ticking */
BOOL as_tray_blink_busy(const AsTrayBlink *b, ULONGLONG now);

/* ---- Service ---- */
void as_attention_reset(void);
/* source_mask: AsAttentionSource bits enabled by dock.badgeSources;
   aliases: helper exe basename -> main exe basename (dock.badgeAliases);
   ignore_keys: tray keys whose blinking is never attention (menuBar.trayAttentionIgnore) */
void as_attention_configure(UINT source_mask,
    const wchar_t (*alias_from)[64], const wchar_t (*alias_to)[64], int alias_count,
    const wchar_t (*ignore_keys)[160], int ignore_count);

/* Each returns TRUE when the visible attention state changed. */
BOOL as_attention_on_tray_icon(DWORD serial, const wchar_t *tray_key, const AsAppIdentity *id,
    UINT32 icon_hash, BOOL blank, ULONGLONG now);
BOOL as_attention_on_tray_removed(DWORD serial);
BOOL as_attention_on_flash(HWND hwnd, const AsAppIdentity *id, ULONGLONG now);
BOOL as_attention_on_foreground(const AsAppIdentity *id, ULONGLONG now);
/* icon_present FALSE = SetOverlayIcon(hwnd, NULL, ...) */
BOOL as_attention_on_overlay(HWND hwnd, const AsAppIdentity *id, BOOL icon_present, ULONGLONG now);
BOOL as_attention_on_overlay_desc(HWND hwnd, const AsAppIdentity *id, const wchar_t *desc, ULONGLONG now);
BOOL as_attention_on_title(HWND hwnd, const AsAppIdentity *id, const wchar_t *title, ULONGLONG now);
BOOL as_attention_on_window_destroyed(HWND hwnd);
BOOL as_attention_tick(ULONGLONG now);
BOOL as_attention_needs_tick(ULONGLONG now);

BOOL as_attention_get_for_identity(const AsAppIdentity *id, AsAttentionState *out);
/* TRUE while the tray icon is blinking (whether or not it was acknowledged) */
BOOL as_attention_tray_flashing(DWORD tray_serial, UINT32 *out_steady_hash);
BOOL as_attention_tray_steady_hash(DWORD tray_serial, UINT32 *out_hash);
/* Attention state for one tray icon (its blink plus any matching window signal) */
BOOL as_attention_get_for_tray(DWORD tray_serial, AsAttentionState *out);
UINT as_attention_generation(void);
int  as_attention_snapshot(AsAttentionEntryInfo *out, int cap);

#endif
