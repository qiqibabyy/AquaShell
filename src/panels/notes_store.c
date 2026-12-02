#include "notes_store.h"
#include "../core/paths.h"
#include <errno.h>
#include <limits.h>
#include <objbase.h>
#include <shlobj.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wctype.h>

enum { notes_max_bytes = 32 * 1024 * 1024, notes_max_count = 8192 };

static BOOL valid_id(const char *id)
{
    if (!id || !*id || strlen(id) >= sizeof(((AsNoteMeta *)0)->id)) return FALSE;
    for (; *id; id++) {
        if ((*id < '0' || *id > '9') && (*id < 'a' || *id > 'z') &&
            (*id < 'A' || *id > 'Z') && *id != '-' && *id != '_') return FALSE;
    }
    return TRUE;
}

static BOOL make_path(wchar_t *path, const wchar_t *dir, const wchar_t *leaf, BOOL ensure)
{
    wchar_t profile[AS_PATH_CAP];
    if (!dir) {
        if (!as_paths_notes_dir(profile, ARRAYSIZE(profile), ensure)) return FALSE;
        dir = profile;
    } else if (!*dir) {
        return FALSE;
    } else if (ensure) {
        int result = SHCreateDirectoryExW(NULL, dir, NULL);
        if (result != ERROR_SUCCESS && result != ERROR_ALREADY_EXISTS && result != ERROR_FILE_EXISTS)
            return FALSE;
    }
    int len = swprintf(path, AS_PATH_CAP, L"%ls\\%ls", dir, leaf);
    return len > 0 && len < AS_PATH_CAP;
}

static BOOL body_path(wchar_t *path, const wchar_t *dir, const char *id, const wchar_t *ext, BOOL ensure)
{
    if (!valid_id(id)) { SetLastError(ERROR_INVALID_NAME); return FALSE; }
    wchar_t stem[40], leaf[52];
    if (!MultiByteToWideChar(CP_UTF8, 0, id, -1, stem, ARRAYSIZE(stem))) return FALSE;
    swprintf(leaf, ARRAYSIZE(leaf), L"note-%ls.%ls", stem, ext);
    if (make_path(path, dir, leaf, ensure)) return TRUE;
    SetLastError(ERROR_INVALID_NAME);
    return FALSE;
}

static char *read_bytes(const wchar_t *path, size_t *out_len)
{
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) return NULL;

    char *bytes = NULL;
    LARGE_INTEGER size;
    if (GetFileSizeEx(file, &size) && size.QuadPart >= 0 && size.QuadPart <= notes_max_bytes) {
        DWORD len = (DWORD)size.QuadPart, read = 0;
        bytes = malloc((size_t)len + 1);
        if (bytes && ReadFile(file, bytes, len, &read, NULL) && read == len) {
            bytes[len] = 0;
            *out_len = len;
        } else {
            free(bytes);
            bytes = NULL;
        }
    }
    CloseHandle(file);
    if (!bytes) SetLastError(ERROR_INVALID_DATA);
    return bytes;
}

static BOOL atomic_write(const wchar_t *path, const char *bytes, size_t len)
{
    if (!bytes || len > notes_max_bytes) return FALSE;
    char id[40];
    as_notes_generate_id(id, sizeof(id));
    if (!id[0]) return FALSE;
    wchar_t stamp[40], temp[AS_PATH_CAP];
    if (!MultiByteToWideChar(CP_UTF8, 0, id, -1, stamp, ARRAYSIZE(stamp))) return FALSE;
    int n = swprintf(temp, ARRAYSIZE(temp), L"%ls.%ls.tmp", path, stamp);
    if (n <= 0 || (size_t)n >= ARRAYSIZE(temp)) return FALSE;
    HANDLE file = CreateFileW(temp, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) return FALSE;

    DWORD written = 0;
    BOOL ok = WriteFile(file, bytes, (DWORD)len, &written, NULL) && written == len && FlushFileBuffers(file);
    CloseHandle(file);
    if (ok) ok = MoveFileExW(temp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    if (!ok) DeleteFileW(temp);
    return ok;
}

void as_notes_store_init(AsNoteStore *store)
{
    *store = (AsNoteStore){0};
}

void as_notes_store_free(AsNoteStore *store)
{
    free(store->items);
    as_notes_store_init(store);
}

int as_notes_clamp_opacity(int opacity)
{
    if (opacity <= 0 || opacity > AS_NOTE_OPACITY_MAX) return AS_NOTE_OPACITY_MAX;
    return opacity < AS_NOTE_OPACITY_MIN ? AS_NOTE_OPACITY_MIN : opacity;
}

void as_notes_store_sticky_style(const AsNoteStore *store, int *color, int *custom_rgb, int *opacity, BOOL *clear)
{
    int value = store ? store->sticky_color : 0;
    if (value <= AS_NOTE_COLOR_DEFAULT || value > AS_NOTE_COLOR_CUSTOM) value = AS_NOTE_COLOR_YELLOW;
    if (color) *color = value;
    if (custom_rgb) *custom_rgb = store ? store->sticky_custom_color & 0xFFFFFF : 0;
    if (opacity) *opacity = as_notes_clamp_opacity(store ? store->sticky_opacity : 0);
    if (clear) *clear = store && store->sticky_clear;
}

void as_notes_store_set_sticky_style(AsNoteStore *store, int color, int custom_rgb, int opacity, BOOL clear)
{
    if (!store) return;
    store->sticky_color = color > AS_NOTE_COLOR_DEFAULT && color <= AS_NOTE_COLOR_CUSTOM ? color : AS_NOTE_COLOR_YELLOW;
    store->sticky_custom_color = custom_rgb & 0xFFFFFF;
    store->sticky_opacity = as_notes_clamp_opacity(opacity);
    store->sticky_clear = clear != 0;
}

static AsNoteMeta *append_note(AsNoteStore *store)
{
    if (store->count == notes_max_count) return NULL;
    if (store->count == store->capacity) {
        int capacity = store->capacity ? store->capacity * 2 : 8;
        AsNoteMeta *items = realloc(store->items, (size_t)capacity * sizeof(*items));
        if (!items) return NULL;
        store->items = items;
        store->capacity = capacity;
    }
    AsNoteMeta *note = &store->items[store->count++];
    *note = (AsNoteMeta){ .font_size_pt = 12, .sticky_w = 320, .sticky_h = 300, .sticky_opacity = 100 };
    return note;
}

uint64_t as_notes_now_ms(void)
{
    FILETIME time;
    GetSystemTimeAsFileTime(&time);
    ULARGE_INTEGER ticks = { .LowPart = time.dwLowDateTime, .HighPart = time.dwHighDateTime };
    return (ticks.QuadPart - UINT64_C(116444736000000000)) / 10000;
}

void as_notes_generate_id(char *out_id, size_t cap)
{
    if (!out_id || !cap) return;
    out_id[0] = '\0';
    GUID guid;
    if (cap < 33 || FAILED(CoCreateGuid(&guid))) return;
    snprintf(out_id, cap, "%08lx%04x%04x%02x%02x%02x%02x%02x%02x%02x%02x",
        (unsigned long)guid.Data1, guid.Data2, guid.Data3,
        guid.Data4[0], guid.Data4[1], guid.Data4[2], guid.Data4[3],
        guid.Data4[4], guid.Data4[5], guid.Data4[6], guid.Data4[7]);
}

int as_notes_store_find(const AsNoteStore *store, const char *id)
{
    if (!store || !id || !*id) return -1;
    for (int i = 0; i < store->count; i++) {
        if (_stricmp(store->items[i].id, id) == 0) return i;
    }
    return -1;
}

int as_notes_store_find_by_external_path(const AsNoteStore *store, const wchar_t *path)
{
    if (!store || !path || !*path) return -1;
    for (int i = 0; i < store->count; i++) {
        const AsNoteMeta *note = &store->items[i];
        if (note->is_plain_file && CompareStringOrdinal(note->external_path, -1, path, -1, TRUE) == CSTR_EQUAL)
            return i;
    }
    return -1;
}

AsNoteMeta *as_notes_store_create(AsNoteStore *store, const wchar_t *folder, int color, int font_size_pt)
{
    char id[40] = {0};
    as_notes_generate_id(id, sizeof(id));
    if (!id[0] || as_notes_store_find(store, id) >= 0) return NULL;
    AsNoteMeta *note = append_note(store);
    if (!note) return NULL;
    strcpy(note->id, id);
    lstrcpynW(note->title, L"无标题便签", ARRAYSIZE(note->title));
    if (folder) lstrcpynW(note->folder, folder, ARRAYSIZE(note->folder));
    note->color = color >= 0 && color < AS_NOTE_COLOR_COUNT ? color : AS_NOTE_COLOR_DEFAULT;
    note->font_size_pt = font_size_pt >= 10 && font_size_pt <= 28 ? font_size_pt : 12;
    note->created_at = note->updated_at = as_notes_now_ms();
    return note;
}

static int compare_notes(const void *left, const void *right)
{
    const AsNoteMeta *a = left, *b = right;
    if (a->deleted != b->deleted) return a->deleted ? 1 : -1;
    if (a->pinned != b->pinned) return a->pinned ? -1 : 1;
    if (a->updated_at != b->updated_at) return a->updated_at > b->updated_at ? -1 : 1;
    return strcmp(a->id, b->id);
}

void as_notes_store_sort(AsNoteStore *store)
{
    if (store->count > 1) qsort(store->items, (size_t)store->count, sizeof(*store->items), compare_notes);
}

typedef enum { json_id, json_wide, json_int, json_bool, json_time } NoteFieldType;
typedef struct { const char *key; size_t offset; size_t cap; NoteFieldType type; } NoteField;

#define FIELD(key, member, type) { key, offsetof(AsNoteMeta, member), sizeof(((AsNoteMeta *)0)->member), type }
static const NoteField note_fields[] = {
    FIELD("id", id, json_id),
    FIELD("title", title, json_wide), FIELD("preview", preview, json_wide),
    FIELD("folder", folder, json_wide), FIELD("color", color, json_int),
    FIELD("customColor", custom_color, json_int), FIELD("stickyOpacity", sticky_opacity, json_int),
    FIELD("stickyClear", sticky_clear, json_bool),
    FIELD("pinned", pinned, json_bool), FIELD("deleted", deleted, json_bool),
    FIELD("stickyOpen", sticky_open, json_bool), FIELD("stickyTopmost", sticky_topmost, json_bool),
    FIELD("stickyCollapsed", sticky_collapsed, json_bool), FIELD("stickyPositioned", sticky_positioned, json_bool),
    FIELD("stickyX", sticky_x, json_int),
    FIELD("stickyY", sticky_y, json_int), FIELD("stickyW", sticky_w, json_int),
    FIELD("stickyH", sticky_h, json_int), FIELD("createdAt", created_at, json_time),
    FIELD("updatedAt", updated_at, json_time), FIELD("externalPath", external_path, json_wide),
    FIELD("isPlainFile", is_plain_file, json_bool), FIELD("fontSizePt", font_size_pt, json_int),
};
#undef FIELD

typedef struct { const char *p; const char *end; } Json;
typedef struct { char *buf; size_t len, cap; BOOL failed; } Writer;

static void write_bytes(Writer *w, const char *text, size_t len)
{
    if (w->failed || len > notes_max_bytes - w->len) { w->failed = TRUE; return; }
    size_t needed = w->len + len + 1;
    if (needed > w->cap) {
        size_t capacity = w->cap ? w->cap * 2 : 1024;
        if (capacity < needed) capacity = needed;
        char *buffer = realloc(w->buf, capacity);
        if (!buffer) { w->failed = TRUE; return; }
        w->buf = buffer;
        w->cap = capacity;
    }
    memcpy(w->buf + w->len, text, len);
    w->len += len;
    w->buf[w->len] = 0;
}

static void emit(Writer *w, const char *text)
{
    write_bytes(w, text, strlen(text));
}

static void emit_quoted(Writer *w, const char *text)
{
    emit(w, "\"");
    for (const unsigned char *p = (const unsigned char *)text; *p; p++) {
        if (*p == '"' || *p == '\\') emit(w, "\\");
        if (*p < 32) {
            char escaped[7];
            snprintf(escaped, sizeof(escaped), "\\u%04x", (unsigned)*p);
            emit(w, escaped);
        } else {
            write_bytes(w, (const char *)p, 1);
        }
    }
    emit(w, "\"");
}

char *as_notes_store_serialize_json(const AsNoteStore *store, size_t *out_len)
{
    if (out_len) *out_len = 0;
    Writer w = {0};
    emit(&w, "{\"version\":1,\"seededWelcome\":");
    emit(&w, store->seeded_welcome ? "true" : "false");
    if (store->sticky_color || store->sticky_opacity) {
        int color, custom, opacity;
        BOOL clear;
        char style[128];
        as_notes_store_sticky_style(store, &color, &custom, &opacity, &clear);
        snprintf(style, sizeof(style),
            ",\"stickyColor\":%d,\"stickyCustomColor\":%d,\"stickyOpacity\":%d,\"stickyClear\":%s",
            color, custom, opacity, clear ? "true" : "false");
        emit(&w, style);
    }
    emit(&w, ",\"items\":[");
    for (int i = 0; i < store->count && !w.failed; i++) {
        const AsNoteMeta *note = &store->items[i];
        emit(&w, i ? ",\n{" : "\n{");
        for (size_t k = 0; k < ARRAYSIZE(note_fields); k++) {
            const NoteField *f = &note_fields[k];
            const void *value = (const char *)note + f->offset;
            char number[32], utf8[AS_PATH_CAP * 3];
            if (k) emit(&w, ",");
            emit_quoted(&w, f->key);
            emit(&w, ":");
            switch (f->type) {
            case json_id: emit_quoted(&w, value); break;
            case json_wide:
                if (!WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value, -1,
                        utf8, sizeof(utf8), NULL, NULL)) w.failed = TRUE;
                else emit_quoted(&w, utf8);
                break;
            case json_bool: emit(&w, *(const BOOL *)value ? "true" : "false"); break;
            case json_int:
                snprintf(number, sizeof(number), "%d", *(const int *)value);
                emit(&w, number);
                break;
            case json_time:
                snprintf(number, sizeof(number), "%llu", (unsigned long long)*(const uint64_t *)value);
                emit(&w, number);
                break;
            }
        }
        emit(&w, "}");
    }
    emit(&w, "\n]}\n");
    if (w.failed) { free(w.buf); return NULL; }
    if (out_len) *out_len = w.len;
    return w.buf;
}

static char peek(Json *j)
{
    while (j->p < j->end && (*j->p == ' ' || *j->p == '\r' || *j->p == '\n' || *j->p == '\t')) j->p++;
    return j->p < j->end ? *j->p : '\0';
}

static BOOL take(Json *j, char ch)
{
    if (peek(j) != ch) return FALSE;
    j->p++;
    return TRUE;
}

static BOOL literal(Json *j, const char *value)
{
    peek(j);
    size_t len = strlen(value);
    if ((size_t)(j->end - j->p) < len || memcmp(j->p, value, len)) return FALSE;
    j->p += len;
    return TRUE;
}

static BOOL read_bool(Json *j, BOOL *out)
{
    if (literal(j, "true")) *out = TRUE;
    else if (literal(j, "false")) *out = FALSE;
    else return FALSE;
    return TRUE;
}

static int hex_digit(char ch)
{
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
    return -1;
}

static BOOL read_string(Json *j, wchar_t *out, size_t cap)
{
    if (!take(j, '"')) return FALSE;
    size_t used = 0;
    while (j->p < j->end) {
        unsigned char ch = (unsigned char)*j->p++;
        if (ch == '"') {
            if (out) {
                out[used] = 0;
                if (used && !WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, out, -1, NULL, 0, NULL, NULL))
                    return FALSE;
            }
            return TRUE;
        }
        if (ch < 32) return FALSE;
        wchar_t wide[2] = { ch, 0 };
        int count = 1;
        if (ch == '\\') {
            if (j->p == j->end) return FALSE;
            switch (*j->p++) {
            case '"': wide[0] = L'"'; break;
            case '\\': wide[0] = L'\\'; break;
            case '/': wide[0] = L'/'; break;
            case 'b': wide[0] = L'\b'; break;
            case 'f': wide[0] = L'\f'; break;
            case 'r': wide[0] = L'\r'; break;
            case 'n': wide[0] = L'\n'; break;
            case 't': wide[0] = L'\t'; break;
            case 'u':
                if (j->end - j->p < 4) return FALSE;
                wide[0] = 0;
                for (int n = 0; n < 4; n++) {
                    int digit = hex_digit(*j->p++);
                    if (digit < 0) return FALSE;
                    wide[0] = (wchar_t)(wide[0] * 16 + digit);
                }
                if (out && !wide[0]) return FALSE;
                break;
            default: return FALSE;
            }
        } else if (ch >= 128) {
            int bytes = ch < 0xE0 ? 2 : ch < 0xF0 ? 3 : 4;
            if (j->end - (j->p - 1) < bytes) return FALSE;
            count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, j->p - 1, bytes, wide, ARRAYSIZE(wide));
            if (!count) return FALSE;
            j->p += bytes - 1;
        }
        if (out) {
            if (used + (size_t)count >= cap) return FALSE;
            memcpy(out + used, wide, (size_t)count * sizeof(*out));
            used += (size_t)count;
        }
    }
    return FALSE;
}

static BOOL digit(char ch)
{
    return ch >= '0' && ch <= '9';
}

static BOOL read_number(Json *j, char *out, size_t cap)
{
    peek(j);
    const char *begin = j->p;
    if (j->p < j->end && *j->p == '-') j->p++;
    if (j->p == j->end || !digit(*j->p)) return FALSE;
    if (*j->p++ != '0') while (j->p < j->end && digit(*j->p)) j->p++;
    if (out) {
        size_t len = (size_t)(j->p - begin);
        if (len >= cap) return FALSE;
        memcpy(out, begin, len);
        out[len] = 0;
        return TRUE;
    }
    if (j->p < j->end && *j->p == '.') {
        j->p++;
        if (j->p == j->end || !digit(*j->p)) return FALSE;
        while (j->p < j->end && digit(*j->p)) j->p++;
    }
    if (j->p < j->end && (*j->p == 'e' || *j->p == 'E')) {
        j->p++;
        if (j->p < j->end && (*j->p == '+' || *j->p == '-')) j->p++;
        if (j->p == j->end || !digit(*j->p)) return FALSE;
        while (j->p < j->end && digit(*j->p)) j->p++;
    }
    return TRUE;
}

static BOOL skip_value(Json *j, int depth)
{
    if (depth == 24) return FALSE;
    char ch = peek(j);
    if (ch == '"') return read_string(j, NULL, 0);
    if (ch == 't' || ch == 'f' || ch == 'n')
        return literal(j, ch == 't' ? "true" : ch == 'f' ? "false" : "null");
    if (ch != '[' && ch != '{') return read_number(j, NULL, 0);
    j->p++;
    char close = ch == '[' ? ']' : '}';
    if (take(j, close)) return TRUE;
    do {
        if (ch == '{' && (!read_string(j, NULL, 0) || !take(j, ':'))) return FALSE;
        if (!skip_value(j, depth + 1)) return FALSE;
    } while (take(j, ','));
    return take(j, close);
}

static BOOL read_field(Json *j, AsNoteMeta *note, const NoteField *f)
{
    void *out = (char *)note + f->offset;
    if (f->type == json_bool) return read_bool(j, out);
    if (f->type == json_wide) return read_string(j, out, f->cap / sizeof(wchar_t));
    if (f->type == json_id) {
        wchar_t id[40];
        return read_string(j, id, ARRAYSIZE(id)) &&
            WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, id, -1, out, (int)f->cap, NULL, NULL) &&
            valid_id(out);
    }
    char number[32];
    if (!read_number(j, number, sizeof(number))) return FALSE;
    errno = 0;
    if (f->type == json_time) {
        if (number[0] == '-') return FALSE;
        *(uint64_t *)out = strtoull(number, NULL, 10);
    } else {
        long long value = strtoll(number, NULL, 10);
        if (value < INT_MIN || value > INT_MAX) return FALSE;
        *(int *)out = (int)value;
    }
    return errno != ERANGE;
}

static BOOL read_item(Json *j, AsNoteStore *store)
{
    if (!take(j, '{')) return FALSE;
    AsNoteMeta *note = append_note(store);
    if (!note) return FALSE;
    do {
        wchar_t key[128];
        if (!read_string(j, key, ARRAYSIZE(key)) || !take(j, ':')) return FALSE;
        const NoteField *field = NULL;
        for (size_t i = 0; i < ARRAYSIZE(note_fields); i++) {
            wchar_t name[32];
            MultiByteToWideChar(CP_UTF8, 0, note_fields[i].key, -1, name, ARRAYSIZE(name));
            if (wcscmp(key, name) == 0) { field = &note_fields[i]; break; }
        }
        if (!(field ? read_field(j, note, field) : skip_value(j, 0))) return FALSE;
    } while (take(j, ','));
    if (!take(j, '}') || !note->id[0] || (note->is_plain_file && !note->external_path[0]) ||
        as_notes_store_find(store, note->id) != store->count - 1) return FALSE;
    if (note->color < 0 || note->color > AS_NOTE_COLOR_CUSTOM) note->color = AS_NOTE_COLOR_DEFAULT;
    note->custom_color &= 0xFFFFFF;
    note->sticky_opacity = as_notes_clamp_opacity(note->sticky_opacity);
    if (note->font_size_pt < 10 || note->font_size_pt > 28) note->font_size_pt = 12;
    if (note->sticky_open || note->sticky_collapsed || note->sticky_x || note->sticky_y ||
        note->sticky_w != 320 || note->sticky_h != 300) note->sticky_positioned = TRUE;
    if (note->deleted) note->sticky_open = FALSE;
    return TRUE;
}

static BOOL read_store(Json *j, AsNoteStore *store)
{
    BOOL have_items = FALSE;
    if (!take(j, '{')) return FALSE;
    do {
        wchar_t key[128];
        if (!read_string(j, key, ARRAYSIZE(key)) || !take(j, ':')) return FALSE;
        if (wcscmp(key, L"items") == 0) {
            if (have_items || !take(j, '[')) return FALSE;
            have_items = TRUE;
            if (!take(j, ']')) {
                do { if (!read_item(j, store)) return FALSE; } while (take(j, ','));
                if (!take(j, ']')) return FALSE;
            }
        } else if (wcscmp(key, L"seededWelcome") == 0) {
            if (!read_bool(j, &store->seeded_welcome)) return FALSE;
        } else if (wcscmp(key, L"stickyClear") == 0) {
            if (!read_bool(j, &store->sticky_clear)) return FALSE;
        } else if (wcscmp(key, L"stickyColor") == 0 || wcscmp(key, L"stickyCustomColor") == 0 ||
            wcscmp(key, L"stickyOpacity") == 0) {
            char number[32];
            if (!read_number(j, number, sizeof(number))) return FALSE;
            int value = (int)strtol(number, NULL, 10);
            if (wcscmp(key, L"stickyColor") == 0) store->sticky_color = value;
            else if (wcscmp(key, L"stickyCustomColor") == 0) store->sticky_custom_color = value & 0xFFFFFF;
            else store->sticky_opacity = value;
        } else if (wcscmp(key, L"version") == 0) {
            if (!literal(j, "1")) return FALSE;
        } else if (!skip_value(j, 0)) {
            return FALSE;
        }
    } while (take(j, ','));
    return have_items && take(j, '}') && (peek(j), j->p == j->end);
}

BOOL as_notes_store_parse_json(const char *utf8, size_t len, AsNoteStore *out_store)
{
    if (!utf8 || !out_store || !len || len > notes_max_bytes) return FALSE;
    Json j = { utf8, utf8 + len };
    if (len >= 3 && memcmp(utf8, "\xef\xbb\xbf", 3) == 0) j.p += 3;
    AsNoteStore loaded = {0};
    if (!read_store(&j, &loaded)) { as_notes_store_free(&loaded); return FALSE; }
    as_notes_store_free(out_store);
    *out_store = loaded;
    return TRUE;
}

BOOL as_notes_store_load(AsNoteStore *store, const wchar_t *dir)
{
    wchar_t path[AS_PATH_CAP];
    if (!make_path(path, dir, L"index.json", FALSE)) return FALSE;
    size_t len = 0;
    char *bytes = read_bytes(path, &len);
    if (!bytes) {
        DWORD error = GetLastError();
        if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND) return FALSE;
        as_notes_store_free(store);
        return TRUE;
    }
    BOOL ok = as_notes_store_parse_json(bytes, len, store);
    free(bytes);
    return ok;
}

BOOL as_notes_store_save(const AsNoteStore *store, const wchar_t *dir)
{
    wchar_t path[AS_PATH_CAP];
    if (!make_path(path, dir, L"index.json", TRUE)) return FALSE;
    size_t len = 0;
    char *bytes = as_notes_store_serialize_json(store, &len);
    BOOL ok = atomic_write(path, bytes, len);
    free(bytes);
    return ok;
}

BOOL as_notes_store_has_open_stickies(const wchar_t *dir)
{
    AsNoteStore store = {0};
    BOOL open = FALSE;
    if (as_notes_store_load(&store, dir)) {
        for (int i = 0; i < store.count && !open; i++) open = store.items[i].sticky_open && !store.items[i].deleted;
    }
    as_notes_store_free(&store);
    return open;
}

BOOL as_notes_store_remove_permanent(AsNoteStore *store, const wchar_t *dir, const char *id)
{
    int index = as_notes_store_find(store, id);
    if (index < 0) return FALSE;
    AsNoteMeta removed = store->items[index];
    size_t tail = (size_t)(store->count - index - 1) * sizeof(removed);
    memmove(&store->items[index], &store->items[index + 1], tail);
    store->count--;
    if (!as_notes_store_save(store, dir)) {
        memmove(&store->items[index + 1], &store->items[index], tail);
        store->items[index] = removed;
        store->count++;
        return FALSE;
    }
    wchar_t path[AS_PATH_CAP];
    if (body_path(path, dir, removed.id, L"body", FALSE)) DeleteFileW(path);
    return TRUE;
}

/* The editor commits both representations in one rename so search and editing see the same revision. */
static const unsigned char body_magic[] = { 'A', 'Q', 'N', '1' };
enum { body_header_size = sizeof(body_magic) + 4 };

static char *load_snapshot(const wchar_t *dir, const char *id, size_t *len, size_t *rtf_len)
{
    wchar_t path[AS_PATH_CAP];
    if (!body_path(path, dir, id, L"body", FALSE)) return NULL;
    char *bytes = read_bytes(path, len);
    if (!bytes) return NULL;
    if (*len >= body_header_size && memcmp(bytes, body_magic, sizeof(body_magic)) == 0) {
        const unsigned char *size = (const unsigned char *)bytes + sizeof(body_magic);
        *rtf_len = (size_t)size[0] | ((size_t)size[1] << 8) | ((size_t)size[2] << 16) | ((size_t)size[3] << 24);
        if (*rtf_len <= *len - body_header_size) return bytes;
    }
    free(bytes);
    SetLastError(ERROR_INVALID_DATA);
    return NULL;
}

BOOL as_notes_save_body(const wchar_t *dir, const char *id, const char *rtf, size_t rtf_len, const wchar_t *text)
{
    if (!text || (rtf_len && !rtf) || rtf_len > notes_max_bytes - body_header_size) return FALSE;
    int count = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text, -1, NULL, 0, NULL, NULL);
    if (count <= 0 || (size_t)count - 1 > notes_max_bytes - body_header_size - rtf_len) return FALSE;
    wchar_t path[AS_PATH_CAP];
    if (!body_path(path, dir, id, L"body", TRUE)) return FALSE;
    size_t length = body_header_size + rtf_len + (size_t)count;
    char *bytes = malloc(length);
    if (!bytes) return FALSE;
    memcpy(bytes, body_magic, sizeof(body_magic));
    for (size_t i = 0; i < 4; i++) bytes[sizeof(body_magic) + i] = (char)(rtf_len >> (i * 8));
    if (rtf_len) memcpy(bytes + body_header_size, rtf, rtf_len);
    BOOL ok = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text, -1,
        bytes + body_header_size + rtf_len, count, NULL, NULL) != 0 &&
        atomic_write(path, bytes, length - 1);
    free(bytes);
    return ok;
}

char *as_notes_load_body_rtf(const wchar_t *dir, const char *id, size_t *out_len)
{
    size_t len = 0, rtf_len = 0;
    char *rtf = load_snapshot(dir, id, &len, &rtf_len);
    if (out_len) *out_len = rtf ? rtf_len : 0;
    if (!rtf || !rtf_len) { free(rtf); return NULL; }
    memmove(rtf, rtf + body_header_size, rtf_len);
    rtf[rtf_len] = 0;
    return rtf;
}

BOOL as_notes_save_body_rtf(const wchar_t *dir, const char *id, const char *rtf, size_t len)
{
    wchar_t *text = as_notes_load_body_text(dir, id);
    DWORD error = text ? ERROR_SUCCESS : GetLastError();
    BOOL ok = (text || error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) &&
        as_notes_save_body(dir, id, rtf, len, text ? text : L"");
    free(text);
    return ok;
}

static wchar_t *decode_utf8(const char *bytes, size_t len)
{
    if (memchr(bytes, 0, len)) return NULL;
    int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes, -1, NULL, 0);
    if (count <= 0) return NULL;
    wchar_t *text = malloc((size_t)count * sizeof(*text));
    if (text) MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes, -1, text, count);
    return text;
}

typedef enum { plain_utf8, plain_utf8_bom, plain_utf16le, plain_utf16be } PlainEncoding;

static wchar_t *decode_plain(const char *bytes, size_t len, PlainEncoding *encoding)
{
    const unsigned char *raw = (const unsigned char *)bytes;
    BOOL little = len >= 2 && raw[0] == 0xff && raw[1] == 0xfe;
    BOOL big = len >= 2 && raw[0] == 0xfe && raw[1] == 0xff;
    if (!little && !big) {
        size_t bom = len >= 3 && memcmp(bytes, "\xef\xbb\xbf", 3) == 0 ? 3 : 0;
        *encoding = bom ? plain_utf8_bom : plain_utf8;
        return decode_utf8(bytes + bom, len - bom);
    }

    *encoding = little ? plain_utf16le : plain_utf16be;
    if (len % 2) return NULL;
    size_t count = (len - 2) / 2;
    wchar_t *text = malloc((count + 1) * sizeof(*text));
    if (!text) return NULL;
    for (size_t i = 0; i < count; i++) {
        const unsigned char *pair = raw + 2 + 2 * i;
        text[i] = (wchar_t)(pair[little ? 0 : 1] | (pair[little ? 1 : 0] << 8));
    }
    text[count] = 0;
    if (wcslen(text) != count ||
        !WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text, -1, NULL, 0, NULL, NULL)) {
        free(text);
        return NULL;
    }
    return text;
}

static wchar_t *load_plain(const wchar_t *path, PlainEncoding *encoding)
{
    if (!path || !*path) return NULL;
    size_t len = 0;
    char *bytes = read_bytes(path, &len);
    if (!bytes) return NULL;
    wchar_t *text = decode_plain(bytes, len, encoding);
    free(bytes);
    if (!text) SetLastError(ERROR_INVALID_DATA);
    return text;
}

wchar_t *as_notes_load_plain_file(const wchar_t *path)
{
    PlainEncoding encoding;
    return load_plain(path, &encoding);
}

static BOOL save_encoded(const wchar_t *path, const wchar_t *text, PlainEncoding encoding)
{
    if (!path || !*path || !text) return FALSE;
    int count = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text, -1, NULL, 0, NULL, NULL);
    if (count <= 0 || count > notes_max_bytes + 1) return FALSE;
    if (encoding == plain_utf16le || encoding == plain_utf16be) {
        size_t units = wcslen(text), length = 2 + 2 * units;
        if (length > notes_max_bytes) return FALSE;
        unsigned char *bytes = malloc(length);
        if (!bytes) return FALSE;
        BOOL little = encoding == plain_utf16le;
        bytes[0] = little ? 0xff : 0xfe;
        bytes[1] = little ? 0xfe : 0xff;
        for (size_t i = 0; i < units; i++) {
            bytes[2 + 2 * i + (little ? 0 : 1)] = (unsigned char)text[i];
            bytes[2 + 2 * i + (little ? 1 : 0)] = (unsigned char)(text[i] >> 8);
        }
        BOOL ok = atomic_write(path, (const char *)bytes, length);
        free(bytes);
        return ok;
    }
    size_t bom = encoding == plain_utf8_bom ? 3 : 0;
    char *utf8 = malloc((size_t)count + bom);
    if (!utf8) return FALSE;
    if (bom) memcpy(utf8, "\xef\xbb\xbf", bom);
    BOOL ok = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text, -1, utf8 + bom, count, NULL, NULL) != 0 &&
        atomic_write(path, utf8, (size_t)count + bom - 1);
    free(utf8);
    return ok;
}

BOOL as_notes_save_plain_file(const wchar_t *path, const wchar_t *text)
{
    return save_encoded(path, text, plain_utf8);
}

enum { newline_crlf, newline_lf, newline_cr, newline_kinds };

static size_t normalize_newlines(wchar_t *target, const wchar_t *source, unsigned char *endings)
{
    size_t lines = 0;
    while (*source) {
        wchar_t ch = *source++;
        if (ch == L'\r' || ch == L'\n') {
            int ending = ch == L'\n' ? newline_lf : newline_cr;
            if (ch == L'\r' && *source == L'\n') {
                source++;
                ending = newline_crlf;
            }
            if (endings) endings[lines] = (unsigned char)ending;
            lines++;
            ch = L'\n';
        }
        *target++ = ch;
    }
    *target = 0;
    return lines;
}

static size_t count_newlines(const wchar_t *text, size_t length)
{
    size_t lines = 0;
    for (size_t i = 0; i < length; i++) lines += text[i] == L'\n';
    return lines;
}

static wchar_t *restore_newlines(const wchar_t *edited, const wchar_t *original,
    const unsigned char *endings, size_t old_lines, size_t new_lines)
{
    size_t bins[newline_kinds] = {0};
    for (size_t i = 0; i < old_lines; i++) bins[endings[i]]++;
    int usual = old_lines ? endings[0] : newline_crlf;
    for (int i = 0; i < newline_kinds; i++) {
        if (bins[i] > bins[usual]) usual = i;
    }

    /* Anchor the unchanged text at both ends when the edit inserted or removed lines. */
    size_t old_len = wcslen(original), new_len = wcslen(edited), prefix = 0, suffix = 0;
    while (prefix < old_len && prefix < new_len && original[prefix] == edited[prefix]) prefix++;
    while (suffix < old_len - prefix && suffix < new_len - prefix &&
        original[old_len - 1 - suffix] == edited[new_len - 1 - suffix]) suffix++;
    size_t before = count_newlines(edited, prefix);
    size_t after = count_newlines(edited + new_len - suffix, suffix);
    wchar_t *result = malloc((new_len + new_lines + 1) * sizeof(*result));
    if (!result) return NULL;
    wchar_t *out = result;
    size_t line = 0;
    for (const wchar_t *p = edited; *p; p++) {
        if (*p != L'\n') {
            *out++ = *p;
            continue;
        }
        int ending = usual;
        if (new_lines == old_lines || line < before) ending = endings[line];
        else if (line >= new_lines - after) ending = endings[old_lines - (new_lines - line)];
        if (ending != newline_lf) *out++ = L'\r';
        if (ending != newline_cr) *out++ = L'\n';
        line++;
    }
    *out = 0;
    return result;
}

BOOL as_notes_update_linked_file(const wchar_t *path, const wchar_t *text)
{
    if (!text || wcslen(text) > notes_max_bytes) return FALSE;
    PlainEncoding encoding;
    wchar_t *original = load_plain(path, &encoding);
    if (!original) return FALSE;
    unsigned char *endings = malloc(wcslen(original) + 1);
    wchar_t *edited = malloc((wcslen(text) + 1) * sizeof(*edited));
    BOOL ok = FALSE;
    if (endings && edited) {
        size_t old_lines = normalize_newlines(original, original, endings);
        size_t new_lines = normalize_newlines(edited, text, NULL);
        if (wcscmp(edited, original) == 0) {
            ok = TRUE;
        } else {
            wchar_t *restored = restore_newlines(edited, original, endings, old_lines, new_lines);
            ok = restored && save_encoded(path, restored, encoding);
            free(restored);
        }
    }
    free(edited);
    free(endings);
    free(original);
    return ok;
}

wchar_t *as_notes_load_body_text(const wchar_t *dir, const char *id)
{
    size_t length = 0, rtf_len = 0;
    char *snapshot = load_snapshot(dir, id, &length, &rtf_len);
    if (!snapshot) return NULL;
    size_t offset = body_header_size + rtf_len;
    wchar_t *text = decode_utf8(snapshot + offset, length - offset);
    free(snapshot);
    if (!text) SetLastError(ERROR_INVALID_DATA);
    return text;
}

BOOL as_notes_save_body_text(const wchar_t *dir, const char *id, const wchar_t *text)
{
    size_t length = 0, rtf_len = 0;
    char *snapshot = load_snapshot(dir, id, &length, &rtf_len);
    if (snapshot) {
        BOOL ok = as_notes_save_body(dir, id, snapshot + body_header_size, rtf_len, text);
        free(snapshot);
        return ok;
    }
    DWORD error = GetLastError();
    return (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) &&
        as_notes_save_body(dir, id, NULL, 0, text);
}

BOOL as_notes_store_add(AsNoteStore *store, const wchar_t *dir, const wchar_t *folder,
    const wchar_t *external_path, const wchar_t *text, char out_id[40])
{
    AsNoteMeta *note = as_notes_store_create(store, folder, AS_NOTE_COLOR_DEFAULT, 12);
    if (!note) return FALSE;
    if (external_path) {
        lstrcpynW(note->external_path, external_path, ARRAYSIZE(note->external_path));
        note->is_plain_file = TRUE;
    }
    if (text) as_notes_extract_title_preview(text, note->title, ARRAYSIZE(note->title),
        note->preview, ARRAYSIZE(note->preview));
    BOOL wrote_body = text && !external_path && as_notes_save_body(dir, note->id, NULL, 0, text);
    if ((!text || external_path || wrote_body) && as_notes_store_save(store, dir)) {
        if (out_id) strcpy(out_id, note->id);
        return TRUE;
    }
    if (wrote_body) {
        wchar_t path[AS_PATH_CAP];
        if (body_path(path, dir, note->id, L"body", FALSE)) DeleteFileW(path);
    }
    store->count--;
    return FALSE;
}

BOOL as_notes_seed_welcome_if_empty(AsNoteStore *store, const wchar_t *dir)
{
    if (store->seeded_welcome || store->count > 0) return TRUE;
    static const wchar_t welcome[] = L"欢迎使用 AquaShell 便签\r\n\r\n"
        L"用便签记下灵感、待办和临时信息。点击「贴到桌面」可打开独立便利贴。\r\n"
        L"☐ 写一张新便签\r\n☐ 把常看的便签贴到桌面";
    AsNoteMeta *note = as_notes_store_create(store, L"", AS_NOTE_COLOR_DEFAULT, 12);
    if (!note) return FALSE;
    as_notes_extract_title_preview(welcome, note->title, ARRAYSIZE(note->title), note->preview, ARRAYSIZE(note->preview));
    store->seeded_welcome = TRUE;
    if (as_notes_save_body_text(dir, note->id, welcome) && as_notes_store_save(store, dir)) return TRUE;
    wchar_t path[AS_PATH_CAP];
    if (body_path(path, dir, note->id, L"body", FALSE)) DeleteFileW(path);
    store->count--;
    store->seeded_welcome = FALSE;
    return FALSE;
}
