#ifndef AQUASHELL_APPS_DOCK_FOLDER_H
#define AQUASHELL_APPS_DOCK_FOLDER_H

#include "../native/win32_common.h"
#include "../render/anim.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    AS_FOLDER_DISPLAY_STACK = 0,
    AS_FOLDER_DISPLAY_FOLDER = 1
} AsDockFolderDisplay;

typedef enum {
    AS_FOLDER_SORT_MODIFIED = 0,
    AS_FOLDER_SORT_NAME = 1,
    AS_FOLDER_SORT_CREATED = 2,
    AS_FOLDER_SORT_KIND = 3
} AsDockFolderSort;

typedef enum {
    AS_FOLDER_COLOR_AUTO = 0,
    AS_FOLDER_COLOR_BLUE,
    AS_FOLDER_COLOR_TEAL,
    AS_FOLDER_COLOR_GREEN,
    AS_FOLDER_COLOR_YELLOW,
    AS_FOLDER_COLOR_ORANGE,
    AS_FOLDER_COLOR_RED,
    AS_FOLDER_COLOR_PURPLE,
    AS_FOLDER_COLOR_GRAY,
    AS_FOLDER_COLOR_SYSTEM,
    AS_FOLDER_COLOR_COUNT
} AsDockFolderColor;

typedef enum {
    AS_FOLDER_CLICK_POPUP = 0,
    AS_FOLDER_CLICK_OPEN = 1
} AsDockFolderClick;

typedef enum {
    AS_FOLDER_GLYPH_NONE = 0,
    AS_FOLDER_GLYPH_DOWNLOADS,
    AS_FOLDER_GLYPH_DOCUMENTS,
    AS_FOLDER_GLYPH_DESKTOP,
    AS_FOLDER_GLYPH_PICTURES,
    AS_FOLDER_GLYPH_MUSIC,
    AS_FOLDER_GLYPH_VIDEOS,
    AS_FOLDER_GLYPH_HOME,
    AS_FOLDER_GLYPH_CODE,
    AS_FOLDER_GLYPH_APPS
} AsDockFolderGlyph;

typedef struct {
    AsColor tab_top;
    AsColor tab_bottom;
    AsColor body_top;
    AsColor body_bottom;
    AsColor rim_highlight;
    AsColor fold_shadow;
    AsColor glyph_ink;
    AsColor glyph_highlight;
    AsColor swatch;
    const wchar_t *label;
} AsDockFolderPalette;

typedef struct {
    AsDockFolderPalette palette;
    AsDockFolderGlyph glyph;
    wchar_t monogram[4];
} AsMacFolderStyle;

typedef struct {
    wchar_t name[MAX_PATH];
    wchar_t path[AS_PATH_CAP];
    BOOL is_dir;
    ULONGLONG modified_ticks;
    ULONGLONG created_ticks;
    wchar_t ext[32];
} AsFolderChildEntry;

/* Config string <-> enum normalization helpers */
AsDockFolderDisplay as_dock_folder_parse_display(const wchar_t *s);
const wchar_t *as_dock_folder_display_name(AsDockFolderDisplay v);

AsDockFolderSort as_dock_folder_parse_sort(const wchar_t *s);
const wchar_t *as_dock_folder_sort_name(AsDockFolderSort v);

AsDockFolderColor as_dock_folder_parse_color(const wchar_t *s);
const wchar_t *as_dock_folder_color_name(AsDockFolderColor v);
const wchar_t *as_dock_folder_color_label(AsDockFolderColor v);

AsDockFolderClick as_dock_folder_parse_click(const wchar_t *s);
const wchar_t *as_dock_folder_click_name(AsDockFolderClick v);

/* Semantic classification, stable auto color, monogram, and palette lookup */
AsDockFolderGlyph as_dock_folder_classify(const wchar_t *folder_path, const wchar_t *display_name);
AsDockFolderColor as_dock_folder_auto_color(const wchar_t *folder_path, const wchar_t *display_name,
    AsDockFolderGlyph glyph);
void as_dock_folder_palette(AsDockFolderColor color, AsDockFolderPalette *out);
void as_dock_folder_monogram(const wchar_t *display_name, const wchar_t *folder_path, wchar_t *out, size_t cap);
void as_dock_folder_build_style(const wchar_t *folder_path, const wchar_t *display_name,
    AsDockFolderColor configured_color, AsMacFolderStyle *out);

/* Directory inspection for Stack icons and click-to-preview popup */
ULONGLONG as_dock_folder_write_stamp(const wchar_t *folder_path);
int as_dock_folder_list_items(const wchar_t *folder_path, AsDockFolderSort sort,
    AsFolderChildEntry *out, int max_out, int *out_total_count);

/* Pure drop-into-folder path validation & Move/Copy effect selection */
BOOL as_dock_folder_same_volume(const wchar_t *path_a, const wchar_t *path_b);
BOOL as_dock_folder_is_same_or_descendant(const wchar_t *ancestor_dir, const wchar_t *candidate_path);
BOOL as_dock_folder_has_parent(const wchar_t *item_path, const wchar_t *parent_dir);
BOOL as_dock_folder_can_accept_path(const wchar_t *dest_dir, const wchar_t *src_path, BOOL is_copy);
DWORD as_dock_folder_pick_drop_effect(const wchar_t *dest_dir, const wchar_t *const *src_paths,
    int count, DWORD key_state, DWORD allowed);

#ifdef __cplusplus
}
#endif

#endif
