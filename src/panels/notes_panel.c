#include "notes_panel.h"
#include "notes_chrome.h"
#include "notes_quick.h"
#include "notes_store.h"
#include "../core/log.h"
#include "../shell/monitors.h"
#include "../ui/confirm_dialog.h"
#include "../ui/popup_menu.h"
#include "../ui/tray_overflow.h"
#include <commctrl.h>
#include <commdlg.h>
#include <dwmapi.h>
#include <richedit.h>
#include <richole.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <tom.h>
#include <wchar.h>
#include <windowsx.h>

#define NOTES_CLASS L"AquaShell.Notes"
#define STICKY_CLASS L"AquaShell.StickyNote"

enum {
    note_new = 100, note_open_file, note_import, note_export, note_search, note_filter, note_list,
    note_editor, note_bold, note_italic, note_underline, note_check, note_pin, note_stick,
    note_folder, note_more, note_delete, note_restore, note_erase, note_main, note_topmost, note_collapse, note_copy,
    note_strike, note_body_style, note_heading, note_subheading, note_bullets, note_numbering, note_find,
    note_format_menu, note_color_menu, note_close_sticky, note_search_clear,
    note_style, note_custom_color, note_opacity, note_style_default, note_clear,
    note_color = 150, note_font = 170, note_alpha = 200,
    hit_side = 1000, hit_row = 2000,
    note_save_timer = 1, note_filter_timer, note_geometry_timer, note_tip_timer,
    msg_menu_command = WM_APP + 0x320, msg_erase_confirmed, msg_clear_render
};

enum { max_note_chars = 1024 * 1024, max_sticky_windows = 64, max_folders = 48, max_hits = 96 };

/* Layout, in dp */
enum {
    k_side_w = 214, k_list_w = 290, k_list_min_w = 238, k_editor_min_w = 330,
    k_header_h = 52, k_list_top = 96, k_footer_h = 40,
    k_row_h = 66, k_section_h = 30, k_side_row_h = 30,
    k_strip_h = 26, k_style_h = 36, k_sticky_pad = 14,
    k_main_w = 1040, k_main_h = 680, k_main_min_w = 780, k_main_min_h = 460,
    k_sticky_w = 300, k_sticky_h = 280, k_sticky_min_w = 250, k_sticky_min_h = 150,
    k_text_column = 760
};

enum { row_pinned_header = -1, row_other_header = -2 };
enum { filter_all = 0, filter_pinned = 1, filter_trash = 2, filter_folder = 3 };
enum { submenu_format = 1, submenu_color, submenu_size, submenu_opacity };
static const int k_opacity_steps[] = { 100, 85, 70, 55 };

typedef struct { int id; float x, y, w, h; } NoteHit;
typedef struct { int side_w, list_x, list_w, ed_x, ed_w, header, footer; } NoteGeo;

typedef struct NoteView NoteView;
struct NoteView {
    NoteView *next;
    HWND hwnd, editor, search, folder, find_window, last_focus;
    HFONT font;
    HBRUSH search_brush, folder_brush;
    COLORREF search_bg, folder_bg;
    AsCanvas *canvas;
    AsNotePaperPalette palette;
    NcTheme theme;
    FINDREPLACEW find_request;
    wchar_t find_needle[256], find_replacement[256];
    wchar_t status_text[160];
    char id[40], pending_erase[40];
    UINT dpi;
    int client_w, client_h, glass_w;
    WIN32_FILE_ATTRIBUTE_DATA linked_file;
    /* main window list state */
    int filter;
    wchar_t filter_folder[48];
    wchar_t folders[max_folders][48];
    int folder_counts[max_folders], folder_count, counts[3];
    int *rows, row_count, row_cap, selected_row;
    float list_scroll, list_content_h, side_scroll, side_content_h;
    /* pointer state, rebuilt on every paint */
    NoteHit hits[max_hits];
    int hit_count, hover, press, caption_hover, caption_press, tip;
    BOOL sticky, collapsed, ready, updating, failed_load, external_changed;
    BOOL mica, active, tracking, strip_hover, status_warn, style_open, clear_idle, clear_pending;
};

typedef struct {
    char *data;
    size_t length, capacity, position;
} RtfStream;

typedef struct { AsMenuEntry *items; int count, cap; } MenuList;

static AsNoteStore g_notes;
static NoteView *g_main, *g_stickies, *g_draft;
static HINSTANCE g_instance;
static HMODULE g_rich_edit;
static UINT g_find_message;
static BOOL g_loaded, g_dark, g_meta_dirty, g_shutting_down, g_test_mode, g_in_file_dialog, g_render_ok;
static wchar_t g_test_dir[AS_PATH_CAP];
static AsBitmap *g_dots[AS_NOTE_COLOR_COUNT], *g_custom_dot;
static UINT g_dots_dpi, g_custom_dot_dpi;
static BOOL g_dots_dark;
static int g_custom_dot_rgb = -1;
static COLORREF g_custom_colors[16];
static AsMenuEntry g_menu_root[32], g_menu_format[16], g_menu_colors[AS_NOTE_COLOR_COUNT + 2], g_menu_sizes[12],
    g_menu_opacity[ARRAYSIZE(k_opacity_steps)], g_menu_spare;

static LRESULT CALLBACK window_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
static void command(NoteView *view, int id);
static void layout(NoteView *view);
static BOOL load_editor(NoteView *view);
static BOOL flush_draft(void);
static void mark_edited(NoteView *view);
static void refresh_list(BOOL rebuild_folders);
static void refresh_view(NoteView *view);
static void save_geometry(NoteView *view);
static NoteView *open_sticky(const char *id, BOOL activate);
static void hide_note(NoteView *view);
static void update_clear(NoteView *view);
static void popup_dismissed(void *ctx);

static const wchar_t *store_dir(void)
{
    return g_test_mode ? g_test_dir : NULL;
}

static int px(const NoteView *view, int value)
{
    return as_dpi_scale(value, view->dpi);
}

static float fpx(const NoteView *view, float value)
{
    return value * (float)(view->dpi ? view->dpi : USER_DEFAULT_SCREEN_DPI) / 96.0f;
}

static COLORREF color(AsColor value)
{
    return RGB(value.r, value.g, value.b);
}

static void invalidate(NoteView *view)
{
    if (!view || !view->hwnd) return;
    if (view->clear_idle) {
        /* Text-only stickies are layered windows: coalesce redraws into one UpdateLayeredWindow */
        if (!view->clear_pending) {
            view->clear_pending = TRUE;
            PostMessageW(view->hwnd, msg_clear_render, 0, 0);
        }
        return;
    }
    InvalidateRect(view->hwnd, NULL, FALSE);
}

static AsNoteMeta *view_note(const NoteView *view)
{
    int index = as_notes_store_find(&g_notes, view->id);
    return index >= 0 ? &g_notes.items[index] : NULL;
}

static void set_status(NoteView *view, const wchar_t *text, BOOL warning)
{
    if (!view) return;
    lstrcpynW(view->status_text, text ? text : L"", ARRAYSIZE(view->status_text));
    view->status_warn = warning;
    invalidate(view);
}

static void status(NoteView *view, const wchar_t *text)
{
    set_status(view, text, FALSE);
}

static void warn(NoteView *view, const wchar_t *text)
{
    set_status(view, text, TRUE);
}

static void notify_error(NoteView *view, const wchar_t *text)
{
    if (view) warn(view, text);
    if (!g_test_mode) MessageBoxW(view ? view->hwnd : NULL, text, L"AquaShell 便签", MB_OK | MB_ICONWARNING);
}

static BOOL register_classes(void)
{
    if (!g_rich_edit) g_rich_edit = LoadLibraryW(L"Msftedit.dll");
    if (!g_rich_edit) return FALSE;
    if (!g_render_ok) g_render_ok = as_render_init();
    if (!g_find_message) g_find_message = RegisterWindowMessageW(FINDMSGSTRINGW);
    WNDCLASSEXW wc = { .cbSize = sizeof(wc), .style = CS_DBLCLKS, .lpfnWndProc = window_proc,
        .hInstance = g_instance, .hCursor = LoadCursorW(NULL, IDC_ARROW),
        .hIcon = LoadIconW(g_instance, MAKEINTRESOURCEW(1)), .lpszClassName = NOTES_CLASS };
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return FALSE;
    wc.lpszClassName = STICKY_CLASS;
    return RegisterClassExW(&wc) != 0 || GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
}

static BOOL ensure_store(BOOL seed)
{
    if (!g_loaded) {
        if (!as_notes_store_load(&g_notes, store_dir())) return FALSE;
        g_loaded = TRUE;
    }
    return !seed || as_notes_seed_welcome_if_empty(&g_notes, store_dir());
}

static BOOL persist(void)
{
    if (!g_meta_dirty) return TRUE;
    if (!as_notes_store_save(&g_notes, store_dir())) return FALSE;
    g_meta_dirty = FALSE;
    return TRUE;
}

static DWORD CALLBACK stream_out(DWORD_PTR cookie, LPBYTE bytes, LONG count, LONG *written)
{
    RtfStream *stream = (RtfStream *)cookie;
    *written = 0;
    if (count < 0 || (size_t)count > 32 * 1024 * 1024 - stream->length) return ERROR_NOT_ENOUGH_MEMORY;
    size_t needed = stream->length + (size_t)count;
    if (needed > stream->capacity) {
        size_t capacity = stream->capacity ? stream->capacity * 2 : 2048;
        if (capacity < needed) capacity = needed;
        char *data = realloc(stream->data, capacity);
        if (!data) return ERROR_NOT_ENOUGH_MEMORY;
        stream->capacity = capacity;
        stream->data = data;
    }
    memcpy(stream->data + stream->length, bytes, (size_t)count);
    stream->length = needed;
    *written = count;
    return 0;
}

static DWORD CALLBACK stream_in(DWORD_PTR cookie, LPBYTE bytes, LONG count, LONG *read)
{
    RtfStream *stream = (RtfStream *)cookie;
    size_t available = stream->length - stream->position;
    if (available > (size_t)count) available = (size_t)count;
    memcpy(bytes, stream->data + stream->position, available);
    stream->position += available;
    *read = (LONG)available;
    return 0;
}

static BOOL read_rtf(HWND editor, RtfStream *stream)
{
    EDITSTREAM input = { .dwCookie = (DWORD_PTR)stream, .pfnCallback = stream_out };
    SendMessageW(editor, EM_STREAMOUT, SF_RTF, (LPARAM)&input);
    return !input.dwError && stream->length > 0;
}

static BOOL put_rtf(HWND editor, char *data, size_t length)
{
    if (length < 5 || memcmp(data, "{\\rtf", 5) != 0) return FALSE;
    RtfStream stream = { .data = data, .length = length };
    EDITSTREAM input = { .dwCookie = (DWORD_PTR)&stream, .pfnCallback = stream_in };
    SendMessageW(editor, EM_STREAMIN, SF_RTF, (LPARAM)&input);
    return input.dwError == 0;
}

static wchar_t *editor_text(HWND editor, BOOL crlf)
{
    GETTEXTLENGTHEX query = { GTL_PRECISE | GTL_NUMCHARS | (crlf ? GTL_USECRLF : 0), 1200 };
    LRESULT length = SendMessageW(editor, EM_GETTEXTLENGTHEX, (WPARAM)&query, 0);
    if (length < 0 || length > (LRESULT)max_note_chars * 2) return NULL;
    DWORD bytes = (DWORD)((length + 1) * sizeof(wchar_t));
    wchar_t *text = calloc(1, bytes);
    if (!text) return NULL;
    GETTEXTEX settings = { bytes, crlf ? GT_USECRLF : GT_DEFAULT, 1200, NULL, NULL };
    SendMessageW(editor, EM_GETTEXTEX, (WPARAM)&settings, (LPARAM)text);
    return text;
}

static void set_brush(HBRUSH *target, COLORREF value)
{
    HBRUSH brush = CreateSolidBrush(value);
    if (brush) {
        if (*target) DeleteObject(*target);
        *target = brush;
    }
}

static void apply_editor_colors(NoteView *view)
{
    if (!view->editor) return;
    BOOL updating = view->updating;
    view->updating = TRUE;
    CHARFORMAT2W fmt = { .cbSize = sizeof(fmt), .dwMask = CFM_COLOR, .crTextColor = color(view->palette.text) };
    SendMessageW(view->editor, EM_SETBKGNDCOLOR, 0, color(view->palette.body_bg));
    SendMessageW(view->editor, EM_SETCHARFORMAT, SCF_ALL, (LPARAM)&fmt);
    SendMessageW(view->editor, EM_SETCHARFORMAT, SCF_DEFAULT, (LPARAM)&fmt);
    view->updating = updating;
}

static void apply_palette(NoteView *view, const AsNoteMeta *note)
{
    nc_theme(g_dark, &view->theme);
    as_note_paper_palette(note ? note->color : AS_NOTE_COLOR_DEFAULT, note ? note->custom_color : 0,
        g_dark, view->sticky, &view->palette);
    BOOL high = view->theme.high_contrast;
    if (high) {
        view->palette.body_bg = view->palette.header_bg = view->theme.list;
        view->palette.text = view->palette.subtext = view->palette.accent = view->palette.border = view->theme.text;
        view->palette.swatch = view->theme.text;
    }
    AsColor folder_fill = high ? view->palette.body_bg
        : nc_over(nc_alpha(view->palette.text, g_dark ? 0.10f : 0.06f), view->palette.body_bg);
    view->folder_bg = color(folder_fill);
    view->search_bg = color(view->theme.field);
    set_brush(&view->folder_brush, view->folder_bg);
    set_brush(&view->search_brush, view->search_bg);
    AsColor border = as_rgba(0, 0, 0, 0);
    if (view->sticky && !high)
        border = nc_mix(view->palette.header_bg, as_rgba(0, 0, 0, 255), g_dark ? 0.28f : 0.12f);
    nc_set_frame(view->hwnd, g_dark && !high, view->sticky ? 3 /* DWMWCP_ROUNDSMALL */ : 2 /* DWMWCP_ROUND */,
        border);
    if (view->clear_idle) {
        COLORREF no_border = 0xFFFFFFFE; /* DWMWA_COLOR_NONE */
        DwmSetWindowAttribute(view->hwnd, 34 /* DWMWA_BORDER_COLOR */, &no_border, sizeof(no_border));
    }
    apply_editor_colors(view);
    RedrawWindow(view->hwnd, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
    if (view->clear_idle) invalidate(view);
}

static void default_font(NoteView *view, int points)
{
    CHARFORMAT2W fmt = { .cbSize = sizeof(fmt), .dwMask = CFM_FACE | CFM_SIZE,
        .yHeight = points * 20, .bCharSet = DEFAULT_CHARSET };
    lstrcpynW(fmt.szFaceName, L"Microsoft YaHei UI", ARRAYSIZE(fmt.szFaceName));
    SendMessageW(view->editor, EM_SETCHARFORMAT, SCF_DEFAULT, (LPARAM)&fmt);
}

static void set_editor_rect(NoteView *view, int left, int top, int right, int bottom)
{
    RECT rect;
    GetClientRect(view->editor, &rect);
    rect.left += left;
    rect.top += top;
    rect.right -= right;
    rect.bottom -= bottom;
    if (rect.right <= rect.left || rect.bottom <= rect.top) return;
    SendMessageW(view->editor, EM_SETRECT, 0, (LPARAM)&rect);
}

static BOOL file_matches(const wchar_t *path, const WIN32_FILE_ATTRIBUTE_DATA *baseline)
{
    WIN32_FILE_ATTRIBUTE_DATA current;
    return GetFileAttributesExW(path, GetFileExInfoStandard, &current) &&
        current.nFileSizeHigh == baseline->nFileSizeHigh && current.nFileSizeLow == baseline->nFileSizeLow &&
        CompareFileTime(&current.ftLastWriteTime, &baseline->ftLastWriteTime) == 0 &&
        CompareFileTime(&current.ftCreationTime, &baseline->ftCreationTime) == 0;
}

static BOOL load_editor(NoteView *view)
{
    AsNoteMeta *note = view_note(view);
    view->updating = TRUE;
    CHARRANGE origin = {0, 0};
    SendMessageW(view->editor, WM_SETREDRAW, FALSE, 0);
    SendMessageW(view->editor, EM_SETREADONLY, FALSE, 0);
    SetWindowTextW(view->editor, L"");
    SendMessageW(view->editor, EM_SETTEXTMODE, (note && note->is_plain_file ? TM_PLAINTEXT : TM_RICHTEXT) |
        TM_MULTILEVELUNDO, 0);
    default_font(view, note ? note->font_size_pt : 12);

    view->failed_load = FALSE;
    view->external_changed = FALSE;
    if (note && !note->deleted) {
        BOOL loaded_rtf = FALSE;
        if (!note->is_plain_file) {
            size_t length = 0;
            char *rtf = as_notes_load_body_rtf(store_dir(), note->id, &length);
            if (rtf) loaded_rtf = put_rtf(view->editor, rtf, length);
            free(rtf);
        }
        if (!loaded_rtf) {
            BOOL readable = !note->is_plain_file ||
                GetFileAttributesExW(note->external_path, GetFileExInfoStandard, &view->linked_file);
            wchar_t *text = note->is_plain_file ? as_notes_load_plain_file(note->external_path)
                : as_notes_load_body_text(store_dir(), note->id);
            DWORD error = text ? ERROR_SUCCESS : GetLastError();
            readable = readable && (!note->is_plain_file || file_matches(note->external_path, &view->linked_file));
            if (readable && text && wcslen(text) <= max_note_chars) SetWindowTextW(view->editor, text);
            else if (text || note->is_plain_file || note->preview[0] ||
                (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND)) view->failed_load = TRUE;
            free(text);
        }
    }
    apply_palette(view, note);
    SendMessageW(view->editor, EM_EXSETSEL, 0, (LPARAM)&origin);
    SendMessageW(view->editor, EM_EMPTYUNDOBUFFER, 0, 0);
    SendMessageW(view->editor, EM_SETMODIFY, FALSE, 0);
    SendMessageW(view->editor, EM_SETREADONLY, !note || note->deleted || view->failed_load, 0);
    SendMessageW(view->editor, WM_SETREDRAW, TRUE, 0);
    if (view->collapsed) ShowWindow(view->editor, SW_HIDE);
    InvalidateRect(view->editor, NULL, TRUE);
    if (view->folder) SetWindowTextW(view->folder, note ? note->folder : L"");
    view->updating = FALSE;
    refresh_view(view);
    return !view->failed_load;
}

static void refresh_view(NoteView *view)
{
    AsNoteMeta *note = view_note(view);
    BOOL editable = note && !note->deleted && !view->failed_load;
    if (view->sticky) {
        SetWindowTextW(view->hwnd, note ? note->title : L"桌面便利贴");
    } else {
        if (!view->collapsed) ShowWindow(view->editor, note ? SW_SHOWNA : SW_HIDE);
        ShowWindow(view->folder, editable ? SW_SHOWNA : SW_HIDE);
        EnableWindow(view->folder, editable);
    }

    if (!note) {
        status(view, L"选择一张便签，或按 Ctrl+N 新建");
    } else if (note->deleted) {
        status(view, L"这张便签在「最近删除」里，可从「更多」恢复");
    } else if (view->failed_load) {
        warn(view, L"正文读取失败");
    } else {
        wchar_t text[128], time[48];
        wchar_t *content = editor_text(view->editor, FALSE);
        int chars = 0, lines = 0;
        as_notes_count_stats(content, &chars, &lines);
        free(content);
        as_notes_format_time(note->updated_at, as_notes_now_ms(), time, ARRAYSIZE(time));
        swprintf(text, ARRAYSIZE(text), L"%ls%ls%d 字 · %d 行%ls%ls",
            note->is_plain_file ? L"关联文本文件 · " : L"",
            g_draft == view ? L"保存中 · " : L"", chars, lines, time[0] ? L" · " : L"", time);
        status(view, text);
    }
}

static BOOL flush_draft(void)
{
    NoteView *view = g_draft;
    if (!view) return persist();
    AsNoteMeta *note = view_note(view);
    if (!note) return FALSE;
    wchar_t *text = editor_text(view->editor, TRUE);
    if (!text) return FALSE;
    RtfStream stream = {0};
    BOOL ok;
    if (note->is_plain_file) {
        view->external_changed = !file_matches(note->external_path, &view->linked_file);
        ok = !view->external_changed && as_notes_update_linked_file(note->external_path, text);
        if (ok) GetFileAttributesExW(note->external_path, GetFileExInfoStandard, &view->linked_file);
    } else {
        ok = read_rtf(view->editor, &stream) && as_notes_save_body(store_dir(), note->id, stream.data, stream.length, text);
    }
    free(stream.data);
    if (ok) {
        as_notes_extract_title_preview(text, note->title, ARRAYSIZE(note->title),
            note->preview, ARRAYSIZE(note->preview));
        note->updated_at = as_notes_now_ms();
        g_meta_dirty = TRUE;
        ok = persist();
    }
    free(text);
    if (!ok) {
        warn(view, view->external_changed ? L"源文件已变动，请从「更多」保存副本"
            : L"保存失败，正文仍在编辑窗口。按 Ctrl+S 重试。");
        return FALSE;
    }
    KillTimer(view->hwnd, note_save_timer);
    SendMessageW(view->editor, EM_SETMODIFY, FALSE, 0);
    g_draft = NULL;
    refresh_view(view);
    if (g_main && g_main != view && strcmp(g_main->id, view->id) == 0) load_editor(g_main);
    for (NoteView *sticky = g_stickies; sticky; sticky = sticky->next) {
        if (sticky != view && strcmp(sticky->id, view->id) == 0) load_editor(sticky);
    }
    refresh_list(FALSE);
    return TRUE;
}

static BOOL select_note(NoteView *view, const char *id)
{
    if (!flush_draft()) return FALSE;
    if (id && id != view->id) strcpy(view->id, id);
    else if (id) return TRUE;
    else view->id[0] = 0;
    load_editor(view);
    return TRUE;
}

/* ---------- list model: filters, folders and rows ---------- */

static BOOL same_folder(const wchar_t *a, const wchar_t *b)
{
    return CompareStringOrdinal(a, -1, b, -1, TRUE) == CSTR_EQUAL;
}

static void rebuild_folders(NoteView *view)
{
    view->folder_count = 0;
    view->counts[filter_all] = view->counts[filter_pinned] = view->counts[filter_trash] = 0;
    for (int i = 0; i < g_notes.count; i++) {
        const AsNoteMeta *note = &g_notes.items[i];
        if (note->deleted) {
            view->counts[filter_trash]++;
            continue;
        }
        view->counts[filter_all]++;
        if (note->pinned) view->counts[filter_pinned]++;
        if (!note->folder[0]) continue;
        int f = 0;
        while (f < view->folder_count && !same_folder(view->folders[f], note->folder)) f++;
        if (f == view->folder_count) {
            if (f >= max_folders) continue;
            lstrcpynW(view->folders[f], note->folder, ARRAYSIZE(view->folders[f]));
            view->folder_counts[f] = 0;
            view->folder_count++;
        }
        view->folder_counts[f]++;
    }
    for (int i = 1; i < view->folder_count; i++) {
        for (int j = i; j > 0 && CompareStringEx(LOCALE_NAME_USER_DEFAULT, NORM_IGNORECASE, view->folders[j], -1,
                view->folders[j - 1], -1, NULL, NULL, 0) == CSTR_LESS_THAN; j--) {
            wchar_t name[48];
            int count = view->folder_counts[j];
            memcpy(name, view->folders[j], sizeof(name));
            memcpy(view->folders[j], view->folders[j - 1], sizeof(name));
            memcpy(view->folders[j - 1], name, sizeof(name));
            view->folder_counts[j] = view->folder_counts[j - 1];
            view->folder_counts[j - 1] = count;
        }
    }
    if (view->filter == filter_folder) {
        BOOL found = FALSE;
        for (int f = 0; f < view->folder_count && !found; f++) found = same_folder(view->folders[f], view->filter_folder);
        if (!found) view->filter = filter_all;
    }
}

static BOOL matches_filter(const NoteView *view, const AsNoteMeta *note)
{
    if (view->filter == filter_trash) return note->deleted;
    if (note->deleted) return FALSE;
    if (view->filter == filter_pinned) return note->pinned;
    if (view->filter == filter_folder) return same_folder(view->filter_folder, note->folder);
    return TRUE;
}

static BOOL push_row(NoteView *view, int value)
{
    if (view->row_count == view->row_cap) {
        int capacity = view->row_cap ? view->row_cap * 2 : 64;
        int *rows = realloc(view->rows, (size_t)capacity * sizeof(*rows));
        if (!rows) return FALSE;
        view->rows = rows;
        view->row_cap = capacity;
    }
    view->rows[view->row_count++] = value;
    return TRUE;
}

static void add_row(NoteView *view, int index)
{
    const AsNoteMeta *note = &g_notes.items[index];
    if (!matches_filter(view, note)) return;
    if (push_row(view, index) && strcmp(view->id, note->id) == 0) view->selected_row = view->row_count - 1;
}

static int row_height(const NoteView *view, int row)
{
    return px(view, view->rows[row] < 0 ? k_section_h : k_row_h);
}

static int row_top(const NoteView *view, int row)
{
    int y = px(view, 4);
    for (int i = 0; i < row && i < view->row_count; i++) y += row_height(view, i);
    return y;
}

static int list_view_h(const NoteView *view)
{
    return max(0, view->client_h - px(view, k_list_top));
}

static void clamp_scroll(float *scroll, float content, float visible)
{
    float limit = content - visible;
    if (*scroll > limit) *scroll = limit;
    if (*scroll < 0) *scroll = 0;
}

static void clamp_list_scroll(NoteView *view)
{
    float content = (float)(row_top(view, view->row_count) + px(view, 8));
    clamp_scroll(&view->list_scroll, content, (float)list_view_h(view));
}

static void ensure_row_visible(NoteView *view, int row)
{
    if (row < 0 || row >= view->row_count) return;
    float top = (float)row_top(view, row), bottom = top + (float)row_height(view, row);
    if (row > 0 && view->rows[row - 1] < 0) top -= (float)row_height(view, row - 1);
    float visible = (float)list_view_h(view);
    if (top < view->list_scroll) view->list_scroll = top - (float)px(view, 4);
    else if (bottom > view->list_scroll + visible) view->list_scroll = bottom - visible + (float)px(view, 4);
    clamp_list_scroll(view);
    invalidate(view);
}

static void refresh_list(BOOL rebuild)
{
    (void)rebuild;
    NoteView *view = g_main;
    if (!view || !view->ready) return;
    as_notes_store_sort(&g_notes);
    rebuild_folders(view);
    view->row_count = 0;
    view->selected_row = -1;
    wchar_t query[256];
    GetWindowTextW(view->search, query, ARRAYSIZE(query));
    if (*query) {
        if (view->filter == filter_trash) {
            for (int i = 0; i < g_notes.count; i++) {
                const AsNoteMeta *note = &g_notes.items[i];
                if (note->deleted && FindNLSStringEx(LOCALE_NAME_INVARIANT, FIND_FROMSTART | NORM_IGNORECASE,
                        note->title, -1, query, -1, NULL, NULL, NULL, 0) >= 0) add_row(view, i);
            }
        } else if (g_notes.count) {
            AsNoteSearchHit *hits = malloc((size_t)g_notes.count * sizeof(*hits));
            int count = hits ? as_notes_search(&g_notes, store_dir(), query, hits, g_notes.count) : 0;
            for (int i = 0; i < count; i++) {
                int index = as_notes_store_find(&g_notes, hits[i].id);
                if (index >= 0) add_row(view, index);
            }
            free(hits);
        }
    } else {
        BOOL pinned = FALSE, others = FALSE;
        for (int i = 0; i < g_notes.count; i++) {
            const AsNoteMeta *note = &g_notes.items[i];
            if (!matches_filter(view, note)) continue;
            if (note->pinned) pinned = TRUE;
            else others = TRUE;
        }
        BOOL sections = pinned && view->filter != filter_pinned && view->filter != filter_trash;
        if (sections) {
            push_row(view, row_pinned_header);
            for (int i = 0; i < g_notes.count; i++) if (g_notes.items[i].pinned) add_row(view, i);
            if (others) push_row(view, row_other_header);
            for (int i = 0; i < g_notes.count; i++) if (!g_notes.items[i].pinned) add_row(view, i);
        } else {
            for (int i = 0; i < g_notes.count; i++) add_row(view, i);
        }
    }
    clamp_list_scroll(view);
    invalidate(view);
}

static int note_row_near(const NoteView *view, int row)
{
    if (row < 0) row = 0;
    for (int i = row; i < view->row_count; i++) if (view->rows[i] >= 0) return i;
    for (int i = min(row, view->row_count - 1); i >= 0; i--) if (view->rows[i] >= 0) return i;
    return -1;
}

static void select_row(NoteView *view, int row)
{
    row = note_row_near(view, row);
    int index = row >= 0 ? view->rows[row] : -1;
    char id[40] = {0};
    if (index >= 0 && index < g_notes.count) strcpy(id, g_notes.items[index].id);
    select_note(view, id[0] ? id : NULL);
    refresh_list(FALSE);
    if (view->selected_row >= 0) ensure_row_visible(view, view->selected_row);
}

static void step_selection(NoteView *view, int delta)
{
    if (!view->row_count) return;
    int row = view->selected_row;
    if (row < 0) {
        select_row(view, delta > 0 ? 0 : view->row_count - 1);
        return;
    }
    for (int next = row + delta; next >= 0 && next < view->row_count; next += delta) {
        if (view->rows[next] >= 0) {
            select_row(view, next);
            return;
        }
    }
}

static void set_filter(NoteView *view, int code)
{
    if (!flush_draft()) return;
    if (code >= filter_folder) {
        int f = code - filter_folder;
        if (f >= view->folder_count) return;
        lstrcpynW(view->filter_folder, view->folders[f], ARRAYSIZE(view->filter_folder));
        view->filter = filter_folder;
    } else {
        view->filter = code;
    }
    view->list_scroll = 0;
    refresh_list(FALSE);
    if (view->selected_row < 0) select_row(view, 0);
}

static void update_folder(NoteView *view)
{
    AsNoteMeta *note = view_note(view);
    if (!note || note->deleted) return;
    wchar_t folder[48];
    GetWindowTextW(view->folder, folder, ARRAYSIZE(folder));
    const wchar_t *start = folder + wcsspn(folder, L" \t");
    size_t length = wcslen(start);
    while (length && (start[length - 1] == L' ' || start[length - 1] == L'\t')) length--;
    if (length && start[length - 1] >= 0xd800 && start[length - 1] <= 0xdbff) length--;
    if (wcsncmp(note->folder, start, length) != 0 || note->folder[length]) {
        memmove(note->folder, start, length * sizeof(wchar_t));
        note->folder[length] = 0;
        g_meta_dirty = TRUE;
        if (!persist()) warn(view, L"分组保存失败，按 Ctrl+S 重试");
        refresh_list(TRUE);
    }
}

static BOOL select_file(NoteView *view, BOOL save, BOOL markdown, wchar_t *path)
{
    if (g_in_file_dialog) return FALSE;
    OPENFILENAMEW file = {
        .lStructSize = sizeof(file), .hwndOwner = view->hwnd,
        .lpstrFilter = markdown ? L"Markdown (*.md)\0*.md\0所有文件\0*.*\0"
            : L"文本文件 (*.txt;*.md;*.log)\0*.txt;*.md;*.log\0所有文件\0*.*\0",
        .lpstrFile = path, .nMaxFile = AS_PATH_CAP, .lpstrDefExt = markdown ? L"md" : L"txt",
        .Flags = OFN_NOCHANGEDIR | OFN_EXPLORER | OFN_PATHMUSTEXIST |
            (save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST),
    };
    g_in_file_dialog = TRUE;
    BOOL ok = save ? GetSaveFileNameW(&file) : GetOpenFileNameW(&file);
    g_in_file_dialog = FALSE;
    return ok;
}

static void format_action(NoteView *view, int action)
{
    DWORD mask = CFM_UNDERLINE;
    if (action == note_bold) mask = CFM_BOLD;
    else if (action == note_italic) mask = CFM_ITALIC;
    else if (action == note_strike) mask = CFM_STRIKEOUT;
    CHARFORMAT2W fmt = { .cbSize = sizeof(fmt) };
    SendMessageW(view->editor, EM_GETCHARFORMAT, SCF_SELECTION, (LPARAM)&fmt);
    fmt.dwEffects = (fmt.dwMask & mask) && (fmt.dwEffects & mask) ? 0 : mask;
    fmt.dwMask = mask;
    SendMessageW(view->editor, EM_SETCHARFORMAT, SCF_SELECTION, (LPARAM)&fmt);
}

static BOOL line_break(wchar_t c)
{
    return c == L'\r' || c == L'\n';
}

static void heading_action(NoteView *view, int action, int font_points)
{
    wchar_t *text = editor_text(view->editor, FALSE);
    if (!text) return;
    CHARRANGE selection;
    SendMessageW(view->editor, EM_EXGETSEL, 0, (LPARAM)&selection);
    LONG length = (LONG)wcslen(text);
    LONG start = min(selection.cpMin, length), end = min(selection.cpMax, length);
    if (end > start && line_break(text[end - 1])) end--;
    while (start > 0 && !line_break(text[start - 1])) start--;
    while (end < length && !line_break(text[end])) end++;
    free(text);

    int extra = action == note_heading ? 10 : action == note_subheading ? 5 : 0;
    CHARFORMAT2W format = {
        .cbSize = sizeof(format), .dwMask = CFM_SIZE | CFM_BOLD,
        .dwEffects = extra ? CFE_BOLD : 0, .yHeight = (font_points + extra) * 20
    };
    CHARRANGE paragraphs = { start, end };
    SendMessageW(view->editor, EM_EXSETSEL, 0, (LPARAM)&paragraphs);
    SendMessageW(view->editor, EM_SETCHARFORMAT, SCF_SELECTION, (LPARAM)&format);
    if (selection.cpMin != start || selection.cpMax != end)
        SendMessageW(view->editor, EM_EXSETSEL, 0, (LPARAM)&selection);
}

static void list_action(NoteView *view, int action)
{
    PARAFORMAT2 format = { .cbSize = sizeof(format) };
    SendMessageW(view->editor, EM_GETPARAFORMAT, 0, (LPARAM)&format);
    WORD style = action == note_bullets ? PFN_BULLET : PFN_ARABIC;
    BOOL remove = (format.dwMask & PFM_NUMBERING) && format.wNumbering == style;
    format = (PARAFORMAT2){
        .cbSize = sizeof(format),
        .dwMask = PFM_NUMBERING | PFM_NUMBERINGSTYLE | PFM_NUMBERINGSTART | PFM_NUMBERINGTAB |
            PFM_STARTINDENT | PFM_OFFSET,
        .wNumbering = remove ? 0 : style,
        .wNumberingStyle = style == PFN_ARABIC ? PFNS_PERIOD : PFNS_PLAIN,
        .wNumberingStart = remove ? 0 : 1, .wNumberingTab = remove ? 0 : 420,
        .dxStartIndent = remove ? 0 : 420, .dxOffset = remove ? 0 : -250
    };
    SendMessageW(view->editor, EM_SETPARAFORMAT, 0, (LPARAM)&format);
}

static BOOL find_range(HWND editor, const wchar_t *query, DWORD flags, LONG start, LONG end, CHARRANGE *out)
{
    if (!*query || (end != -1 && start >= end)) return FALSE;
    FINDTEXTEXW search = { .chrg = { start, end }, .lpstrText = query };
    DWORD options = FR_DOWN | (flags & (FR_MATCHCASE | FR_WHOLEWORD));
    if (SendMessageW(editor, EM_FINDTEXTEXW, options, (LPARAM)&search) < 0 ||
        search.chrgText.cpMax <= search.chrgText.cpMin) return FALSE;
    *out = search.chrgText;
    return TRUE;
}

static BOOL find_next(NoteView *view, const wchar_t *query, DWORD flags)
{
    CHARRANGE current, match;
    SendMessageW(view->editor, EM_EXGETSEL, 0, (LPARAM)&current);
    if (!find_range(view->editor, query, flags, current.cpMax, -1, &match) &&
        !find_range(view->editor, query, flags, 0, current.cpMax, &match)) {
        status(view, L"未找到匹配项");
        return FALSE;
    }
    SendMessageW(view->editor, EM_EXSETSEL, 0, (LPARAM)&match);
    SendMessageW(view->editor, EM_SCROLLCARET, 0, 0);
    status(view, L"已定位匹配项");
    return TRUE;
}

static LONG editor_length(HWND editor)
{
    GETTEXTLENGTHEX query = { GTL_PRECISE | GTL_NUMCHARS, 1200 };
    return (LONG)SendMessageW(editor, EM_GETTEXTLENGTHEX, (WPARAM)&query, 0);
}

static void replace_range(HWND editor, CHARRANGE range, const wchar_t *replacement, LONG length, BOOL rich)
{
    CHARFORMAT2W style = { .cbSize = sizeof(style) };
    if (rich && length) {
        CHARRANGE first = { range.cpMin, range.cpMin + 1 };
        SendMessageW(editor, EM_EXSETSEL, 0, (LPARAM)&first);
        SendMessageW(editor, EM_GETCHARFORMAT, SCF_SELECTION, (LPARAM)&style);
    }
    SendMessageW(editor, EM_EXSETSEL, 0, (LPARAM)&range);
    SendMessageW(editor, EM_REPLACESEL, TRUE, (LPARAM)replacement);
    if (rich && length && style.dwMask) {
        range.cpMax = range.cpMin + length;
        SendMessageW(editor, EM_EXSETSEL, 0, (LPARAM)&range);
        SendMessageW(editor, EM_SETCHARFORMAT, SCF_SELECTION, (LPARAM)&style);
        range.cpMin = range.cpMax;
        SendMessageW(editor, EM_EXSETSEL, 0, (LPARAM)&range);
    }
}

static ITextDocument *begin_edit_collection(HWND editor)
{
    static const GUID text_document_iid =
        { 0x8CC497C0, 0xA1DF, 0x11CE, { 0x80, 0x98, 0x00, 0xAA, 0x00, 0x47, 0xBE, 0x5D } };
    IRichEditOle *object = NULL;
    if (!SendMessageW(editor, EM_GETOLEINTERFACE, 0, (LPARAM)&object) || !object) return NULL;
    ITextDocument *document = NULL;
    HRESULT hr = object->lpVtbl->QueryInterface(object, &text_document_iid, (void **)&document);
    object->lpVtbl->Release(object);
    if (FAILED(hr) || !document) return NULL;
    if (SUCCEEDED(document->lpVtbl->BeginEditCollection(document))) return document;
    document->lpVtbl->Release(document);
    return NULL;
}

static int replace_matches(NoteView *view, const wchar_t *query, const wchar_t *replacement, DWORD flags)
{
    const AsNoteMeta *note = view_note(view);
    if (!note || note->deleted || view->failed_load || !*query ||
        (GetWindowLongPtrW(view->editor, GWL_STYLE) & ES_READONLY)) return 0;
    HWND editor = view->editor;
    CHARRANGE selection, match;
    SendMessageW(editor, EM_EXGETSEL, 0, (LPARAM)&selection);

    CHARRANGE single[1], *ranges = single;
    int count = 0, capacity = 0;
    LONG length = (LONG)wcslen(replacement);
    int64_t result_length = editor_length(editor);
    if (flags & FR_REPLACEALL) {
        ranges = NULL;
        LONG start = 0;
        while (find_range(editor, query, flags, start, -1, &match)) {
            if (count == capacity) {
                int next = capacity ? capacity * 2 : 32;
                CHARRANGE *larger = realloc(ranges, (size_t)next * sizeof(*larger));
                if (!larger) { free(ranges); warn(view, L"内存不足，未执行替换"); return 0; }
                ranges = larger;
                capacity = next;
            }
            ranges[count++] = match;
            result_length += length - (match.cpMax - match.cpMin);
            start = match.cpMax;
        }
    } else if (find_range(editor, query, flags, selection.cpMin, selection.cpMax, &match) &&
        selection.cpMin == match.cpMin && selection.cpMax == match.cpMax) {
        single[count++] = match;
        result_length += length - (match.cpMax - match.cpMin);
    } else {
        find_next(view, query, flags);
        return 0;
    }

    if (!count || result_length > max_note_chars) {
        if (ranges != single) free(ranges);
        set_status(view, count ? L"替换后的正文超出长度限制" : L"未找到匹配项", count != 0);
        return 0;
    }

    SendMessageW(editor, EM_STOPGROUPTYPING, 0, 0);
    ITextDocument *document = begin_edit_collection(editor);
    BOOL suppress_paint = IsWindowVisible(editor);
    if (suppress_paint) SendMessageW(editor, WM_SETREDRAW, FALSE, 0);
    view->updating = TRUE;
    for (int i = count - 1; i >= 0; i--) replace_range(editor, ranges[i], replacement, length, !note->is_plain_file);
    view->updating = FALSE;
    if (suppress_paint) {
        SendMessageW(editor, WM_SETREDRAW, TRUE, 0);
        InvalidateRect(editor, NULL, TRUE);
    }
    if (document) {
        document->lpVtbl->EndEditCollection(document);
        document->lpVtbl->Release(document);
    }
    SendMessageW(editor, EM_STOPGROUPTYPING, 0, 0);
    if (ranges != single) free(ranges);
    mark_edited(view);
    if (flags & FR_REPLACEALL) {
        wchar_t summary[40];
        swprintf(summary, ARRAYSIZE(summary), L"已替换 %d 处", count);
        status(view, summary);
    } else {
        find_next(view, query, flags);
    }
    return count;
}

static void open_find(NoteView *view)
{
    const AsNoteMeta *note = view_note(view);
    if (!note || note->deleted || view->failed_load || view->collapsed || !g_find_message) return;
    if (view->find_window) { SetForegroundWindow(view->find_window); return; }

    CHARRANGE selection;
    SendMessageW(view->editor, EM_EXGETSEL, 0, (LPARAM)&selection);
    LONG size = selection.cpMax - selection.cpMin;
    if (size > 0 && size < (LONG)ARRAYSIZE(view->find_needle)) {
        wchar_t *text = editor_text(view->editor, FALSE);
        if (text && selection.cpMax <= (LONG)wcslen(text)) {
            text[selection.cpMax] = 0;
            const wchar_t *selected = text + selection.cpMin;
            if (*selected && !wcspbrk(selected, L"\r\n")) wcscpy(view->find_needle, selected);
        }
        free(text);
    }
    view->find_request = (FINDREPLACEW){
        .lStructSize = sizeof(view->find_request), .hwndOwner = view->hwnd,
        .Flags = FR_DOWN | FR_HIDEUPDOWN, .lpstrFindWhat = view->find_needle,
        .lpstrReplaceWith = view->find_replacement, .wFindWhatLen = ARRAYSIZE(view->find_needle),
        .wReplaceWithLen = ARRAYSIZE(view->find_replacement)
    };
    view->find_window = ReplaceTextW(&view->find_request);
    if (!view->find_window) warn(view, L"无法打开查找与替换窗口");
}

static void on_find(NoteView *view, const FINDREPLACEW *request)
{
    if (request != &view->find_request) return;
    DWORD flags = request->Flags;
    if (flags & FR_DIALOGTERM) {
        view->find_window = NULL;
    } else if (flags & FR_FINDNEXT) {
        find_next(view, view->find_needle, flags);
    } else if (flags & (FR_REPLACE | FR_REPLACEALL)) {
        if (g_draft && g_draft != view && !flush_draft()) {
            warn(view, L"请先保存另一窗口中的正文");
            return;
        }
        replace_matches(view, view->find_needle, view->find_replacement, flags);
    }
}

static void checklist_action(NoteView *view)
{
    wchar_t *text = editor_text(view->editor, FALSE);
    if (!text) return;
    CHARRANGE current;
    SendMessageW(view->editor, EM_EXGETSEL, 0, (LPARAM)&current);
    size_t pos = (size_t)current.cpMin, length = wcslen(text);
    if (pos > length) pos = length;
    while (pos > 0 && text[pos - 1] != L'\r' && text[pos - 1] != L'\n') pos--;
    while (text[pos] == L' ' || text[pos] == L'\t') pos++;
    BOOL has_box = text[pos] == L'☐' || text[pos] == L'☑';
    CHARRANGE at = { (LONG)pos, (LONG)pos + has_box };
    SendMessageW(view->editor, EM_EXSETSEL, 0, (LPARAM)&at);
    SendMessageW(view->editor, EM_REPLACESEL, TRUE, (LPARAM)(has_box ?
        (text[pos] == L'☐' ? L"☑" : L"☐") : L"☐ "));
    free(text);
}


static BOOL show_in_list(NoteView *view, const char *id, BOOL keep_filter)
{
    view->updating = TRUE;
    if (!keep_filter) view->filter = filter_all;
    SetWindowTextW(view->search, L"");
    view->updating = FALSE;
    if (!select_note(view, id)) return FALSE;
    refresh_list(TRUE);
    if (view->selected_row >= 0) ensure_row_visible(view, view->selected_row);
    return TRUE;
}

static BOOL choose_main_note(const char *id)
{
    return g_main && show_in_list(g_main, id, FALSE);
}

static void create_note(NoteView *view, const wchar_t *external, const wchar_t *body)
{
    NoteView *main = g_main;
    if (!main) return;
    wchar_t folder[48] = {0};
    if (!external && !body && main->filter == filter_folder)
        lstrcpynW(folder, main->filter_folder, ARRAYSIZE(folder));
    char id[40];
    if (as_notes_store_add(&g_notes, store_dir(), folder, external, body, id)) {
        g_meta_dirty = FALSE;
        if (g_draft == view && view->external_changed) {
            KillTimer(view->hwnd, note_save_timer);
            g_draft = NULL;
            load_editor(view);
        }
        show_in_list(main, id, folder[0] != 0);
        if (!g_test_mode) SetFocus(main->editor);
    } else {
        notify_error(view, L"新便签保存失败，请检查存储位置");
    }
}

BOOL as_notes_capture_text(const wchar_t *text)
{
    if (!text || !*text || wcslen(text) > max_note_chars || !ensure_store(TRUE)) return FALSE;
    BOOL saved = as_notes_store_add(&g_notes, store_dir(), NULL, NULL, text, NULL);
    if (saved) {
        g_meta_dirty = FALSE;
        refresh_list(TRUE);
    }
    if (!g_main && !g_stickies) {
        as_notes_store_free(&g_notes);
        g_loaded = FALSE;
    }
    return saved;
}

static void open_text(NoteView *view, BOOL import)
{
    wchar_t path[AS_PATH_CAP] = {0};
    if (!select_file(view, FALSE, import, path)) return;
    if (!import) {
        int index = as_notes_store_find_by_external_path(&g_notes, path);
        if (index >= 0) {
            AsNoteMeta *note = &g_notes.items[index];
            if (note->deleted) {
                note->deleted = FALSE;
                g_meta_dirty = TRUE;
            }
            char id[40];
            strcpy(id, note->id);
            choose_main_note(id);
            return;
        }
    }

    wchar_t *plain = as_notes_load_plain_file(path);
    wchar_t *body = import && plain ? as_notes_markdown_to_text(plain) : plain;
    if (!body || wcslen(body) > max_note_chars) notify_error(view,
        L"无法读取文件。请选择大小适中的 UTF-8 或带 BOM 的 UTF-16 文本文件。");
    else create_note(view, import ? NULL : path, body);
    if (body != plain) free(body);
    free(plain);
}

static void export_markdown(NoteView *view)
{
    wchar_t path[AS_PATH_CAP] = L"便签.md";
    if (!select_file(view, TRUE, TRUE, path)) return;
    wchar_t *text = editor_text(view->editor, TRUE);
    wchar_t *md = text ? as_notes_text_to_markdown(text) : NULL;
    if (!md || !as_notes_save_plain_file(path, md)) notify_error(view, L"Markdown 导出失败");
    else status(view, L"已导出 Markdown");
    free(md);
    free(text);
}


/* ---------- menus: AquaShell's rounded acrylic popup ---------- */

static AsMenuEntry *menu_item(MenuList *menu, int id, const wchar_t *text, const wchar_t *hint)
{
    AsMenuEntry *entry = menu->count < menu->cap ? &menu->items[menu->count++] : &g_menu_spare;
    memset(entry, 0, sizeof(*entry));
    entry->command_id = id;
    entry->enabled = TRUE;
    if (text) lstrcpynW(entry->text, text, ARRAYSIZE(entry->text));
    if (hint) lstrcpynW(entry->hint, hint, ARRAYSIZE(entry->hint));
    return entry;
}

static void menu_separator(MenuList *menu)
{
    AsMenuEntry *entry = menu_item(menu, 0, NULL, NULL);
    entry->separator = TRUE;
    entry->enabled = FALSE;
}

static void menu_submenu(MenuList *menu, int submenu, const wchar_t *text)
{
    menu_item(menu, 0, text, NULL)->submenu_id = submenu;
}

static void ensure_dots(const NoteView *view)
{
    if (g_dots[0] && g_dots_dpi == view->dpi && g_dots_dark == g_dark) return;
    for (int i = 0; i < AS_NOTE_COLOR_COUNT; i++) {
        as_bitmap_destroy(g_dots[i]);
        g_dots[i] = NULL;
    }
    g_dots_dpi = view->dpi;
    g_dots_dark = g_dark;
    AsColor ring = g_dark ? as_rgba(255, 255, 255, 70) : as_rgba(0, 0, 0, 46);
    for (int i = 0; i < AS_NOTE_COLOR_COUNT; i++) {
        AsNotePaperPalette paper;
        as_note_color_palette(i, g_dark, FALSE, &paper);
        g_dots[i] = as_bitmap_create_dot(px(view, 16), i == AS_NOTE_COLOR_DEFAULT ? paper.body_bg : paper.swatch, ring);
    }
}

static void build_format_menu(MenuList *menu)
{
    menu_item(menu, note_heading, L"大标题", NULL);
    menu_item(menu, note_subheading, L"小标题", NULL);
    menu_item(menu, note_body_style, L"正文", NULL);
    menu_separator(menu);
    menu_item(menu, note_bold, L"粗体", L"Ctrl+B")->bold = TRUE;
    menu_item(menu, note_italic, L"斜体", L"Ctrl+I");
    menu_item(menu, note_underline, L"下划线", L"Ctrl+U");
    menu_item(menu, note_strike, L"删除线", NULL);
    menu_separator(menu);
    menu_item(menu, note_bullets, L"项目符号列表", NULL);
    menu_item(menu, note_numbering, L"编号列表", NULL);
}

static AsBitmap *custom_dot(const NoteView *view, int rgb)
{
    if (g_custom_dot && g_custom_dot_rgb == rgb && g_custom_dot_dpi == view->dpi) return g_custom_dot;
    as_bitmap_destroy(g_custom_dot);
    g_custom_dot_rgb = rgb;
    g_custom_dot_dpi = view->dpi;
    AsColor ring = g_dark ? as_rgba(255, 255, 255, 70) : as_rgba(0, 0, 0, 46);
    g_custom_dot = as_bitmap_create_dot(px(view, 16),
        as_rgba((uint8_t)(rgb >> 16), (uint8_t)(rgb >> 8), (uint8_t)rgb, 255), ring);
    return g_custom_dot;
}

static void build_color_menu(MenuList *menu, const NoteView *view, const AsNoteMeta *note)
{
    ensure_dots(view);
    for (int i = view->sticky ? AS_NOTE_COLOR_YELLOW : 0; i < AS_NOTE_COLOR_COUNT; i++) {
        AsMenuEntry *entry = menu_item(menu, note_color + i, as_note_color_name(i), NULL);
        entry->checked = note->color == i || (view->sticky && i == AS_NOTE_COLOR_YELLOW && !note->color);
        entry->icon = g_dots[i];
    }
    menu_separator(menu);
    AsMenuEntry *custom = menu_item(menu, note_custom_color, L"自定义颜色…", NULL);
    custom->checked = note->color == AS_NOTE_COLOR_CUSTOM;
    if (custom->checked) custom->icon = custom_dot(view, note->custom_color);
}

static void build_opacity_menu(MenuList *menu, const AsNoteMeta *note)
{
    for (size_t i = 0; i < ARRAYSIZE(k_opacity_steps); i++) {
        wchar_t label[24];
        int value = k_opacity_steps[i];
        if (value == 100) lstrcpynW(label, L"不透明", ARRAYSIZE(label));
        else swprintf(label, ARRAYSIZE(label), L"%d%%", value);
        menu_item(menu, note_alpha + value, label, NULL)->checked =
            as_notes_clamp_opacity(note->sticky_opacity) == value;
    }
}

static BOOL is_default_style(const AsNoteMeta *note)
{
    int color, custom, opacity;
    BOOL clear;
    as_notes_store_sticky_style(&g_notes, &color, &custom, &opacity, &clear);
    int mine = note->color ? note->color : AS_NOTE_COLOR_YELLOW;
    return mine == color && as_notes_clamp_opacity(note->sticky_opacity) == opacity &&
        !note->sticky_clear == !clear && (color != AS_NOTE_COLOR_CUSTOM || custom == note->custom_color);
}

static void build_size_menu(MenuList *menu, const AsNoteMeta *note)
{
    for (int size = 10; size <= 28; size += 2) {
        wchar_t label[16];
        swprintf(label, ARRAYSIZE(label), L"%d 磅", size);
        menu_item(menu, note_font + size, label, NULL)->checked = note->font_size_pt == size;
    }
}

static void menu_selected(int command_id, void *ctx)
{
    HWND hwnd = (HWND)ctx;
    if (command_id > 0 && IsWindow(hwnd)) PostMessageW(hwnd, msg_menu_command, (WPARAM)command_id, 0);
}

static void show_menu(NoteView *view, const MenuList *root, const MenuList *format, const MenuList *colors,
    const MenuList *sizes, const MenuList *opacity, POINT anchor, BOOL center)
{
    if (g_test_mode || !root->count) return;
    as_tray_tip_hide();
    AsMenuSubmenu subs[4];
    int count = 0;
    if (format && format->count) subs[count++] = (AsMenuSubmenu){ submenu_format, format->items, format->count };
    if (colors && colors->count) subs[count++] = (AsMenuSubmenu){ submenu_color, colors->items, colors->count };
    if (sizes && sizes->count) subs[count++] = (AsMenuSubmenu){ submenu_size, sizes->items, sizes->count };
    if (opacity && opacity->count) subs[count++] = (AsMenuSubmenu){ submenu_opacity, opacity->items, opacity->count };
    as_popup_menu_show_with_submenus(g_instance, view->hwnd, root->items, root->count, subs, count,
        anchor, FALSE, center, view->dpi, g_dark, menu_selected, popup_dismissed, view->hwnd);
}

static BOOL find_hit(const NoteView *view, int id, NoteHit *out)
{
    for (int i = 0; i < view->hit_count; i++) {
        if (view->hits[i].id == id) {
            *out = view->hits[i];
            return TRUE;
        }
    }
    return FALSE;
}

static POINT menu_anchor(const NoteView *view, int id)
{
    NoteHit hit;
    POINT pt;
    if (find_hit(view, id, &hit)) {
        pt.x = (LONG)(hit.x + hit.w / 2);
        pt.y = (LONG)(hit.y + hit.h + fpx(view, 4));
        ClientToScreen(view->hwnd, &pt);
    } else {
        GetCursorPos(&pt);
    }
    return pt;
}

static void more_menu(NoteView *view, POINT anchor, BOOL center)
{
    AsNoteMeta *note = view_note(view);
    MenuList root = { g_menu_root, 0, ARRAYSIZE(g_menu_root) }, format = { g_menu_format, 0, ARRAYSIZE(g_menu_format) };
    MenuList colors = { g_menu_colors, 0, ARRAYSIZE(g_menu_colors) }, sizes = { g_menu_sizes, 0, ARRAYSIZE(g_menu_sizes) };
    MenuList opacity = { g_menu_opacity, 0, ARRAYSIZE(g_menu_opacity) };
    if (view->sticky) {
        menu_item(&root, note_main, L"在便签中打开", NULL);
        if (note && !note->deleted) {
            menu_item(&root, note_topmost, L"置顶显示", NULL)->checked = note->sticky_topmost;
            menu_item(&root, note_collapse, view->collapsed ? L"展开" : L"折叠", L"双击标题栏");
        }
    } else {
        menu_item(&root, note_open_file, L"关联纯文本文件…", NULL);
        menu_item(&root, note_import, L"导入 Markdown…", NULL);
    }
    if (note && note->deleted) {
        menu_separator(&root);
        menu_item(&root, note_restore, L"恢复便签", NULL);
        menu_item(&root, note_erase, L"永久删除…", NULL)->danger = TRUE;
    } else if (note && !view->failed_load) {
        menu_separator(&root);
        if (!view->collapsed) menu_item(&root, note_find, L"查找与替换…", L"Ctrl+H");
        if (!note->is_plain_file && !view->collapsed) {
            build_format_menu(&format);
            menu_submenu(&root, submenu_format, L"文字格式");
        }
        build_color_menu(&colors, view, note);
        menu_submenu(&root, submenu_color, L"纸张颜色");
        if (view->sticky) {
            build_opacity_menu(&opacity, note);
            menu_submenu(&root, submenu_opacity, L"透明度");
            menu_item(&root, note_clear, L"透明背景（只显示文字）", NULL)->checked = note->sticky_clear;
            menu_item(&root, note_style_default, L"设为新桌面贴的默认样式", NULL)->checked = is_default_style(note);
        }
        if (!note->is_plain_file) {
            build_size_menu(&sizes, note);
            menu_submenu(&root, submenu_size, L"正文字号");
        }
        if (view->sticky && !view->collapsed) menu_item(&root, note_check, L"添加或勾选待办", L"Ctrl+Enter");
        if (view->external_changed) menu_item(&root, note_copy, L"保存副本为独立便签", NULL);
        menu_item(&root, note_export, L"导出 Markdown…", NULL);
    }
    if (note && !note->deleted && !view->sticky) {
        menu_separator(&root);
        menu_item(&root, note_delete, L"移到最近删除", NULL)->danger = TRUE;
    }
    if (view->sticky) {
        menu_separator(&root);
        menu_item(&root, note_close_sticky, L"关闭桌面贴", NULL);
    }
    show_menu(view, &root, &format, &colors, &sizes, &opacity, anchor, center);
}

static void row_menu(NoteView *view, POINT anchor)
{
    AsNoteMeta *note = view_note(view);
    if (!note) return;
    MenuList root = { g_menu_root, 0, ARRAYSIZE(g_menu_root) };
    MenuList colors = { g_menu_colors, 0, ARRAYSIZE(g_menu_colors) };
    if (note->deleted) {
        menu_item(&root, note_restore, L"恢复便签", NULL);
        menu_item(&root, note_erase, L"永久删除…", NULL)->danger = TRUE;
    } else {
        menu_item(&root, note_stick, note->sticky_open ? L"显示桌面贴" : L"贴到桌面", NULL);
        menu_item(&root, note_pin, note->pinned ? L"取消固定" : L"固定到顶部", NULL);
        if (!view->failed_load) {
            build_color_menu(&colors, view, note);
            menu_submenu(&root, submenu_color, L"纸张颜色");
            menu_item(&root, note_export, L"导出 Markdown…", NULL);
        }
        menu_separator(&root);
        menu_item(&root, note_delete, L"移到最近删除", NULL)->danger = TRUE;
    }
    show_menu(view, &root, NULL, &colors, NULL, NULL, anchor, FALSE);
}

static void format_menu(NoteView *view, POINT anchor)
{
    MenuList root = { g_menu_root, 0, ARRAYSIZE(g_menu_root) };
    build_format_menu(&root);
    show_menu(view, &root, NULL, NULL, NULL, NULL, anchor, TRUE);
}

static void color_menu(NoteView *view, POINT anchor)
{
    AsNoteMeta *note = view_note(view);
    if (!note) return;
    MenuList root = { g_menu_root, 0, ARRAYSIZE(g_menu_root) };
    build_color_menu(&root, view, note);
    show_menu(view, &root, NULL, NULL, NULL, NULL, anchor, TRUE);
}

static const wchar_t *tip_text(const NoteView *view, int id)
{
    const AsNoteMeta *note = view_note(view);
    if (id >= note_color && id < note_color + AS_NOTE_COLOR_COUNT) return as_note_color_name(id - note_color);
    switch (id) {
    case note_style: return view->style_open ? L"收起颜色与样式" : L"颜色与样式";
    case note_custom_color: return L"自定义颜色…";
    case note_clear: return L"透明背景（只显示文字）";
    case note_opacity: return L"透明度（点按切换）";
    case note_new: return L"新建便签  Ctrl+N";
    case note_format_menu: return L"文字格式";
    case note_check: return L"待办清单  Ctrl+Enter";
    case note_color_menu: return L"纸张颜色";
    case note_pin: return note && note->pinned ? L"取消固定" : L"固定到顶部";
    case note_stick: return note && note->sticky_open ? L"显示桌面贴" : L"贴到桌面";
    case note_more: return L"更多";
    case note_delete: return L"移到最近删除";
    case note_erase: return L"永久删除";
    case note_search_clear: return L"清除搜索";
    case note_close_sticky: return L"关闭桌面贴（便签仍保留）";
    case note_main: return L"在便签中打开";
    case note_topmost: return note && note->sticky_topmost ? L"取消置顶" : L"置顶显示";
    case note_collapse: return view->collapsed ? L"展开" : L"折叠";
    default: return NULL;
    }
}

static void show_window(NoteView *view, BOOL activate)
{
    if (g_test_mode) return;
    if (IsIconic(view->hwnd)) ShowWindow(view->hwnd, SW_RESTORE);
    else ShowWindow(view->hwnd, activate ? SW_SHOW : SW_SHOWNOACTIVATE);
    if (activate) {
        SetForegroundWindow(view->hwnd);
        if (IsWindowEnabled(view->editor) && !view->collapsed) SetFocus(view->editor);
    }
}

static void mark_edited(NoteView *view)
{
    if (view->updating || !view->ready || view->failed_load || !view_note(view)) return;
    if (g_draft && g_draft != view && !flush_draft()) return;
    g_draft = view;
    status(view, L"保存中…");
    if (!SetTimer(view->hwnd, note_save_timer, 440, NULL)) flush_draft();
}

static void apply_font_size(NoteView *view, AsNoteMeta *note, int points)
{
    note->font_size_pt = points;
    CHARFORMAT2W fmt = { .cbSize = sizeof(fmt), .dwMask = CFM_SIZE, .yHeight = points * 20 };
    SendMessageW(view->editor, EM_SETCHARFORMAT, SCF_ALL, (LPARAM)&fmt);
    SendMessageW(view->editor, EM_SETCHARFORMAT, SCF_DEFAULT, (LPARAM)&fmt);
    mark_edited(view);
}


static void collapse_sticky(NoteView *view, AsNoteMeta *note)
{
    RECT rect, client;
    GetWindowRect(view->hwnd, &rect);
    GetClientRect(view->hwnd, &client);
    if (!view->collapsed) note->sticky_h = rect.bottom - rect.top;
    view->collapsed = !view->collapsed;
    view->style_open = FALSE;
    note->sticky_collapsed = view->collapsed;
    int frame = (rect.bottom - rect.top) - client.bottom;
    int height = view->collapsed ? frame + px(view, k_strip_h) : (int)max(note->sticky_h, px(view, k_sticky_min_h));
    SetWindowPos(view->hwnd, NULL, 0, 0, rect.right - rect.left, height, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    layout(view);
    refresh_view(view);
    invalidate(view);
    update_clear(view);
}

static void move_to_trash(NoteView *view, AsNoteMeta *note)
{
    note->deleted = TRUE;
    BOOL was_open = note->sticky_open;
    note->sticky_open = FALSE;
    g_meta_dirty = TRUE;
    if (!persist()) {
        note->deleted = FALSE;
        note->sticky_open = was_open;
        notify_error(view, L"无法将便签移到废纸篓");
        return;
    }
    for (NoteView *sticky = g_stickies; sticky; sticky = sticky->next) {
        if (strcmp(sticky->id, note->id) == 0) { DestroyWindow(sticky->hwnd); break; }
    }
    view->id[0] = 0;
    refresh_list(TRUE);
    select_row(view, 0);
}

/* ---------- sticky colour & opacity ---------- */

static void apply_opacity(NoteView *view)
{
    const AsNoteMeta *note = view_note(view);
    if (!view->sticky || !note || !view->hwnd || view->clear_idle) return;
    int opacity = as_notes_clamp_opacity(note->sticky_opacity);
    LONG_PTR ex = GetWindowLongPtrW(view->hwnd, GWL_EXSTYLE);
    BOOL layered = (ex & WS_EX_LAYERED) != 0, want = opacity < AS_NOTE_OPACITY_MAX;
    if (layered != want) {
        /* The Direct2D target belongs to the old redirection surface */
        as_canvas_destroy(view->canvas);
        view->canvas = NULL;
        SetWindowLongPtrW(view->hwnd, GWL_EXSTYLE, want ? ex | WS_EX_LAYERED : ex & ~WS_EX_LAYERED);
    }
    if (want) SetLayeredWindowAttributes(view->hwnd, 0, (BYTE)(opacity * 255 / 100), LWA_ALPHA);
    if (layered != want) RedrawWindow(view->hwnd, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_ALLCHILDREN);
}

/* Repaint every open window that shows this note */
static void restyle_note(const AsNoteMeta *note)
{
    if (g_main && strcmp(g_main->id, note->id) == 0) apply_palette(g_main, note);
    for (NoteView *sticky = g_stickies; sticky; sticky = sticky->next) {
        if (strcmp(sticky->id, note->id) != 0) continue;
        apply_palette(sticky, note);
        apply_opacity(sticky);
    }
}

static BOOL pick_custom_color(NoteView *view, const AsNoteMeta *note, int *out_rgb)
{
    if (g_test_mode || g_in_file_dialog) return FALSE;
    if (!g_custom_colors[0]) {
        for (int i = 0; i < 16; i++) g_custom_colors[i] = RGB(255, 255, 255);
        for (int i = AS_NOTE_COLOR_YELLOW; i < AS_NOTE_COLOR_COUNT; i++) {
            AsNotePaperPalette paper;
            as_note_color_palette(i, FALSE, TRUE, &paper);
            g_custom_colors[i - 1] = color(paper.body_bg);
        }
    }
    AsNotePaperPalette current;
    as_note_paper_palette(note->color, note->custom_color, FALSE, TRUE, &current);
    CHOOSECOLORW chooser = { .lStructSize = sizeof(chooser), .hwndOwner = view->hwnd,
        .rgbResult = color(current.body_bg), .lpCustColors = g_custom_colors,
        .Flags = CC_FULLOPEN | CC_RGBINIT | CC_ANYCOLOR };
    g_in_file_dialog = TRUE;
    BOOL picked = ChooseColorW(&chooser);
    g_in_file_dialog = FALSE;
    if (!picked) return FALSE;
    COLORREF value = chooser.rgbResult;
    *out_rgb = (GetRValue(value) << 16) | (GetGValue(value) << 8) | GetBValue(value);
    return TRUE;
}

static int next_opacity(int opacity)
{
    opacity = as_notes_clamp_opacity(opacity);
    for (size_t i = 0; i < ARRAYSIZE(k_opacity_steps); i++) {
        if (k_opacity_steps[i] < opacity) return k_opacity_steps[i];
    }
    return k_opacity_steps[0];
}

static void erase_note(NoteView *view)
{
    if (!as_notes_store_remove_permanent(&g_notes, store_dir(), view->id)) {
        notify_error(view, L"删除便签失败");
        return;
    }
    view->id[0] = 0;
    refresh_list(TRUE);
    select_row(view, 0);
}

static void erase_confirmed(void *ctx)
{
    HWND hwnd = (HWND)ctx;
    if (IsWindow(hwnd)) PostMessageW(hwnd, msg_erase_confirmed, 0, 0);
}

static void confirm_erase(NoteView *view, const AsNoteMeta *note)
{
    if (g_test_mode) {
        erase_note(view);
        return;
    }
    strcpy(view->pending_erase, note->id);
    if (as_confirm_dialog_show(g_instance, view->hwnd, L"永久删除这张便签？",
            L"删除后无法再从「最近删除」中恢复。", L"永久删除", TRUE, L"notes.png", view->dpi, g_dark,
            erase_confirmed, view->hwnd)) return;
    view->pending_erase[0] = 0;
    if (MessageBoxW(view->hwnd, L"永久删除这张便签？", L"AquaShell 便签",
            MB_YESNO | MB_DEFBUTTON2 | MB_ICONWARNING) == IDYES) erase_note(view);
}

static void command(NoteView *view, int id)
{
    as_tray_tip_hide();
    if (id == note_more) { more_menu(view, menu_anchor(view, id), TRUE); return; }
    if (id == note_format_menu) { format_menu(view, menu_anchor(view, id)); return; }
    if (id == note_color_menu) { color_menu(view, menu_anchor(view, id)); return; }
    if (id == note_search_clear && view->search) {
        SetWindowTextW(view->search, L"");
        SetFocus(view->search);
        return;
    }
    if (id == note_find) { open_find(view); return; }
    if (id == note_export) { export_markdown(view); return; }
    if (id == note_close_sticky && view->sticky) { hide_note(view); return; }
    if (id == note_style && view->sticky) {
        view->style_open = !view->style_open && !view->collapsed;
        layout(view);
        return;
    }
    if (id == note_copy && view == g_draft && view->external_changed) {
        if (!g_main && !as_notes_panel_open(g_instance, g_dark, NULL)) return;
        wchar_t *text = editor_text(view->editor, TRUE);
        if (text) create_note(view, NULL, text);
        free(text);
        return;
    }
    if (!flush_draft()) {
        notify_error(g_draft ? g_draft : view, L"保存失败，请先保存当前正文。");
        return;
    }
    AsNoteMeta *note = view_note(view);
    if (id == note_new) { create_note(view, NULL, NULL); return; }
    if (id == note_open_file || id == note_import) { open_text(view, id == note_import); return; }
    if (id == note_main) { as_notes_panel_open(g_instance, g_dark, view->id); return; }
    if (!note) return;

    if (id == note_erase && note->deleted) {
        confirm_erase(view, note);
        return;
    }
    if (id == note_restore && note->deleted) {
        note->deleted = FALSE;
        g_meta_dirty = TRUE;
        if (!persist()) { note->deleted = TRUE; notify_error(view, L"恢复便签失败"); return; }
        char restored[40];
        strcpy(restored, note->id);
        choose_main_note(restored);
        return;
    }
    if (note->deleted) return;
    if (id == note_delete && !view->sticky) { move_to_trash(view, note); return; }
    if (view->failed_load) return;

    if (id >= note_color && id < note_color + AS_NOTE_COLOR_COUNT) {
        note->color = id - note_color;
        restyle_note(note);
    } else if (id == note_custom_color) {
        int rgb = 0;
        if (!pick_custom_color(view, note, &rgb) || !(note = view_note(view))) return;
        note->color = AS_NOTE_COLOR_CUSTOM;
        note->custom_color = rgb;
        restyle_note(note);
    } else if ((id == note_opacity || (id >= note_alpha + AS_NOTE_OPACITY_MIN && id <= note_alpha + AS_NOTE_OPACITY_MAX))) {
        note->sticky_opacity = id == note_opacity ? next_opacity(note->sticky_opacity) : id - note_alpha;
        restyle_note(note);
    } else if (id == note_style_default) {
        as_notes_store_set_sticky_style(&g_notes, note->color ? note->color : AS_NOTE_COLOR_YELLOW,
            note->custom_color, note->sticky_opacity, note->sticky_clear);
    } else if (id == note_clear && view->sticky) {
        note->sticky_clear = !note->sticky_clear;
        /* Preview right away: move the caret out of the text so the sticky drops its paper */
        if (note->sticky_clear && GetFocus() == view->editor) SetFocus(view->hwnd);
        update_clear(view);
    } else if (id >= note_font + 10 && id <= note_font + 28 && !note->is_plain_file) {
        apply_font_size(view, note, id - note_font);
    } else if (id == note_pin) {
        note->pinned = !note->pinned;
    } else if (id == note_stick) {
        if (!open_sticky(view->id, TRUE)) notify_error(view, L"无法打开桌面便利贴");
        return;
    } else if (id == note_topmost && view->sticky) {
        note->sticky_topmost = !note->sticky_topmost;
        SetWindowPos(view->hwnd, note->sticky_topmost ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0,
            SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    } else if (id == note_collapse && view->sticky) {
        collapse_sticky(view, note);
    } else if (id == note_check) {
        checklist_action(view);
        SetFocus(view->editor);
        return;
    } else if (!note->is_plain_file && ((id >= note_bold && id <= note_underline) || id == note_strike)) {
        format_action(view, id);
        mark_edited(view);
        SetFocus(view->editor);
        return;
    } else if (!note->is_plain_file && id >= note_body_style && id <= note_numbering) {
        if (id == note_bullets || id == note_numbering) list_action(view, id);
        else heading_action(view, id, note->font_size_pt);
        mark_edited(view);
        SetFocus(view->editor);
        return;
    } else {
        return;
    }

    g_meta_dirty = TRUE;
    refresh_view(view);
    refresh_list(FALSE);
    invalidate(view);
    if (!persist()) warn(view, L"保存失败，按 Ctrl+S 重试");
}

/* ---------- layout & child controls ---------- */

static NoteGeo geometry(const NoteView *view)
{
    NoteGeo g = { .side_w = px(view, k_side_w), .header = px(view, k_header_h), .footer = px(view, k_footer_h) };
    int rest = view->client_w - g.side_w, min_editor = px(view, k_editor_min_w);
    g.list_w = px(view, k_list_w);
    if (rest - g.list_w < min_editor) g.list_w = max(px(view, k_list_min_w), rest - min_editor);
    g.list_x = g.side_w;
    g.ed_x = g.list_x + g.list_w;
    g.ed_w = max(0, view->client_w - g.ed_x);
    return g;
}

static void place(HWND child, int x, int y, int width, int height)
{
    if (child) MoveWindow(child, x, y, max(width, 0), max(height, 0), TRUE);
}

static void layout(NoteView *view)
{
    if (!view->ready) return;
    RECT rect;
    GetClientRect(view->hwnd, &rect);
    view->client_w = rect.right;
    view->client_h = rect.bottom;
    if (view->canvas) as_canvas_resize(view->canvas, max(1, (int)rect.right), max(1, (int)rect.bottom));
    int width = rect.right, height = rect.bottom, field_h = px(view, 20);
    if (view->sticky) {
        int strip = px(view, k_strip_h) + (view->style_open && !view->collapsed ? px(view, k_style_h) : 0);
        int pad = px(view, k_sticky_pad);
        ShowWindow(view->editor, view->collapsed ? SW_HIDE : SW_SHOWNA);
        if (!view->collapsed) {
            place(view->editor, 0, strip + px(view, 6), width, height - strip - px(view, 6) - pad);
            set_editor_rect(view, px(view, 14), 0, px(view, 12), 0);
        }
        invalidate(view);
        return;
    }
    NoteGeo g = geometry(view);
    int search_y = g.header + px(view, 2), search_h = px(view, 30);
    place(view->search, g.list_x + px(view, 42), search_y + (search_h - field_h) / 2,
        g.list_w - px(view, 24 + 30 + 28), field_h);
    int top = g.header + px(view, 24), bottom = height - g.footer;
    place(view->editor, g.ed_x + 1, top, g.ed_w - 1, bottom - top);
    int side = max(px(view, 28), (g.ed_w - px(view, k_text_column)) / 2);
    set_editor_rect(view, side, px(view, 2), max(px(view, 12), side - px(view, 8)), px(view, 6));
    int pill_w = min(px(view, 176), g.ed_w / 2), pill_h = px(view, 26);
    int pill_y = height - g.footer + (g.footer - pill_h) / 2;
    place(view->folder, g.ed_x + px(view, 16 + 28), pill_y + (pill_h - field_h) / 2,
        pill_w - px(view, 28 + 12), field_h);
    if (view->mica && view->glass_w != g.side_w) {
        view->glass_w = g.side_w;
        nc_set_mica(view->hwnd, TRUE, g.side_w);
    }
    clamp_list_scroll(view);
    invalidate(view);
}

static HWND child(NoteView *view, const wchar_t *class_name, DWORD style, int id)
{
    return CreateWindowExW(0, class_name, L"", WS_CHILD | WS_VISIBLE | style, 0, 0, 0, 0,
        view->hwnd, (HMENU)(INT_PTR)id, g_instance, NULL);
}

static LRESULT CALLBACK editor_messages(HWND editor, UINT msg, WPARAM wp, LPARAM lp,
    UINT_PTR subclass_id, DWORD_PTR ref)
{
    (void)subclass_id;
    NoteView *view = (NoteView *)ref;
    if (msg == WM_KEYDOWN && (GetKeyState(VK_CONTROL) & 0x8000) && !(GetKeyState(VK_MENU) & 0x8000)) {
        int action = 0;
        if (wp == 'S') { if (flush_draft()) refresh_view(view); return 0; }
        if (wp == 'N' && !view->sticky) action = note_new;
        if (wp == 'F' || wp == 'H') action = note_find;
        if (wp == 'B') action = note_bold;
        if (wp == 'I') action = note_italic;
        if (wp == 'U') action = note_underline;
        if (wp == VK_RETURN) action = note_check;
        if (action) { command(view, action); return 0; }
    }
    if (msg == WM_CHAR && (GetKeyState(VK_CONTROL) & 0x8000) && !(GetKeyState(VK_MENU) & 0x8000) &&
        (wp == 2 || wp == 6 || wp == 8 || wp == 9 || wp == 14 || wp == 19 || wp == 21 || wp == 13)) return 0;
    return DefSubclassProc(editor, msg, wp, lp);
}

/* Search and group fields: Return/Escape move on instead of beeping */
static LRESULT CALLBACK field_messages(HWND field, UINT msg, WPARAM wp, LPARAM lp,
    UINT_PTR subclass_id, DWORD_PTR ref)
{
    (void)subclass_id;
    NoteView *view = (NoteView *)ref;
    BOOL ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    if (msg == WM_KEYDOWN) {
        if (field == view->search) {
            if (wp == VK_DOWN) {
                SetFocus(view->hwnd);
                if (view->selected_row < 0) step_selection(view, 1);
                return 0;
            }
            if (wp == VK_RETURN) {
                if (IsWindowVisible(view->editor)) SetFocus(view->editor);
                return 0;
            }
            if (wp == VK_ESCAPE) {
                if (GetWindowTextLengthW(field)) SetWindowTextW(field, L"");
                else SetFocus(view->hwnd);
                return 0;
            }
        } else if (wp == VK_RETURN || wp == VK_ESCAPE) {
            AsNoteMeta *note = view_note(view);
            if (wp == VK_ESCAPE) SetWindowTextW(field, note ? note->folder : L"");
            SetFocus(IsWindowVisible(view->editor) ? view->editor : view->hwnd);
            return 0;
        }
        if (ctrl && wp == 'N') { command(view, note_new); return 0; }
    }
    if (msg == WM_CHAR && (wp == L'\r' || wp == 27 || (ctrl && wp == 14))) return 0;
    return DefSubclassProc(field, msg, wp, lp);
}

static void setup_fonts(NoteView *view)
{
    HFONT font = CreateFontW(-px(view, 13), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, 0, L"Microsoft YaHei UI");
    if (!font) return;
    if (view->search) SendMessageW(view->search, WM_SETFONT, (WPARAM)font, TRUE);
    if (view->folder) SendMessageW(view->folder, WM_SETFONT, (WPARAM)font, TRUE);
    if (view->font) DeleteObject(view->font);
    view->font = font;
}

static BOOL create_controls(NoteView *view)
{
    view->dpi = GetDpiForWindow(view->hwnd);
    if (!view->dpi) view->dpi = USER_DEFAULT_SCREEN_DPI;
    view->editor = child(view, MSFTEDIT_CLASS, WS_TABSTOP | (view->sticky ? 0 : WS_VSCROLL) | ES_MULTILINE |
        ES_AUTOVSCROLL | ES_NOHIDESEL, note_editor);
    if (!view->editor) return FALSE;
    SendMessageW(view->editor, EM_EXLIMITTEXT, 0, max_note_chars);
    SendMessageW(view->editor, EM_SETEVENTMASK, 0, ENM_CHANGE);
    if (!SetWindowSubclass(view->editor, editor_messages, 1, (DWORD_PTR)view)) return FALSE;
    if (!view->sticky) {
        view->search = child(view, L"EDIT", WS_TABSTOP | ES_AUTOHSCROLL, note_search);
        view->folder = child(view, L"EDIT", WS_TABSTOP | ES_AUTOHSCROLL, note_folder);
        if (!view->search || !view->folder ||
            !SetWindowSubclass(view->search, field_messages, 2, (DWORD_PTR)view) ||
            !SetWindowSubclass(view->folder, field_messages, 3, (DWORD_PTR)view)) return FALSE;
        SendMessageW(view->search, EM_SETCUEBANNER, TRUE, (LPARAM)L"搜索");
        SendMessageW(view->search, EM_LIMITTEXT, 255, 0);
        SendMessageW(view->folder, EM_SETCUEBANNER, TRUE, (LPARAM)L"未分组");
        SendMessageW(view->folder, EM_LIMITTEXT, 47, 0);
    }
    setup_fonts(view);
    return TRUE;
}

/* ---------- hit testing ---------- */

static void add_hit(NoteView *view, int id, float x, float y, float w, float h)
{
    if (view->hit_count < max_hits && w > 0 && h > 0) view->hits[view->hit_count++] = (NoteHit){ id, x, y, w, h };
}

static int hit_at(const NoteView *view, POINT pt)
{
    for (int i = view->hit_count - 1; i >= 0; i--) {
        const NoteHit *hit = &view->hits[i];
        if ((float)pt.x >= hit->x && (float)pt.x < hit->x + hit->w &&
            (float)pt.y >= hit->y && (float)pt.y < hit->y + hit->h) return hit->id;
    }
    return 0;
}

/* ---------- dates ---------- */

static BOOL local_time(uint64_t ms, SYSTEMTIME *out)
{
    if (!ms || ms > (UINT64_MAX - UINT64_C(116444736000000000)) / 10000) return FALSE;
    ULARGE_INTEGER ticks = { .QuadPart = ms * 10000 + UINT64_C(116444736000000000) };
    FILETIME time = { ticks.LowPart, ticks.HighPart };
    SYSTEMTIME utc;
    return FileTimeToSystemTime(&time, &utc) && SystemTimeToTzSpecificLocalTime(NULL, &utc, out);
}

static LONGLONG day_number(const SYSTEMTIME *t)
{
    SYSTEMTIME day = { .wYear = t->wYear, .wMonth = t->wMonth, .wDay = t->wDay };
    FILETIME time;
    if (!SystemTimeToFileTime(&day, &time)) return 0;
    ULARGE_INTEGER value = { .LowPart = time.dwLowDateTime, .HighPart = time.dwHighDateTime };
    return (LONGLONG)(value.QuadPart / UINT64_C(864000000000));
}

/* Notes-style list date: time today, then 昨天, the weekday, the date */
static void short_time(uint64_t ms, wchar_t *out, size_t cap)
{
    static const wchar_t *const weekdays[7] = { L"星期日", L"星期一", L"星期二", L"星期三", L"星期四", L"星期五", L"星期六" };
    SYSTEMTIME when, now;
    out[0] = 0;
    if (!local_time(ms, &when)) return;
    GetLocalTime(&now);
    LONGLONG age = day_number(&now) - day_number(&when);
    if (age <= 0) swprintf(out, cap, L"%02u:%02u", when.wHour, when.wMinute);
    else if (age == 1) lstrcpynW(out, L"昨天", (int)cap);
    else if (age < 7) lstrcpynW(out, weekdays[when.wDayOfWeek % 7], (int)cap);
    else if (when.wYear == now.wYear) swprintf(out, cap, L"%u月%u日", when.wMonth, when.wDay);
    else swprintf(out, cap, L"%u/%u/%u", when.wYear, when.wMonth, when.wDay);
}

static void long_time(uint64_t ms, wchar_t *out, size_t cap)
{
    SYSTEMTIME when;
    out[0] = 0;
    if (local_time(ms, &when))
        swprintf(out, cap, L"%u年%u月%u日 %02u:%02u", when.wYear, when.wMonth, when.wDay, when.wHour, when.wMinute);
}

/* ---------- painting ---------- */

static const AsColor k_clear = { 0, 0, 0, 0 };

static void tool_button(NoteView *view, AsCanvas *c, int id, float x, float y, float w, float h,
    wchar_t glyph, const wchar_t *label, BOOL enabled, AsColor ink)
{
    if (enabled && view->hover == id)
        as_canvas_round_rect(c, x, y, w, h, fpx(view, 6), view->press == id ? view->theme.press : view->theme.hover,
            k_clear, 0);
    AsColor tint = enabled ? ink : nc_alpha(ink, 0.34f);
    if (glyph) nc_glyph(c, x, y, w, h, glyph, fpx(view, 15), tint);
    else nc_label(c, x, y, w, h, label, nc_text(fpx(view, 15), 600, tint, AS_TEXT_ALIGN_CENTER));
    if (enabled) add_hit(view, id, x, y, w, h);
}

static void side_item(NoteView *view, AsCanvas *c, int code, wchar_t glyph, const wchar_t *label, int count,
    float y, float width, float clip_top, float clip_bottom)
{
    const NcTheme *t = &view->theme;
    float s = fpx(view, 1), x = 10 * s, w = width - 20 * s, h = k_side_row_h * s;
    BOOL selected = code < filter_folder ? view->filter == code :
        view->filter == filter_folder && same_folder(view->folders[code - filter_folder], view->filter_folder);
    if (selected) as_canvas_round_rect(c, x, y, w, h, 7 * s, t->side_select, k_clear, 0);
    AsColor ink = selected && t->high_contrast ? t->select_text : t->text;
    nc_glyph(c, x + 4 * s, y, 26 * s, h, glyph, 15 * s, selected && t->high_contrast ? ink : t->accent);
    nc_label(c, x + 34 * s, y, w - 78 * s, h, label, nc_text(13 * s, 400, ink, AS_TEXT_ALIGN_LEFT));
    if (count) {
        wchar_t number[16];
        swprintf(number, ARRAYSIZE(number), L"%d", count);
        nc_label(c, x + w - 46 * s, y, 38 * s, h, number, nc_text(12 * s, 400, selected && t->high_contrast ? ink : t->sub,
            AS_TEXT_ALIGN_RIGHT));
    }
    float top = max(y, clip_top), bottom = min(y + h, clip_bottom);
    if (bottom > top) add_hit(view, hit_side + code, x, top, w, bottom - top);
}

static void paint_sidebar(NoteView *view, AsCanvas *c, const NoteGeo *g)
{
    const NcTheme *t = &view->theme;
    float s = fpx(view, 1), width = (float)g->side_w, top = (float)g->header, bottom = (float)view->client_h;
    if (view->mica) as_canvas_fill_rect(c, 0, 0, width, bottom, t->sidebar_tint);
    int pressed = view->caption_press == HTCLOSE ? NC_LIGHT_CLOSE : view->caption_press == HTMINBUTTON ? NC_LIGHT_MIN :
        view->caption_press == HTMAXBUTTON ? NC_LIGHT_ZOOM : -1;
    nc_traffic_paint(c, 20 * s, top / 2, s, view->active, view->caption_hover != 0, pressed, t->dark);

    as_canvas_push_clip(c, 0, top, width, bottom - top);
    AsTextStyle section = nc_text(11.5f * s, 600, nc_alpha(t->sub, 0.9f), AS_TEXT_ALIGN_LEFT);
    float y = top + 2 * s - view->side_scroll, step = (k_side_row_h + 2) * s;
    nc_label(c, 22 * s, y, width - 40 * s, 24 * s, L"我的便签", section);
    y += 26 * s;
    side_item(view, c, filter_all, 0xE8B7, L"所有便签", view->counts[filter_all], y, width, top, bottom);
    y += step;
    side_item(view, c, filter_pinned, 0xE718, L"已固定", view->counts[filter_pinned], y, width, top, bottom);
    y += step;
    if (view->folder_count) {
        y += 10 * s;
        nc_label(c, 22 * s, y, width - 40 * s, 24 * s, L"分组", section);
        y += 26 * s;
        for (int f = 0; f < view->folder_count; f++) {
            side_item(view, c, filter_folder + f, 0xE8B7, view->folders[f], view->folder_counts[f], y, width, top, bottom);
            y += step;
        }
    }
    y += 10 * s;
    side_item(view, c, filter_trash, 0xE74D, L"最近删除", view->counts[filter_trash], y, width, top, bottom);
    y += step;
    view->side_content_h = y + view->side_scroll - top + 8 * s;
    as_canvas_pop_clip(c);
}

static const wchar_t *filter_title(const NoteView *view)
{
    switch (view->filter) {
    case filter_pinned: return L"已固定";
    case filter_trash: return L"最近删除";
    case filter_folder: return view->filter_folder;
    default: return L"所有便签";
    }
}

static void paint_row(NoteView *view, AsCanvas *c, int row, float x, float y, float w, float h,
    float clip_top, float clip_bottom)
{
    const NcTheme *t = &view->theme;
    float s = fpx(view, 1);
    int value = view->rows[row];
    if (value < 0) {
        BOOL pinned = value == row_pinned_header;
        float tx = x + 20 * s;
        if (pinned) {
            nc_glyph(c, tx - 2 * s, y + 6 * s, 14 * s, h - 6 * s, 0xE718, 11 * s, t->sub);
            tx += 15 * s;
        }
        nc_label(c, tx, y + 6 * s, w - (tx - x) - 12 * s, h - 6 * s, pinned ? L"已固定" : L"便签",
            nc_text(12 * s, 700, t->sub, AS_TEXT_ALIGN_LEFT));
        return;
    }
    const AsNoteMeta *note = &g_notes.items[value];
    BOOL selected = row == view->selected_row;
    float bx = x + 8 * s, bw = w - 16 * s;
    if (selected) {
        as_canvas_round_rect(c, bx, y + s, bw, h - 2 * s, 8 * s, view->active ? t->select : t->select_idle, k_clear, 0);
    } else if (row + 1 < view->row_count && view->rows[row + 1] >= 0 && row + 1 != view->selected_row) {
        as_canvas_line(c, bx + 12 * s, y + h - 0.5f, bx + bw - 10 * s, y + h - 0.5f, t->separator, 1.0f);
    }
    AsColor title = selected && view->active ? t->select_text : t->text;
    AsColor detail = selected && view->active ? nc_alpha(t->select_text, 0.66f) : t->sub;
    float right = 14 * s;
    if (note->color != AS_NOTE_COLOR_DEFAULT && !t->high_contrast) {
        AsNotePaperPalette paper;
        as_note_paper_palette(note->color, note->custom_color, g_dark, FALSE, &paper);
        as_canvas_fill_ellipse(c, bx + bw - 17 * s, y + 21 * s, 4.5f * s, 4.5f * s, paper.swatch);
        right += 16 * s;
    }
    float tx = bx + 12 * s, tw = bw - 12 * s - right;
    nc_label(c, tx, y + 10 * s, tw, 22 * s, note->title, nc_text(14 * s, 600, title, AS_TEXT_ALIGN_LEFT));
    wchar_t when[32];
    short_time(note->updated_at, when, ARRAYSIZE(when));
    AsTextStyle time_style = nc_text(12.5f * s, 400, nc_alpha(title, 0.92f), AS_TEXT_ALIGN_LEFT);
    float time_w = min(nc_text_width(when, time_style), tw * 0.5f);
    nc_label(c, tx, y + 34 * s, time_w + 2 * s, 20 * s, when, time_style);
    const wchar_t *preview = note->preview[0] ? note->preview : note->is_plain_file ? L"关联的文本文件" : L"无附加文本";
    float mark = note->sticky_open ? 18 * s : 0;
    float px0 = tx + time_w + 8 * s;
    nc_label(c, px0, y + 34 * s, tx + tw + right - 14 * s - mark - px0, 20 * s, preview,
        nc_text(12.5f * s, 400, detail, AS_TEXT_ALIGN_LEFT));
    if (note->sticky_open) nc_glyph(c, bx + bw - 25 * s, y + 34 * s, 16 * s, 20 * s, 0xE70B, 11 * s, detail);
    float top = max(y, clip_top), bottom = min(y + h, clip_bottom);
    if (bottom > top) add_hit(view, hit_row + row, bx, top, bw, bottom - top);
}

static void paint_list(NoteView *view, AsCanvas *c, const NoteGeo *g)
{
    const NcTheme *t = &view->theme;
    float s = fpx(view, 1), x = (float)g->list_x, w = (float)g->list_w, height = (float)view->client_h;
    as_canvas_fill_rect(c, x, 0, w, height, t->list);
    as_canvas_line(c, x + 0.5f, 0, x + 0.5f, height, t->separator, 1.0f);
    BOOL searching = GetWindowTextLengthW(view->search) > 0;
    int notes = 0;
    for (int i = 0; i < view->row_count; i++) notes += view->rows[i] >= 0;
    nc_label(c, x + 18 * s, 8 * s, w - 78 * s, 24 * s, searching ? L"搜索结果" : filter_title(view),
        nc_text(16 * s, 700, t->text, AS_TEXT_ALIGN_LEFT));
    wchar_t count[40];
    swprintf(count, ARRAYSIZE(count), L"%d 条便签", notes);
    nc_label(c, x + 18 * s, 30 * s, w - 78 * s, 16 * s, count, nc_text(11.5f * s, 400, t->sub, AS_TEXT_ALIGN_LEFT));
    const AsNoteMeta *note = view_note(view);
    BOOL trash = view->filter == filter_trash;
    tool_button(view, c, trash ? note_erase : note_delete, x + w - 46 * s, 12 * s, 34 * s, 28 * s, 0xE74D, NULL,
        note && (trash ? note->deleted : !note->deleted), t->sub);

    float fx = x + 12 * s, fy = (float)g->header + 2 * s, fw = w - 24 * s, fh = 30 * s;
    BOOL focused = GetFocus() == view->search;
    as_canvas_round_rect(c, fx, fy, fw, fh, 8 * s, t->field, focused ? nc_alpha(t->accent, 0.85f) : k_clear,
        focused ? 2 * s : 0);
    nc_glyph(c, fx + 6 * s, fy, 24 * s, fh, 0xE721, 13 * s, t->sub);
    if (searching) {
        BOOL hover = view->hover == note_search_clear;
        float cx = fx + fw - 15 * s, cy = fy + fh / 2, k = 2.6f * s;
        as_canvas_fill_ellipse(c, cx, cy, 7 * s, 7 * s, nc_alpha(t->sub, hover ? 0.8f : 0.5f));
        as_canvas_line(c, cx - k, cy - k, cx + k, cy + k, t->field, 1.3f * s);
        as_canvas_line(c, cx - k, cy + k, cx + k, cy - k, t->field, 1.3f * s);
        add_hit(view, note_search_clear, fx + fw - 28 * s, fy, 28 * s, fh);
    }

    float top = (float)px(view, k_list_top);
    as_canvas_push_clip(c, x + 1, top, w - 1, height - top);
    float y = top + (float)px(view, 4) - view->list_scroll;
    for (int row = 0; row < view->row_count && y < height; row++) {
        float h = (float)row_height(view, row);
        if (y + h >= top) paint_row(view, c, row, x, y, w, h, top, height);
        y += h;
    }
    if (!view->row_count) {
        const wchar_t *empty = searching ? L"没有找到相关便签" : trash ? L"「最近删除」是空的" : L"这里还没有便签";
        nc_label(c, x, top + 36 * s, w, 24 * s, empty, nc_text(13 * s, 400, t->sub, AS_TEXT_ALIGN_CENTER));
    }
    as_canvas_pop_clip(c);
}

static void paint_editor(NoteView *view, AsCanvas *c, const NoteGeo *g)
{
    const NcTheme *t = &view->theme;
    float s = fpx(view, 1), x = (float)g->ed_x, w = (float)g->ed_w, height = (float)view->client_h;
    AsNoteMeta *note = view_note(view);
    BOOL editable = note && !note->deleted && !view->failed_load;
    BOOL rich = editable && !note->is_plain_file;
    AsColor icon = nc_alpha(view->palette.text, 0.6f);
    as_canvas_fill_rect(c, x, 0, w, height, view->palette.body_bg);
    as_canvas_line(c, x + 0.5f, 0, x + 0.5f, height, t->separator, 1.0f);

    float bw = 34 * s, bh = 28 * s, by = 12 * s, bx = x + 12 * s, gap = 2 * s;
    tool_button(view, c, note_new, bx, by, bw, bh, 0xE932, NULL, TRUE, icon);
    bx += bw + gap;
    tool_button(view, c, note_format_menu, bx, by, bw, bh, 0, L"Aa", rich, icon);
    bx += bw + gap;
    tool_button(view, c, note_check, bx, by, bw, bh, 0xE9D5, NULL, editable, icon);
    bx += bw + gap;
    tool_button(view, c, note_color_menu, bx, by, bw, bh, 0xE790, NULL, editable, icon);
    if (editable && note->color != AS_NOTE_COLOR_DEFAULT && !t->high_contrast) {
        AsNotePaperPalette paper;
        as_note_paper_palette(note->color, note->custom_color, g_dark, FALSE, &paper);
        float cx = bx + bw / 2 + 6.5f * s, cy = by + bh / 2 + 5.5f * s;
        as_canvas_fill_ellipse(c, cx, cy, 4.6f * s, 4.6f * s, view->palette.body_bg);
        as_canvas_fill_ellipse(c, cx, cy, 3.4f * s, 3.4f * s, paper.swatch);
    }
    float rx = x + w - 12 * s - bw;
    tool_button(view, c, note_more, rx, by, bw, bh, 0xE712, NULL, TRUE, icon);
    rx -= bw + gap;
    tool_button(view, c, note_stick, rx, by, bw, bh, 0xE70B, NULL, editable,
        note && note->sticky_open ? t->accent : icon);
    rx -= bw + gap;
    tool_button(view, c, note_pin, rx, by, bw, bh, note && note->pinned ? 0xE842 : 0xE718, NULL, editable,
        note && note->pinned ? t->accent : icon);

    if (!note) {
        nc_label(c, x, height * 0.42f, w, 24 * s, view->status_text, nc_text(14 * s, 400, t->sub, AS_TEXT_ALIGN_CENTER));
        return;
    }
    wchar_t date[64];
    if (note->deleted) lstrcpynW(date, L"已移到「最近删除」", ARRAYSIZE(date));
    else long_time(note->updated_at, date, ARRAYSIZE(date));
    nc_label(c, x, (float)g->header, w, 22 * s, date,
        nc_text(12 * s, 400, nc_alpha(view->palette.subtext, 0.9f), AS_TEXT_ALIGN_CENTER));

    float footer = (float)g->footer, fy = height - footer;
    float status_x = x + 16 * s;
    if (editable) {
        float pill_w = (float)min(px(view, 176), g->ed_w / 2), pill_h = 26 * s, py = fy + (footer - pill_h) / 2;
        AsColor pill = as_rgba(GetRValue(view->folder_bg), GetGValue(view->folder_bg), GetBValue(view->folder_bg), 255);
        BOOL focused = GetFocus() == view->folder;
        as_canvas_round_rect(c, status_x, py, pill_w, pill_h, pill_h / 2, pill,
            focused ? nc_alpha(t->accent, 0.85f) : k_clear, focused ? 2 * s : 0);
        nc_glyph(c, status_x + 6 * s, py, 22 * s, pill_h, 0xE8B7, 12 * s, nc_alpha(view->palette.text, 0.55f));
        status_x += pill_w + 12 * s;
    }
    AsColor ink = view->status_warn ? t->warn : nc_alpha(view->palette.subtext, 0.9f);
    nc_label(c, status_x, fy, x + w - 18 * s - status_x, footer, view->status_text,
        nc_text(12 * s, 400, ink, AS_TEXT_ALIGN_RIGHT));
}

static void paint_main(NoteView *view, AsCanvas *c)
{
    NoteGeo g = geometry(view);
    view->hit_count = 0;
    if (!as_canvas_begin(c, view->mica ? k_clear : view->theme.sidebar)) return;
    paint_sidebar(view, c, &g);
    paint_list(view, c, &g);
    paint_editor(view, c, &g);
    as_canvas_end(c);
}

static void sticky_icon(NoteView *view, AsCanvas *c, int id, float x, float y, float w, float h,
    wchar_t glyph, AsColor ink)
{
    float s = fpx(view, 1);
    BOOL hover = view->hover == id;
    if (hover) as_canvas_round_rect(c, x, y, w, h, 5 * s,
        nc_alpha(view->palette.text, view->press == id ? 0.16f : 0.08f), k_clear, 0);
    nc_glyph(c, x, y, w, h, glyph, 12 * s, hover ? nc_alpha(view->palette.text, 0.9f) : ink);
    add_hit(view, id, x, y, w, h);
}

/* Colour, transparency and opacity row under a sticky's title strip: the Stickies colour menu laid out inline */
static void paint_style_bar(NoteView *view, AsCanvas *c, const AsNoteMeta *note, float top, float width, float h,
    AsColor fill)
{
    float s = fpx(view, 1), cy = top + h / 2, cell = 22 * s, r = 8 * s, x = 10 * s;
    AsColor ink = view->palette.text;
    as_canvas_fill_rect(c, 0, top, width, h, fill);
    as_canvas_line(c, 0, top + h - 0.5f, width, top + h - 0.5f, nc_alpha(ink, 0.08f), 1.0f);
    int current = note->color ? note->color : AS_NOTE_COLOR_YELLOW;
    for (int i = AS_NOTE_COLOR_YELLOW; i <= AS_NOTE_COLOR_CUSTOM + 1; i++) {
        BOOL clear = i > AS_NOTE_COLOR_CUSTOM;
        int id = clear ? note_clear : i == AS_NOTE_COLOR_CUSTOM ? note_custom_color : note_color + i;
        BOOL chosen = clear ? note->sticky_clear : current == i;
        float cx = x + cell / 2;
        if (chosen || view->hover == id)
            as_canvas_round_rect(c, cx - r - 3 * s, cy - r - 3 * s, (r + 3 * s) * 2, (r + 3 * s) * 2, r + 3 * s,
                k_clear, nc_alpha(ink, chosen ? 0.62f : 0.22f), 1.6f * s);
        if (clear) {
            /* checkerboard: the usual "transparent" swatch */
            as_canvas_fill_ellipse(c, cx, cy, r, r, nc_alpha(ink, 0.25f));
            if (as_canvas_push_rounded_clip(c, cx - r + s, cy - r + s, (r - s) * 2, (r - s) * 2, r - s)) {
                float q = (r - s) * 2 / 4;
                for (int row = 0; row < 4; row++) {
                    for (int col = 0; col < 4; col++) {
                        AsColor tile = (row + col) % 2 ? as_rgba(0xC8, 0xC8, 0xCC, 255) : as_rgba(0xFF, 0xFF, 0xFF, 255);
                        as_canvas_fill_rect(c, cx - r + s + col * q, cy - r + s + row * q, q, q, tile);
                    }
                }
                as_canvas_pop_opacity(c);
            }
        } else if (i == AS_NOTE_COLOR_CUSTOM) {
            static const AsColor rainbow[6] = {
                { 0xFF, 0x5F, 0x57, 255 }, { 0xFE, 0xBC, 0x2E, 255 }, { 0x6C, 0xD4, 0x5C, 255 },
                { 0x4D, 0xB6, 0xF5, 255 }, { 0xA7, 0x7B, 0xF3, 255 }, { 0xF2, 0x6D, 0xB5, 255 },
            };
            as_canvas_gradient_round_rect(c, cx - r, cy - r, r * 2, r * 2, r, rainbow, NULL, 6,
                cx - r, cy - r, cx + r, cy + r);
            if (chosen) {
                AsColor mine = as_rgba((uint8_t)(note->custom_color >> 16), (uint8_t)(note->custom_color >> 8),
                    (uint8_t)note->custom_color, 255);
                as_canvas_fill_ellipse(c, cx, cy, r * 0.55f, r * 0.55f, mine);
            }
        } else {
            AsNotePaperPalette paper;
            as_note_color_palette(i, g_dark, TRUE, &paper);
            as_canvas_fill_ellipse(c, cx, cy, r, r, nc_alpha(ink, 0.22f));
            as_canvas_fill_ellipse(c, cx, cy, r - s, r - s, nc_mix(paper.body_bg, paper.swatch, 0.45f));
        }
        add_hit(view, id, x, top, cell, h);
        x += cell;
    }

    wchar_t label[16];
    swprintf(label, ARRAYSIZE(label), L"%d%%", as_notes_clamp_opacity(note->sticky_opacity));
    float pw = 44 * s, ph = 22 * s, left = width - 8 * s - pw, py = cy - ph / 2;
    if (left > x + 2 * s) {
        BOOL hover = view->hover == note_opacity;
        as_canvas_round_rect(c, left, py, pw, ph, ph / 2, nc_alpha(ink, hover ? 0.14f : 0.07f), k_clear, 0);
        nc_label(c, left, py, pw, ph, label, nc_text(11 * s, 600, nc_alpha(ink, 0.72f), AS_TEXT_ALIGN_CENTER));
        add_hit(view, note_opacity, left, py, pw, ph);
    }
}

/* Title strip (close box, icons, collapsed title) plus the style bar when it is open */
static void sticky_chrome(NoteView *view, AsCanvas *c, const AsNoteMeta *note, BOOL chrome, float strip_alpha)
{
    float s = fpx(view, 1), width = (float)view->client_w, strip = (float)px(view, k_strip_h);
    AsColor header = nc_alpha(view->palette.header_bg, strip_alpha);
    as_canvas_fill_rect(c, 0, 0, width, strip, header);
    AsColor line = nc_alpha(view->palette.text, 0.42f);
    float right = width - 5 * s, left = 10 * s;
    if (chrome) {
        float box = 11 * s;
        nc_close_box(c, 9 * s, (strip - box) / 2, box, s, line, view->hover == note_close_sticky);
        add_hit(view, note_close_sticky, 3 * s, 0, 23 * s, strip);
        left = 30 * s;
        float cw = 24 * s, ch = 20 * s, cy = (strip - ch) / 2;
        BOOL topmost = note && note->sticky_topmost;
        right -= cw;
        sticky_icon(view, c, note_more, right, cy, cw, ch, 0xE712, line);
        right -= cw;
        sticky_icon(view, c, note_collapse, right, cy, cw, ch, view->collapsed ? 0xE70D : 0xE70E, line);
        if (!view->collapsed) {
            right -= cw;
            if (view->style_open)
                as_canvas_round_rect(c, right, cy, cw, ch, 5 * s, nc_alpha(view->palette.text, 0.12f), k_clear, 0);
            sticky_icon(view, c, note_style, right, cy, cw, ch, 0xE790,
                view->style_open ? nc_alpha(view->palette.text, 0.8f) : line);
        }
        right -= cw;
        sticky_icon(view, c, note_topmost, right, cy, cw, ch, topmost ? 0xE842 : 0xE718,
            topmost ? nc_alpha(view->palette.text, 0.72f) : line);
        right -= cw;
        sticky_icon(view, c, note_main, right, cy, cw, ch, 0xE8A7, line);
    }
    if (view->collapsed && note)
        nc_label(c, left, 0, right - left - 4 * s, strip, note->title,
            nc_text(12 * s, 600, nc_alpha(view->palette.text, 0.78f), AS_TEXT_ALIGN_LEFT));
    if (!view->collapsed && view->style_open && note)
        paint_style_bar(view, c, note, strip, width, (float)px(view, k_style_h), header);
}

static void paint_sticky(NoteView *view, AsCanvas *c)
{
    float s = fpx(view, 1), width = (float)view->client_w, height = (float)view->client_h;
    AsNoteMeta *note = view_note(view);
    view->hit_count = 0;
    if (!as_canvas_begin(c, view->palette.body_bg)) return;
    sticky_chrome(view, c, note, view->active || view->strip_hover || view->style_open, 1.0f);
    if (!view->collapsed) {
        AsColor grip = nc_alpha(view->palette.text, 0.24f);
        for (int i = 1; i <= 3; i++) {
            float k = (float)i * 3.5f * s;
            as_canvas_line(c, width - 3 * s - k, height - 3 * s, width - 3 * s, height - 3 * s - k, grip, s);
        }
        if (view->status_warn)
            nc_label(c, 12 * s, height - 15 * s, width - 40 * s, 14 * s, view->status_text,
                nc_text(10.5f * s, 400, view->theme.warn, AS_TEXT_ALIGN_LEFT));
    }
    as_canvas_end(c);
}

/* ---------- text-only ("transparent background") stickies ---------- */

/* White text with a soft dark halo stays readable on light and dark wallpapers alike */
static void halo_text(AsCanvas *c, float x, float y, float w, float h, const wchar_t *text, AsTextStyle style, float s)
{
    static const float offsets[][3] = {
        { 0, 1.6f, 0.50f }, { 1, 0, 0.30f }, { -1, 0, 0.30f }, { 0, -1, 0.30f }, { 0, 1, 0.30f },
    };
    if (!text || !text[0] || h <= 0) return;
    AsTextStyle shade = style;
    for (size_t i = 0; i < ARRAYSIZE(offsets); i++) {
        shade.color = as_rgba(0, 0, 0, (uint8_t)(offsets[i][2] * 255.0f));
        as_canvas_draw_text(c, x + offsets[i][0] * s, y + offsets[i][1] * s, w, h, text, shade, TRUE);
    }
    as_canvas_draw_text(c, x, y, w, h, text, style, TRUE);
}

static void clear_text(NoteView *view, AsCanvas *c, const AsNoteMeta *note, float top)
{
    wchar_t *text = editor_text(view->editor, FALSE);
    if (!text) return;
    float s = fpx(view, 1), x = 14 * s, w = (float)view->client_w - 26 * s, bottom = (float)view->client_h - 8 * s;
    float size = (float)note->font_size_pt * (float)view->dpi / 72.0f;
    AsColor ink = as_rgba(255, 255, 255, 255);
    wchar_t *rest = text + wcscspn(text, L"\r\n");
    wchar_t saved = *rest;
    *rest = 0;
    AsTextStyle title = nc_text(size * 1.12f, 700, ink, AS_TEXT_ALIGN_LEFT);
    title.ellipsis = FALSE;
    SIZE measured = {0, 0};
    float title_h = 0;
    if (text[0] && as_visual_measure_wrapped_text(text, title, w, bottom - top, &measured)) title_h = (float)measured.cy;
    halo_text(c, x, top, w, title_h + 2 * s, text, title, s);
    *rest = saved;
    while (*rest == L'\r' || *rest == L'\n') rest++;
    AsTextStyle body = nc_text(size, 400, ink, AS_TEXT_ALIGN_LEFT);
    body.ellipsis = FALSE;
    float body_top = top + title_h + (title_h > 0 ? 6 * s : 0);
    if (!text[0] && !rest[0]) {
        body.color = nc_alpha(ink, 0.75f);
        halo_text(c, x, body_top, w, size * 2, L"空白便签 · 点一下开始输入", body, s);
    }
    halo_text(c, x, body_top, w, bottom - body_top, rest, body, s);
    free(text);
}

static void render_clear(NoteView *view)
{
    view->clear_pending = FALSE;
    AsNoteMeta *note = view_note(view);
    if (!view->clear_idle || !note || !view->hwnd) return;
    RECT frame;
    POINT origin = { 0, 0 };
    if (!GetWindowRect(view->hwnd, &frame) || !ClientToScreen(view->hwnd, &origin)) return;
    int w = frame.right - frame.left, h = frame.bottom - frame.top;
    AsCanvas *c = w > 0 && h > 0 ? as_canvas_create_offscreen(w, h) : NULL;
    if (!c) return;
    if (as_canvas_begin(c, k_clear)) {
        as_canvas_set_translation(c, (float)(origin.x - frame.left), (float)(origin.y - frame.top));
        float s = fpx(view, 1), width = (float)view->client_w, height = (float)view->client_h;
        BOOL chrome = view->active || view->strip_hover || view->style_open;
        view->hit_count = 0;
        BOOL clipped = as_canvas_push_rounded_clip(c, 0, 0, width, height, 6 * s);
        /* A barely visible pane keeps the whole note clickable; hovering shows where it is */
        as_canvas_fill_rect(c, 0, 0, width, height, nc_alpha(view->palette.body_bg, chrome ? 0.28f : 0.03f));
        float top = 6 * s;
        if (chrome) {
            sticky_chrome(view, c, note, TRUE, 0.92f);
            top += (float)px(view, k_strip_h) + (view->style_open ? (float)px(view, k_style_h) : 0);
        } else {
            top += (float)px(view, k_strip_h);
        }
        clear_text(view, c, note, top);
        if (clipped) as_canvas_pop_opacity(c);
        if (chrome)
            as_canvas_round_rect(c, 0, 0, width, height, 6 * s, k_clear, nc_alpha(view->palette.text, 0.18f), s);
        as_canvas_end(c);
        as_canvas_present_layered(c, view->hwnd);
    }
    as_canvas_destroy(c);
}

static BOOL clear_wanted(const NoteView *view)
{
    const AsNoteMeta *note = view_note(view);
    return view->sticky && view->ready && note && note->sticky_clear && !note->deleted && !view->collapsed &&
        !g_test_mode && g_render_ok && !(view->active && GetFocus() == view->editor);
}

/* Text-only while idle, paper again as soon as the text is being edited */
static void update_clear(NoteView *view)
{
    if (!view->sticky || !view->hwnd) return;
    BOOL want = clear_wanted(view);
    if (want == view->clear_idle) {
        if (want) invalidate(view);
        return;
    }
    LONG_PTR ex = GetWindowLongPtrW(view->hwnd, GWL_EXSTYLE);
    as_canvas_destroy(view->canvas);
    view->canvas = NULL;
    if (want) {
        view->clear_idle = TRUE;
        ShowWindow(view->editor, SW_HIDE);
        /* Re-adding the style resets any SetLayeredWindowAttributes opacity, which blocks UpdateLayeredWindow */
        if (ex & WS_EX_LAYERED) SetWindowLongPtrW(view->hwnd, GWL_EXSTYLE, ex & ~WS_EX_LAYERED);
        SetWindowLongPtrW(view->hwnd, GWL_EXSTYLE, ex | WS_EX_LAYERED);
        COLORREF no_border = 0xFFFFFFFE; /* DWMWA_COLOR_NONE */
        DwmSetWindowAttribute(view->hwnd, 34 /* DWMWA_BORDER_COLOR */, &no_border, sizeof(no_border));
        render_clear(view);
    } else {
        view->clear_idle = FALSE;
        view->clear_pending = FALSE;
        SetWindowLongPtrW(view->hwnd, GWL_EXSTYLE, ex & ~WS_EX_LAYERED);
        apply_palette(view, view_note(view));
        apply_opacity(view);
        if (!view->collapsed) ShowWindow(view->editor, SW_SHOWNA);
        RedrawWindow(view->hwnd, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_ALLCHILDREN | RDW_UPDATENOW);
    }
}

static void paint(NoteView *view, HDC dc)
{
    if (view->clear_idle) return;
    if (!view->canvas && g_render_ok) view->canvas = as_canvas_create_ex(view->hwnd, view->mica);
    if (view->canvas) {
        if (view->sticky) paint_sticky(view, view->canvas);
        else paint_main(view, view->canvas);
        return;
    }
    RECT area;
    GetClientRect(view->hwnd, &area);
    HBRUSH brush = CreateSolidBrush(color(view->palette.body_bg));
    if (brush) {
        FillRect(dc, &area, brush);
        DeleteObject(brush);
    }
}

/* ---------- window behaviour ---------- */

static void save_geometry(NoteView *view)
{
    AsNoteMeta *note = view_note(view);
    if (!view->ready || !view->sticky || !note || IsIconic(view->hwnd)) return;
    KillTimer(view->hwnd, note_geometry_timer);
    RECT r;
    if (!GetWindowRect(view->hwnd, &r)) return;
    int width = r.right - r.left, height = view->collapsed ? note->sticky_h : r.bottom - r.top;
    if (note->sticky_x != r.left || note->sticky_y != r.top || note->sticky_w != width || note->sticky_h != height) {
        note->sticky_x = r.left;
        note->sticky_y = r.top;
        note->sticky_w = width;
        note->sticky_h = height;
        g_meta_dirty = TRUE;
    }
}

static void hide_note(NoteView *view)
{
    if (!flush_draft()) return;
    if (view->sticky) {
        AsNoteMeta *note = view_note(view);
        save_geometry(view);
        if (note) {
            note->sticky_open = FALSE;
            g_meta_dirty = TRUE;
            if (!persist()) {
                note->sticky_open = TRUE;
                warn(view, L"桌面贴状态保存失败");
                return;
            }
        }
    }
    as_tray_tip_hide();
    DestroyWindow(view->hwnd);
    if (g_main) {
        refresh_view(g_main);
        refresh_list(FALSE);
    }
    if (!g_main && !g_stickies) {
        as_notes_panel_shutdown();
        if (!g_test_mode) as_render_trim_memory();
    }
}

static BOOL window_is_active(const NoteView *view)
{
    HWND front = GetForegroundWindow();
    return front && (front == view->hwnd || GetWindow(front, GW_OWNER) == view->hwnd);
}

static void set_hover(NoteView *view, int id)
{
    if (view->hover == id) return;
    view->hover = id;
    as_tray_tip_hide();
    KillTimer(view->hwnd, note_tip_timer);
    if (id && id < hit_side && tip_text(view, id)) SetTimer(view->hwnd, note_tip_timer, 650, NULL);
    invalidate(view);
}

static void show_tip(NoteView *view)
{
    NoteHit hit;
    const wchar_t *text = tip_text(view, view->hover);
    if (!text || view->press || !find_hit(view, view->hover, &hit) || as_popup_menu_is_open()) return;
    RECT rect = { (LONG)hit.x, (LONG)hit.y, (LONG)(hit.x + hit.w), (LONG)(hit.y + hit.h) };
    MapWindowPoints(view->hwnd, NULL, (POINT *)&rect, 2);
    as_tray_tip_show(text, rect);
}

static void track_leave(NoteView *view, BOOL nonclient)
{
    TRACKMOUSEEVENT track = { sizeof(track), TME_LEAVE | (nonclient ? TME_NONCLIENT : 0), view->hwnd, 0 };
    TrackMouseEvent(&track);
}

static void on_mouse_move(NoteView *view, POINT pt)
{
    track_leave(view, FALSE);
    if (view->caption_hover) {
        view->caption_hover = 0;
        invalidate(view);
    }
    BOOL strip = view->sticky && (view->clear_idle ||
        pt.y < px(view, k_strip_h) + (view->style_open && !view->collapsed ? px(view, k_style_h) : 0));
    if (strip != view->strip_hover) {
        view->strip_hover = strip;
        invalidate(view);
    }
    set_hover(view, hit_at(view, pt));
}

static void on_mouse_down(NoteView *view, POINT pt, BOOL twice)
{
    as_tray_tip_hide();
    KillTimer(view->hwnd, note_tip_timer);
    int id = hit_at(view, pt);
    if (id >= hit_row) {
        int row = id - hit_row;
        SetFocus(view->hwnd);
        if (row != view->selected_row) select_row(view, row);
        else if (twice) command(view, note_stick);
        return;
    }
    if (id >= hit_side) {
        set_filter(view, id - hit_side);
        return;
    }
    if (view->sticky && view->clear_idle && !id) {
        /* Clicking a text-only sticky brings its paper back and drops the caret where it was clicked */
        SetFocus(view->editor);
        if (!view->clear_idle) {
            POINT at = pt;
            MapWindowPoints(view->hwnd, view->editor, &at, 1);
            POINTL where = { at.x, at.y };
            LONG index = (LONG)SendMessageW(view->editor, EM_CHARFROMPOS, 0, (LPARAM)&where);
            CHARRANGE caret = { index, index };
            if (index >= 0) SendMessageW(view->editor, EM_EXSETSEL, 0, (LPARAM)&caret);
        }
        return;
    }
    if (!view->sticky) {
        NoteGeo g = geometry(view);
        if (pt.x >= g.list_x && pt.x < g.ed_x && pt.y >= px(view, k_list_top)) SetFocus(view->hwnd);
    }
    if (!id) return;
    view->press = id;
    SetCapture(view->hwnd);
    invalidate(view);
}

static void on_mouse_up(NoteView *view, POINT pt)
{
    int id = view->press;
    view->press = 0;
    if (GetCapture() == view->hwnd) ReleaseCapture();
    invalidate(view);
    if (id && hit_at(view, pt) == id) command(view, id);
}

static void on_context_menu(NoteView *view, POINT pt)
{
    int id = hit_at(view, pt);
    POINT screen = pt;
    ClientToScreen(view->hwnd, &screen);
    if (view->sticky) {
        if (pt.y < px(view, k_strip_h)) more_menu(view, screen, FALSE);
        return;
    }
    if (id < hit_row) return;
    int row = id - hit_row;
    SetFocus(view->hwnd);
    if (row != view->selected_row) select_row(view, row);
    if (row == view->selected_row) row_menu(view, screen);
}

static void on_wheel(NoteView *view, WPARAM wp, LPARAM lp)
{
    if (view->sticky) return;
    POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
    ScreenToClient(view->hwnd, &pt);
    float step = (float)GET_WHEEL_DELTA_WPARAM(wp) * fpx(view, 66) / (float)WHEEL_DELTA;
    NoteGeo g = geometry(view);
    if (pt.x < g.side_w) {
        view->side_scroll -= step;
        clamp_scroll(&view->side_scroll, view->side_content_h, (float)(view->client_h - g.header));
    } else if (pt.x < g.ed_x) {
        view->list_scroll -= step;
        clamp_list_scroll(view);
    } else {
        return;
    }
    set_hover(view, 0);
    invalidate(view);
}

static BOOL on_key(NoteView *view, WPARAM key)
{
    if (view->sticky) return FALSE;
    if (GetKeyState(VK_CONTROL) < 0) {
        if (key == 'N') { command(view, note_new); return TRUE; }
        if (key == 'F') {
            SetFocus(view->search);
            SendMessageW(view->search, EM_SETSEL, 0, -1);
            return TRUE;
        }
        return FALSE;
    }
    switch (key) {
    case VK_UP: step_selection(view, -1); return TRUE;
    case VK_DOWN: step_selection(view, 1); return TRUE;
    case VK_HOME: select_row(view, 0); return TRUE;
    case VK_END: select_row(view, view->row_count - 1); return TRUE;
    case VK_RETURN:
        if (IsWindowVisible(view->editor)) SetFocus(view->editor);
        return TRUE;
    case VK_DELETE:
    case VK_BACK:
        command(view, view->filter == filter_trash ? note_erase : note_delete);
        return TRUE;
    default:
        return FALSE;
    }
}

static void on_control(NoteView *view, int id, int event)
{
    if ((id == note_search || id == note_folder) && (event == EN_SETFOCUS || event == EN_KILLFOCUS)) invalidate(view);
    if (id == note_editor && view->sticky && (event == EN_SETFOCUS || event == EN_KILLFOCUS)) update_clear(view);
    if (view->updating || !view->ready) return;
    if (id == note_editor && event == EN_CHANGE) {
        mark_edited(view);
    } else if (id == note_editor && event == EN_SETFOCUS) {
        BOOL blocked = g_draft && g_draft != view && !flush_draft();
        AsNoteMeta *note = view_note(view);
        SendMessageW(view->editor, EM_SETREADONLY, blocked || !note || note->deleted || view->failed_load, 0);
        if (blocked) warn(view, L"请先保存另一窗口中的正文");
    } else if (id == note_search && event == EN_CHANGE) {
        SetTimer(view->hwnd, note_filter_timer, 160, NULL);
        invalidate(view);
    } else if (id == note_folder && event == EN_KILLFOCUS) {
        update_folder(view);
    }
}

static LRESULT hit_test(NoteView *view, LPARAM lp)
{
    POINT pt;
    int band = view->sticky ? px(view, 4) : nc_frame(view->dpi);
    LRESULT hit = nc_hit_frame(view->hwnd, lp, band, &pt);
    if (hit != HTCLIENT) return hit;
    if (view->sticky) {
        int top = px(view, k_strip_h) + (view->style_open && !view->collapsed ? px(view, k_style_h) : 0);
        if (pt.y < top) return hit_at(view, pt) ? HTCLIENT : HTCAPTION;
        int grip = px(view, k_sticky_pad);
        if (!view->collapsed && pt.x >= view->client_w - grip && pt.y >= view->client_h - grip) return HTBOTTOMRIGHT;
        return HTCLIENT;
    }
    float s = fpx(view, 1), header = (float)px(view, k_header_h);
    int light = nc_traffic_hit(20 * s, header / 2, s, pt);
    if (light == NC_LIGHT_CLOSE) return HTCLOSE;
    if (light == NC_LIGHT_MIN) return HTMINBUTTON;
    if (light == NC_LIGHT_ZOOM) return HTMAXBUTTON;
    if ((float)pt.y < header && !hit_at(view, pt)) return HTCAPTION;
    return HTCLIENT;
}

static void caption_command(HWND hwnd, int code)
{
    WPARAM sc = code == HTCLOSE ? SC_CLOSE : code == HTMINBUTTON ? SC_MINIMIZE : (IsZoomed(hwnd) ? SC_RESTORE : SC_MAXIMIZE);
    PostMessageW(hwnd, WM_SYSCOMMAND, sc, 0);
}

static void popup_dismissed(void *ctx)
{
    HWND hwnd = (HWND)ctx;
    if (IsWindow(hwnd)) PostMessageW(hwnd, msg_menu_command, 0, 0);
}

static LRESULT CALLBACK window_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    NoteView *view = (NoteView *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (msg == WM_NCCREATE) {
        view = ((const CREATESTRUCTW *)lp)->lpCreateParams;
        view->hwnd = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)view);
    }
    if (!view) return DefWindowProcW(hwnd, msg, wp, lp);
    if (g_find_message && msg == g_find_message) {
        on_find(view, (const FINDREPLACEW *)lp);
        return 0;
    }
    switch (msg) {
    case WM_CREATE:
        return create_controls(view) ? 0 : -1;
    case WM_NCCALCSIZE:
        return nc_calc_size(hwnd, wp, lp, view->dpi);
    case WM_NCHITTEST:
        return hit_test(view, lp);
    case WM_NCMOUSEMOVE: {
        int code = !view->sticky && (wp == HTCLOSE || wp == HTMINBUTTON || wp == HTMAXBUTTON) ? (int)wp : 0;
        if (code != view->caption_hover) {
            view->caption_hover = code;
            invalidate(view);
        }
        if (view->sticky && wp == HTCAPTION && !view->strip_hover) {
            view->strip_hover = TRUE;
            invalidate(view);
        }
        if (view->hover) set_hover(view, 0);
        track_leave(view, TRUE);
        break;
    }
    case WM_NCMOUSELEAVE:
        if (view->caption_hover || view->caption_press) {
            view->caption_hover = view->caption_press = 0;
            invalidate(view);
        }
        if (view->strip_hover) {
            POINT pt;
            GetCursorPos(&pt);
            ScreenToClient(hwnd, &pt);
            if (pt.y < 0 || pt.y >= px(view, k_strip_h) || pt.x < 0 || pt.x >= view->client_w) {
                view->strip_hover = FALSE;
                invalidate(view);
            }
        }
        break;
    case WM_NCLBUTTONDOWN:
    case WM_NCLBUTTONDBLCLK:
        if (!view->sticky && (wp == HTCLOSE || wp == HTMINBUTTON || wp == HTMAXBUTTON)) {
            view->caption_press = view->caption_hover = (int)wp;
            invalidate(view);
            return 0;
        }
        if (view->sticky && msg == WM_NCLBUTTONDBLCLK && wp == HTCAPTION) {
            command(view, note_collapse);
            return 0;
        }
        break;
    case WM_NCLBUTTONUP:
        if (view->caption_press && (int)wp == view->caption_press) {
            int code = view->caption_press;
            view->caption_press = 0;
            invalidate(view);
            caption_command(hwnd, code);
            return 0;
        }
        view->caption_press = 0;
        break;
    case WM_NCRBUTTONUP:
        if (view->sticky && wp == HTCAPTION) {
            POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
            more_menu(view, pt, FALSE);
            return 0;
        }
        break;
    case WM_MOUSEMOVE: {
        POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        on_mouse_move(view, pt);
        return 0;
    }
    case WM_MOUSELEAVE:
        if (!view->press) set_hover(view, 0);
        if (view->strip_hover) {
            view->strip_hover = FALSE;
            invalidate(view);
        }
        return 0;
    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK: {
        POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        on_mouse_down(view, pt, msg == WM_LBUTTONDBLCLK);
        return 0;
    }
    case WM_LBUTTONUP: {
        POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        on_mouse_up(view, pt);
        return 0;
    }
    case WM_RBUTTONUP: {
        POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        on_context_menu(view, pt);
        return 0;
    }
    case WM_CAPTURECHANGED:
        if (view->press && (HWND)lp != hwnd) {
            view->press = 0;
            invalidate(view);
        }
        return 0;
    case WM_MOUSEWHEEL:
        on_wheel(view, wp, lp);
        return 0;
    case WM_KEYDOWN:
        if (on_key(view, wp)) return 0;
        break;
    case WM_SETFOCUS:
    case WM_KILLFOCUS:
        invalidate(view);
        return 0;
    case WM_ACTIVATE: {
        BOOL active = LOWORD(wp) != WA_INACTIVE;
        HWND other = (HWND)lp;
        if (!active && other && GetWindow(other, GW_OWNER) == hwnd) active = TRUE;
        if (view->active != active) {
            view->active = active;
            invalidate(view);
        }
        if (LOWORD(wp) == WA_INACTIVE) {
            HWND focus = GetFocus();
            if (focus && (focus == hwnd || IsChild(hwnd, focus))) view->last_focus = focus;
            as_tray_tip_hide();
            if (view->sticky && view->style_open && !active) {
                view->style_open = FALSE;
                layout(view);
            }
            update_clear(view);
            break;
        }
        if (!HIWORD(wp) && view->last_focus && IsWindow(view->last_focus) && IsWindowVisible(view->last_focus) &&
            IsWindowEnabled(view->last_focus)) {
            SetFocus(view->last_focus);
            update_clear(view);
            return 0;
        }
        if (!HIWORD(wp) && view->sticky && view->clear_idle && view->last_focus == view->editor) {
            SetFocus(view->editor);
            update_clear(view);
            return 0;
        }
        update_clear(view);
        break;
    }
    case WM_SIZE:
        layout(view);
        if (view->ready && view->sticky && wp != SIZE_MINIMIZED) SetTimer(hwnd, note_geometry_timer, 250, NULL);
        return 0;
    case WM_MOVE:
        if (view->ready && view->sticky) SetTimer(hwnd, note_geometry_timer, 250, NULL);
        return 0;
    case WM_EXITSIZEMOVE:
        if (view->sticky) { save_geometry(view); persist(); }
        break;
    case WM_DPICHANGED: {
        RECT dest = *(const RECT *)lp;
        view->dpi = HIWORD(wp);
        setup_fonts(view);
        if (view->collapsed) dest.bottom = dest.top + px(view, k_strip_h) + nc_frame(view->dpi);
        view->glass_w = 0;
        SetWindowPos(hwnd, NULL, dest.left, dest.top, dest.right - dest.left, dest.bottom - dest.top,
            SWP_NOZORDER | SWP_NOACTIVATE);
        layout(view);
        return 0;
    }
    case WM_GETMINMAXINFO: {
        MINMAXINFO *limits = (MINMAXINFO *)lp;
        int frame = nc_frame(view->dpi);
        if (view->sticky) {
            limits->ptMinTrackSize.x = px(view, k_sticky_min_w) + frame * 2;
            limits->ptMinTrackSize.y = px(view, view->collapsed ? k_strip_h : k_sticky_min_h) + frame;
            if (view->collapsed) limits->ptMaxTrackSize.y = limits->ptMinTrackSize.y;
        } else {
            limits->ptMinTrackSize.x = px(view, k_main_min_w) + frame * 2;
            limits->ptMinTrackSize.y = px(view, k_main_min_h) + frame;
        }
        return 0;
    }
    case WM_COMMAND:
        on_control(view, LOWORD(wp), HIWORD(wp));
        return 0;
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORSTATIC: {
        HDC dc = (HDC)wp;
        BOOL search = (HWND)lp == view->search;
        SetTextColor(dc, color(search ? view->theme.text : view->palette.text));
        SetBkColor(dc, search ? view->search_bg : view->folder_bg);
        return (LRESULT)(search ? view->search_brush : view->folder_brush);
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        paint(view, dc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_TIMER:
        if (wp == note_save_timer) { KillTimer(hwnd, wp); flush_draft(); }
        if (wp == note_filter_timer) { KillTimer(hwnd, wp); refresh_list(FALSE); }
        if (wp == note_geometry_timer) { save_geometry(view); persist(); }
        if (wp == note_tip_timer) { KillTimer(hwnd, wp); show_tip(view); }
        return 0;
    case msg_menu_command:
        if (!wp) {
            BOOL active = window_is_active(view);
            if (active != view->active) {
                view->active = active;
                invalidate(view);
            }
            return 0;
        }
        command(view, (int)wp);
        return 0;
    case msg_clear_render:
        render_clear(view);
        return 0;
    case msg_erase_confirmed:
        if (view->pending_erase[0] && strcmp(view->pending_erase, view->id) == 0 && flush_draft()) erase_note(view);
        view->pending_erase[0] = 0;
        return 0;
    case WM_QUERYENDSESSION:
        return as_notes_panel_flush();
    case WM_CLOSE:
        if (!g_shutting_down && view->ready) { hide_note(view); return 0; }
        break;
    case WM_DESTROY:
        if (view->find_window && IsWindow(view->find_window)) DestroyWindow(view->find_window);
        view->find_window = NULL;
        break;
    case WM_NCDESTROY:
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        view->hwnd = NULL;
        if (!view->ready) break; /* CreateWindowExW failure leaves cleanup to its caller. */
        if (g_main == view) g_main = NULL;
        if (g_draft == view) g_draft = NULL;
        if (view->sticky) {
            NoteView **link = &g_stickies;
            while (*link && *link != view) link = &(*link)->next;
            if (*link) *link = view->next;
        }
        as_canvas_destroy(view->canvas);
        if (view->font) DeleteObject(view->font);
        if (view->search_brush) DeleteObject(view->search_brush);
        if (view->folder_brush) DeleteObject(view->folder_brush);
        free(view->rows);
        free(view);
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

/* ---------- windows ---------- */

static NoteView *create_view(BOOL sticky, const char *id, DWORD ex, DWORD style, RECT bounds)
{
    NoteView *view = calloc(1, sizeof(*view));
    if (!view) return NULL;
    view->sticky = sticky;
    view->dpi = USER_DEFAULT_SCREEN_DPI;
    view->selected_row = -1;
    if (id) strcpy(view->id, id);
    HWND hwnd = CreateWindowExW(ex, sticky ? STICKY_CLASS : NOTES_CLASS,
        sticky ? L"桌面便利贴" : L"AquaShell 便签", style, bounds.left, bounds.top,
        bounds.right - bounds.left, bounds.bottom - bounds.top, NULL, NULL, g_instance, view);
    if (!hwnd) { free(view); return NULL; }
    if (!sticky && !nc_high_contrast()) {
        view->glass_w = px(view, k_side_w);
        view->mica = nc_set_mica(hwnd, TRUE, view->glass_w);
    }
    SetWindowPos(hwnd, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    view->ready = TRUE;
    load_editor(view);
    layout(view);
    return view;
}

static RECT sticky_bounds(const AsNoteMeta *note, BOOL saved)
{
    POINT cursor = {0};
    GetCursorPos(&cursor);
    HMONITOR monitor = MonitorFromPoint(saved ? (POINT){ note->sticky_x, note->sticky_y } : cursor,
        MONITOR_DEFAULTTONEAREST);
    MONITORINFO info = { .cbSize = sizeof(info) };
    GetMonitorInfoW(monitor, &info);
    RECT work = info.rcWork;
    UINT dpi = as_monitor_get_dpi(monitor);
    int width = saved ? note->sticky_w : as_dpi_scale(k_sticky_w, dpi);
    int height = saved ? note->sticky_h : as_dpi_scale(k_sticky_h, dpi);
    width = min(max(width, as_dpi_scale(k_sticky_min_w, dpi)), work.right - work.left);
    height = min(max(height, as_dpi_scale(k_sticky_min_h, dpi)), work.bottom - work.top);
    int left = saved ? note->sticky_x : work.right - width - as_dpi_scale(28, dpi);
    int top = saved ? note->sticky_y : work.top + as_dpi_scale(56 + 25 * (g_notes.count % 5), dpi);
    left = max(work.left, min(left, work.right - width));
    top = max(work.top, min(top, work.bottom - height));
    return (RECT){ left, top, left + width, top + height };
}

static NoteView *open_sticky(const char *id, BOOL activate)
{
    int index = as_notes_store_find(&g_notes, id);
    if (index < 0 || g_notes.items[index].deleted || !register_classes()) return NULL;
    int count = 0;
    for (NoteView *view = g_stickies; view; view = view->next) {
        if (strcmp(view->id, id) == 0) { show_window(view, activate); return view; }
        count++;
    }
    if (count >= max_sticky_windows) return NULL;
    AsNoteMeta *note = &g_notes.items[index];
    AsNoteMeta previous = *note;
    BOOL saved = note->sticky_positioned;
    if (!saved) {
        /* First time on the desktop: take the default sticky style (yellow until the user sets one) */
        int style_color, style_custom, style_opacity;
        BOOL style_clear;
        as_notes_store_sticky_style(&g_notes, &style_color, &style_custom, &style_opacity, &style_clear);
        if (note->color == AS_NOTE_COLOR_DEFAULT) {
            note->color = style_color;
            note->custom_color = style_custom;
        }
        note->sticky_opacity = style_opacity;
        note->sticky_clear = style_clear;
        g_meta_dirty = TRUE;
        if (g_main && strcmp(g_main->id, note->id) == 0) apply_palette(g_main, note);
    }
    BOOL topmost = !saved || note->sticky_topmost;
    DWORD ex = WS_EX_TOOLWINDOW | (topmost ? WS_EX_TOPMOST : 0);
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME | WS_CLIPCHILDREN;
    NoteView *view = create_view(TRUE, id, ex, style, sticky_bounds(note, saved));
    if (!view) {
        *note = previous;
        return NULL;
    }
    view->next = g_stickies;
    g_stickies = view;
    if (note->sticky_collapsed) collapse_sticky(view, note);
    apply_opacity(view);
    note->sticky_open = TRUE;
    note->sticky_positioned = TRUE;
    note->sticky_topmost = topmost;
    save_geometry(view);
    if (!previous.sticky_open) g_meta_dirty = TRUE;
    if (!persist() && activate) {
        *note = previous;
        DestroyWindow(view->hwnd);
        return NULL;
    }
    refresh_view(view);
    if (g_main) {
        refresh_view(g_main);
        refresh_list(FALSE);
    }
    show_window(view, activate);
    update_clear(view);
    return view;
}

BOOL as_notes_panel_open(HINSTANCE instance, BOOL dark, const char *id)
{
    g_instance = instance;
    as_notes_panel_set_theme(dark);
    if (!ensure_store(TRUE)) {
        notify_error(g_main, L"无法加载便签。请检查 AquaShell 的数据目录。");
        return FALSE;
    }
    if (id) {
        int index = as_notes_store_find(&g_notes, id);
        if (index < 0 || g_notes.items[index].deleted) return FALSE;
    }
    if (!g_main) {
        if (!register_classes()) return FALSE;
        POINT cursor = {0};
        GetCursorPos(&cursor);
        MONITORINFO info = { .cbSize = sizeof(info) };
        HMONITOR monitor = MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST);
        GetMonitorInfoW(monitor, &info);
        RECT work = info.rcWork;
        UINT dpi = as_monitor_get_dpi(monitor);
        int width = min(work.right - work.left, as_dpi_scale(k_main_w, dpi));
        int height = min(work.bottom - work.top, as_dpi_scale(k_main_h, dpi));
        int x = work.left + (work.right - work.left - width) / 2;
        int y = work.top + (work.bottom - work.top - height) / 2;
        RECT bounds = { x, y, x + width, y + height };
        g_main = create_view(FALSE, NULL, WS_EX_APPWINDOW, WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, bounds);
        if (!g_main) return FALSE;
        refresh_list(TRUE);
        if (!id) select_row(g_main, 0);
    }
    if (id && !choose_main_note(id)) return FALSE;
    show_window(g_main, TRUE);
    return TRUE;
}

HWND as_notes_panel_window(void)
{
    return g_main && IsWindow(g_main->hwnd) ? g_main->hwnd : NULL;
}

void as_notes_panel_restore(HINSTANCE instance, BOOL dark)
{
    g_instance = instance;
    g_dark = dark;
    if (!ensure_store(FALSE)) return;
    for (int i = 0; i < g_notes.count; i++) {
        if (g_notes.items[i].sticky_open && !g_notes.items[i].deleted)
            open_sticky(g_notes.items[i].id, FALSE);
    }
    if (!g_stickies && !g_main) {
        as_notes_store_free(&g_notes);
        g_loaded = FALSE;
    }
}

void as_notes_panel_set_theme(BOOL dark)
{
    if (g_dark == dark) return;
    g_dark = dark;
    if (g_main) apply_palette(g_main, view_note(g_main));
    for (NoteView *view = g_stickies; view; view = view->next) {
        const AsNoteMeta *note = view_note(view);
        if (note) apply_palette(view, note);
    }
}

BOOL as_notes_panel_flush(void)
{
    if (g_main && GetFocus() == g_main->folder) update_folder(g_main);
    for (NoteView *view = g_stickies; view; view = view->next) save_geometry(view);
    return flush_draft();
}

BOOL as_notes_panel_route_tab(const MSG *message)
{
    if (!g_main && !g_stickies) return FALSE;
    if (g_main && g_main->find_window && (message->hwnd == g_main->find_window ||
        IsChild(g_main->find_window, message->hwnd))) {
        MSG copy = *message;
        return IsDialogMessageW(g_main->find_window, &copy);
    }
    for (NoteView *view = g_stickies; view; view = view->next) {
        if (view->find_window && (message->hwnd == view->find_window || IsChild(view->find_window, message->hwnd))) {
            MSG copy = *message;
            return IsDialogMessageW(view->find_window, &copy);
        }
    }
    if (message->message != WM_KEYDOWN || message->wParam != VK_TAB) return FALSE;
    HWND root = GetAncestor(message->hwnd, GA_ROOT);
    if (!root || GetWindowLongPtrW(root, GWLP_WNDPROC) != (LONG_PTR)window_proc) return FALSE;
    HWND next = GetNextDlgTabItem(root, message->hwnd == root ? NULL : message->hwnd,
        (GetKeyState(VK_SHIFT) & 0x8000) != 0);
    if (!next) return FALSE;
    SetFocus(next);
    return TRUE;
}

void as_notes_panel_shutdown(void)
{
    if (!as_notes_panel_flush()) as_log_error("Could not flush AquaShell Notes on exit");
    g_shutting_down = TRUE;
    if (g_main) DestroyWindow(g_main->hwnd);
    while (g_stickies) DestroyWindow(g_stickies->hwnd);
    g_shutting_down = FALSE;
    as_notes_store_free(&g_notes);
    g_loaded = g_meta_dirty = FALSE;
    for (int i = 0; i < AS_NOTE_COLOR_COUNT; i++) {
        as_bitmap_destroy(g_dots[i]);
        g_dots[i] = NULL;
    }
    as_bitmap_destroy(g_custom_dot);
    g_custom_dot = NULL;
    g_custom_dot_rgb = -1;
    if (g_rich_edit) {
        FreeLibrary(g_rich_edit);
        g_rich_edit = NULL;
    }
}

static BOOL editor_format_selftest(NoteView *view)
{
    HWND editor = view->editor;
    const AsNoteMeta *note = view_note(view);
    if (!note) return FALSE;
    CHARRANGE title = { 0, 4 };
    CHARRANGE caret = { 2, 2 };
    SendMessageW(editor, EM_EXSETSEL, 0, (LPARAM)&caret);
    heading_action(view, note_heading, note->font_size_pt);
    SendMessageW(editor, EM_EXSETSEL, 0, (LPARAM)&title);
    CHARFORMAT2W style = { .cbSize = sizeof(style) };
    SendMessageW(editor, EM_GETCHARFORMAT, SCF_SELECTION, (LPARAM)&style);
    if (!(style.dwEffects & CFE_BOLD) || style.yHeight != (note->font_size_pt + 10) * 20) return FALSE;

    if (!find_next(view, L"第二行", 0)) return FALSE;
    format_action(view, note_strike);
    list_action(view, note_bullets);
    PARAFORMAT2 paragraph = { .cbSize = sizeof(paragraph) };
    SendMessageW(editor, EM_GETPARAFORMAT, 0, (LPARAM)&paragraph);
    if (!(paragraph.dwMask & PFM_NUMBERING) || paragraph.wNumbering != PFN_BULLET) return FALSE;

    if (replace_matches(view, L"第二行", L"🐱第二行", FR_REPLACE) != 1) return FALSE;
    if (!find_next(view, L"🐱第二行", 0)) return FALSE;
    style = (CHARFORMAT2W){ .cbSize = sizeof(style) };
    SendMessageW(editor, EM_GETCHARFORMAT, SCF_SELECTION, (LPARAM)&style);
    if (!(style.dwMask & CFM_STRIKEOUT) || !(style.dwEffects & CFE_STRIKEOUT)) return FALSE;

    if (!find_next(view, L"第三行检索词", 0)) return FALSE;
    list_action(view, note_numbering);
    paragraph = (PARAFORMAT2){ .cbSize = sizeof(paragraph) };
    SendMessageW(editor, EM_GETPARAFORMAT, 0, (LPARAM)&paragraph);
    if (paragraph.wNumbering != PFN_ARABIC || replace_matches(view, L"行", L"行·", FR_REPLACEALL) != 2) return FALSE;
    wchar_t *text = editor_text(editor, TRUE);
    BOOL ok = text && wcscmp(text, L"便签自检\r\n☐ 🐱第二行·\r\n第三行·检索词") == 0;
    free(text);
    return ok && flush_draft();
}

BOOL as_notes_panel_selftest(HINSTANCE instance, BOOL dark)
{
    if (g_main || g_stickies || g_loaded) return FALSE;
    wchar_t base[AS_PATH_CAP];
    char token[40];
    as_notes_generate_id(token, sizeof(token));
    DWORD length = GetTempPathW(ARRAYSIZE(base), base);
    if (!length || length >= ARRAYSIZE(base) || !token[0]) return FALSE;
    if (swprintf(g_test_dir, ARRAYSIZE(g_test_dir), L"%lsAquaShell-notes-%hs", base, token) <= 0 ||
        !CreateDirectoryW(g_test_dir, NULL)) return FALSE;
    g_test_mode = TRUE;
    BOOL ok = FALSE;
    const char *phase = "open and edit";
    char welcome[40] = {0}, test_note[40] = {0};
    wchar_t linked[AS_PATH_CAP] = {0};
    if (!as_notes_panel_open(instance, dark, NULL) || !g_main || !view_note(g_main)) goto done;
    strcpy(welcome, g_main->id);
    command(g_main, note_new);
    if (g_notes.count != 2 || strcmp(g_main->id, welcome) == 0) goto done;
    strcpy(test_note, g_main->id);

    static const wchar_t body[] = L"便签自检\r\n☐ 第二行\r\n第三行检索词";
    SetWindowTextW(g_main->editor, body);
    CHARRANGE selection = {0, 4};
    SendMessageW(g_main->editor, EM_EXSETSEL, 0, (LPARAM)&selection);
    format_action(g_main, note_bold);
    mark_edited(g_main);
    if (!flush_draft()) goto done;
    command(g_main, note_stick);
    NoteView *sticky = g_stickies;
    if (!sticky || !view_note(sticky)->sticky_topmost ||
        !(GetWindowLongPtrW(sticky->hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST)) goto done;
    wchar_t *text = editor_text(sticky->editor, TRUE);
    BOOL same = text && wcscmp(text, body) == 0;
    free(text);
    SendMessageW(sticky->editor, EM_EXSETSEL, 0, (LPARAM)&selection);
    CHARFORMAT2W fmt = { .cbSize = sizeof(fmt) };
    SendMessageW(sticky->editor, EM_GETCHARFORMAT, SCF_SELECTION, (LPARAM)&fmt);
    if (!same || !(fmt.dwEffects & CFE_BOLD)) goto done;

    phase = "heading, strikeout, lists and Unicode find/replace";
    if (!editor_format_selftest(g_main)) goto done;

    phase = "sync and restore sticky";
    static const wchar_t changed[] = L"便签自检\r\n新正文\r\n恢复后也能找到";
    SendMessageW(sticky->editor, WM_SETTEXT, 0, (LPARAM)changed);
    mark_edited(sticky);
    if (!flush_draft()) goto done;
    text = editor_text(g_main->editor, TRUE);
    same = text && wcscmp(text, changed) == 0;
    free(text);
    if (!same) goto done;
    command(sticky, note_topmost);
    if (view_note(sticky)->sticky_topmost) goto done;
    command(sticky, note_topmost);
    command(sticky, note_collapse);
    command(sticky, note_color + AS_NOTE_COLOR_BLUE);
    if (!as_notes_panel_flush()) goto done;
    as_notes_panel_shutdown();
    if (!as_notes_store_has_open_stickies(g_test_dir)) goto done;
    as_notes_panel_restore(instance, !dark);
    sticky = g_stickies;
    AsNoteMeta *restored = sticky ? view_note(sticky) : NULL;
    if (!restored || strcmp(restored->id, test_note) || !restored->sticky_topmost ||
        !sticky->collapsed || restored->color != AS_NOTE_COLOR_BLUE) goto done;
    AsNoteSearchHit hit;
    if (as_notes_search_disk(g_test_dir, L"恢复后也能找到", &hit, 1) != 1 || strcmp(hit.id, test_note)) goto done;
    if (!as_notes_panel_open(instance, dark, test_note)) goto done;
    phase = "trash and restore";
    command(g_main, note_delete);
    int index = as_notes_store_find(&g_notes, test_note);
    if (g_stickies || index < 0 || !g_notes.items[index].deleted ||
        as_notes_search_disk(g_test_dir, L"恢复后也能找到", &hit, 1) != 0) goto done;
    if (!select_note(g_main, test_note)) goto done;
    command(g_main, note_restore);
    if (strcmp(g_main->id, test_note) || view_note(g_main)->deleted) goto done;
    command(g_main, note_delete);
    if (!select_note(g_main, test_note)) goto done;
    command(g_main, note_erase);
    if (as_notes_store_find(&g_notes, test_note) >= 0) goto done;

    phase = "create linked file";
    if (swprintf(linked, ARRAYSIZE(linked), L"%ls\\external.txt", g_test_dir) <= 0 ||
        !as_notes_save_plain_file(linked, L"外部原文")) goto done;
    create_note(g_main, linked, L"外部原文");
    if (!view_note(g_main) || !view_note(g_main)->is_plain_file || g_main->failed_load) goto done;
    phase = "detect linked file conflict";
    SetWindowTextW(g_main->editor, L"便签中的草稿");
    mark_edited(g_main);
    if (!as_notes_save_plain_file(linked, L"其他编辑器的新内容") || flush_draft() || !g_main->external_changed)
        goto done;
    phase = "save conflicting draft as independent copy";
    command(g_main, note_copy);
    if (g_draft || !view_note(g_main) || view_note(g_main)->is_plain_file) goto done;
    phase = "verify linked and copied bodies";
    text = editor_text(g_main->editor, TRUE);
    same = text && wcscmp(text, L"便签中的草稿") == 0;
    free(text);
    text = as_notes_load_plain_file(linked);
    same = same && text && wcscmp(text, L"其他编辑器的新内容") == 0;
    free(text);
    if (!same) goto done;

    phase = "save quick capture without changing the selected note";
    char before_quick[40];
    strcpy(before_quick, g_main->id);
    static const wchar_t captured[] = L"快速便签样例\r\n第二行\r\n独立快记内容";
    if (!as_notes_quick_selftest(instance, dark, captured) || strcmp(g_main->id, before_quick) ||
        as_notes_search_disk(g_test_dir, L"独立快记内容", &hit, 1) != 1) goto done;
    text = as_notes_load_body_text(g_test_dir, hit.id);
    ok = text && wcscmp(text, captured) == 0;
    free(text);

done:
    if (!ok) as_log_error("AquaShell Notes self-test failed at %s", phase);
    as_notes_panel_shutdown();
    AsNoteStore store = {0};
    if (as_notes_store_load(&store, g_test_dir)) {
        while (store.count && as_notes_store_remove_permanent(&store, g_test_dir, store.items[0].id)) {}
    }
    as_notes_store_free(&store);
    if (linked[0]) DeleteFileW(linked);
    wchar_t index_path[AS_PATH_CAP];
    if (swprintf(index_path, ARRAYSIZE(index_path), L"%ls\\index.json", g_test_dir) > 0) DeleteFileW(index_path);
    RemoveDirectoryW(g_test_dir);
    g_test_dir[0] = 0;
    g_test_mode = FALSE;
    return ok;
}
