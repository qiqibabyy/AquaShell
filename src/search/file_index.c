#include "file_index.h"
#include "pinyin.h"
#include "../core/log.h"
#include <shlobj.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <wctype.h>

static const KNOWNFOLDERID k_kf_desktop = {
    0xB4BFCC3A, 0xDB2C, 0x424C, {0xB0, 0x29, 0x7F, 0xE9, 0x9A, 0x87, 0xC6, 0x41}
};
static const KNOWNFOLDERID k_kf_documents = {
    0xFDD39AD0, 0x238F, 0x46AF, {0xAD, 0xB4, 0x6C, 0x85, 0x48, 0x03, 0x69, 0xC7}
};
static const KNOWNFOLDERID k_kf_pictures = {
    0x33E28130, 0x4E1E, 0x4676, {0x83, 0x5A, 0x98, 0x39, 0x5C, 0x3B, 0xC3, 0xBB}
};
static const KNOWNFOLDERID k_kf_music = {
    0x4BD8D571, 0x6D19, 0x48D3, {0xBE, 0x97, 0x42, 0x22, 0x20, 0x08, 0x0E, 0x43}
};
static const KNOWNFOLDERID k_kf_videos = {
    0x18989B1D, 0x99B5, 0x455B, {0x84, 0x1C, 0xAB, 0x7C, 0x74, 0xE4, 0xDD, 0xFC}
};
static const KNOWNFOLDERID k_kf_downloads = {
    0x374DE290, 0x123F, 0x4565, {0x91, 0x64, 0x39, 0xC4, 0x92, 0x5E, 0x46, 0x7B}
};

static const wchar_t *const k_excluded_dirs[] = {
    L"node_modules", L".git", L".svn", L".hg", L".vs", L".idea",
    L"bin", L"obj", L"__pycache__", L".venv", L"venv",
    L"$RECYCLE.BIN", L"System Volume Information",
    L".gradle", L".m2", L"target", L"dist", L"build", L".next", L".cache"
};

BOOL as_file_index_resolve_root(const wchar_t *name, wchar_t *out_path, size_t cap)
{
    if (!name || !name[0] || !out_path || cap < 4) return FALSE;
    out_path[0] = 0;

    const KNOWNFOLDERID *kf = NULL;
    if (_wcsicmp(name, L"Desktop") == 0) kf = &k_kf_desktop;
    else if (_wcsicmp(name, L"Documents") == 0) kf = &k_kf_documents;
    else if (_wcsicmp(name, L"Pictures") == 0) kf = &k_kf_pictures;
    else if (_wcsicmp(name, L"Music") == 0) kf = &k_kf_music;
    else if (_wcsicmp(name, L"Videos") == 0) kf = &k_kf_videos;
    else if (_wcsicmp(name, L"Downloads") == 0) kf = &k_kf_downloads;

    if (kf) {
        PWSTR p = NULL;
        if (SUCCEEDED(SHGetKnownFolderPath(kf, KF_FLAG_DEFAULT, NULL, &p)) && p) {
            lstrcpynW(out_path, p, (int)cap);
            CoTaskMemFree(p);
            return out_path[0] != 0;
        }
        return FALSE;
    }

    /* Rooted drive path (C:\...) or UNC path (\\server\share) */
    if ((iswalpha(name[0]) && name[1] == L':' && (name[2] == L'\\' || name[2] == L'/' || name[2] == 0)) ||
        (name[0] == L'\\' && name[1] == L'\\')) {
        lstrcpynW(out_path, name, (int)cap);
        size_t len = wcslen(out_path);
        while (len > 3 && (out_path[len - 1] == L'\\' || out_path[len - 1] == L'/')) {
            out_path[--len] = 0;
        }
        return TRUE;
    }
    return FALSE;
}

BOOL as_file_index_is_excluded_dir(const wchar_t *dir_name)
{
    if (!dir_name || !dir_name[0]) return TRUE;
    if (dir_name[0] == L'.') return TRUE;
    for (size_t i = 0; i < ARRAYSIZE(k_excluded_dirs); i++) {
        if (_wcsicmp(dir_name, k_excluded_dirs[i]) == 0) return TRUE;
    }
    return FALSE;
}

void as_file_index_init(AsFileIndex *idx)
{
    if (!idx) return;
    memset(idx, 0, sizeof(*idx));
}

void as_file_index_free(AsFileIndex *idx)
{
    if (!idx) return;
    free(idx->entries);
    free(idx->pool);
    memset(idx, 0, sizeof(*idx));
}

static BOOL fi_append(AsFileIndex *idx, const wchar_t *full_path, size_t full_len, size_t name_offset, BOOL is_dir)
{
    if (full_len == 0 || full_len >= AS_PATH_CAP || full_len > 65530) return TRUE;
    if (idx->pool_len + full_len + 1 > 0x3FFFFFFFu) return FALSE;

    if (idx->count >= idx->cap) {
        int next_cap = idx->cap ? idx->cap * 2 : 2048;
        AsFileIndexEntry *next = (AsFileIndexEntry *)realloc(idx->entries, (size_t)next_cap * sizeof(AsFileIndexEntry));
        if (!next) return FALSE;
        idx->entries = next;
        idx->cap = next_cap;
    }

    if (idx->pool_len + full_len + 1 > idx->pool_cap) {
        size_t next_cap = idx->pool_cap ? idx->pool_cap * 2 : 131072;
        while (next_cap < idx->pool_len + full_len + 1) next_cap *= 2;
        wchar_t *next_pool = (wchar_t *)realloc(idx->pool, next_cap * sizeof(wchar_t));
        if (!next_pool) return FALSE;
        idx->pool = next_pool;
        idx->pool_cap = next_cap;
    }

    AsFileIndexEntry *e = &idx->entries[idx->count++];
    e->path_offset = (uint32_t)idx->pool_len;
    e->path_len = (uint16_t)full_len;
    e->name_offset = (uint16_t)name_offset;
    e->is_dir = is_dir ? 1 : 0;

    memcpy(idx->pool + idx->pool_len, full_path, full_len * sizeof(wchar_t));
    idx->pool[idx->pool_len + full_len] = 0;
    idx->pool_len += full_len + 1;
    return TRUE;
}

static BOOL fi_walk(AsFileIndex *idx, const wchar_t *dir, int level, int max_depth, int max_entries)
{
    if (idx->count >= max_entries) return FALSE;

    wchar_t pattern[AS_PATH_CAP + 8];
    size_t dlen = wcslen(dir);
    if (dlen == 0 || dlen + 4 >= ARRAYSIZE(pattern)) return TRUE;

    BOOL has_slash = (dir[dlen - 1] == L'\\' || dir[dlen - 1] == L'/');
    if (has_slash) swprintf(pattern, ARRAYSIZE(pattern), L"%ls*", dir);
    else swprintf(pattern, ARRAYSIZE(pattern), L"%ls\\*", dir);

    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileExW(pattern, FindExInfoBasic, &fd, FindExSearchNameMatch, NULL, FIND_FIRST_EX_LARGE_FETCH);
    if (h == INVALID_HANDLE_VALUE) return TRUE;

    /* Collect subdirs so FindClose runs before recursing (keeps open search handle count tiny) */
    wchar_t **subdirs = NULL;
    int sub_count = 0;
    int sub_cap = 0;
    BOOL ok = TRUE;

    do {
        const wchar_t *name = fd.cFileName;
        if (name[0] == L'.' && (name[1] == 0 || (name[1] == L'.' && name[2] == 0))) continue;
        if (fd.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) continue;

        BOOL is_dir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        if (is_dir) {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) continue;
            if (as_file_index_is_excluded_dir(name)) continue;
        }

        if (idx->count >= max_entries) {
            ok = FALSE;
            break;
        }

        wchar_t full[AS_PATH_CAP];
        int n = has_slash
            ? swprintf(full, ARRAYSIZE(full), L"%ls%ls", dir, name)
            : swprintf(full, ARRAYSIZE(full), L"%ls\\%ls", dir, name);
        if (n <= 0 || (size_t)n >= ARRAYSIZE(full)) continue;

        size_t name_off = (size_t)n - wcslen(name);
        if (!fi_append(idx, full, (size_t)n, name_off, is_dir)) {
            ok = FALSE;
            break;
        }

        if (is_dir && level + 1 < max_depth) {
            if (sub_count >= sub_cap) {
                int next_cap = sub_cap ? sub_cap * 2 : 32;
                wchar_t **ns = (wchar_t **)realloc(subdirs, (size_t)next_cap * sizeof(wchar_t *));
                if (ns) {
                    subdirs = ns;
                    sub_cap = next_cap;
                }
            }
            if (sub_count < sub_cap) {
                wchar_t *copy = (wchar_t *)malloc(((size_t)n + 1) * sizeof(wchar_t));
                if (copy) {
                    memcpy(copy, full, ((size_t)n + 1) * sizeof(wchar_t));
                    subdirs[sub_count++] = copy;
                }
            }
        }
    } while (FindNextFileW(h, &fd));

    FindClose(h);

    for (int i = 0; i < sub_count; i++) {
        if (ok && !fi_walk(idx, subdirs[i], level + 1, max_depth, max_entries)) {
            ok = FALSE;
        }
        free(subdirs[i]);
    }
    free(subdirs);
    return ok;
}

BOOL as_file_index_build(AsFileIndex *idx, const AsSpotlightConfig *cfg)
{
    if (!idx || !cfg) return FALSE;
    as_file_index_free(idx);
    if (!cfg->search_files) return TRUE;

    int depth = cfg->search_depth;
    if (depth < 1) depth = 1;
    if (depth > 8) depth = 8;
    int max_entries = cfg->max_index_entries;
    if (max_entries < 1000) max_entries = 1000;
    if (max_entries > 500000) max_entries = 500000;

    wchar_t resolved[AS_MAX_SPOTLIGHT_PATHS][AS_PATH_CAP];
    int rcount = 0;

    for (int i = 0; i < cfg->path_count && i < AS_MAX_SPOTLIGHT_PATHS; i++) {
        wchar_t path[AS_PATH_CAP];
        if (!as_file_index_resolve_root(cfg->paths[i], path, ARRAYSIZE(path))) continue;
        DWORD attrs = GetFileAttributesW(path);
        if (attrs == INVALID_FILE_ATTRIBUTES || !(attrs & FILE_ATTRIBUTE_DIRECTORY)) continue;

        BOOL dup = FALSE;
        for (int j = 0; j < rcount; j++) {
            if (_wcsicmp(resolved[j], path) == 0) { dup = TRUE; break; }
        }
        if (!dup) {
            lstrcpynW(resolved[rcount++], path, AS_PATH_CAP);
        }
    }

    BOOL truncated = FALSE;
    for (int i = 0; i < rcount; i++) {
        if (!fi_walk(idx, resolved[i], 0, depth, max_entries)) {
            truncated = TRUE;
            break;
        }
    }
    idx->truncated = truncated;

    FILETIME ft = {0};
    GetSystemTimeAsFileTime(&ft);
    idx->built_filetime = ((ULONGLONG)ft.dwHighDateTime << 32) | (ULONGLONG)ft.dwLowDateTime;
    return TRUE;
}

typedef struct {
    DWORD magic;
    DWORD version;
    DWORD count;
    DWORD truncated;
    uint64_t pool_wchars;
    uint64_t built_filetime;
} AsFileIndexHeader;

enum {
    AS_FILE_INDEX_MAGIC = 0x58465341u, /* 'ASFX' */
    AS_FILE_INDEX_VERSION = 1u
};

BOOL as_file_index_save_cache(const AsFileIndex *idx, const wchar_t *cache_path)
{
    if (!idx || !cache_path || !cache_path[0]) return FALSE;

    wchar_t tmp_path[AS_PATH_CAP + 16];
    swprintf(tmp_path, ARRAYSIZE(tmp_path), L"%ls.tmp.%lu", cache_path, (unsigned long)GetCurrentProcessId());

    HANDLE h = CreateFileW(tmp_path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return FALSE;

    AsFileIndexHeader hdr;
    hdr.magic = AS_FILE_INDEX_MAGIC;
    hdr.version = AS_FILE_INDEX_VERSION;
    hdr.count = (DWORD)idx->count;
    hdr.truncated = idx->truncated ? 1u : 0u;
    hdr.pool_wchars = (uint64_t)idx->pool_len;
    hdr.built_filetime = (uint64_t)idx->built_filetime;

    DWORD wr = 0;
    BOOL ok = WriteFile(h, &hdr, (DWORD)sizeof(hdr), &wr, NULL) && wr == sizeof(hdr);

    if (ok && idx->count > 0) {
        size_t ebytes = (size_t)idx->count * sizeof(AsFileIndexEntry);
        const uint8_t *p = (const uint8_t *)idx->entries;
        size_t left = ebytes;
        while (ok && left > 0) {
            DWORD chunk = (left > 16u * 1024u * 1024u) ? (16u * 1024u * 1024u) : (DWORD)left;
            ok = WriteFile(h, p, chunk, &wr, NULL) && wr == chunk;
            p += chunk;
            left -= chunk;
        }
    }
    if (ok && idx->pool_len > 0) {
        size_t pbytes = idx->pool_len * sizeof(wchar_t);
        const uint8_t *p = (const uint8_t *)idx->pool;
        size_t left = pbytes;
        while (ok && left > 0) {
            DWORD chunk = (left > 16u * 1024u * 1024u) ? (16u * 1024u * 1024u) : (DWORD)left;
            ok = WriteFile(h, p, chunk, &wr, NULL) && wr == chunk;
            p += chunk;
            left -= chunk;
        }
    }
    CloseHandle(h);

    if (!ok) {
        DeleteFileW(tmp_path);
        return FALSE;
    }
    if (!MoveFileExW(tmp_path, cache_path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(tmp_path);
        return FALSE;
    }
    return TRUE;
}

BOOL as_file_index_load_cache(AsFileIndex *idx, const wchar_t *cache_path)
{
    if (!idx || !cache_path || !cache_path[0]) return FALSE;
    as_file_index_free(idx);

    HANDLE h = CreateFileW(cache_path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE,
        NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return FALSE;

    AsFileIndexHeader hdr = {0};
    DWORD rd = 0;
    if (!ReadFile(h, &hdr, (DWORD)sizeof(hdr), &rd, NULL) || rd != sizeof(hdr) ||
        hdr.magic != AS_FILE_INDEX_MAGIC ||
        hdr.version != AS_FILE_INDEX_VERSION ||
        hdr.count > 500000u ||
        hdr.pool_wchars > 200000000u) {
        CloseHandle(h);
        return FALSE;
    }

    if (hdr.count == 0 || hdr.pool_wchars == 0) {
        idx->truncated = hdr.truncated != 0;
        idx->built_filetime = hdr.built_filetime;
        CloseHandle(h);
        return TRUE;
    }

    AsFileIndexEntry *entries = (AsFileIndexEntry *)malloc((size_t)hdr.count * sizeof(AsFileIndexEntry));
    wchar_t *pool = (wchar_t *)malloc(((size_t)hdr.pool_wchars + 1) * sizeof(wchar_t));
    if (!entries || !pool) {
        free(entries);
        free(pool);
        CloseHandle(h);
        return FALSE;
    }

    BOOL ok = TRUE;
    {
        size_t ebytes = (size_t)hdr.count * sizeof(AsFileIndexEntry);
        uint8_t *p = (uint8_t *)entries;
        size_t left = ebytes;
        while (ok && left > 0) {
            DWORD chunk = (left > 16u * 1024u * 1024u) ? (16u * 1024u * 1024u) : (DWORD)left;
            ok = ReadFile(h, p, chunk, &rd, NULL) && rd == chunk;
            p += chunk;
            left -= chunk;
        }
    }
    {
        size_t pbytes = (size_t)hdr.pool_wchars * sizeof(wchar_t);
        uint8_t *p = (uint8_t *)pool;
        size_t left = pbytes;
        while (ok && left > 0) {
            DWORD chunk = (left > 16u * 1024u * 1024u) ? (16u * 1024u * 1024u) : (DWORD)left;
            ok = ReadFile(h, p, chunk, &rd, NULL) && rd == chunk;
            p += chunk;
            left -= chunk;
        }
    }
    CloseHandle(h);

    if (!ok) {
        free(entries);
        free(pool);
        return FALSE;
    }

    pool[hdr.pool_wchars] = 0;

    /* Validate bounds to prevent out-of-range reads from corrupted cache */
    for (DWORD i = 0; i < hdr.count; i++) {
        uint64_t end = (uint64_t)entries[i].path_offset + (uint64_t)entries[i].path_len;
        if (end >= hdr.pool_wchars || entries[i].name_offset > entries[i].path_len) {
            free(entries);
            free(pool);
            return FALSE;
        }
        pool[end] = 0;
    }

    idx->entries = entries;
    idx->count = (int)hdr.count;
    idx->cap = (int)hdr.count;
    idx->pool = pool;
    idx->pool_len = (size_t)hdr.pool_wchars;
    idx->pool_cap = (size_t)hdr.pool_wchars + 1;
    idx->truncated = hdr.truncated != 0;
    idx->built_filetime = hdr.built_filetime;
    return TRUE;
}

BOOL as_file_index_build_and_save_cache(const AsSpotlightConfig *cfg, const wchar_t *cache_path, int *out_count, BOOL *out_truncated)
{
    if (out_count) *out_count = 0;
    if (out_truncated) *out_truncated = FALSE;
    if (!cfg || !cache_path || !cache_path[0]) return FALSE;

    AsFileIndex idx;
    as_file_index_init(&idx);
    ULONGLONG t0 = GetTickCount64();
    BOOL ok = as_file_index_build(&idx, cfg);
    if (ok) {
        ok = as_file_index_save_cache(&idx, cache_path);
        ULONGLONG dt = GetTickCount64() - t0;
        as_log_info("File index cached: %d entries in %llu ms%s",
            idx.count, (unsigned long long)dt, idx.truncated ? " (limit reached)" : "");
        if (out_count) *out_count = idx.count;
        if (out_truncated) *out_truncated = idx.truncated;
    }
    as_file_index_free(&idx);
    return ok;
}

static int find_substring_ci(const wchar_t *hay, size_t hay_len, const wchar_t *needle_lower, size_t needle_len)
{
    if (needle_len == 0 || needle_len > hay_len) return -1;
    size_t limit = hay_len - needle_len;
    wchar_t first = needle_lower[0];
    for (size_t i = 0; i <= limit; i++) {
        if (towlower(hay[i]) == first) {
            size_t j = 1;
            while (j < needle_len && towlower(hay[i + j]) == needle_lower[j]) j++;
            if (j == needle_len) return (int)i;
        }
    }
    return -1;
}

static BOOL is_ascii_alpha_str(const wchar_t *s, size_t len)
{
    if (len == 0) return FALSE;
    for (size_t i = 0; i < len; i++) {
        if (!((s[i] >= L'a' && s[i] <= L'z') || (s[i] >= L'A' && s[i] <= L'Z'))) return FALSE;
    }
    return TRUE;
}

static BOOL has_cjk_char(const wchar_t *s, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        if (as_pinyin_is_cjk(s[i])) return TRUE;
    }
    return FALSE;
}

/* Lightweight pinyin initials match for CJK filenames (PRD section 10: "文件名也可考虑拼音") */
static BOOL match_filename_pinyin_initials(const wchar_t *name, size_t name_len,
    const wchar_t *q_lower, size_t q_len, int *out_hl_start, int *out_hl_len)
{
    wchar_t initials[128];
    int char_map[128];
    size_t ilen = 0;
    BOOL new_word = TRUE;

    for (size_t i = 0; i < name_len && ilen + 1 < ARRAYSIZE(initials); i++) {
        wchar_t c = name[i];
        if (as_pinyin_is_cjk(c)) {
            const char *py = as_pinyin_get(c);
            if (py && py[0]) {
                initials[ilen] = (wchar_t)py[0];
                char_map[ilen] = (int)i;
                ilen++;
            }
            new_word = TRUE;
        } else if (iswalnum(c)) {
            if (new_word) {
                initials[ilen] = (wchar_t)towlower(c);
                char_map[ilen] = (int)i;
                ilen++;
            }
            new_word = FALSE;
        } else {
            new_word = TRUE;
        }
    }
    initials[ilen] = 0;
    if (q_len > ilen) return FALSE;

    int pos = find_substring_ci(initials, ilen, q_lower, q_len);
    if (pos < 0) return FALSE;

    if (out_hl_start) *out_hl_start = char_map[pos];
    if (out_hl_len) *out_hl_len = (char_map[pos + q_len - 1] - char_map[pos]) + 1;
    return TRUE;
}

int as_file_index_query(const AsFileIndex *idx, const wchar_t *query, AsFileHit *out_hits, int max_out)
{
    if (!idx || !query || !out_hits || max_out <= 0 || idx->count <= 0) return 0;

    /* Trim query */
    const wchar_t *qs = query;
    while (*qs && iswspace(*qs)) qs++;
    size_t qlen = wcslen(qs);
    while (qlen > 0 && iswspace(qs[qlen - 1])) qlen--;
    if (qlen < 2) return 0;

    wchar_t q_lower[128];
    if (qlen >= ARRAYSIZE(q_lower)) qlen = ARRAYSIZE(q_lower) - 1;
    for (size_t i = 0; i < qlen; i++) q_lower[i] = (wchar_t)towlower(qs[i]);
    q_lower[qlen] = 0;

    BOOL allow_pinyin = as_pinyin_is_loaded() && is_ascii_alpha_str(q_lower, qlen);
    int out_count = 0;

    for (int i = 0; i < idx->count; i++) {
        const AsFileIndexEntry *e = &idx->entries[i];
        const wchar_t *full = idx->pool + e->path_offset;
        const wchar_t *name = full + e->name_offset;
        size_t name_len = (size_t)(e->path_len - e->name_offset);

        int score = 0;
        int hl_start = -1;
        int hl_len = 0;

        int pos = find_substring_ci(name, name_len, q_lower, qlen);
        if (pos >= 0) {
            score = (pos == 0) ? 300 : 150;
            if (name_len == qlen) score += 200;
            else if (pos == 0 && name_len > qlen && name[qlen] == L'.') score += 150;
            int len_pen = (int)(name_len > 100 ? 100 : name_len);
            score -= len_pen;
            hl_start = pos;
            hl_len = (int)qlen;
        } else if (allow_pinyin && has_cjk_char(name, name_len)) {
            int p_start = -1, p_len = 0;
            if (match_filename_pinyin_initials(name, name_len, q_lower, qlen, &p_start, &p_len)) {
                score = (p_start == 0) ? 220 : 120;
                int len_pen = (int)(name_len > 100 ? 100 : name_len);
                score -= len_pen;
                hl_start = p_start;
                hl_len = p_len;
            }
        }

        if (score <= 0) continue;

        /* Insertion sort into top-K out_hits (max_out is small, typically 5) */
        int ins = out_count;
        while (ins > 0) {
            const AsFileHit *prev = &out_hits[ins - 1];
            BOOL better = (score > prev->score) ||
                          (score == prev->score && (size_t)e->path_len < wcslen(prev->path));
            if (!better) break;
            if (ins < max_out) out_hits[ins] = out_hits[ins - 1];
            ins--;
        }

        if (ins < max_out) {
            AsFileHit *dst = &out_hits[ins];
            lstrcpynW(dst->path, full, ARRAYSIZE(dst->path));
            dst->name_start = (int)e->name_offset;
            dst->is_dir = e->is_dir != 0;
            dst->score = score;
            dst->highlight_start = hl_start;
            dst->highlight_length = hl_len;
            if (out_count < max_out) out_count++;
        }
    }

    return out_count;
}
