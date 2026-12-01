#ifndef AQUASHELL_SEARCH_PINYIN_H
#define AQUASHELL_SEARCH_PINYIN_H

#include "../native/win32_common.h"
#include "../apps/app_catalog.h"
#include "../core/config.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    wchar_t lower[128];
    wchar_t full[384];
    wchar_t initials[128];
} AsPinyinKey;

typedef struct {
    int score;
    int highlight_start;
    int highlight_length;
} AsMatchResult;

typedef struct {
    int app_index;
    AsMatchResult match;
} AsAppMatch;

/* Table lifecycle */
BOOL as_pinyin_init_from_memory(const uint8_t *data, size_t len);
BOOL as_pinyin_init_from_file(const wchar_t *path);
BOOL as_pinyin_init_default(void);
void as_pinyin_shutdown(void);
BOOL as_pinyin_is_loaded(void);

/* Character lookup */
BOOL as_pinyin_is_cjk(wchar_t c);
const char *as_pinyin_get(wchar_t c);

/* Key building & matching (exact > prefix > word-start > initials > full pinyin > substring) */
void as_pinyin_build_key(const wchar_t *name, AsPinyinKey *out_key);
void as_pinyin_normalize_query(const wchar_t *raw, wchar_t *out, size_t cap);
AsMatchResult as_pinyin_match(const wchar_t *name, const AsPinyinKey *key, const wchar_t *norm_query);

/* Shared app matching with recent-20 boost (Launchpad & Spotlight) */
int as_search_match_apps(
    const AsAppEntry *apps,
    const AsPinyinKey *keys,
    int app_count,
    const wchar_t *query,
    const AsRecentConfig *recent,
    AsAppMatch *out_matches,
    int max_out);

#ifdef __cplusplus
}
#endif

#endif
