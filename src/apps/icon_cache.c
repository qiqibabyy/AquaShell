#include "icon_cache.h"
#include "../core/paths.h"
#include <bcrypt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

static BOOL g_pruned_this_session = FALSE;

BOOL as_icon_cache_build_path(const wchar_t *source, int size_px, wchar_t *out_path, size_t cap)
{
    if (!source || !source[0] || size_px <= 0 || !out_path || cap < 32) return FALSE;
    out_path[0] = 0;

    wchar_t expanded[AS_PATH_CAP];
    DWORD exp_len = ExpandEnvironmentStringsW(source, expanded, ARRAYSIZE(expanded));
    const wchar_t *effective = (exp_len > 0 && exp_len < ARRAYSIZE(expanded)) ? expanded : source;

    wchar_t key_wide[AS_PATH_CAP + 32];
    if (swprintf(key_wide, ARRAYSIZE(key_wide), L"%ls|%d", effective, size_px) <= 0) return FALSE;
    CharLowerBuffW(key_wide, lstrlenW(key_wide));

    BYTE utf8[(AS_PATH_CAP + 32) * 3];
    int utf8_len = WideCharToMultiByte(CP_UTF8, 0, key_wide, -1, (char *)utf8, sizeof(utf8), NULL, NULL);
    if (utf8_len <= 1) return FALSE;

    BCRYPT_ALG_HANDLE alg = NULL;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA1_ALGORITHM, NULL, 0) < 0 || !alg) {
        return FALSE;
    }

    BYTE digest[20] = {0};
    NTSTATUS status = BCryptHash(alg, NULL, 0, utf8, (ULONG)(utf8_len - 1), digest, sizeof(digest));
    BCryptCloseAlgorithmProvider(alg, 0);
    if (status < 0) return FALSE;

    wchar_t hex24[25];
    for (int i = 0; i < 12; i++) {
        swprintf(hex24 + i * 2, 3, L"%02X", (unsigned)digest[i]);
    }
    hex24[24] = 0;

    wchar_t dir[AS_PATH_CAP];
    if (!as_paths_icon_cache_dir(dir, ARRAYSIZE(dir), TRUE)) return FALSE;

    int written = swprintf(out_path, cap, L"%ls\\%ls.png", dir, hex24);
    return written > 0 && (size_t)written < cap;
}

static BOOL is_cache_file_fresh(const wchar_t *path)
{
    WIN32_FILE_ATTRIBUTE_DATA fad = {0};
    if (!GetFileAttributesExW(path, GetFileExInfoStandard, &fad)) return FALSE;
    if (fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) return FALSE;
    if (fad.nFileSizeHigh == 0 && fad.nFileSizeLow < 64) return FALSE;

    FILETIME now_ft = {0};
    GetSystemTimeAsFileTime(&now_ft);

    ULARGE_INTEGER now_ui, file_ui;
    now_ui.LowPart = now_ft.dwLowDateTime;
    now_ui.HighPart = now_ft.dwHighDateTime;
    file_ui.LowPart = fad.ftLastWriteTime.dwLowDateTime;
    file_ui.HighPart = fad.ftLastWriteTime.dwHighDateTime;

    const ULONGLONG ttl_7d = 7ULL * 24ULL * 3600ULL * 10000000ULL;
    if (now_ui.QuadPart > file_ui.QuadPart && (now_ui.QuadPart - file_ui.QuadPart) > ttl_7d) {
        return FALSE;
    }
    return TRUE;
}

typedef struct {
    ULONGLONG write_ticks;
    wchar_t filename[128];
} CacheFileEntry;

static int cmp_cache_newest_first(const void *a, const void *b)
{
    const CacheFileEntry *fa = (const CacheFileEntry *)a;
    const CacheFileEntry *fb = (const CacheFileEntry *)b;
    if (fa->write_ticks > fb->write_ticks) return -1;
    if (fa->write_ticks < fb->write_ticks) return 1;
    return 0;
}

void as_icon_cache_prune(void)
{
    wchar_t dir[AS_PATH_CAP];
    if (!as_paths_icon_cache_dir(dir, ARRAYSIZE(dir), FALSE)) return;

    wchar_t pattern[AS_PATH_CAP];
    if (swprintf(pattern, ARRAYSIZE(pattern), L"%ls\\*.png", dir) <= 0) return;

    WIN32_FIND_DATAW fd = {0};
    HANDLE hfind = FindFirstFileW(pattern, &fd);
    if (hfind == INVALID_HANDLE_VALUE) return;

    size_t cap = 640;
    size_t count = 0;
    CacheFileEntry *entries = (CacheFileEntry *)malloc(cap * sizeof(CacheFileEntry));
    if (!entries) {
        FindClose(hfind);
        return;
    }

    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        if (count == cap) {
            size_t next_cap = cap * 2;
            CacheFileEntry *grown = (CacheFileEntry *)realloc(entries, next_cap * sizeof(CacheFileEntry));
            if (!grown) break;
            entries = grown;
            cap = next_cap;
        }
        ULARGE_INTEGER ui;
        ui.LowPart = fd.ftLastWriteTime.dwLowDateTime;
        ui.HighPart = fd.ftLastWriteTime.dwHighDateTime;
        entries[count].write_ticks = ui.QuadPart;
        lstrcpynW(entries[count].filename, fd.cFileName, ARRAYSIZE(entries[count].filename));
        count++;
    } while (FindNextFileW(hfind, &fd));

    FindClose(hfind);

    if (count > AS_ICON_CACHE_MAX_FILES) {
        qsort(entries, count, sizeof(entries[0]), cmp_cache_newest_first);
        for (size_t i = AS_ICON_CACHE_MAX_FILES; i < count; i++) {
            wchar_t full[AS_PATH_CAP];
            if (swprintf(full, ARRAYSIZE(full), L"%ls\\%ls", dir, entries[i].filename) > 0) {
                DeleteFileW(full);
            }
        }
    }

    free(entries);
}

AsBitmap *as_icon_cache_load(const wchar_t *source, const wchar_t *fallback_icon_file, int icon_index, int size_px)
{
    int desired = size_px > 0 ? size_px : 256;
    wchar_t cache_path[AS_PATH_CAP] = {0};
    BOOL has_cache_key = (source && source[0]) &&
                         as_icon_cache_build_path(source, desired, cache_path, ARRAYSIZE(cache_path));

    if (has_cache_key && is_cache_file_fresh(cache_path)) {
        AsBitmap *cached = as_bitmap_load_file(cache_path);
        if (cached) return cached;
    }

    AsBitmap *extracted = as_bitmap_load_shell(source, fallback_icon_file, icon_index, desired);
    if (extracted && has_cache_key && !as_paths_has_data_override()) {
        as_bitmap_save_png_file(extracted, cache_path);
        if (!g_pruned_this_session) {
            g_pruned_this_session = TRUE;
            as_icon_cache_prune();
        }
    }
    return extracted;
}

AsBitmap *as_icon_cache_load_sta(const wchar_t *source, const wchar_t *fallback_icon_file, int icon_index, int size_px)
{
    int desired = size_px > 0 ? size_px : 256;
    wchar_t cache_path[AS_PATH_CAP] = {0};
    BOOL has_cache_key = (source && source[0]) &&
                         as_icon_cache_build_path(source, desired, cache_path, ARRAYSIZE(cache_path));

    if (has_cache_key && is_cache_file_fresh(cache_path)) {
        AsBitmap *cached = as_bitmap_load_file_sta(cache_path);
        if (cached) return cached;
    }

    AsBitmap *extracted = as_bitmap_load_shell_sta(source, fallback_icon_file, icon_index, desired);
    if (extracted && has_cache_key && !as_paths_has_data_override()) {
        as_bitmap_save_png_file_sta(extracted, cache_path);
    }
    return extracted;
}
