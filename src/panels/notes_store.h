#ifndef AQUASHELL_PANELS_NOTES_STORE_H
#define AQUASHELL_PANELS_NOTES_STORE_H

#include "../native/win32_common.h"
#include "../render/anim.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    AS_NOTE_COLOR_DEFAULT = 0,  /* 自适应纸张（浅白/深灰） */
    AS_NOTE_COLOR_YELLOW  = 1,  /* 经典黄 */
    AS_NOTE_COLOR_PINK    = 2,  /* 樱花粉 */
    AS_NOTE_COLOR_GREEN   = 3,  /* 薄荷绿 */
    AS_NOTE_COLOR_BLUE    = 4,  /* 天空蓝 */
    AS_NOTE_COLOR_PURPLE  = 5,  /* 薰衣草紫 */
    AS_NOTE_COLOR_GRAPHITE = 6, /* 石墨灰 */
    AS_NOTE_COLOR_COUNT   = 7,  /* presets; AS_NOTE_COLOR_CUSTOM sits outside them */
    AS_NOTE_COLOR_CUSTOM  = 7   /* user-picked colour in AsNoteMeta.custom_color (0xRRGGBB) */
} AsNoteColor;

enum { AS_NOTE_OPACITY_MIN = 40, AS_NOTE_OPACITY_MAX = 100 };

typedef struct {
    AsColor header_bg;
    AsColor body_bg;
    AsColor border;
    AsColor text;
    AsColor subtext;
    AsColor swatch;
    AsColor accent;
} AsNotePaperPalette;

typedef struct {
    char id[40];
    wchar_t title[128];
    wchar_t preview[160];
    wchar_t folder[48];
    int color;                  /* AsNoteColor */
    int custom_color;           /* 0xRRGGBB when color == AS_NOTE_COLOR_CUSTOM */
    int sticky_opacity;         /* desktop sticky opacity in percent, 40..100 */
    BOOL sticky_clear;          /* desktop sticky shows only its text while not being edited */
    BOOL pinned;
    BOOL deleted;
    BOOL sticky_open;
    BOOL sticky_topmost;
    BOOL sticky_collapsed;
    BOOL sticky_positioned;
    int sticky_x;
    int sticky_y;
    int sticky_w;
    int sticky_h;
    uint64_t created_at;        /* Unix epoch ms */
    uint64_t updated_at;        /* Unix epoch ms */
    wchar_t external_path[AS_PATH_CAP];
    BOOL is_plain_file;
    int font_size_pt;           /* 10..28, default 12 */
} AsNoteMeta;

typedef struct {
    AsNoteMeta *items;
    int count;
    int capacity;
    BOOL seeded_welcome;
    /* Style a note gets when it is first put on the desktop; 0 means "not chosen yet" */
    int sticky_color;
    int sticky_custom_color;
    int sticky_opacity;
    BOOL sticky_clear;
} AsNoteStore;

typedef struct {
    char id[40];
    wchar_t title[128];
    wchar_t snippet[160];
    int color;
    int highlight_start;
    int highlight_length;
    int score;
    uint64_t updated_at;
} AsNoteSearchHit;

/* Color palette & display names */
void as_note_color_palette(int color, BOOL dark, BOOL is_sticky, AsNotePaperPalette *out);
/* Same, plus AS_NOTE_COLOR_CUSTOM derived from custom_rgb (0xRRGGBB) */
void as_note_paper_palette(int color, int custom_rgb, BOOL dark, BOOL is_sticky, AsNotePaperPalette *out);
const wchar_t *as_note_color_name(int color);

/* Default desktop sticky style, normalised (yellow at full opacity until the user picks one) */
void as_notes_store_sticky_style(const AsNoteStore *store, int *color, int *custom_rgb, int *opacity, BOOL *clear);
void as_notes_store_set_sticky_style(AsNoteStore *store, int color, int custom_rgb, int opacity, BOOL clear);
int as_notes_clamp_opacity(int opacity);

/* Store lifecycle & CRUD */
void as_notes_store_init(AsNoteStore *store);
void as_notes_store_free(AsNoteStore *store);
BOOL as_notes_store_load(AsNoteStore *store, const wchar_t *dir_or_null);
BOOL as_notes_store_save(const AsNoteStore *store, const wchar_t *dir_or_null);
BOOL as_notes_store_has_open_stickies(const wchar_t *dir_or_null);

/* JSON serialization (pure, unit-testable) */
/* Initialize the destination first. On failure the previous contents are preserved. */
BOOL as_notes_store_parse_json(const char *utf8, size_t len, AsNoteStore *out_store);
char *as_notes_store_serialize_json(const AsNoteStore *store, size_t *out_len);

/* Note manipulation */
uint64_t as_notes_now_ms(void);
void as_notes_generate_id(char *out_id, size_t cap);
int as_notes_store_find(const AsNoteStore *store, const char *id);
int as_notes_store_find_by_external_path(const AsNoteStore *store, const wchar_t *path);
AsNoteMeta *as_notes_store_create(AsNoteStore *store, const wchar_t *folder, int color, int font_size_pt);
BOOL as_notes_store_add(AsNoteStore *store, const wchar_t *dir, const wchar_t *folder,
    const wchar_t *external_path, const wchar_t *text, char out_id[40]);
BOOL as_notes_store_remove_permanent(AsNoteStore *store, const wchar_t *dir_or_null, const char *id);
void as_notes_store_sort(AsNoteStore *store);
BOOL as_notes_seed_welcome_if_empty(AsNoteStore *store, const wchar_t *dir_or_null);

/* Body I/O (caller frees returned buffer with free()) */
char *as_notes_load_body_rtf(const wchar_t *dir_or_null, const char *id, size_t *out_len);
BOOL as_notes_save_body_rtf(const wchar_t *dir_or_null, const char *id, const char *rtf, size_t len);
wchar_t *as_notes_load_body_text(const wchar_t *dir_or_null, const char *id);
BOOL as_notes_save_body_text(const wchar_t *dir_or_null, const char *id, const wchar_t *text);
BOOL as_notes_save_body(const wchar_t *dir_or_null, const char *id,
    const char *rtf, size_t rtf_len, const wchar_t *text);

/* External plain-text file I/O (UTF-8 / UTF-16 BOM read, lossless UTF-8 no-BOM write) */
wchar_t *as_notes_load_plain_file(const wchar_t *path);
BOOL as_notes_save_plain_file(const wchar_t *path, const wchar_t *text);
/* Editing a linked file keeps its Unicode encoding, BOM, and existing line endings. */
BOOL as_notes_update_linked_file(const wchar_t *path, const wchar_t *text);

/* Text & checklist helpers (pure) */
void as_notes_extract_title_preview(const wchar_t *plain_text,
    wchar_t *title_out, size_t title_cap,
    wchar_t *preview_out, size_t preview_cap);
void as_notes_count_stats(const wchar_t *plain_text, int *out_chars, int *out_lines);
wchar_t *as_notes_text_to_markdown(const wchar_t *text);
wchar_t *as_notes_markdown_to_text(const wchar_t *md);
void as_notes_format_time(uint64_t epoch_ms, uint64_t now_ms, wchar_t *out, size_t cap);

/* Search across notes (for both Notes sidebar and Spotlight) */
int as_notes_search(const AsNoteStore *store, const wchar_t *dir_or_null,
    const wchar_t *query, AsNoteSearchHit *out_hits, int max_hits);
int as_notes_search_disk(const wchar_t *dir_or_null,
    const wchar_t *query, AsNoteSearchHit *out_hits, int max_hits);

#ifdef __cplusplus
}
#endif

#endif
