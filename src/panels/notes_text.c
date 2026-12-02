#include "notes_store.h"
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <wctype.h>

static int color_index(int color)
{
    return color >= 0 && color < AS_NOTE_COLOR_COUNT ? color : AS_NOTE_COLOR_DEFAULT;
}

static AsColor rgb(unsigned value)
{
    return as_rgba((uint8_t)(value >> 16), (uint8_t)(value >> 8), (uint8_t)value, 255);
}

const wchar_t *as_note_color_name(int color)
{
    static const wchar_t *const names[] = {
        L"跟随主题", L"经典黄", L"樱花粉", L"薄荷绿", L"天空蓝", L"薰衣草紫", L"石墨灰",
    };
    return color == AS_NOTE_COLOR_CUSTOM ? L"自定义颜色" : names[color_index(color)];
}

static AsColor blend(AsColor a, AsColor b, float t)
{
    return as_rgba((uint8_t)(a.r + (b.r - a.r) * t + 0.5f), (uint8_t)(a.g + (b.g - a.g) * t + 0.5f),
        (uint8_t)(a.b + (b.b - a.b) * t + 0.5f), 255);
}

static float luma(AsColor c)
{
    return 0.299f * c.r + 0.587f * c.g + 0.114f * c.b;
}

void as_note_paper_palette(int color, int custom_rgb, BOOL dark, BOOL sticky, AsNotePaperPalette *out)
{
    if (color != AS_NOTE_COLOR_CUSTOM) {
        as_note_color_palette(color, dark, sticky, out);
        return;
    }
    AsColor base = rgb((unsigned)custom_rgb & 0xFFFFFF), black = rgb(0), white = rgb(0xFFFFFF);
    /* Dark mode dims the page towards the window background, like the preset night papers */
    AsColor page = dark ? blend(base, rgb(0x1C1C1E), 0.62f) : base;
    BOOL light_page = luma(page) > 150.0f;
    AsColor strip = light_page ? blend(page, black, 0.08f) : blend(page, white, 0.10f);
    *out = (AsNotePaperPalette){
        .header_bg = strip, .body_bg = page,
        .border = rgb(dark ? 0x48484C : 0xD1D1D6),
        .text = light_page ? rgb(0x1D1D1F) : rgb(0xF5F5F7),
        .subtext = light_page ? rgb(0x6E6E73) : rgb(0xC7C7CC),
        .swatch = base,
        .accent = light_page ? blend(base, black, 0.55f) : blend(base, white, 0.55f),
    };
}

void as_note_color_palette(int color, BOOL dark, BOOL sticky, AsNotePaperPalette *out)
{
    /* macOS Stickies-style paper: { title strip, page, accent } */
    static const unsigned light[AS_NOTE_COLOR_COUNT][3] = {
        {0xF3F3F5, 0xFFFFFF, 0xB98300}, {0xF6E48A, 0xFFF7B4, 0x7D5900},
        {0xF6C5D2, 0xFFE1E9, 0xA3325A}, {0xC8EAB3, 0xE4F7D7, 0x3B7628},
        {0xC1DEF7, 0xDDEEFF, 0x2D5E9E}, {0xDACBF6, 0xEEE6FF, 0x6744A6},
        {0xDCDCE0, 0xEFEFF2, 0x48484F},
    };
    static const unsigned night[AS_NOTE_COLOR_COUNT][3] = {
        {0x2A2A2D, 0x1C1C1E, 0xFFD43B}, {0x5A4D20, 0x453B19, 0xFFD860},
        {0x5B3341, 0x462731, 0xFFA9C2}, {0x34502E, 0x283E24, 0xA8E39A},
        {0x2C4A66, 0x223A52, 0x9CCBFF}, {0x483A66, 0x372D50, 0xCDB6FF},
        {0x3B3B3F, 0x2C2C2F, 0xD0D0D6},
    };
    static const unsigned swatch[AS_NOTE_COLOR_COUNT] = {
        0xD1D1D6, 0xF5C842, 0xF08AA6, 0x7CC86A, 0x5AA9EE, 0xA88BEB, 0x8E8E93,
    };

    int index = color_index(color);
    if (sticky && index == AS_NOTE_COLOR_DEFAULT) index = AS_NOTE_COLOR_YELLOW;
    const unsigned *paper = dark ? night[index] : light[index];
    *out = (AsNotePaperPalette){
        .header_bg = rgb(paper[0]), .body_bg = rgb(paper[1]),
        .border = rgb(dark ? 0x48484C : 0xD1D1D6), .text = rgb(dark ? 0xF5F5F7 : 0x1D1D1F),
        .subtext = rgb(dark ? 0xA1A1A6 : 0x6E6E73), .swatch = rgb(swatch[index]),
        .accent = rgb(paper[2]),
    };
}

static BOOL high_surrogate(wchar_t ch)
{
    return ch >= 0xd800 && ch <= 0xdbff;
}

static BOOL low_surrogate(wchar_t ch)
{
    return ch >= 0xdc00 && ch <= 0xdfff;
}

static void copy_span(wchar_t *out, size_t cap, const wchar_t *text, size_t len)
{
    if (!out || !cap) return;
    if (len >= cap) len = cap - 1;
    if (len && high_surrogate(text[len - 1])) len--;
    memcpy(out, text, len * sizeof(*out));
    out[len] = 0;
}

static const wchar_t *skip_blank(const wchar_t *text)
{
    while (*text && iswspace(*text)) text++;
    return text;
}

static size_t line_length(const wchar_t *text)
{
    return wcscspn(text, L"\r\n");
}

void as_notes_extract_title_preview(const wchar_t *text, wchar_t *title, size_t title_cap,
    wchar_t *preview, size_t preview_cap)
{
    const wchar_t *first = skip_blank(text ? text : L"");
    size_t first_len = line_length(first);
    const wchar_t *rest = skip_blank(first + first_len);
    while (first_len && iswspace(first[first_len - 1])) first_len--;
    if (first_len) copy_span(title, title_cap, first, first_len);
    else copy_span(title, title_cap, L"无标题便签", ARRAYSIZE(L"无标题便签") - 1);
    copy_span(preview, preview_cap, rest, line_length(rest));
}

void as_notes_count_stats(const wchar_t *text, int *out_chars, int *out_lines)
{
    int chars = 0, lines = text && *text ? 1 : 0;
    for (const wchar_t *p = text ? text : L""; *p; p++) {
        if (*p == L'\r' || *p == L'\n') {
            if (lines < INT_MAX) lines++;
            if (*p == L'\r' && p[1] == L'\n') p++;
        } else {
            if (chars < INT_MAX) chars++;
            if (high_surrogate(*p) && low_surrogate(p[1])) p++;
        }
    }
    if (out_chars) *out_chars = chars;
    if (out_lines) *out_lines = lines;
}

static wchar_t *convert_checklist(const wchar_t *text, BOOL to_markdown)
{
    if (!text) text = L"";
    size_t len = wcslen(text);
    if (len > (SIZE_MAX / sizeof(wchar_t) - 1) / 6) return NULL;
    wchar_t *result = malloc((len * 6 + 1) * sizeof(*result));
    if (!result) return NULL;
    wchar_t *out = result;
    const wchar_t *p = text;
    while (*p) {
        while (*p == L' ' || *p == L'\t') *out++ = *p++;
        if (to_markdown) {
            if (*p == L'☐' || *p == L'☑' || *p == L'☒') {
                const wchar_t *mark = *p++ == L'☐' ? L"- [ ]" : L"- [x]";
                memcpy(out, mark, 5 * sizeof(*out));
                out += 5;
                if (*p && *p != L' ' && *p != L'\t' && *p != L'\r' && *p != L'\n') *out++ = L' ';
            }
        } else if ((*p == L'-' || *p == L'*' || *p == L'+') && p[1] == L' ' && p[2] == L'[' &&
            (p[3] == L' ' || p[3] == L'x' || p[3] == L'X') && p[4] == L']' &&
            (!p[5] || iswspace(p[5]))) {
            *out++ = p[3] == L' ' ? L'☐' : L'☑';
            p += 5;
        }
        while (*p && *p != L'\r' && *p != L'\n') *out++ = *p++;
        if (*p == L'\r') *out++ = *p++;
        if (*p == L'\n') *out++ = *p++;
    }
    *out = 0;
    return result;
}

wchar_t *as_notes_text_to_markdown(const wchar_t *text)
{
    return convert_checklist(text, TRUE);
}

wchar_t *as_notes_markdown_to_text(const wchar_t *md)
{
    return convert_checklist(md, FALSE);
}

void as_notes_format_time(uint64_t epoch_ms, uint64_t now_ms, wchar_t *out, size_t cap)
{
    if (!out || !cap) return;
    out[0] = 0;
    if (!epoch_ms || epoch_ms > (INT64_MAX - UINT64_C(116444736000000000)) / 10000) return;
    uint64_t age = now_ms >= epoch_ms ? now_ms - epoch_ms : UINT64_MAX;
    if (age < 60000) {
        lstrcpynW(out, L"刚刚", (int)cap);
    } else if (age < 3600000) {
        swprintf(out, cap, L"%u 分钟前", (unsigned)(age / 60000));
    } else {
        ULARGE_INTEGER ticks = { .QuadPart = epoch_ms * 10000 + UINT64_C(116444736000000000) };
        FILETIME time = { ticks.LowPart, ticks.HighPart };
        SYSTEMTIME utc, local;
        if (FileTimeToSystemTime(&time, &utc) && SystemTimeToTzSpecificLocalTime(NULL, &utc, &local))
            swprintf(out, cap, L"%04u-%02u-%02u %02u:%02u", local.wYear, local.wMonth, local.wDay,
                local.wHour, local.wMinute);
    }
}

static int match_text(const wchar_t *text, const wchar_t *query, int *length)
{
    if (!text || !*text) return -1;
    return FindNLSStringEx(LOCALE_NAME_INVARIANT, FIND_FROMSTART | NORM_IGNORECASE,
        text, -1, query, -1, length, NULL, NULL, 0);
}

static void body_snippet(const wchar_t *text, int position, wchar_t *out, size_t cap)
{
    const wchar_t *match = text + position;
    const wchar_t *start = match;
    while (start > text && match - start < 36 && start[-1] != L'\r' && start[-1] != L'\n') start--;
    if (low_surrogate(*start) && start < match) start++;
    copy_span(out, cap, start, line_length(start));
}

static BOOL hit_precedes(const AsNoteSearchHit *hit, const AsNoteSearchHit *other)
{
    if (hit->score != other->score) return hit->score > other->score;
    if (hit->updated_at != other->updated_at) return hit->updated_at > other->updated_at;
    return strcmp(hit->id, other->id) < 0;
}

int as_notes_search(const AsNoteStore *store, const wchar_t *dir, const wchar_t *query,
    AsNoteSearchHit *hits, int max_hits)
{
    if (!store || !hits || max_hits <= 0 || !query) return 0;
    query = skip_blank(query);
    size_t len = wcslen(query);
    while (len && iswspace(query[len - 1])) len--;
    wchar_t needle[256];
    if (!len || len >= ARRAYSIZE(needle)) return 0;
    copy_span(needle, ARRAYSIZE(needle), query, len);
    int count = 0;
    for (int i = 0; i < store->count; i++) {
        const AsNoteMeta *note = &store->items[i];
        if (note->deleted) continue;
        AsNoteSearchHit hit = { .color = note->color, .updated_at = note->updated_at };
        hit.highlight_start = match_text(note->title, needle, &hit.highlight_length);
        if (hit.highlight_start >= 0) {
            hit.score = hit.highlight_start == 0 ? 1000 : 800;
        } else if (match_text(note->preview, needle, NULL) >= 0) {
            hit.score = 600;
        } else {
            wchar_t *body = note->is_plain_file ? as_notes_load_plain_file(note->external_path)
                : as_notes_load_body_text(dir, note->id);
            int position = match_text(body, needle, NULL);
            if (position >= 0) {
                hit.score = 500;
                body_snippet(body, position, hit.snippet, ARRAYSIZE(hit.snippet));
            } else if (match_text(note->folder, needle, NULL) >= 0) {
                hit.score = 400;
            }
            free(body);
        }
        if (!hit.score) continue;
        hit.score += note->pinned ? 10 : 0;
        strcpy(hit.id, note->id);
        lstrcpynW(hit.title, note->title, ARRAYSIZE(hit.title));
        if (!hit.snippet[0]) lstrcpynW(hit.snippet, note->preview, ARRAYSIZE(hit.snippet));
        int at = count;
        while (at > 0 && hit_precedes(&hit, &hits[at - 1])) at--;
        if (at >= max_hits) continue;
        if (count < max_hits) count++;
        memmove(&hits[at + 1], &hits[at], (size_t)(count - at - 1) * sizeof(hit));
        hits[at] = hit;
    }
    return count;
}

int as_notes_search_disk(const wchar_t *dir, const wchar_t *query, AsNoteSearchHit *hits, int max_hits)
{
    if (!query || !*skip_blank(query)) return 0;
    AsNoteStore store = {0};
    int count = as_notes_store_load(&store, dir) ? as_notes_search(&store, dir, query, hits, max_hits) : 0;
    as_notes_store_free(&store);
    return count;
}
