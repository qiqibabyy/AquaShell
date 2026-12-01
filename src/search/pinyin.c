#include "pinyin.h"
#include "../core/paths.h"
#include "../core/log.h"
#include <stdlib.h>
#include <string.h>
#include <wctype.h>
#include <wchar.h>

enum {
    AS_CJK_FIRST = 0x4E00,
    AS_CJK_LAST  = 0x9FFF,
    AS_CJK_COUNT = (AS_CJK_LAST - AS_CJK_FIRST + 1),
    AS_PINYIN_RES_ID = 101
};

static char **g_syllables = NULL;
static char *g_syllable_blob = NULL;
static uint16_t g_syllable_count = 0;
static uint16_t *g_cjk_map = NULL;
static BOOL g_loaded = FALSE;

void as_pinyin_shutdown(void)
{
    free(g_syllables);
    free(g_syllable_blob);
    free(g_cjk_map);
    g_syllables = NULL;
    g_syllable_blob = NULL;
    g_syllable_count = 0;
    g_cjk_map = NULL;
    g_loaded = FALSE;
}

BOOL as_pinyin_is_loaded(void)
{
    return g_loaded;
}

BOOL as_pinyin_init_from_memory(const uint8_t *data, size_t len)
{
    if (!data || len < 5 + (size_t)AS_CJK_COUNT * 2) return FALSE;
    if (data[0] != 'P' || data[1] != 'Y' || data[2] != '1') return FALSE;

    uint16_t count = (uint16_t)((uint16_t)data[3] | ((uint16_t)data[4] << 8));
    if (count == 0) return FALSE;

    /* Scan null-terminated syllable strings */
    size_t pos = 5;
    size_t blob_start = pos;
    for (uint16_t i = 0; i < count; i++) {
        while (pos < len && data[pos] != 0) pos++;
        if (pos >= len) return FALSE;
        pos++; /* skip NUL */
    }
    size_t blob_len = pos - blob_start;
    size_t map_bytes = (size_t)AS_CJK_COUNT * 2;
    if (pos + map_bytes > len) return FALSE;

    char *blob = (char *)malloc(blob_len);
    char **ptrs = (char **)malloc((size_t)count * sizeof(char *));
    uint16_t *map = (uint16_t *)malloc(map_bytes);
    if (!blob || !ptrs || !map) {
        free(blob);
        free(ptrs);
        free(map);
        return FALSE;
    }

    memcpy(blob, data + blob_start, blob_len);
    size_t cur = 0;
    for (uint16_t i = 0; i < count; i++) {
        ptrs[i] = blob + cur;
        cur += strlen(ptrs[i]) + 1;
    }

    const uint8_t *mp = data + pos;
    for (size_t i = 0; i < AS_CJK_COUNT; i++) {
        uint16_t id = (uint16_t)((uint16_t)mp[i * 2] | ((uint16_t)mp[i * 2 + 1] << 8));
        map[i] = (id < count) ? id : 0;
    }

    as_pinyin_shutdown();
    g_syllable_blob = blob;
    g_syllables = ptrs;
    g_syllable_count = count;
    g_cjk_map = map;
    g_loaded = TRUE;
    return TRUE;
}

BOOL as_pinyin_init_from_file(const wchar_t *path)
{
    if (!path || !path[0]) return FALSE;
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return FALSE;

    LARGE_INTEGER sz = {0};
    BOOL ok = FALSE;
    if (GetFileSizeEx(h, &sz) && sz.QuadPart > 5 && sz.QuadPart < 2 * 1024 * 1024) {
        size_t len = (size_t)sz.QuadPart;
        uint8_t *buf = (uint8_t *)malloc(len);
        if (buf) {
            DWORD got = 0;
            if (ReadFile(h, buf, (DWORD)len, &got, NULL) && got == (DWORD)len) {
                ok = as_pinyin_init_from_memory(buf, len);
            }
            free(buf);
        }
    }
    CloseHandle(h);
    return ok;
}

BOOL as_pinyin_init_default(void)
{
    if (g_loaded) return TRUE;

    /* 1. Try embedded RCDATA resource (zero external file dependency) */
    HMODULE self = GetModuleHandleW(NULL);
    HRSRC res = FindResourceW(self, MAKEINTRESOURCEW(AS_PINYIN_RES_ID), RT_RCDATA);
    if (res) {
        DWORD sz = SizeofResource(self, res);
        HGLOBAL hglob = LoadResource(self, res);
        const uint8_t *ptr = hglob ? (const uint8_t *)LockResource(hglob) : NULL;
        if (ptr && sz > 0 && as_pinyin_init_from_memory(ptr, (size_t)sz)) {
            return TRUE;
        }
    }

    /* 2. Fallback to assets\pinyin.bin alongside exe */
    wchar_t path[AS_PATH_CAP];
    if (as_paths_asset_file(L"pinyin.bin", path, ARRAYSIZE(path))) {
        if (as_pinyin_init_from_file(path)) return TRUE;
    }

    as_log_warn("Pinyin table unavailable; falling back to direct text matching");
    return FALSE;
}

BOOL as_pinyin_is_cjk(wchar_t c)
{
    return (c >= AS_CJK_FIRST && c <= AS_CJK_LAST) ? TRUE : FALSE;
}

const char *as_pinyin_get(wchar_t c)
{
    if (!g_loaded || !g_cjk_map || !g_syllables) return NULL;
    if (c < AS_CJK_FIRST || c > AS_CJK_LAST) return NULL;
    uint16_t id = g_cjk_map[c - AS_CJK_FIRST];
    if (id == 0 || id >= g_syllable_count) return NULL;
    return g_syllables[id];
}

static wchar_t lower_w(wchar_t c)
{
    if (c >= L'A' && c <= L'Z') return (wchar_t)(c + (L'a' - L'A'));
    return (wchar_t)towlower((wint_t)c);
}

static BOOL is_alnum_w(wchar_t c)
{
    if ((c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') || (c >= L'0' && c <= L'9')) return TRUE;
    return iswalnum((wint_t)c) != 0;
}

static BOOL is_compact_skip(wchar_t c)
{
    return c == L' ' || c == L'\t' || c == L'\r' || c == L'\n' || c == L'-' || c == L'_' || iswspace((wint_t)c);
}

static void compact_wide(const wchar_t *src, wchar_t *dst, size_t cap)
{
    if (!dst || cap == 0) return;
    size_t out = 0;
    if (src) {
        for (size_t i = 0; src[i] && out + 1 < cap; i++) {
            if (!is_compact_skip(src[i])) {
                dst[out++] = src[i];
            }
        }
    }
    dst[out] = 0;
}

void as_pinyin_build_key(const wchar_t *name, AsPinyinKey *out_key)
{
    if (!out_key) return;
    memset(out_key, 0, sizeof(*out_key));
    if (!name || !name[0]) return;

    size_t lpos = 0;
    size_t fpos = 0;
    size_t ipos = 0;
    BOOL in_word = FALSE;

    for (size_t i = 0; name[i]; i++) {
        wchar_t ch = name[i];
        wchar_t lch = lower_w(ch);

        if (lpos + 1 < ARRAYSIZE(out_key->lower)) {
            out_key->lower[lpos++] = lch;
        }

        const char *py = as_pinyin_get(ch);
        if (py && py[0]) {
            for (const char *p = py; *p && fpos + 1 < ARRAYSIZE(out_key->full); p++) {
                out_key->full[fpos++] = (wchar_t)(unsigned char)*p;
            }
            if (ipos + 1 < ARRAYSIZE(out_key->initials)) {
                out_key->initials[ipos++] = (wchar_t)(unsigned char)py[0];
            }
            in_word = FALSE;
        } else {
            if (!is_compact_skip(lch) && fpos + 1 < ARRAYSIZE(out_key->full)) {
                out_key->full[fpos++] = lch;
            }
            if (as_pinyin_is_cjk(ch)) {
                in_word = FALSE;
            } else if (is_alnum_w(ch)) {
                if (!in_word && ipos + 1 < ARRAYSIZE(out_key->initials)) {
                    out_key->initials[ipos++] = lch;
                }
                in_word = TRUE;
            } else {
                in_word = FALSE;
            }
        }
    }

    out_key->lower[lpos] = 0;
    out_key->full[fpos] = 0;
    out_key->initials[ipos] = 0;
}

void as_pinyin_normalize_query(const wchar_t *raw, wchar_t *out, size_t cap)
{
    if (!out || cap == 0) return;
    out[0] = 0;
    if (!raw || !raw[0]) return;

    const wchar_t *start = raw;
    while (*start && iswspace((wint_t)*start)) start++;

    size_t len = wcslen(start);
    while (len > 0 && iswspace((wint_t)start[len - 1])) len--;

    size_t n = (len < cap - 1) ? len : (cap - 1);
    for (size_t i = 0; i < n; i++) {
        out[i] = lower_w(start[i]);
    }
    out[n] = 0;
}

static BOOL is_pure_cjk_matching_initials(const wchar_t *name, const AsPinyinKey *key)
{
    size_t nlen = wcslen(name);
    if (nlen == 0 || nlen != wcslen(key->initials)) return FALSE;
    for (size_t i = 0; i < nlen; i++) {
        if (!as_pinyin_is_cjk(name[i])) return FALSE;
    }
    return TRUE;
}

static BOOL starts_with_w(const wchar_t *haystack, const wchar_t *prefix)
{
    size_t plen = wcslen(prefix);
    return wcsncmp(haystack, prefix, plen) == 0;
}

AsMatchResult as_pinyin_match(const wchar_t *name, const AsPinyinKey *key, const wchar_t *norm_query)
{
    AsMatchResult none = { 0, -1, 0 };
    if (!name || !key || !norm_query || !norm_query[0]) return none;

    size_t nlen = wcslen(name);
    size_t qlen = wcslen(norm_query);

    wchar_t compact_q[128];
    compact_wide(norm_query, compact_q, ARRAYSIZE(compact_q));
    size_t cqlen = wcslen(compact_q);

    if (wcscmp(key->lower, norm_query) == 0) {
        return (AsMatchResult){ 1000, 0, (int)nlen };
    }
    if (starts_with_w(key->lower, norm_query)) {
        return (AsMatchResult){ 900, 0, (int)qlen };
    }

    const wchar_t *sub = wcsstr(key->lower, norm_query);
    int idx = sub ? (int)(sub - key->lower) : -1;
    if (idx > 0 && !is_alnum_w(key->lower[idx - 1])) {
        return (AsMatchResult){ 800, idx, (int)qlen };
    }

    BOOL pure_cjk = is_pure_cjk_matching_initials(name, key);

    if (cqlen > 0) {
        if (starts_with_w(key->initials, compact_q)) {
            return (AsMatchResult){
                700,
                pure_cjk ? 0 : -1,
                pure_cjk ? (int)cqlen : 0
            };
        }
        if (starts_with_w(key->full, compact_q)) {
            return (AsMatchResult){ 650, -1, 0 };
        }
    }

    if (idx >= 0) {
        return (AsMatchResult){ 500, idx, (int)qlen };
    }

    if (cqlen >= 2) {
        const wchar_t *ii_ptr = wcsstr(key->initials, compact_q);
        if (ii_ptr) {
            int ii = (int)(ii_ptr - key->initials);
            return (AsMatchResult){
                400,
                pure_cjk ? ii : -1,
                pure_cjk ? (int)cqlen : 0
            };
        }
        if (wcsstr(key->full, compact_q) != NULL) {
            return (AsMatchResult){ 300, -1, 0 };
        }
    }

    return none;
}

static int find_recent_rank(const AsRecentConfig *recent, const AsAppEntry *app)
{
    if (!recent || !app || recent->count <= 0) return -1;
    for (int i = 0; i < recent->count; i++) {
        const wchar_t *rid = recent->app_ids[i];
        if (!rid[0]) continue;
        if (_wcsicmp(rid, app->id) == 0) return i;
        if (app->icon_source[0] && _wcsicmp(rid, app->icon_source) == 0) return i;
        if (app->launch_target[0] && _wcsicmp(rid, app->launch_target) == 0) return i;
        if (app->exe_path[0] && _wcsicmp(rid, app->exe_path) == 0) return i;
    }
    return -1;
}

typedef struct {
    AsAppMatch item;
    size_t name_len;
} SortableMatch;

static int cmp_app_matches(const void *a, const void *b)
{
    const SortableMatch *ma = (const SortableMatch *)a;
    const SortableMatch *mb = (const SortableMatch *)b;
    if (ma->item.match.score != mb->item.match.score) {
        return (mb->item.match.score > ma->item.match.score) ? 1 : -1;
    }
    if (ma->name_len != mb->name_len) {
        return (ma->name_len < mb->name_len) ? -1 : 1;
    }
    return (ma->item.app_index < mb->item.app_index) ? -1 : 1;
}

int as_search_match_apps(
    const AsAppEntry *apps,
    const AsPinyinKey *keys,
    int app_count,
    const wchar_t *query,
    const AsRecentConfig *recent,
    AsAppMatch *out_matches,
    int max_out)
{
    if (!apps || !keys || app_count <= 0 || !query || !out_matches || max_out <= 0) return 0;

    wchar_t norm[128];
    as_pinyin_normalize_query(query, norm, ARRAYSIZE(norm));
    if (!norm[0]) return 0;

    SortableMatch *buf = (SortableMatch *)malloc((size_t)app_count * sizeof(SortableMatch));
    if (!buf) return 0;

    int found = 0;
    for (int i = 0; i < app_count; i++) {
        AsMatchResult m = as_pinyin_match(apps[i].name, &keys[i], norm);
        if (m.score <= 0) continue;

        int rank = find_recent_rank(recent, &apps[i]);
        if (rank >= 0) {
            int bonus = 120 - rank * 5;
            if (bonus > 0) m.score += bonus;
        }

        buf[found].item.app_index = i;
        buf[found].item.match = m;
        buf[found].name_len = wcslen(apps[i].name);
        found++;
    }

    if (found > 1) {
        qsort(buf, (size_t)found, sizeof(SortableMatch), cmp_app_matches);
    }

    int count = found < max_out ? found : max_out;
    for (int i = 0; i < count; i++) {
        out_matches[i] = buf[i].item;
    }

    free(buf);
    return count;
}
