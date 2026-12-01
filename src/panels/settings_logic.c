#include "settings_panel.h"
#include "../core/paths.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

static int ascii_icmp(const char *a, const char *b)
{
    if (!a || !b) return a == b ? 0 : (a ? 1 : -1);
    while (*a && *b) {
        int d = tolower((unsigned char)*a) - tolower((unsigned char)*b);
        if (d != 0) return d;
        a++;
        b++;
    }
    return tolower((unsigned char)*a) - tolower((unsigned char)*b);
}

AsSettingsPage as_settings_parse_page(const char *name)
{
    if (!name || !name[0]) return AS_SETTINGS_PAGE_GENERAL;
    if (ascii_icmp(name, "dock") == 0) return AS_SETTINGS_PAGE_DOCK;
    if (ascii_icmp(name, "menubar") == 0 || ascii_icmp(name, "menu") == 0) return AS_SETTINGS_PAGE_MENUBAR;
    if (ascii_icmp(name, "launchpad") == 0) return AS_SETTINGS_PAGE_LAUNCHPAD;
    if (ascii_icmp(name, "search") == 0 || ascii_icmp(name, "spotlight") == 0) return AS_SETTINGS_PAGE_SEARCH;
    if (ascii_icmp(name, "about") == 0) return AS_SETTINGS_PAGE_ABOUT;
    return AS_SETTINGS_PAGE_GENERAL;
}

const char *as_settings_page_name(AsSettingsPage page)
{
    switch (page) {
    case AS_SETTINGS_PAGE_DOCK:      return "dock";
    case AS_SETTINGS_PAGE_MENUBAR:   return "menubar";
    case AS_SETTINGS_PAGE_LAUNCHPAD: return "launchpad";
    case AS_SETTINGS_PAGE_SEARCH:    return "search";
    case AS_SETTINGS_PAGE_ABOUT:     return "about";
    default:                         return "general";
    }
}

BOOL as_settings_menubar_has_item(const AsMenuBarConfig *mb, const char *id)
{
    if (!mb || !id || !id[0]) return FALSE;
    for (int i = 0; i < mb->item_count && i < AS_MAX_MENUBAR_ITEMS; i++) {
        if (ascii_icmp(mb->items[i], id) == 0) return TRUE;
    }
    return FALSE;
}

BOOL as_settings_toggle_menubar_item(AsMenuBarConfig *mb, const char *id, BOOL enable)
{
    if (!mb || !id || !id[0]) return FALSE;
    static const char *const k_order[5] = { "focus", "volume", "network", "battery", "clock" };

    BOOL present[5] = { FALSE, FALSE, FALSE, FALSE, FALSE };
    for (int k = 0; k < 5; k++) {
        present[k] = as_settings_menubar_has_item(mb, k_order[k]);
        if (ascii_icmp(k_order[k], id) == 0) {
            present[k] = enable ? TRUE : FALSE;
        }
    }

    int next_count = 0;
    for (int k = 0; k < 5; k++) {
        if (present[k]) {
            strncpy(mb->items[next_count], k_order[k], sizeof(mb->items[next_count]) - 1);
            mb->items[next_count][sizeof(mb->items[next_count]) - 1] = 0;
            next_count++;
        }
    }
    mb->item_count = next_count;
    return TRUE;
}

int as_settings_move_pin(AsConfig *cfg, int index, int delta)
{
    if (!cfg || cfg->dock.pinned_count <= 1) return index;
    if (index < 0 || index >= cfg->dock.pinned_count) return index;
    int target = index + delta;
    if (target < 0) target = 0;
    if (target >= cfg->dock.pinned_count) target = cfg->dock.pinned_count - 1;
    if (target == index) return index;

    AsPinnedApp item = cfg->dock.pinned[index];
    if (target < index) {
        for (int i = index; i > target; i--) {
            cfg->dock.pinned[i] = cfg->dock.pinned[i - 1];
        }
    } else {
        for (int i = index; i < target; i++) {
            cfg->dock.pinned[i] = cfg->dock.pinned[i + 1];
        }
    }
    cfg->dock.pinned[target] = item;
    return target;
}

BOOL as_settings_add_spotlight_path(AsSpotlightConfig *sp, const wchar_t *path)
{
    if (!sp || !path || !path[0]) return FALSE;
    if (sp->path_count >= AS_MAX_SPOTLIGHT_PATHS) return FALSE;
    for (int i = 0; i < sp->path_count; i++) {
        if (_wcsicmp(sp->paths[i], path) == 0) return FALSE;
    }
    lstrcpynW(sp->paths[sp->path_count], path, ARRAYSIZE(sp->paths[sp->path_count]));
    sp->path_count++;
    return TRUE;
}

BOOL as_settings_remove_spotlight_path(AsSpotlightConfig *sp, int index)
{
    if (!sp || index < 0 || index >= sp->path_count) return FALSE;
    for (int i = index; i + 1 < sp->path_count; i++) {
        lstrcpynW(sp->paths[i], sp->paths[i + 1], ARRAYSIZE(sp->paths[i]));
    }
    sp->path_count--;
    sp->paths[sp->path_count][0] = 0;
    return TRUE;
}

static void wide_to_utf8_line(const wchar_t *src, char *dst, size_t cap)
{
    if (!dst || cap == 0) return;
    dst[0] = 0;
    if (!src || !src[0]) return;
    int n = WideCharToMultiByte(CP_UTF8, 0, src, -1, dst, (int)cap, NULL, NULL);
    if (n <= 0) {
        dst[cap - 1] = 0;
        return;
    }
    for (size_t i = 0; dst[i]; i++) {
        if (dst[i] == '\r' || dst[i] == '\n') dst[i] = ' ';
    }
}

BOOL as_settings_write_runtime_status(const wchar_t *path_or_null, const AsRuntimeStatus *st)
{
    if (!st) return FALSE;
    wchar_t path[AS_PATH_CAP];
    if (path_or_null && path_or_null[0]) {
        lstrcpynW(path, path_or_null, ARRAYSIZE(path));
    } else if (!as_paths_runtime_status_file(path, ARRAYSIZE(path), TRUE)) {
        return FALSE;
    }

    wchar_t tmp[AS_PATH_CAP];
    int tn = swprintf(tmp, ARRAYSIZE(tmp), L"%ls.tmp", path);
    if (tn <= 0 || (size_t)tn >= ARRAYSIZE(tmp)) return FALSE;

    char tp_utf8[512];
    char bak_utf8[1024];
    char *tray_utf8 = (char *)calloc(1, 12288);
    char *buf = (char *)calloc(1, 16384);
    if (!tray_utf8 || !buf) {
        free(tray_utf8);
        free(buf);
        return FALSE;
    }
    wide_to_utf8_line(st->taskbar_problem, tp_utf8, sizeof(tp_utf8));
    wide_to_utf8_line(st->corrupt_backup, bak_utf8, sizeof(bak_utf8));
    wide_to_utf8_line(st->running_tray_keys, tray_utf8, 12288);

    int n = snprintf(buf, 16384,
        "activeSpotlightHotkey=%s\n"
        "activeLaunchpadHotkey=%s\n"
        "taskbarProblem=%s\n"
        "corruptBackup=%s\n"
        "catalogCount=%d\n"
        "fileIndexCount=%d\n"
        "fileIndexTruncated=%d\n"
        "runningTrayKeys=%s\n",
        st->active_spotlight_hotkey,
        st->active_launchpad_hotkey,
        tp_utf8,
        bak_utf8,
        st->catalog_count,
        st->file_index_count,
        st->file_index_truncated ? 1 : 0,
        tray_utf8);
    free(tray_utf8);
    if (n <= 0 || n >= 16384) {
        free(buf);
        return FALSE;
    }

    HANDLE h = CreateFileW(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        free(buf);
        return FALSE;
    }
    DWORD written = 0;
    BOOL ok = WriteFile(h, buf, (DWORD)n, &written, NULL) && written == (DWORD)n;
    CloseHandle(h);
    free(buf);
    if (!ok) {
        DeleteFileW(tmp);
        return FALSE;
    }
    if (!MoveFileExW(tmp, path, MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileW(tmp);
        return FALSE;
    }
    return TRUE;
}

BOOL as_settings_read_runtime_status(const wchar_t *path_or_null, AsRuntimeStatus *out_st)
{
    if (!out_st) return FALSE;
    memset(out_st, 0, sizeof(*out_st));

    wchar_t path[AS_PATH_CAP];
    if (path_or_null && path_or_null[0]) {
        lstrcpynW(path, path_or_null, ARRAYSIZE(path));
    } else if (!as_paths_runtime_status_file(path, ARRAYSIZE(path), FALSE)) {
        return FALSE;
    }

    HANDLE h = CreateFileW(path, GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return FALSE;

    char *buf = (char *)calloc(1, 16384);
    if (!buf) {
        CloseHandle(h);
        return FALSE;
    }
    DWORD rd = 0;
    BOOL ok = ReadFile(h, buf, 16383, &rd, NULL);
    CloseHandle(h);
    if (!ok || rd == 0) {
        free(buf);
        return FALSE;
    }
    buf[rd] = 0;

    char *p = buf;
    while (*p) {
        char *line = p;
        while (*p && *p != '\n' && *p != '\r') p++;
        if (*p) {
            *p++ = 0;
            while (*p == '\n' || *p == '\r') p++;
        }
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = 0;
        const char *k = line;
        const char *v = eq + 1;

        if (strcmp(k, "activeSpotlightHotkey") == 0) {
            strncpy(out_st->active_spotlight_hotkey, v, sizeof(out_st->active_spotlight_hotkey) - 1);
        } else if (strcmp(k, "activeLaunchpadHotkey") == 0) {
            strncpy(out_st->active_launchpad_hotkey, v, sizeof(out_st->active_launchpad_hotkey) - 1);
        } else if (strcmp(k, "taskbarProblem") == 0) {
            MultiByteToWideChar(CP_UTF8, 0, v, -1, out_st->taskbar_problem, ARRAYSIZE(out_st->taskbar_problem));
        } else if (strcmp(k, "corruptBackup") == 0) {
            MultiByteToWideChar(CP_UTF8, 0, v, -1, out_st->corrupt_backup, ARRAYSIZE(out_st->corrupt_backup));
        } else if (strcmp(k, "catalogCount") == 0) {
            out_st->catalog_count = (int)strtol(v, NULL, 10);
        } else if (strcmp(k, "fileIndexCount") == 0) {
            out_st->file_index_count = (int)strtol(v, NULL, 10);
        } else if (strcmp(k, "fileIndexTruncated") == 0) {
            out_st->file_index_truncated = (strtol(v, NULL, 10) != 0);
        } else if (strcmp(k, "runningTrayKeys") == 0) {
            MultiByteToWideChar(CP_UTF8, 0, v, -1, out_st->running_tray_keys, ARRAYSIZE(out_st->running_tray_keys));
        }
    }
    free(buf);
    return TRUE;
}

const wchar_t *as_settings_about_notice_text(void)
{
    return L"AquaShell \x662F\x4E00\x4E2A\x72EC\x7ACB\x7684\x5F00\x6E90\x9879\x76EE\xFF0C"
           L"\x7528\x4E8E\x5728 Windows \x4E0A\x63D0\x4F9B\x63A5\x8FD1 macOS \x7684\x684C\x9762\x4EA4\x4E92\x3002"
           L"\x5B83\x4E0E Apple Inc. \x6CA1\x6709\x4EFB\x4F55\x4ECE\x5C5E\x6216\x5408\x4F5C\x5173\x7CFB\x3002"
           L"macOS\x3001Mac \x548C Apple \x662F Apple Inc. \x7684\x5546\x6807\x3002"
           L"\x672C\x5E94\x7528\x4E0D\x5305\x542B Apple \x7684\x4E13\x6709\x5B57\x4F53\x3001\x56FE\x6807\x6216\x7CFB\x7EDF\x7EC4\x4EF6\x3002";
}
