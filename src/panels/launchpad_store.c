#include "launchpad_store.h"
#include "../core/paths.h"
#include "../apps/shortcut_reader.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

BOOL as_launchpad_store_default_path(wchar_t *out_path, size_t cap)
{
    if (!out_path || cap < 32) return FALSE;
    wchar_t dir[AS_PATH_CAP] = {0};
    if (!as_paths_roaming_dir(dir, ARRAYSIZE(dir), TRUE)) return FALSE;
    int written = swprintf(out_path, cap, L"%ls\\launchpad.json", dir);
    return written > 0 && (size_t)written < cap;
}

static BOOL lp_ensure_parent_dir(const wchar_t *file_path)
{
    wchar_t dir[AS_PATH_CAP];
    if (!file_path || wcslen(file_path) >= ARRAYSIZE(dir)) return FALSE;
    wcscpy(dir, file_path);
    wchar_t *sep = wcsrchr(dir, L'\\');
    if (!sep) sep = wcsrchr(dir, L'/');
    if (!sep) return TRUE;
    *sep = 0;
    for (wchar_t *p = dir + 3; *p; p++) {
        if (*p == L'\\' || *p == L'/') {
            wchar_t ch = *p;
            *p = 0;
            CreateDirectoryW(dir, NULL);
            *p = ch;
        }
    }
    return CreateDirectoryW(dir, NULL) || GetLastError() == ERROR_ALREADY_EXISTS;
}

/* --- Minimal UTF-8 JSON Writer --- */

typedef struct {
    char *buf;
    size_t cap;
    size_t len;
} LpJsonWriter;

static void ljw_append_n(LpJsonWriter *w, const char *s, size_t n)
{
    if (w->buf && w->cap > 0) {
        size_t avail = (w->len < w->cap) ? (w->cap - 1 - w->len) : 0;
        size_t copy = n < avail ? n : avail;
        if (copy > 0) memcpy(w->buf + w->len, s, copy);
        if (w->len + copy < w->cap) w->buf[w->len + copy] = 0;
    }
    w->len += n;
}

static void ljw_cstr(LpJsonWriter *w, const char *s)
{
    ljw_append_n(w, s, strlen(s));
}

static void ljw_escaped_utf8(LpJsonWriter *w, const char *s)
{
    ljw_cstr(w, "\"");
    if (s) {
        for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
            unsigned char c = *p;
            switch (c) {
            case '"':  ljw_cstr(w, "\\\""); break;
            case '\\': ljw_cstr(w, "\\\\"); break;
            case '\b': ljw_cstr(w, "\\b"); break;
            case '\f': ljw_cstr(w, "\\f"); break;
            case '\n': ljw_cstr(w, "\\n"); break;
            case '\r': ljw_cstr(w, "\\r"); break;
            case '\t': ljw_cstr(w, "\\t"); break;
            default:
                if (c < 0x20u) {
                    char esc[8];
                    snprintf(esc, sizeof(esc), "\\u%04x", (unsigned)c);
                    ljw_cstr(w, esc);
                } else {
                    ljw_append_n(w, (const char *)p, 1);
                }
                break;
            }
        }
    }
    ljw_cstr(w, "\"");
}

static void ljw_escaped_wide(LpJsonWriter *w, const wchar_t *ws)
{
    if (!ws || !ws[0]) {
        ljw_cstr(w, "\"\"");
        return;
    }
    char utf8[AS_PATH_CAP * 3];
    int n = WideCharToMultiByte(CP_UTF8, 0, ws, -1, utf8, sizeof(utf8), NULL, NULL);
    if (n <= 0) {
        ljw_cstr(w, "\"\"");
        return;
    }
    ljw_escaped_utf8(w, utf8);
}

static size_t lp_serialize_items(const AsLaunchpadItem *items, int count, char *out_buf, size_t out_cap)
{
    LpJsonWriter w = { out_buf, out_cap, 0 };
    if (out_buf && out_cap > 0) out_buf[0] = 0;

    ljw_cstr(&w, "{\r\n  \"version\": 2,\r\n  \"items\": [");
    for (int i = 0; i < count; i++) {
        const AsLaunchpadItem *it = &items[i];
        ljw_cstr(&w, i == 0 ? "\r\n    {\r\n" : ",\r\n    {\r\n");
        ljw_cstr(&w, "      \"name\": "); ljw_escaped_wide(&w, it->name); ljw_cstr(&w, ",\r\n");
        ljw_cstr(&w, "      \"target\": "); ljw_escaped_wide(&w, it->target); ljw_cstr(&w, ",\r\n");
        ljw_cstr(&w, "      \"args\": "); ljw_escaped_wide(&w, it->args); ljw_cstr(&w, ",\r\n");
        ljw_cstr(&w, "      \"workingDir\": "); ljw_escaped_wide(&w, it->working_dir); ljw_cstr(&w, ",\r\n");
        ljw_cstr(&w, "      \"iconSource\": "); ljw_escaped_wide(&w, it->icon_source);
        if (it->desktop_shortcut[0]) {
            ljw_cstr(&w, ",\r\n      \"desktopShortcut\": "); ljw_escaped_wide(&w, it->desktop_shortcut);
        }
        ljw_cstr(&w, "\r\n");
        ljw_cstr(&w, "    }");
    }
    ljw_cstr(&w, count > 0 ? "\r\n  ]\r\n}\r\n" : "]\r\n}\r\n");
    return w.len;
}

BOOL as_launchpad_store_save(const wchar_t *path, const AsLaunchpadItem *items, int count)
{
    if (!path || !path[0]) return FALSE;
    if (count < 0) count = 0;
    if (count > AS_LAUNCHPAD_STORE_MAX_ITEMS) count = AS_LAUNCHPAD_STORE_MAX_ITEMS;
    if (!lp_ensure_parent_dir(path)) return FALSE;

    size_t needed = lp_serialize_items(items, count, NULL, 0);
    if (needed == 0 || needed > 4 * 1024 * 1024) return FALSE;

    char *buf = (char *)malloc(needed + 4);
    if (!buf) return FALSE;
    lp_serialize_items(items, count, buf, needed + 4);

    wchar_t tmp[AS_PATH_CAP];
    if (swprintf(tmp, ARRAYSIZE(tmp), L"%ls.tmp", path) <= 0) {
        free(buf);
        return FALSE;
    }

    HANDLE h = CreateFileW(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        free(buf);
        return FALSE;
    }

    DWORD written = 0;
    BOOL ok = WriteFile(h, buf, (DWORD)needed, &written, NULL) &&
              written == (DWORD)needed &&
              FlushFileBuffers(h);
    CloseHandle(h);
    free(buf);

    if (!ok) {
        DeleteFileW(tmp);
        return FALSE;
    }
    if (!MoveFileExW(tmp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(tmp);
        return FALSE;
    }
    return TRUE;
}

/* --- Minimal UTF-8 JSON Reader --- */

typedef struct {
    const char *src;
    size_t len;
    size_t pos;
} LpJsonReader;

static void ljr_skip_ws(LpJsonReader *r)
{
    while (r->pos < r->len) {
        unsigned char c = (unsigned char)r->src[r->pos];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            r->pos++;
        } else {
            break;
        }
    }
}

static BOOL ljr_hex4(LpJsonReader *r, unsigned *out_val)
{
    if (r->pos + 4 > r->len) return FALSE;
    unsigned v = 0;
    for (int i = 0; i < 4; i++) {
        char c = r->src[r->pos++];
        v <<= 4;
        if (c >= '0' && c <= '9') v |= (unsigned)(c - '0');
        else if (c >= 'a' && c <= 'f') v |= (unsigned)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') v |= (unsigned)(c - 'A' + 10);
        else return FALSE;
    }
    *out_val = v;
    return TRUE;
}

static void ljr_append_utf8_cp(unsigned cp, char *out, size_t cap, size_t *w)
{
    if (!out || cap == 0) return;
    if (cp < 0x80u) {
        if (*w + 1 < cap) out[(*w)++] = (char)cp;
    } else if (cp < 0x800u) {
        if (*w + 2 < cap) {
            out[(*w)++] = (char)(0xC0u | (cp >> 6));
            out[(*w)++] = (char)(0x80u | (cp & 0x3Fu));
        }
    } else if (cp < 0x10000u) {
        if (*w + 3 < cap) {
            out[(*w)++] = (char)(0xE0u | (cp >> 12));
            out[(*w)++] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
            out[(*w)++] = (char)(0x80u | (cp & 0x3Fu));
        }
    } else {
        if (*w + 4 < cap) {
            out[(*w)++] = (char)(0xF0u | (cp >> 18));
            out[(*w)++] = (char)(0x80u | ((cp >> 12) & 0x3Fu));
            out[(*w)++] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
            out[(*w)++] = (char)(0x80u | (cp & 0x3Fu));
        }
    }
}

static BOOL ljr_parse_string_utf8(LpJsonReader *r, char *out, size_t cap)
{
    ljr_skip_ws(r);
    if (r->pos >= r->len || r->src[r->pos] != '"') return FALSE;
    r->pos++;
    size_t w = 0;
    if (out && cap > 0) out[0] = 0;

    while (r->pos < r->len) {
        unsigned char c = (unsigned char)r->src[r->pos++];
        if (c == '"') {
            if (out && cap > 0) out[w] = 0;
            return TRUE;
        }
        if (c < 0x20u) return FALSE;
        if (c == '\\') {
            if (r->pos >= r->len) return FALSE;
            char esc = r->src[r->pos++];
            switch (esc) {
            case '"': case '\\': case '/':
                if (out && w + 1 < cap) out[w++] = esc;
                break;
            case 'b': if (out && w + 1 < cap) out[w++] = '\b'; break;
            case 'f': if (out && w + 1 < cap) out[w++] = '\f'; break;
            case 'n': if (out && w + 1 < cap) out[w++] = '\n'; break;
            case 'r': if (out && w + 1 < cap) out[w++] = '\r'; break;
            case 't': if (out && w + 1 < cap) out[w++] = '\t'; break;
            case 'u': {
                unsigned u1 = 0;
                if (!ljr_hex4(r, &u1)) return FALSE;
                unsigned cp = u1;
                if (u1 >= 0xD800u && u1 <= 0xDBFFu &&
                    r->pos + 2 <= r->len && r->src[r->pos] == '\\' && r->src[r->pos + 1] == 'u') {
                    size_t save = r->pos;
                    r->pos += 2;
                    unsigned u2 = 0;
                    if (ljr_hex4(r, &u2) && u2 >= 0xDC00u && u2 <= 0xDFFFu) {
                        cp = 0x10000u + (((u1 - 0xD800u) << 10) | (u2 - 0xDC00u));
                    } else {
                        r->pos = save;
                    }
                }
                ljr_append_utf8_cp(cp, out, cap, &w);
                break;
            }
            default:
                return FALSE;
            }
        } else {
            if (out && w + 1 < cap) out[w++] = (char)c;
        }
    }
    return FALSE;
}

static BOOL ljr_parse_wide(LpJsonReader *r, wchar_t *dst, size_t cap)
{
    ljr_skip_ws(r);
    if (r->pos + 4 <= r->len && memcmp(r->src + r->pos, "null", 4) == 0) {
        r->pos += 4;
        if (dst && cap > 0) dst[0] = 0;
        return TRUE;
    }
    char tmp[AS_PATH_CAP * 3];
    if (!ljr_parse_string_utf8(r, tmp, sizeof(tmp))) return FALSE;
    if (dst && cap > 0) {
        dst[0] = 0;
        if (tmp[0]) MultiByteToWideChar(CP_UTF8, 0, tmp, -1, dst, (int)cap);
    }
    return TRUE;
}

static BOOL ljr_skip_value(LpJsonReader *r, int depth)
{
    if (depth > 16) return FALSE;
    ljr_skip_ws(r);
    if (r->pos >= r->len) return FALSE;
    char c = r->src[r->pos];
    if (c == '"') return ljr_parse_string_utf8(r, NULL, 0);
    if (c == '{') {
        r->pos++;
        ljr_skip_ws(r);
        if (r->pos < r->len && r->src[r->pos] == '}') { r->pos++; return TRUE; }
        while (r->pos < r->len) {
            if (!ljr_parse_string_utf8(r, NULL, 0)) return FALSE;
            ljr_skip_ws(r);
            if (r->pos >= r->len || r->src[r->pos] != ':') return FALSE;
            r->pos++;
            if (!ljr_skip_value(r, depth + 1)) return FALSE;
            ljr_skip_ws(r);
            if (r->pos < r->len && r->src[r->pos] == ',') { r->pos++; continue; }
            if (r->pos < r->len && r->src[r->pos] == '}') { r->pos++; return TRUE; }
            return FALSE;
        }
        return FALSE;
    }
    if (c == '[') {
        r->pos++;
        ljr_skip_ws(r);
        if (r->pos < r->len && r->src[r->pos] == ']') { r->pos++; return TRUE; }
        while (r->pos < r->len) {
            if (!ljr_skip_value(r, depth + 1)) return FALSE;
            ljr_skip_ws(r);
            if (r->pos < r->len && r->src[r->pos] == ',') { r->pos++; continue; }
            if (r->pos < r->len && r->src[r->pos] == ']') { r->pos++; return TRUE; }
            return FALSE;
        }
        return FALSE;
    }
    /* number / true / false / null */
    size_t start = r->pos;
    while (r->pos < r->len) {
        char ch = r->src[r->pos];
        if (ch == ',' || ch == '}' || ch == ']' || ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n') break;
        r->pos++;
    }
    return r->pos > start;
}

static BOOL ljr_parse_item(LpJsonReader *r, AsLaunchpadItem *out)
{
    memset(out, 0, sizeof(*out));
    ljr_skip_ws(r);
    if (r->pos >= r->len || r->src[r->pos] != '{') return FALSE;
    r->pos++;
    ljr_skip_ws(r);
    if (r->pos < r->len && r->src[r->pos] == '}') { r->pos++; return TRUE; }

    char key[64];
    while (r->pos < r->len) {
        if (!ljr_parse_string_utf8(r, key, sizeof(key))) return FALSE;
        ljr_skip_ws(r);
        if (r->pos >= r->len || r->src[r->pos] != ':') return FALSE;
        r->pos++;
        ljr_skip_ws(r);

        if (_stricmp(key, "name") == 0) {
            if (!ljr_parse_wide(r, out->name, ARRAYSIZE(out->name))) return FALSE;
        } else if (_stricmp(key, "target") == 0) {
            if (!ljr_parse_wide(r, out->target, ARRAYSIZE(out->target))) return FALSE;
        } else if (_stricmp(key, "args") == 0) {
            if (!ljr_parse_wide(r, out->args, ARRAYSIZE(out->args))) return FALSE;
        } else if (_stricmp(key, "workingDir") == 0) {
            if (!ljr_parse_wide(r, out->working_dir, ARRAYSIZE(out->working_dir))) return FALSE;
        } else if (_stricmp(key, "iconSource") == 0) {
            if (!ljr_parse_wide(r, out->icon_source, ARRAYSIZE(out->icon_source))) return FALSE;
        } else if (_stricmp(key, "desktopShortcut") == 0) {
            if (!ljr_parse_wide(r, out->desktop_shortcut, ARRAYSIZE(out->desktop_shortcut))) return FALSE;
        } else {
            if (!ljr_skip_value(r, 1)) return FALSE;
        }

        ljr_skip_ws(r);
        if (r->pos < r->len && r->src[r->pos] == ',') { r->pos++; continue; }
        if (r->pos < r->len && r->src[r->pos] == '}') { r->pos++; return TRUE; }
        return FALSE;
    }
    return FALSE;
}

BOOL as_launchpad_store_load(const wchar_t *path, AsLaunchpadItem **out_items, int *out_count)
{
    if (!out_items || !out_count) return FALSE;
    *out_items = NULL;
    *out_count = 0;
    if (!path || !path[0]) return FALSE;

    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
        NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        /* First-run / no file yet is valid empty list */
        return TRUE;
    }

    LARGE_INTEGER sz = {0};
    if (!GetFileSizeEx(h, &sz) || sz.QuadPart <= 0 || sz.QuadPart > 4 * 1024 * 1024) {
        CloseHandle(h);
        return TRUE;
    }

    char *buf = (char *)malloc((size_t)sz.QuadPart + 1);
    if (!buf) {
        CloseHandle(h);
        return FALSE;
    }

    DWORD read = 0;
    BOOL ok = ReadFile(h, buf, (DWORD)sz.QuadPart, &read, NULL);
    CloseHandle(h);
    if (!ok) {
        free(buf);
        return FALSE;
    }
    buf[read] = 0;

    LpJsonReader r = { buf, (size_t)read, 0 };
    if (r.len >= 3 && (unsigned char)buf[0] == 0xEF && (unsigned char)buf[1] == 0xBB && (unsigned char)buf[2] == 0xBF) {
        r.pos = 3;
    }

    ljr_skip_ws(&r);
    if (r.pos >= r.len || r.src[r.pos] != '{') {
        free(buf);
        return TRUE;
    }
    r.pos++;

    AsLaunchpadItem *items = NULL;
    int count = 0;
    int cap = 0;

    ljr_skip_ws(&r);
    while (r.pos < r.len && r.src[r.pos] != '}') {
        char key[64];
        if (!ljr_parse_string_utf8(&r, key, sizeof(key))) break;
        ljr_skip_ws(&r);
        if (r.pos >= r.len || r.src[r.pos] != ':') break;
        r.pos++;
        ljr_skip_ws(&r);

        if (_stricmp(key, "items") == 0 && r.pos < r.len && r.src[r.pos] == '[') {
            r.pos++;
            ljr_skip_ws(&r);
            while (r.pos < r.len && r.src[r.pos] != ']') {
                AsLaunchpadItem it;
                if (!ljr_parse_item(&r, &it)) break;
                if (it.target[0] && count < AS_LAUNCHPAD_STORE_MAX_ITEMS) {
                    if (!it.name[0]) {
                        const wchar_t *slash = wcsrchr(it.target, L'\\');
                        lstrcpynW(it.name, slash ? slash + 1 : it.target, ARRAYSIZE(it.name));
                    }
                    if (!it.icon_source[0]) {
                        lstrcpynW(it.icon_source, it.target, ARRAYSIZE(it.icon_source));
                    }
                    if (count >= cap) {
                        int ncap = cap ? cap * 2 : 16;
                        AsLaunchpadItem *grown = (AsLaunchpadItem *)realloc(items, (size_t)ncap * sizeof(AsLaunchpadItem));
                        if (!grown) break;
                        items = grown;
                        cap = ncap;
                    }
                    items[count++] = it;
                }
                ljr_skip_ws(&r);
                if (r.pos < r.len && r.src[r.pos] == ',') { r.pos++; continue; }
                break;
            }
            if (r.pos < r.len && r.src[r.pos] == ']') r.pos++;
        } else {
            if (!ljr_skip_value(&r, 1)) break;
        }

        ljr_skip_ws(&r);
        if (r.pos < r.len && r.src[r.pos] == ',') { r.pos++; continue; }
        break;
    }

    free(buf);
    *out_items = items;
    *out_count = count;
    return TRUE;
}

static void lp_extract_file_stem(const wchar_t *path, wchar_t *out, size_t cap)
{
    if (!out || cap == 0) return;
    out[0] = 0;
    if (!path || !path[0]) return;
    const wchar_t *slash = wcsrchr(path, L'\\');
    const wchar_t *slash2 = wcsrchr(path, L'/');
    if (slash2 && (!slash || slash2 > slash)) slash = slash2;
    const wchar_t *base = slash ? (slash + 1) : path;
    lstrcpynW(out, base, (int)cap);
    wchar_t *dot = wcsrchr(out, L'.');
    if (dot && dot != out) *dot = 0;
}

static void lp_extract_parent_dir(const wchar_t *path, wchar_t *out, size_t cap)
{
    if (!out || cap == 0) return;
    out[0] = 0;
    if (!path || !path[0]) return;
    lstrcpynW(out, path, (int)cap);
    wchar_t *slash = wcsrchr(out, L'\\');
    if (slash) *slash = 0;
    else out[0] = 0;
}

BOOL as_launchpad_store_resolve_path(const wchar_t *file_path, AsLaunchpadItem *out_item)
{
    if (!file_path || !file_path[0] || !out_item) return FALSE;
    memset(out_item, 0, sizeof(*out_item));

    DWORD attrs = GetFileAttributesW(file_path);
    if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY)) {
        const wchar_t *slash = wcsrchr(file_path, L'\\');
        lstrcpynW(out_item->name, slash && slash[1] ? slash + 1 : file_path, ARRAYSIZE(out_item->name));
        lstrcpynW(out_item->target, file_path, ARRAYSIZE(out_item->target));
        lstrcpynW(out_item->icon_source, file_path, ARRAYSIZE(out_item->icon_source));
        return TRUE;
    }

    const wchar_t *ext = wcsrchr(file_path, L'.');
    if (ext && _wcsicmp(ext, L".lnk") == 0) {
        AsShortcutInfo sc = {0};
        lp_extract_file_stem(file_path, out_item->name, ARRAYSIZE(out_item->name));
        BOOL read = as_shortcut_read_lnk(file_path, &sc);
        if (read && wcschr(sc.aumid, L'!')) {
            swprintf(out_item->target, ARRAYSIZE(out_item->target), L"shell:AppsFolder\\%ls", sc.aumid);
            lstrcpynW(out_item->icon_source, out_item->target, ARRAYSIZE(out_item->icon_source));
        } else if (read && sc.target[0]) {
            lstrcpynW(out_item->target, sc.target, ARRAYSIZE(out_item->target));
            lstrcpynW(out_item->args, sc.args, ARRAYSIZE(out_item->args));
            if (sc.working_dir[0]) {
                lstrcpynW(out_item->working_dir, sc.working_dir, ARRAYSIZE(out_item->working_dir));
            } else {
                lp_extract_parent_dir(sc.target, out_item->working_dir, ARRAYSIZE(out_item->working_dir));
            }
            /* Keep .lnk path as icon_source so custom shortcut icons are preserved */
            lstrcpynW(out_item->icon_source, file_path, ARRAYSIZE(out_item->icon_source));
        } else {
            lstrcpynW(out_item->target, file_path, ARRAYSIZE(out_item->target));
            lstrcpynW(out_item->icon_source, file_path, ARRAYSIZE(out_item->icon_source));
        }
        return out_item->target[0] != 0;
    }

    if (ext && _wcsicmp(ext, L".exe") == 0) {
        as_shortcut_friendly_exe_name(file_path, out_item->name, ARRAYSIZE(out_item->name));
        if (!out_item->name[0]) lp_extract_file_stem(file_path, out_item->name, ARRAYSIZE(out_item->name));
        lstrcpynW(out_item->target, file_path, ARRAYSIZE(out_item->target));
        lp_extract_parent_dir(file_path, out_item->working_dir, ARRAYSIZE(out_item->working_dir));
        lstrcpynW(out_item->icon_source, file_path, ARRAYSIZE(out_item->icon_source));
        return TRUE;
    }

    if (ext && (_wcsicmp(ext, L".url") == 0 || _wcsicmp(ext, L".appref-ms") == 0 || _wcsicmp(ext, L".bat") == 0 ||
                _wcsicmp(ext, L".cmd") == 0 || _wcsicmp(ext, L".msc") == 0)) {
        lp_extract_file_stem(file_path, out_item->name, ARRAYSIZE(out_item->name));
        lstrcpynW(out_item->target, file_path, ARRAYSIZE(out_item->target));
        lp_extract_parent_dir(file_path, out_item->working_dir, ARRAYSIZE(out_item->working_dir));
        lstrcpynW(out_item->icon_source, file_path, ARRAYSIZE(out_item->icon_source));
        return TRUE;
    }

    return FALSE;
}

BOOL as_launchpad_store_add_unique(AsLaunchpadItem **items, int *count, const AsLaunchpadItem *item)
{
    if (!items || !count || !item || !item->target[0]) return FALSE;
    if (*count >= AS_LAUNCHPAD_STORE_MAX_ITEMS) return FALSE;

    for (int i = 0; i < *count; i++) {
        if (_wcsicmp((*items)[i].target, item->target) == 0 &&
            _wcsicmp((*items)[i].args, item->args) == 0) {
            return FALSE;
        }
    }

    AsLaunchpadItem *grown = (AsLaunchpadItem *)realloc(*items, (size_t)(*count + 1) * sizeof(AsLaunchpadItem));
    if (!grown) return FALSE;
    *items = grown;
    (*items)[*count] = *item;
    (*count)++;
    return TRUE;
}

BOOL as_launchpad_store_remove_at(AsLaunchpadItem *items, int *count, int index)
{
    if (!items || !count || index < 0 || index >= *count) return FALSE;
    for (int i = index; i + 1 < *count; i++) {
        items[i] = items[i + 1];
    }
    (*count)--;
    return TRUE;
}

BOOL as_launchpad_store_move(AsLaunchpadItem *items, int count, int from_idx, int to_idx)
{
    if (!items || count <= 1 || from_idx < 0 || from_idx >= count || to_idx < 0 || to_idx >= count) return FALSE;
    if (from_idx == to_idx) return FALSE;
    AsLaunchpadItem moved = items[from_idx];
    if (from_idx < to_idx) {
        for (int i = from_idx; i < to_idx; i++) items[i] = items[i + 1];
    } else {
        for (int i = from_idx; i > to_idx; i--) items[i] = items[i - 1];
    }
    items[to_idx] = moved;
    return TRUE;
}
