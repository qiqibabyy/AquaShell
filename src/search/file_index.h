#ifndef AQUASHELL_SEARCH_FILE_INDEX_H
#define AQUASHELL_SEARCH_FILE_INDEX_H

#include "../native/win32_common.h"
#include "../core/config.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    wchar_t path[AS_PATH_CAP];
    int name_start;
    BOOL is_dir;
    int score;
    int highlight_start;
    int highlight_length;
} AsFileHit;

typedef struct {
    uint32_t path_offset;   /* offset in wchar_t units into string_pool */
    uint16_t path_len;      /* length in wchar_t (excluding NUL) */
    uint16_t name_offset;   /* offset of filename inside path */
    uint8_t  is_dir;
} AsFileIndexEntry;

typedef struct {
    AsFileIndexEntry *entries;
    int count;
    int cap;
    wchar_t *pool;
    size_t pool_len;
    size_t pool_cap;
    BOOL truncated;
    ULONGLONG built_filetime;
} AsFileIndex;

/* Maps config names ("Desktop", "Documents", "Downloads", "Pictures", "Music", "Videos") or rooted paths */
BOOL as_file_index_resolve_root(const wchar_t *name, wchar_t *out_path, size_t cap);

/* Returns TRUE for excluded build/VCS/cache directories (node_modules, .git, bin, obj, dot-dirs, etc.) */
BOOL as_file_index_is_excluded_dir(const wchar_t *dir_name);

void as_file_index_init(AsFileIndex *idx);
void as_file_index_free(AsFileIndex *idx);

/* Walks configured roots with depth & entry limits, skipping excluded/hidden/system/reparse directories */
BOOL as_file_index_build(AsFileIndex *idx, const AsSpotlightConfig *cfg);

/* Fast atomic binary cache read/write (%LOCALAPPDATA%\AquaShell\file-index.cache) */
BOOL as_file_index_save_cache(const AsFileIndex *idx, const wchar_t *cache_path);
BOOL as_file_index_load_cache(AsFileIndex *idx, const wchar_t *cache_path);

/* Builds index in a temporary buffer, saves cache atomically, and frees memory (for lean Core background thread) */
BOOL as_file_index_build_and_save_cache(const AsSpotlightConfig *cfg, const wchar_t *cache_path, int *out_count, BOOL *out_truncated);

/* Queries index by filename substring (and Pinyin fallback if pinyin table is loaded). Requires trimmed len >= 2. */
int as_file_index_query(const AsFileIndex *idx, const wchar_t *query, AsFileHit *out_hits, int max_out);

#ifdef __cplusplus
}
#endif

#endif
