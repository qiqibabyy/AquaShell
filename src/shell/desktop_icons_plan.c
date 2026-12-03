#include "desktop_icons.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

static BOOL in_monitor_area(const AsDesktopIconPos *it, RECT rc, int cell_w, int cell_h)
{
    int pad_x = cell_w > 0 ? cell_w / 2 : 32;
    int pad_y = cell_h > 0 ? cell_h / 2 : 32;
    return it->x >= rc.left - pad_x && it->x < rc.right &&
           it->y >= rc.top - pad_y && it->y < rc.bottom;
}

static BOOL collides_point(int ax, int ay, int bx, int by, int cell_w, int cell_h)
{
    int dx = ax - bx;
    int dy = ay - by;
    if (dx < 0) dx = -dx;
    if (dy < 0) dy = -dy;
    int thresh_x = (cell_w * 7) / 10;
    int thresh_y = (cell_h * 7) / 10;
    if (thresh_x < 16) thresh_x = 16;
    if (thresh_y < 16) thresh_y = 16;
    return dx < thresh_x && dy < thresh_y;
}

static BOOL slot_free(const AsDesktopIconPos *pos, int count, int ignore_idx,
    int x, int y, int cell_w, int cell_h)
{
    for (int i = 0; i < count; i++) {
        if (i == ignore_idx) continue;
        if (collides_point(pos[i].x, pos[i].y, x, y, cell_w, cell_h)) return FALSE;
    }
    return TRUE;
}

static BOOL find_free_grid_slot(const AsDesktopIconPos *pos, int count, int ignore_idx,
    RECT bounds, int safe_left, int cell_w, int cell_h, int prefer_y, int *out_x, int *out_y)
{
    int max_x = bounds.right - cell_w;
    int max_y = bounds.bottom - cell_h;
    if (max_x < safe_left) max_x = safe_left;
    if (max_y < bounds.top) max_y = bounds.top;

    /* Scan columns left-to-right starting at safe_left, preferring rows near prefer_y first */
    int cols = (max_x - safe_left) / cell_w + 1;
    int rows = (max_y - bounds.top) / cell_h + 1;
    if (cols < 1) cols = 1;
    if (rows < 1) rows = 1;

    int best_score = 0x7fffffff;
    BOOL found = FALSE;
    int bx = safe_left, by = bounds.top;

    for (int c = 0; c < cols; c++) {
        int gx = safe_left + c * cell_w;
        for (int r = 0; r < rows; r++) {
            int gy = bounds.top + r * cell_h;
            if (!slot_free(pos, count, ignore_idx, gx, gy, cell_w, cell_h)) continue;
            int dy = gy - prefer_y;
            if (dy < 0) dy = -dy;
            int score = c * 10000 + dy;
            if (score < best_score) {
                best_score = score;
                bx = gx;
                by = gy;
                found = TRUE;
            }
        }
    }
    if (!found) return FALSE;
    *out_x = bx;
    *out_y = by;
    return TRUE;
}

int as_desktop_icons_plan_left_avoidance(const AsDesktopIconPos *items, int count,
    RECT mon_bounds, int safe_left, int cell_w, int cell_h,
    AsDesktopIconPos *out_new_pos, BOOL *out_moved)
{
    if (!items || count <= 0 || !out_new_pos || !out_moved) return 0;
    if (count > AS_MAX_DESKTOP_ICONS) count = AS_MAX_DESKTOP_ICONS;
    if (cell_w < 32) cell_w = 75;
    if (cell_h < 32) cell_h = 100;

    int min_danger_x = 0x7fffffff;
    BOOL any_danger = FALSE;
    for (int i = 0; i < count; i++) {
        out_new_pos[i] = items[i];
        out_moved[i] = FALSE;
        if (in_monitor_area(&items[i], mon_bounds, cell_w, cell_h) && items[i].x < safe_left) {
            any_danger = TRUE;
            if (items[i].x < min_danger_x) min_danger_x = items[i].x;
        }
    }
    if (!any_danger) return 0;

    int gap = safe_left - min_danger_x;
    int shift_cols = (gap + cell_w - 1) / cell_w;
    if (shift_cols < 1) shift_cols = 1;
    int shift_x = shift_cols * cell_w;
    int max_x = mon_bounds.right - cell_w;
    if (max_x < safe_left) max_x = safe_left;

    /* First move all icons inside the left dock band rightward by shift_x */
    for (int i = 0; i < count; i++) {
        if (in_monitor_area(&items[i], mon_bounds, cell_w, cell_h) && items[i].x < safe_left) {
            out_new_pos[i].x = items[i].x + shift_x;
            out_moved[i] = TRUE;
        }
    }

    /* Iteratively cascade-push any colliding stationary icons rightward by one column */
    for (int pass = 0; pass < count; pass++) {
        BOOL pushed = FALSE;
        for (int i = 0; i < count; i++) {
            if (!out_moved[i]) continue;
            for (int j = 0; j < count; j++) {
                if (i == j) continue;
                if (!in_monitor_area(&out_new_pos[j], mon_bounds, cell_w, cell_h)) continue;
                if (!collides_point(out_new_pos[i].x, out_new_pos[i].y,
                        out_new_pos[j].x, out_new_pos[j].y, cell_w, cell_h)) {
                    continue;
                }
                /* Push the icon that sits at or to the right, or j if j wasn't moved yet */
                int victim = (!out_moved[j] || out_new_pos[j].x >= out_new_pos[i].x) ? j : i;
                int next_x = out_new_pos[victim].x + cell_w;
                if (next_x <= max_x) {
                    out_new_pos[victim].x = next_x;
                } else {
                    int fx = safe_left, fy = mon_bounds.top;
                    if (find_free_grid_slot(out_new_pos, count, victim, mon_bounds,
                            safe_left, cell_w, cell_h, out_new_pos[victim].y, &fx, &fy)) {
                        out_new_pos[victim].x = fx;
                        out_new_pos[victim].y = fy;
                    }
                }
                out_moved[victim] = TRUE;
                pushed = TRUE;
            }
        }
        if (!pushed) break;
    }

    /* Final safety clamp: ensure no moved icon overflows right edge or collides */
    for (int i = 0; i < count; i++) {
        if (!out_moved[i]) continue;
        if (out_new_pos[i].x > max_x || !slot_free(out_new_pos, count, i,
                out_new_pos[i].x, out_new_pos[i].y, cell_w, cell_h)) {
            int fx = safe_left, fy = mon_bounds.top;
            if (find_free_grid_slot(out_new_pos, count, i, mon_bounds,
                    safe_left, cell_w, cell_h, out_new_pos[i].y, &fx, &fy)) {
                out_new_pos[i].x = fx;
                out_new_pos[i].y = fy;
            }
        }
    }

    int moved_count = 0;
    for (int i = 0; i < count; i++) {
        if (out_new_pos[i].x != items[i].x || out_new_pos[i].y != items[i].y) {
            out_moved[i] = TRUE;
            moved_count++;
        } else {
            out_moved[i] = FALSE;
        }
    }
    return moved_count;
}

typedef struct {
    int index;
    int col;
    int y;
    int x;
} SortIcon;

static int compare_sort_icon(const void *a, const void *b)
{
    const SortIcon *sa = (const SortIcon *)a;
    const SortIcon *sb = (const SortIcon *)b;
    if (sa->col != sb->col) return sa->col < sb->col ? -1 : 1;
    if (sa->y != sb->y) return sa->y < sb->y ? -1 : 1;
    if (sa->x != sb->x) return sa->x < sb->x ? -1 : 1;
    return sa->index - sb->index;
}

int as_desktop_icons_plan_arrange_right(const AsDesktopIconPos *items, int count,
    RECT mon_bounds, RECT work_bounds, BOOL include_all,
    int cell_w, int cell_h, int top_margin, int right_margin,
    AsDesktopIconPos *out_new_pos, BOOL *out_moved)
{
    if (!items || count <= 0 || !out_new_pos || !out_moved) return 0;
    if (count > AS_MAX_DESKTOP_ICONS) count = AS_MAX_DESKTOP_ICONS;
    if (cell_w < 32) cell_w = 75;
    if (cell_h < 32) cell_h = 100;
    if (top_margin < 0) top_margin = 0;
    if (right_margin < 0) right_margin = 0;

    int selected[AS_MAX_DESKTOP_ICONS];
    int list_n = 0;
    int mid_x = mon_bounds.left + (mon_bounds.right - mon_bounds.left) / 2;
    int right_half = 0;
    for (int i = 0; i < count; i++) {
        out_new_pos[i] = items[i];
        out_moved[i] = FALSE;
        if (include_all || in_monitor_area(&items[i], mon_bounds, cell_w, cell_h)) {
            selected[list_n++] = i;
            if (items[i].x + cell_w / 2 >= mid_x) right_half++;
        }
    }
    if (list_n == 0) return 0;

    /* Preserve right-to-left column order when icons are already on the right (idempotent across relayouts
       and screen-width shrinks); otherwise preserve Windows left-to-right column order. */
    BOOL already_right = (right_half * 2 >= list_n);
    int min_x = items[selected[0]].x;
    int max_x = items[selected[0]].x;
    for (int k = 1; k < list_n; k++) {
        int ix = items[selected[k]].x;
        if (ix < min_x) min_x = ix;
        if (ix > max_x) max_x = ix;
    }
    SortIcon list[AS_MAX_DESKTOP_ICONS];
    for (int k = 0; k < list_n; k++) {
        int i = selected[k];
        if (already_right) {
            int dist_r = max_x - items[i].x;
            list[k] = (SortIcon){ i, (dist_r + cell_w / 2) / cell_w, items[i].y, -items[i].x };
        } else {
            int rel_x = items[i].x - min_x;
            list[k] = (SortIcon){ i, (rel_x + cell_w / 2) / cell_w, items[i].y, items[i].x };
        }
    }

    qsort(list, (size_t)list_n, sizeof(list[0]), compare_sort_icon);

    int start_x = work_bounds.right - right_margin - cell_w;
    if (start_x < work_bounds.left) start_x = work_bounds.left;
    int start_y = work_bounds.top + top_margin;
    int avail_h = work_bounds.bottom - start_y;
    int rows_per_col = avail_h / cell_h;
    if (rows_per_col < 1) rows_per_col = 1;

    int moved_count = 0;
    for (int k = 0; k < list_n; k++) {
        int col = k / rows_per_col;
        int row = k % rows_per_col;
        int nx = start_x - col * cell_w;
        if (nx < work_bounds.left) nx = work_bounds.left;
        int ny = start_y + row * cell_h;
        int idx = list[k].index;
        out_new_pos[idx].x = nx;
        out_new_pos[idx].y = ny;
        if (nx != items[idx].x || ny != items[idx].y) {
            out_moved[idx] = TRUE;
            moved_count++;
        }
    }
    return moved_count;
}

static BOOL slot_free_occupied(const AsDesktopIconPos *pos, const BOOL *occupied, int count,
    int x, int y, int cell_w, int cell_h)
{
    for (int i = 0; i < count; i++) {
        if (!occupied[i]) continue;
        if (collides_point(pos[i].x, pos[i].y, x, y, cell_w, cell_h)) return FALSE;
    }
    return TRUE;
}

int as_desktop_icons_plan_place_new_right(const AsDesktopIconPos *items, int count,
    const BOOL *is_new, RECT work_bounds, int cell_w, int cell_h,
    int top_margin, int right_margin,
    AsDesktopIconPos *out_new_pos, BOOL *out_moved)
{
    if (!items || !is_new || count <= 0 || !out_new_pos || !out_moved) return 0;
    if (count > AS_MAX_DESKTOP_ICONS) count = AS_MAX_DESKTOP_ICONS;
    if (cell_w < 32) cell_w = 75;
    if (cell_h < 32) cell_h = 100;
    if (top_margin < 0) top_margin = 0;
    if (right_margin < 0) right_margin = 0;

    BOOL occupied[AS_MAX_DESKTOP_ICONS];
    for (int i = 0; i < count; i++) {
        out_new_pos[i] = items[i];
        out_moved[i] = FALSE;
        occupied[i] = !is_new[i];
    }

    int start_x = work_bounds.right - right_margin - cell_w;
    if (start_x < work_bounds.left) start_x = work_bounds.left;
    int start_y = work_bounds.top + top_margin;
    int avail_h = work_bounds.bottom - start_y;
    int rows_per_col = avail_h / cell_h;
    if (rows_per_col < 1) rows_per_col = 1;
    int cols = (start_x - work_bounds.left) / cell_w + 1;
    if (cols < 1) cols = 1;

    int moved_count = 0;
    for (int i = 0; i < count; i++) {
        if (!is_new[i]) continue;
        BOOL placed = FALSE;
        for (int c = 0; c < cols && !placed; c++) {
            int gx = start_x - c * cell_w;
            if (gx < work_bounds.left) gx = work_bounds.left;
            for (int r = 0; r < rows_per_col; r++) {
                int gy = start_y + r * cell_h;
                if (!slot_free_occupied(out_new_pos, occupied, count, gx, gy, cell_w, cell_h)) continue;
                out_new_pos[i].x = gx;
                out_new_pos[i].y = gy;
                occupied[i] = TRUE;
                if (gx != items[i].x || gy != items[i].y) {
                    out_moved[i] = TRUE;
                    moved_count++;
                }
                placed = TRUE;
                break;
            }
        }
        if (!placed) occupied[i] = TRUE;
    }
    return moved_count;
}

int as_desktop_icons_plan_restore(const AsDesktopIconPos *current, int cur_count,
    const AsDesktopIconShift *records, int rec_count, int tol_x, int tol_y, BOOL force,
    AsDesktopIconPos *out_new_pos, BOOL *out_moved)
{
    if (!current || cur_count <= 0 || !out_new_pos || !out_moved) return 0;
    if (cur_count > AS_MAX_DESKTOP_ICONS) cur_count = AS_MAX_DESKTOP_ICONS;
    if (tol_x < 0) tol_x = 0;
    if (tol_y < 0) tol_y = 0;

    for (int i = 0; i < cur_count; i++) {
        out_new_pos[i] = current[i];
        out_moved[i] = FALSE;
    }
    if (!records || rec_count <= 0) return 0;

    int restored = 0;
    for (int r = 0; r < rec_count; r++) {
        if (!records[r].id[0]) continue;
        for (int i = 0; i < cur_count; i++) {
            if (_wcsicmp(current[i].id, records[r].id) != 0) continue;
            if (!force) {
                int dx = current[i].x - records[r].moved_x;
                int dy = current[i].y - records[r].moved_y;
                if (dx < 0) dx = -dx;
                if (dy < 0) dy = -dy;
                if (dx > tol_x || dy > tol_y) break;
            }
            if (current[i].x != records[r].orig_x || current[i].y != records[r].orig_y) {
                out_new_pos[i].x = records[r].orig_x;
                out_new_pos[i].y = records[r].orig_y;
                out_moved[i] = TRUE;
                restored++;
            }
            break;
        }
    }
    return restored;
}

/* --- Minimal JSON codec for shift records --- */

typedef struct {
    char *buf;
    size_t cap;
    size_t len;
} JsonOut;

static void jo_ch(JsonOut *o, char ch)
{
    if (o->buf && o->len + 1 < o->cap) o->buf[o->len] = ch;
    o->len++;
}

static void jo_str(JsonOut *o, const char *s)
{
    while (*s) jo_ch(o, *s++);
}

static void jo_int(JsonOut *o, int v)
{
    char tmp[32];
    snprintf(tmp, sizeof(tmp), "%d", v);
    jo_str(o, tmp);
}

static void jo_escaped_wide(JsonOut *o, const wchar_t *ws)
{
    char utf8[1024] = {0};
    if (ws && ws[0]) {
        WideCharToMultiByte(CP_UTF8, 0, ws, -1, utf8, (int)sizeof(utf8), NULL, NULL);
        utf8[sizeof(utf8) - 1] = 0;
    }
    jo_ch(o, '"');
    for (const unsigned char *p = (const unsigned char *)utf8; *p; p++) {
        if (*p == '"' || *p == '\\') {
            jo_ch(o, '\\');
            jo_ch(o, (char)*p);
        } else if (*p == '\n') {
            jo_str(o, "\\n");
        } else if (*p == '\r') {
            jo_str(o, "\\r");
        } else if (*p == '\t') {
            jo_str(o, "\\t");
        } else if (*p < 0x20) {
            char esc[8];
            snprintf(esc, sizeof(esc), "\\u%04x", (unsigned)*p);
            jo_str(o, esc);
        } else {
            jo_ch(o, (char)*p);
        }
    }
    jo_ch(o, '"');
}

size_t as_desktop_icons_serialize_shifts(const AsDesktopIconShift *records, int count,
    char *out_utf8, size_t out_cap)
{
    JsonOut o = { out_utf8, out_cap, 0 };
    if (count < 0) count = 0;
    jo_str(&o, "{\r\n  \"version\": 1,\r\n  \"items\": [\r\n");
    for (int i = 0; i < count; i++) {
        jo_str(&o, "    {\"id\":");
        jo_escaped_wide(&o, records[i].id);
        jo_str(&o, ",\"ox\":"); jo_int(&o, records[i].orig_x);
        jo_str(&o, ",\"oy\":"); jo_int(&o, records[i].orig_y);
        jo_str(&o, ",\"mx\":"); jo_int(&o, records[i].moved_x);
        jo_str(&o, ",\"my\":"); jo_int(&o, records[i].moved_y);
        jo_str(&o, i + 1 < count ? "},\r\n" : "}\r\n");
    }
    jo_str(&o, "  ]\r\n}\r\n");
    if (out_utf8 && out_cap > 0) {
        size_t term = o.len < out_cap ? o.len : out_cap - 1;
        out_utf8[term] = 0;
    }
    return o.len;
}

typedef struct {
    const char *s;
    size_t len;
    size_t pos;
} JsonIn;

static void ji_ws(JsonIn *in)
{
    while (in->pos < in->len && isspace((unsigned char)in->s[in->pos])) in->pos++;
}

static BOOL ji_expect(JsonIn *in, char ch)
{
    ji_ws(in);
    if (in->pos < in->len && in->s[in->pos] == ch) {
        in->pos++;
        return TRUE;
    }
    return FALSE;
}

static BOOL ji_parse_string(JsonIn *in, char *out, size_t cap)
{
    ji_ws(in);
    if (in->pos >= in->len || in->s[in->pos] != '"') return FALSE;
    in->pos++;
    size_t n = 0;
    while (in->pos < in->len) {
        char ch = in->s[in->pos++];
        if (ch == '"') {
            if (out && cap > 0) out[n < cap ? n : cap - 1] = 0;
            return TRUE;
        }
        if (ch == '\\' && in->pos < in->len) {
            char esc = in->s[in->pos++];
            switch (esc) {
            case '"': ch = '"'; break;
            case '\\': ch = '\\'; break;
            case '/': ch = '/'; break;
            case 'n': ch = '\n'; break;
            case 'r': ch = '\r'; break;
            case 't': ch = '\t'; break;
            case 'u':
                if (in->pos + 4 <= in->len) {
                    in->pos += 4;
                    ch = ' ';
                }
                break;
            default: ch = esc; break;
            }
        }
        if (out && n + 1 < cap) out[n++] = ch;
    }
    return FALSE;
}

static BOOL ji_parse_int(JsonIn *in, int *out)
{
    ji_ws(in);
    if (in->pos >= in->len) return FALSE;
    int sign = 1;
    if (in->s[in->pos] == '-') {
        sign = -1;
        in->pos++;
    }
    if (in->pos >= in->len || !isdigit((unsigned char)in->s[in->pos])) return FALSE;
    long val = 0;
    while (in->pos < in->len && isdigit((unsigned char)in->s[in->pos])) {
        val = val * 10 + (in->s[in->pos++] - '0');
    }
    *out = (int)(val * sign);
    return TRUE;
}

static void ji_skip_value(JsonIn *in)
{
    ji_ws(in);
    if (in->pos >= in->len) return;
    char ch = in->s[in->pos];
    if (ch == '"') {
        ji_parse_string(in, NULL, 0);
    } else if (ch == '{' || ch == '[') {
        char close = (ch == '{') ? '}' : ']';
        int depth = 1;
        in->pos++;
        while (in->pos < in->len && depth > 0) {
            char c = in->s[in->pos];
            if (c == '"') {
                ji_parse_string(in, NULL, 0);
            } else {
                if (c == ch) depth++;
                else if (c == close) depth--;
                in->pos++;
            }
        }
    } else {
        while (in->pos < in->len && in->s[in->pos] != ',' &&
               in->s[in->pos] != '}' && in->s[in->pos] != ']') {
            in->pos++;
        }
    }
}

int as_desktop_icons_parse_shifts(const char *json_utf8, size_t len,
    AsDesktopIconShift *out_records, int max_records)
{
    if (!json_utf8 || !len || !out_records || max_records <= 0) return 0;
    JsonIn in = { json_utf8, len, 0 };
    if (!ji_expect(&in, '{')) return 0;

    int count = 0;
    while (in.pos < in.len) {
        ji_ws(&in);
        if (ji_expect(&in, '}')) break;
        char key[32] = {0};
        if (!ji_parse_string(&in, key, sizeof(key)) || !ji_expect(&in, ':')) break;
        if (strcmp(key, "items") == 0 && ji_expect(&in, '[')) {
            while (in.pos < in.len) {
                ji_ws(&in);
                if (ji_expect(&in, ']')) break;
                if (!ji_expect(&in, '{')) break;
                AsDesktopIconShift rec;
                memset(&rec, 0, sizeof(rec));
                while (in.pos < in.len) {
                    ji_ws(&in);
                    if (ji_expect(&in, '}')) break;
                    char fkey[16] = {0};
                    if (!ji_parse_string(&in, fkey, sizeof(fkey)) || !ji_expect(&in, ':')) break;
                    if (strcmp(fkey, "id") == 0) {
                        char id_utf8[1024] = {0};
                        if (ji_parse_string(&in, id_utf8, sizeof(id_utf8))) {
                            MultiByteToWideChar(CP_UTF8, 0, id_utf8, -1, rec.id, ARRAYSIZE(rec.id));
                            rec.id[ARRAYSIZE(rec.id) - 1] = 0;
                        }
                    } else if (strcmp(fkey, "ox") == 0) {
                        ji_parse_int(&in, &rec.orig_x);
                    } else if (strcmp(fkey, "oy") == 0) {
                        ji_parse_int(&in, &rec.orig_y);
                    } else if (strcmp(fkey, "mx") == 0) {
                        ji_parse_int(&in, &rec.moved_x);
                    } else if (strcmp(fkey, "my") == 0) {
                        ji_parse_int(&in, &rec.moved_y);
                    } else {
                        ji_skip_value(&in);
                    }
                    ji_expect(&in, ',');
                }
                if (rec.id[0] && count < max_records) {
                    out_records[count++] = rec;
                }
                ji_expect(&in, ',');
            }
        } else {
            ji_skip_value(&in);
        }
        ji_expect(&in, ',');
    }
    return count;
}
