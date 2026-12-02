#include "spotlight_search.h"
#include "calculator.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <wctype.h>

typedef struct {
    const wchar_t *title;
    const wchar_t *aliases[4];
    wchar_t glyph;
    AsSpotlightCommandId cmd_id;
} BuiltinCommand;

static const BuiltinCommand k_commands[] = {
    { L"\x7761\x7720", { L"sleep", L"shuimian", NULL, NULL }, 0xE708, AS_SP_CMD_SLEEP },
    { L"\x5173\x673A", { L"shutdown", L"guanji", NULL, NULL }, 0xE7E8, AS_SP_CMD_SHUTDOWN },
    { L"\x91CD\x65B0\x542F\x52A8", { L"restart", L"reboot", L"chongqi", NULL }, 0xE777, AS_SP_CMD_RESTART },
    { L"\x9501\x5B9A\x5C4F\x5E55", { L"lock", L"suoping", NULL, NULL }, 0xE72E, AS_SP_CMD_LOCK },
    { L"\x6253\x5F00 AquaShell \x8BBE\x7F6E", { L"settings", L"aquashell", L"shezhi", NULL }, 0xE713, AS_SP_CMD_SETTINGS },
    { L"\x6253\x5F00\x7CFB\x7EDF\x8BBE\x7F6E", { L"windows settings", L"xitongshezhi", NULL, NULL }, 0xE713, AS_SP_CMD_SYS_SETTINGS },
    { L"\x542F\x52A8\x53F0", { L"launchpad", L"qidongtai", NULL, NULL }, 0xE80A, AS_SP_CMD_LAUNCHPAD },
    { L"\x6253\x5F00\x4FBF\x7B7E", { L"notes", L"stickies", L"beiqian", NULL }, 0xE70B, AS_SP_CMD_NOTES },
    { L"\x6E05\x7A7A\x56DE\x6536\x7AD9", { L"empty trash", L"recycle bin", L"huishouzhan", NULL }, 0xE74D, AS_SP_CMD_EMPTY_TRASH },
    { L"\x9000\x51FA AquaShell", { L"quit aquashell", L"tuichu", NULL, NULL }, 0xE7E8, AS_SP_CMD_QUIT }
};

static BOOL g_cmd_keys_ready = FALSE;
static AsPinyinKey g_cmd_title_keys[ARRAYSIZE(k_commands)];
static AsPinyinKey g_cmd_alias_keys[ARRAYSIZE(k_commands)][4];

static void ensure_command_keys(void)
{
    if (g_cmd_keys_ready) return;
    for (size_t i = 0; i < ARRAYSIZE(k_commands); i++) {
        as_pinyin_build_key(k_commands[i].title, &g_cmd_title_keys[i]);
        for (int a = 0; a < 4; a++) {
            if (k_commands[i].aliases[a]) {
                as_pinyin_build_key(k_commands[i].aliases[a], &g_cmd_alias_keys[i][a]);
            }
        }
    }
    g_cmd_keys_ready = TRUE;
}

const wchar_t *as_spotlight_kind_label(AsSearchResultKind kind)
{
    switch (kind) {
    case AS_SR_CALCULATOR: return L"\x8BA1\x7B97"; /* 计算 */
    case AS_SR_APP:        return L"\x5E94\x7528"; /* 应用 */
    case AS_SR_COMMAND:    return L"\x547D\x4EE4"; /* 命令 */
    case AS_SR_FILE:       return L"\x6587\x4EF6"; /* 文件 */
    case AS_SR_NOTE:       return L"\x4FBF\x7B7E"; /* 便签 */
    default:               return L"";
    }
}

static int compare_results(const void *a, const void *b)
{
    const AsSpotlightResult *ra = (const AsSpotlightResult *)a;
    const AsSpotlightResult *rb = (const AsSpotlightResult *)b;
    if (ra->kind != rb->kind) {
        if (ra->kind == AS_SR_NOTE && rb->kind == AS_SR_FILE) return -1;
        if (ra->kind == AS_SR_FILE && rb->kind == AS_SR_NOTE) return 1;
        return (int)ra->kind - (int)rb->kind;
    }
    if (rb->score != ra->score) return rb->score - ra->score;
    return (int)wcslen(ra->title) - (int)wcslen(rb->title);
}

int as_spotlight_search(
    const wchar_t *query,
    BOOL calc_enabled,
    const AsAppEntry *apps,
    const AsPinyinKey *app_keys,
    int app_count,
    const AsRecentConfig *recent,
    const AsFileIndex *files,
    AsSpotlightResult *out_results,
    int max_out)
{
    return as_spotlight_search_with_notes(query, calc_enabled, apps, app_keys, app_count,
        recent, files, NULL, 0, out_results, max_out);
}

int as_spotlight_search_with_notes(
    const wchar_t *query, BOOL calc_enabled,
    const AsAppEntry *apps, const AsPinyinKey *app_keys, int app_count,
    const AsRecentConfig *recent, const AsFileIndex *files,
    const AsNoteSearchHit *notes, int note_count,
    AsSpotlightResult *out_results, int max_out)
{
    if (!query || !out_results || max_out <= 0) return 0;

    /* Trim whitespace */
    const wchar_t *s = query;
    while (*s && iswspace(*s)) s++;
    size_t len = wcslen(s);
    while (len > 0 && iswspace(s[len - 1])) len--;
    if (len == 0) return 0;

    wchar_t trimmed[256];
    if (len >= ARRAYSIZE(trimmed)) len = ARRAYSIZE(trimmed) - 1;
    memcpy(trimmed, s, len * sizeof(wchar_t));
    trimmed[len] = 0;

    AsSpotlightResult all[32];
    int total = 0;

    /* 1. Calculator */
    double calc_val = 0.0;
    if (calc_enabled && as_calc_try_evaluate(trimmed, &calc_val)) {
        AsSpotlightResult *r = &all[total++];
        memset(r, 0, sizeof(*r));
        r->kind = AS_SR_CALCULATOR;
        as_calc_format(calc_val, r->calc_value, ARRAYSIZE(r->calc_value));
        swprintf(r->title, ARRAYSIZE(r->title), L"= %ls", r->calc_value);
        swprintf(r->subtitle, ARRAYSIZE(r->subtitle), L"%ls  \x00B7  \x6309\x56DE\x8F66\x590D\x5236\x7ED3\x679C", trimmed);
        r->glyph = 0xE8EF;
        r->highlight_start = -1;
        r->score = 10000;
        r->app_index = -1;
    }

    /* 2. Apps (max 6) */
    if (apps && app_keys && app_count > 0) {
        AsAppMatch matches[8];
        int found = as_search_match_apps(apps, app_keys, app_count, trimmed, recent, matches, 6);
        for (int i = 0; i < found && total < (int)ARRAYSIZE(all); i++) {
            const AsAppEntry *a = &apps[matches[i].app_index];
            AsSpotlightResult *r = &all[total++];
            memset(r, 0, sizeof(*r));
            r->kind = AS_SR_APP;
            lstrcpynW(r->title, a->name, ARRAYSIZE(r->title));
            lstrcpynW(r->subtitle, L"\x5E94\x7528", ARRAYSIZE(r->subtitle));
            lstrcpynW(r->icon_source, a->icon_source, ARRAYSIZE(r->icon_source));
            r->glyph = 0xE74C;
            r->highlight_start = matches[i].match.highlight_start;
            r->highlight_length = matches[i].match.highlight_length;
            r->score = matches[i].match.score;
            r->app_index = matches[i].app_index;
        }
    }

    /* 3. Commands */
    wchar_t norm_q[128];
    as_pinyin_normalize_query(trimmed, norm_q, ARRAYSIZE(norm_q));
    if (norm_q[0]) {
        ensure_command_keys();
        for (size_t i = 0; i < ARRAYSIZE(k_commands) && total < (int)ARRAYSIZE(all); i++) {
            AsMatchResult best = as_pinyin_match(k_commands[i].title, &g_cmd_title_keys[i], norm_q);
            int best_score = best.score;
            int hl_start = best.highlight_start;
            int hl_len = best.highlight_length;

            for (int a = 0; a < 4; a++) {
                if (!k_commands[i].aliases[a]) break;
                AsMatchResult am = as_pinyin_match(k_commands[i].aliases[a], &g_cmd_alias_keys[i][a], norm_q);
                if (am.score > best_score) {
                    best_score = am.score;
                    hl_start = -1;
                    hl_len = 0;
                }
            }
            if (best_score >= 500) {
                AsSpotlightResult *r = &all[total++];
                memset(r, 0, sizeof(*r));
                r->kind = AS_SR_COMMAND;
                lstrcpynW(r->title, k_commands[i].title, ARRAYSIZE(r->title));
                lstrcpynW(r->subtitle, L"\x547D\x4EE4", ARRAYSIZE(r->subtitle));
                r->glyph = k_commands[i].glyph;
                r->highlight_start = hl_start;
                r->highlight_length = hl_len;
                r->score = best_score;
                r->app_index = -1;
                r->command_id = k_commands[i].cmd_id;
            }
        }
    }

    for (int i = 0; notes && i < note_count && i < 5 && total < (int)ARRAYSIZE(all); i++) {
        const AsNoteSearchHit *hit = &notes[i];
        AsSpotlightResult *r = &all[total++];
        memset(r, 0, sizeof(*r));
        r->kind = AS_SR_NOTE;
        strcpy(r->note_id, hit->id);
        lstrcpynW(r->title, hit->title, ARRAYSIZE(r->title));
        lstrcpynW(r->subtitle, hit->snippet[0] ? hit->snippet : as_spotlight_kind_label(r->kind),
            ARRAYSIZE(r->subtitle));
        r->glyph = 0xE70B;
        r->highlight_start = hit->highlight_start;
        r->highlight_length = hit->highlight_length;
        r->score = hit->score;
        r->app_index = -1;
    }

    /* Files (max 5) */
    if (files && files->count > 0) {
        AsFileHit hits[6];
        int ffound = as_file_index_query(files, trimmed, hits, 5);
        for (int i = 0; i < ffound && total < (int)ARRAYSIZE(all); i++) {
            AsSpotlightResult *r = &all[total++];
            memset(r, 0, sizeof(*r));
            r->kind = AS_SR_FILE;
            const wchar_t *name = hits[i].path + hits[i].name_start;
            lstrcpynW(r->title, name, ARRAYSIZE(r->title));

            /* Parent directory as subtitle */
            if (hits[i].name_start > 0) {
                size_t dir_len = (size_t)hits[i].name_start;
                if (dir_len > 3 && (hits[i].path[dir_len - 1] == L'\\' || hits[i].path[dir_len - 1] == L'/')) {
                    dir_len--;
                }
                if (dir_len >= ARRAYSIZE(r->subtitle)) dir_len = ARRAYSIZE(r->subtitle) - 1;
                memcpy(r->subtitle, hits[i].path, dir_len * sizeof(wchar_t));
                r->subtitle[dir_len] = 0;
            }
            lstrcpynW(r->file_path, hits[i].path, ARRAYSIZE(r->file_path));
            lstrcpynW(r->icon_source, hits[i].path, ARRAYSIZE(r->icon_source));
            r->is_dir = hits[i].is_dir;
            r->glyph = hits[i].is_dir ? 0xE8B7 : 0xE8A5;
            r->highlight_start = hits[i].highlight_start;
            r->highlight_length = hits[i].highlight_length;
            r->score = hits[i].score;
            r->app_index = -1;
        }
    }

    if (total > 1) {
        qsort(all, (size_t)total, sizeof(all[0]), compare_results);
    }

    int emit = (total < max_out) ? total : max_out;
    for (int i = 0; i < emit; i++) {
        out_results[i] = all[i];
    }
    return emit;
}
