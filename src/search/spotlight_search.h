#ifndef AQUASHELL_SEARCH_SPOTLIGHT_SEARCH_H
#define AQUASHELL_SEARCH_SPOTLIGHT_SEARCH_H

#include "../native/win32_common.h"
#include "../apps/app_catalog.h"
#include "../core/config.h"
#include "../panels/notes_store.h"
#include "pinyin.h"
#include "file_index.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    AS_SR_CALCULATOR = 0,
    AS_SR_APP = 1,
    AS_SR_COMMAND = 2,
    AS_SR_FILE = 3,
    AS_SR_NOTE = 4
} AsSearchResultKind;

/* Command IDs matching ShellHost k_cmd_* values for seamless Spotlight -> Core IPC */
typedef enum {
    AS_SP_CMD_NONE = 0,
    AS_SP_CMD_SLEEP = 213,
    AS_SP_CMD_SHUTDOWN = 215,
    AS_SP_CMD_RESTART = 214,
    AS_SP_CMD_LOCK = 216,
    AS_SP_CMD_SETTINGS = 217,
    AS_SP_CMD_SYS_SETTINGS = 209,
    AS_SP_CMD_LAUNCHPAD = 210,
    AS_SP_CMD_NOTES = 236,
    AS_SP_CMD_EMPTY_TRASH = 206,
    AS_SP_CMD_QUIT = 208
} AsSpotlightCommandId;

typedef struct {
    AsSearchResultKind kind;
    wchar_t title[160];
    wchar_t subtitle[AS_PATH_CAP];
    wchar_t icon_source[AS_PATH_CAP];
    wchar_t calc_value[64];
    wchar_t file_path[AS_PATH_CAP];
    char note_id[40];
    wchar_t glyph;
    BOOL is_dir;
    int highlight_start;
    int highlight_length;
    int score;
    int app_index;
    AsSpotlightCommandId command_id;
} AsSpotlightResult;

/* Unified Spotlight search (PRD 5.4 / D3):
   Calculator -> Apps (prefix > pinyin > substring + recent-20) -> Commands -> Files.
   Sorted by kind asc, score desc, capped at max_out (default 10). */
int as_spotlight_search(
    const wchar_t *query,
    BOOL calc_enabled,
    const AsAppEntry *apps,
    const AsPinyinKey *app_keys,
    int app_count,
    const AsRecentConfig *recent,
    const AsFileIndex *files,
    AsSpotlightResult *out_results,
    int max_out);

int as_spotlight_search_with_notes(
    const wchar_t *query, BOOL calc_enabled,
    const AsAppEntry *apps, const AsPinyinKey *app_keys, int app_count,
    const AsRecentConfig *recent, const AsFileIndex *files,
    const AsNoteSearchHit *notes, int note_count,
    AsSpotlightResult *out_results, int max_out);

const wchar_t *as_spotlight_kind_label(AsSearchResultKind kind);

#ifdef __cplusplus
}
#endif

#endif
