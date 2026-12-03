#ifndef AQUASHELL_SHELL_TRAY_IMPORT_H
#define AQUASHELL_SHELL_TRAY_IMPORT_H

#include "../native/win32_common.h"

/*
 * Import of notify icons that Explorer already holds.
 *
 * The menu bar learns icons by being the first "Shell_TrayWnd".  Icons an app
 * registered before AquaShell started reach only Explorer, and apps that ignore
 * TaskbarCreated (or run elevated, so UIPI drops it) never send them again.
 * Windows 11 has no API that lists Explorer's icons, so this reads Explorer's
 * own icon records out of its memory (same user, read-only).
 *
 * The record layout is undocumented, so nothing is assumed about where the
 * records live: the record's class signature (the three pointers in front of
 * the owner HWND) is learned from an icon the menu bar already received
 * directly, and is only accepted when that record's uID, GUID, version and
 * callback message all match what the app sent.  If the layout ever changes,
 * learning fails and nothing is imported.
 */

enum {
    AS_TRAY_IMPORT_PREFIX = 32,        /* signature bytes in front of the HWND */
    AS_TRAY_IMPORT_OFF_UID = 8,
    AS_TRAY_IMPORT_OFF_GUID = 12,
    AS_TRAY_IMPORT_OFF_EXE = 32,       /* std::wstring: 16-byte buffer/pointer, size, capacity */
    AS_TRAY_IMPORT_OFF_VERSION = 68,
    AS_TRAY_IMPORT_OFF_CALLBACK = 72,
    AS_TRAY_IMPORT_OFF_VIEW = 160,     /* non-NULL while Explorer shows the icon */
    AS_TRAY_IMPORT_OFF_ICON = 224,
    AS_TRAY_IMPORT_RECORD = 232,       /* bytes needed after the HWND */
    AS_TRAY_IMPORT_MAX = 64
};

typedef struct {
    UINT64 hwnd;
    UINT uid;
    BOOL has_guid;
    GUID guid;
    UINT version;
    UINT callback;
} AsTrayImportAnchor;

typedef struct {
    UINT64 v[3];
} AsTrayImportSig;

typedef struct {
    UINT64 hwnd;
    UINT uid;
    BOOL has_guid;
    GUID guid;
    UINT version;
    UINT callback;
    UINT64 icon;
    BOOL shown;
    UINT64 exe_len;
    UINT64 exe_cap;
    BYTE exe_buf[16];          /* inline text, or the pointer when exe_cap >= 8 */
    wchar_t exe[260];          /* filled by as_tray_import_scan; may start with {KNOWNFOLDERID} */
} AsTrayImportRecord;

/* Pure buffer helpers (unit-tested). `base_aligned` tells whether buf[0] is
   8-byte aligned in the source address space; records are 8-byte aligned. */
BOOL as_tray_import_learn(const BYTE *buf, size_t len,
    const AsTrayImportAnchor *anchors, int anchor_count, AsTrayImportSig *out_sig);
int  as_tray_import_extract(const BYTE *buf, size_t len, const AsTrayImportSig *sig,
    AsTrayImportRecord *out, int count, int cap);

/* "{KNOWNFOLDERID}\rest" -> absolute path; other paths are copied unchanged */
void as_tray_import_resolve_path(const wchar_t *in, wchar_t *out, size_t cap);

/* Reads Explorer (pid) and returns live, shown records not owned by Explorer,
   de-duplicated by identity.  Blocking: run it off the UI thread. */
int  as_tray_import_scan(DWORD explorer_pid, const AsTrayImportAnchor *anchors, int anchor_count,
    AsTrayImportRecord *out, int cap);

#endif
