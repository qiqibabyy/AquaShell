#include "attention.h"
#include "../core/log.h"
#include <stdio.h>
#include <string.h>
#include <wchar.h>

enum {
    k_blink_window_ms = 2500,
    k_dynamic_window_ms = 10000,
    k_steady_min_ms = 3000,
    k_blink_quiet_ms = 1500,
    k_blink_giveup_ms = 5000,
    k_dynamic_distinct = 4
};

/* ---------------------------------------------------------------------- */
/* Pure helpers                                                            */

static const wchar_t *basename_of(const wchar_t *path)
{
    if (!path) return L"";
    const wchar_t *b = path;
    for (const wchar_t *p = path; *p; p++) {
        if (*p == L'\\' || *p == L'/') b = p + 1;
    }
    return b;
}

void as_attention_make_app_key(const AsAppIdentity *id, wchar_t *out, size_t cap)
{
    if (!out || cap == 0) return;
    out[0] = 0;
    if (!id) return;
    if (id->aumid[0]) {
        swprintf(out, cap, L"aumid:%ls", id->aumid);
    } else if (id->exe_path[0]) {
        swprintf(out, cap, L"exe:%ls", id->exe_path);
    } else if (id->pid) {
        swprintf(out, cap, L"pid:%lu", (unsigned long)id->pid);
    }
    out[cap - 1] = 0;
    _wcslwr(out);
}

BOOL as_attention_app_root(const wchar_t *exe_path, wchar_t *out, size_t cap)
{
    if (!out || cap == 0) return FALSE;
    out[0] = 0;
    if (!exe_path || !exe_path[0]) return FALSE;

    wchar_t low[AS_ATT_PATH_CAP];
    lstrcpynW(low, exe_path, ARRAYSIZE(low));
    for (wchar_t *p = low; *p; p++) if (*p == L'/') *p = L'\\';
    _wcslwr(low);

    /* Segment start offsets; the last segment is the file name */
    int seg_start[64];
    int seg_count = 0;
    int i = 0;
    while (low[i] && seg_count < (int)ARRAYSIZE(seg_start)) {
        while (low[i] == L'\\') i++;
        if (!low[i]) break;
        seg_start[seg_count++] = i;
        while (low[i] && low[i] != L'\\') i++;
    }
    if (seg_count < 3) return FALSE;
    int dir_count = seg_count - 1;

#define SEG_IS(idx, lit) (wcsncmp(low + seg_start[idx], lit, wcslen(lit)) == 0 && \
    (low[seg_start[idx] + wcslen(lit)] == L'\\' || low[seg_start[idx] + wcslen(lit)] == 0))

    int anchor = -1;
    for (int s = 0; s < dir_count; s++) {
        if (SEG_IS(s, L"program files") || SEG_IS(s, L"program files (x86)")) { anchor = s; break; }
        if (s > 0 && SEG_IS(s - 1, L"appdata") && (SEG_IS(s, L"local") || SEG_IS(s, L"roaming"))) { anchor = s; break; }
    }
    int last_dir;
    if (anchor >= 0) {
        int below = dir_count - 1 - anchor;
        if (below <= 0) return FALSE;
        last_dir = anchor + (below >= 2 ? 2 : 1);
    } else {
        /* System folders hold unrelated programs side by side */
        if (SEG_IS(1, L"windows")) return FALSE;
        last_dir = dir_count - 1;
    }
#undef SEG_IS

    int end = seg_start[last_dir];
    while (low[end] && low[end] != L'\\') end++;
    if ((size_t)end + 1 > cap) return FALSE;
    wmemcpy(out, low, (size_t)end);
    out[end] = 0;
    return TRUE;
}

static wchar_t g_alias_from[AS_ATT_MAX_ALIASES][64];
static wchar_t g_alias_to[AS_ATT_MAX_ALIASES][64];
static int g_alias_count;
static wchar_t g_ignore_keys[AS_ATT_MAX_IGNORE][160];
static int g_ignore_count;
static UINT g_source_mask = AS_ATT_SRC_ALL;

static const wchar_t *canonical_exe(const wchar_t *path)
{
    const wchar_t *b = basename_of(path);
    for (int i = 0; i < g_alias_count; i++) {
        if (_wcsicmp(b, g_alias_from[i]) == 0) return g_alias_to[i];
    }
    return b;
}

static BOOL alias_match(const AsAppIdentity *a, const AsAppIdentity *b)
{
    if (g_alias_count == 0) return FALSE;
    const wchar_t *ba = basename_of(a->exe_path);
    const wchar_t *bb = basename_of(b->exe_path);
    const wchar_t *ca = canonical_exe(a->exe_path);
    const wchar_t *cb = canonical_exe(b->exe_path);
    if (ca == ba && cb == bb) return FALSE; /* neither side aliased */
    return _wcsicmp(ca, cb) == 0;
}

static BOOL match_common(const AsAppIdentity *a, const AsAppIdentity *b, BOOL loose)
{
    if (!a || !b) return FALSE;
    if (a->aumid[0] && b->aumid[0]) return _wcsicmp(a->aumid, b->aumid) == 0;
    if (a->exe_path[0] && b->exe_path[0]) {
        if (_wcsicmp(a->exe_path, b->exe_path) == 0) return TRUE;
        if (alias_match(a, b)) return TRUE;
        if (loose) {
            wchar_t ra[AS_ATT_PATH_CAP], rb[AS_ATT_PATH_CAP];
            if (as_attention_app_root(a->exe_path, ra, ARRAYSIZE(ra)) &&
                as_attention_app_root(b->exe_path, rb, ARRAYSIZE(rb))) {
                /* Same root, or one nested in the other ("discord" vs "discord\app-1.0.9") */
                size_t la = wcslen(ra), lb = wcslen(rb);
                const wchar_t *shorter = la <= lb ? ra : rb;
                const wchar_t *longer = la <= lb ? rb : ra;
                size_t ls = la <= lb ? la : lb;
                BOOL anchored = wcsstr(shorter, L"\\program files") || wcsstr(shorter, L"\\appdata\\");
                if (wcsncmp(shorter, longer, ls) == 0 &&
                    (longer[ls] == 0 || (anchored && longer[ls] == L'\\'))) {
                    return TRUE;
                }
            }
        }
    }
    return a->pid != 0 && a->pid == b->pid;
}

BOOL as_attention_match(const AsAppIdentity *a, const AsAppIdentity *b)
{
    return match_common(a, b, TRUE);
}

BOOL as_attention_match_strict(const AsAppIdentity *a, const AsAppIdentity *b)
{
    return match_common(a, b, FALSE);
}

static BOOL is_digit_w(wchar_t c) { return c >= L'0' && c <= L'9'; }

static wchar_t closing_for(wchar_t open)
{
    if (open == L'(') return L')';
    if (open == 0xFF08) return 0xFF09; /* （ ） */
    if (open == L'[') return L']';
    return 0;
}

static wchar_t opening_for(wchar_t close)
{
    if (close == L')') return L'(';
    if (close == 0xFF09) return 0xFF08;
    if (close == L']') return L'[';
    return 0;
}

static int digits_value(const wchar_t *s, int len)
{
    if (len <= 0 || len > 5) return -1;
    int v = 0;
    for (int i = 0; i < len; i++) {
        if (!is_digit_w(s[i])) return -1;
        v = v * 10 + (s[i] - L'0');
    }
    if (v <= 0) return -1;
    if (len == 4 && v >= 1900 && v <= 2099) return -1; /* "(2026)" is a year, not unread */
    return v;
}

int as_attention_parse_title_count(const wchar_t *title)
{
    if (!title) return -1;
    const wchar_t *s = title;
    while (*s == L' ' || *s == L'\t') s++;
    int len = (int)wcslen(s);
    while (len > 0 && (s[len - 1] == L' ' || s[len - 1] == L'\t')) len--;
    if (len < 3) return -1;

    wchar_t close = closing_for(s[0]);
    if (close) {
        int n = 1;
        while (n < len && is_digit_w(s[n])) n++;
        if (n < len && s[n] == close) {
            int v = digits_value(s + 1, n - 1);
            if (v > 0) return v;
        }
    }
    wchar_t open = opening_for(s[len - 1]);
    if (open) {
        int e = len - 1;
        int b = e;
        while (b > 0 && is_digit_w(s[b - 1])) b--;
        if (b > 0 && s[b - 1] == open) {
            int v = digits_value(s + b, e - b);
            if (v > 0) return v;
        }
    }
    return -1;
}

int as_attention_parse_desc_count(const wchar_t *desc)
{
    if (!desc) return -1;
    for (const wchar_t *p = desc; *p; p++) {
        if (!is_digit_w(*p)) continue;
        long v = 0;
        int n = 0;
        while (is_digit_w(p[n]) && n < 7) {
            v = v * 10 + (p[n] - L'0');
            n++;
        }
        return (int)v;
    }
    return -1;
}

/* ---------------------------------------------------------------------- */
/* Tray blink detector                                                     */

void as_tray_blink_reset(AsTrayBlink *b)
{
    if (b) memset(b, 0, sizeof(*b));
}

static void blink_prune(AsTrayBlink *b, ULONGLONG now)
{
    int keep = 0;
    for (int i = 0; i < b->hist_count; i++) {
        if (now - b->hist[i].at <= k_dynamic_window_ms) {
            if (keep != i) b->hist[keep] = b->hist[i];
            keep++;
        }
    }
    b->hist_count = keep;
}

typedef struct {
    int changes;
    int frames;
    int distinct;
    BOOL any_blank;
} BlinkWindowStats;

static void blink_window_stats(const AsTrayBlink *b, ULONGLONG now, ULONGLONG window_ms, BlinkWindowStats *st)
{
    memset(st, 0, sizeof(*st));
    UINT32 seen[AS_ATT_BLINK_HISTORY + 1];
    int seen_n = 0;
    int first = -1;
    for (int i = 0; i < b->hist_count; i++) {
        if (now - b->hist[i].at <= window_ms) { first = i; break; }
    }
    if (first < 0) return;
    for (int i = first - 1; i < b->hist_count; i++) {
        UINT32 h;
        BOOL blank = FALSE;
        if (i < first) {
            h = b->hist[first].from_hash;
        } else {
            h = b->hist[i].hash;
            blank = b->hist[i].blank;
            st->changes++;
        }
        if (blank) st->any_blank = TRUE;
        st->frames++;
        BOOL dup = FALSE;
        for (int k = 0; k < seen_n; k++) if (seen[k] == h) { dup = TRUE; break; }
        if (!dup && seen_n < (int)ARRAYSIZE(seen)) seen[seen_n++] = h;
    }
    st->distinct = seen_n;
}

static void blink_pick_steady_fallback(AsTrayBlink *b)
{
    int best_count = 0;
    UINT32 best = 0;
    for (int i = 0; i < b->hist_count; i++) {
        if (b->hist[i].blank) continue;
        int c = 0;
        for (int k = 0; k < b->hist_count; k++) {
            if (!b->hist[k].blank && b->hist[k].hash == b->hist[i].hash) c++;
        }
        if (c > best_count) { best_count = c; best = b->hist[i].hash; }
    }
    if (best_count > 0) {
        b->steady_hash = best;
        b->has_steady = TRUE;
    }
}

static BOOL blink_evaluate(AsTrayBlink *b, ULONGLONG now)
{
    BOOL was = b->active;
    BlinkWindowStats w10, w2;
    blink_window_stats(b, now, k_dynamic_window_ms, &w10);
    blink_window_stats(b, now, k_blink_window_ms, &w2);

    if (w10.distinct > k_dynamic_distinct && !w10.any_blank) b->dynamic = TRUE;

    if (b->dynamic) {
        b->active = FALSE;
    } else if (!b->active) {
        /* A blank frame makes the intent obvious; without one require faster
           alternation than once a second so slow status icons do not count. */
        int need = w2.any_blank ? 3 : 4;
        BOOL repeated = w2.frames > w2.distinct;
        if (w2.changes >= need && repeated && w2.distinct >= 2) {
            b->active = TRUE;
            if (!b->has_steady) blink_pick_steady_fallback(b);
        }
    }
    return was != b->active;
}

BOOL as_tray_blink_feed(AsTrayBlink *b, UINT32 hash, BOOL blank, ULONGLONG now)
{
    if (!b) return FALSE;
    if (!b->has_cur) {
        b->has_cur = TRUE;
        b->cur_hash = hash;
        b->cur_blank = blank;
        b->cur_since = now;
        if (!blank) { b->steady_hash = hash; b->has_steady = TRUE; }
        return FALSE;
    }
    if (hash == b->cur_hash && blank == b->cur_blank) return FALSE;

    if (!b->active && !b->cur_blank && now - b->cur_since >= k_steady_min_ms) {
        b->steady_hash = b->cur_hash;
        b->has_steady = TRUE;
    }
    blink_prune(b, now);
    if (b->hist_count >= AS_ATT_BLINK_HISTORY) {
        memmove(&b->hist[0], &b->hist[1], (size_t)(AS_ATT_BLINK_HISTORY - 1) * sizeof(b->hist[0]));
        b->hist_count = AS_ATT_BLINK_HISTORY - 1;
    }
    AsTrayBlinkChange *c = &b->hist[b->hist_count++];
    c->from_hash = b->cur_hash;
    c->hash = hash;
    c->blank = blank;
    c->at = now;

    b->cur_hash = hash;
    b->cur_blank = blank;
    b->cur_since = now;
    b->last_change = now;
    return blink_evaluate(b, now);
}

BOOL as_tray_blink_tick(AsTrayBlink *b, ULONGLONG now)
{
    if (!b) return FALSE;
    BOOL was = b->active;
    if (b->active && b->has_cur) {
        ULONGLONG quiet = now - b->last_change;
        BOOL on_steady = !b->has_steady || b->cur_hash == b->steady_hash;
        if ((quiet >= k_blink_quiet_ms && on_steady && !b->cur_blank) || quiet >= k_blink_giveup_ms) {
            b->active = FALSE;
            if (!b->cur_blank) { b->steady_hash = b->cur_hash; b->has_steady = TRUE; }
        }
    }
    if (b->dynamic && b->has_cur && now - b->last_change >= k_dynamic_window_ms) b->dynamic = FALSE;
    blink_prune(b, now);
    return was != b->active;
}

BOOL as_tray_blink_busy(const AsTrayBlink *b, ULONGLONG now)
{
    if (!b) return FALSE;
    if (b->active) return TRUE;
    if (b->dynamic) return TRUE;
    for (int i = 0; i < b->hist_count; i++) {
        if (now - b->hist[i].at <= k_dynamic_window_ms) return TRUE;
    }
    return FALSE;
}

/* ---------------------------------------------------------------------- */
/* Service                                                                 */

typedef struct {
    BOOL used;
    UINT source;
    DWORD serial;          /* tray records */
    HWND hwnd;             /* window records */
    AsAppIdentity id;
    wchar_t tray_key[160];
    BOOL active;
    int count;             /* -1 = dot */
    BOOL seen;             /* tray: acknowledged by activation until blinking stops */
    ULONGLONG since;
    AsTrayBlink blink;
} AttRecord;

static AttRecord g_rec[AS_ATT_MAX_RECORDS];
static UINT g_generation;

static const char *source_name(UINT s)
{
    switch (s) {
    case AS_ATT_SRC_TRAY: return "tray";
    case AS_ATT_SRC_FLASH: return "flash";
    case AS_ATT_SRC_OVERLAY: return "overlay";
    case AS_ATT_SRC_TITLE: return "title";
    default: return "?";
    }
}

static void log_record(const char *what, const AttRecord *r)
{
    char exe8[96];
    exe8[0] = 0;
    WideCharToMultiByte(CP_UTF8, 0, basename_of(r->id.exe_path), -1, exe8, (int)sizeof(exe8), NULL, NULL);
    exe8[sizeof(exe8) - 1] = 0;
    as_log_info("attention: %s src=%s exe=%s aumid=%d count=%d", what, source_name(r->source),
        exe8[0] ? exe8 : "-", r->id.aumid[0] ? 1 : 0, r->count);
}

static BOOL rec_visible(const AttRecord *r)
{
    if (!r->used || !r->active) return FALSE;
    if (r->source == AS_ATT_SRC_TRAY && r->seen) return FALSE;
    return TRUE;
}

static BOOL rec_counts(const AttRecord *r)
{
    if (!rec_visible(r)) return FALSE;
    if ((g_source_mask & r->source) == 0) return FALSE;
    if (r->source == AS_ATT_SRC_TRAY) {
        for (int i = 0; i < g_ignore_count; i++) {
            if (_wcsicmp(r->tray_key, g_ignore_keys[i]) == 0) return FALSE;
        }
    }
    return TRUE;
}

static void bump(void)
{
    g_generation++;
    if (g_generation == 0) g_generation = 1;
}

static AttRecord *find_tray(DWORD serial)
{
    for (int i = 0; i < AS_ATT_MAX_RECORDS; i++) {
        if (g_rec[i].used && g_rec[i].source == AS_ATT_SRC_TRAY && g_rec[i].serial == serial) return &g_rec[i];
    }
    return NULL;
}

static AttRecord *find_window(UINT source, HWND hwnd)
{
    for (int i = 0; i < AS_ATT_MAX_RECORDS; i++) {
        if (g_rec[i].used && g_rec[i].source == source && g_rec[i].hwnd == hwnd) return &g_rec[i];
    }
    return NULL;
}

static AttRecord *alloc_record(void)
{
    for (int i = 0; i < AS_ATT_MAX_RECORDS; i++) {
        if (!g_rec[i].used) {
            memset(&g_rec[i], 0, sizeof(g_rec[i]));
            g_rec[i].used = TRUE;
            g_rec[i].count = -1;
            return &g_rec[i];
        }
    }
    /* Table full: recycle an inactive window record first */
    for (int i = 0; i < AS_ATT_MAX_RECORDS; i++) {
        if (g_rec[i].source != AS_ATT_SRC_TRAY && !g_rec[i].active) {
            memset(&g_rec[i], 0, sizeof(g_rec[i]));
            g_rec[i].used = TRUE;
            g_rec[i].count = -1;
            return &g_rec[i];
        }
    }
    return NULL;
}

static void set_identity(AttRecord *r, const AsAppIdentity *id)
{
    if (id) r->id = *id;
    else memset(&r->id, 0, sizeof(r->id));
}

void as_attention_reset(void)
{
    memset(g_rec, 0, sizeof(g_rec));
    bump();
}

void as_attention_configure(UINT source_mask,
    const wchar_t (*alias_from)[64], const wchar_t (*alias_to)[64], int alias_count,
    const wchar_t (*ignore_keys)[160], int ignore_count)
{
    UINT mask = source_mask & AS_ATT_SRC_ALL;
    int na = (alias_from && alias_to && alias_count > 0) ? alias_count : 0;
    if (na > AS_ATT_MAX_ALIASES) na = AS_ATT_MAX_ALIASES;
    int ni = (ignore_keys && ignore_count > 0) ? ignore_count : 0;
    if (ni > AS_ATT_MAX_IGNORE) ni = AS_ATT_MAX_IGNORE;

    BOOL changed = mask != g_source_mask || na != g_alias_count || ni != g_ignore_count;
    for (int i = 0; i < na && !changed; i++) {
        if (wcscmp(g_alias_from[i], alias_from[i]) != 0 || wcscmp(g_alias_to[i], alias_to[i]) != 0) changed = TRUE;
    }
    for (int i = 0; i < ni && !changed; i++) {
        if (wcscmp(g_ignore_keys[i], ignore_keys[i]) != 0) changed = TRUE;
    }
    if (!changed) return;

    g_source_mask = mask;
    g_alias_count = na;
    for (int i = 0; i < na; i++) {
        lstrcpynW(g_alias_from[i], alias_from[i], 64);
        lstrcpynW(g_alias_to[i], alias_to[i], 64);
    }
    g_ignore_count = ni;
    for (int i = 0; i < ni; i++) lstrcpynW(g_ignore_keys[i], ignore_keys[i], 160);
    bump();
}

BOOL as_attention_on_tray_icon(DWORD serial, const wchar_t *tray_key, const AsAppIdentity *id,
    UINT32 icon_hash, BOOL blank, ULONGLONG now)
{
    if (!serial) return FALSE;
    AttRecord *r = find_tray(serial);
    if (!r) {
        r = alloc_record();
        if (!r) return FALSE;
        r->source = AS_ATT_SRC_TRAY;
        r->serial = serial;
        set_identity(r, id);
        if (tray_key) lstrcpynW(r->tray_key, tray_key, ARRAYSIZE(r->tray_key));
    }
    BOOL was_visible = rec_visible(r);
    if (as_tray_blink_feed(&r->blink, icon_hash, blank, now)) {
        r->active = r->blink.active;
        if (r->active) r->since = now;
        else r->seen = FALSE;
    }
    BOOL changed = was_visible != rec_visible(r);
    if (changed) {
        log_record(rec_visible(r) ? "on" : "off", r);
        bump();
    }
    return changed;
}

BOOL as_attention_on_tray_removed(DWORD serial)
{
    AttRecord *r = find_tray(serial);
    if (!r) return FALSE;
    BOOL was_visible = rec_visible(r);
    if (was_visible) log_record("off(removed)", r);
    memset(r, 0, sizeof(*r));
    if (was_visible) bump();
    return was_visible;
}

static BOOL window_record_set(UINT source, HWND hwnd, const AsAppIdentity *id, BOOL active, int count, ULONGLONG now)
{
    AttRecord *r = find_window(source, hwnd);
    if (!active) {
        if (!r) return FALSE;
        BOOL was = r->active;
        if (was) log_record("off", r);
        memset(r, 0, sizeof(*r));
        if (was) bump();
        return was;
    }
    if (!r) {
        r = alloc_record();
        if (!r) return FALSE;
        r->source = source;
        r->hwnd = hwnd;
    }
    if (id) set_identity(r, id);
    BOOL changed = !r->active || r->count != count;
    if (!r->active) r->since = now;
    r->active = TRUE;
    r->count = count;
    if (changed) {
        log_record("on", r);
        bump();
    }
    return changed;
}

BOOL as_attention_on_flash(HWND hwnd, const AsAppIdentity *id, ULONGLONG now)
{
    if (!hwnd) return FALSE;
    return window_record_set(AS_ATT_SRC_FLASH, hwnd, id, TRUE, -1, now);
}

BOOL as_attention_on_foreground(const AsAppIdentity *id, ULONGLONG now)
{
    (void)now;
    if (!id || (!id->aumid[0] && !id->exe_path[0] && !id->pid)) return FALSE;
    BOOL changed = FALSE;
    for (int i = 0; i < AS_ATT_MAX_RECORDS; i++) {
        AttRecord *r = &g_rec[i];
        if (!r->used || !r->active) continue;
        if (r->source == AS_ATT_SRC_FLASH && as_attention_match_strict(&r->id, id)) {
            log_record("off(activated)", r);
            memset(r, 0, sizeof(*r));
            changed = TRUE;
        } else if (r->source == AS_ATT_SRC_TRAY && !r->seen && as_attention_match(&r->id, id)) {
            r->seen = TRUE;
            log_record("seen(activated)", r);
            changed = TRUE;
        }
    }
    if (changed) bump();
    return changed;
}

BOOL as_attention_on_overlay(HWND hwnd, const AsAppIdentity *id, BOOL icon_present, ULONGLONG now)
{
    if (!hwnd) return FALSE;
    if (!icon_present) return window_record_set(AS_ATT_SRC_OVERLAY, hwnd, id, FALSE, -1, now);
    AttRecord *r = find_window(AS_ATT_SRC_OVERLAY, hwnd);
    int count = r ? r->count : -1;
    return window_record_set(AS_ATT_SRC_OVERLAY, hwnd, id, TRUE, count, now);
}

BOOL as_attention_on_overlay_desc(HWND hwnd, const AsAppIdentity *id, const wchar_t *desc, ULONGLONG now)
{
    if (!hwnd) return FALSE;
    int n = as_attention_parse_desc_count(desc);
    int count = n > 0 ? n : -1;
    AttRecord *r = find_window(AS_ATT_SRC_OVERLAY, hwnd);
    if (r && r->active) return window_record_set(AS_ATT_SRC_OVERLAY, hwnd, id, TRUE, count, now);
    /* Description may arrive before the icon: remember the number without showing anything */
    if (!r) {
        r = alloc_record();
        if (!r) return FALSE;
        r->source = AS_ATT_SRC_OVERLAY;
        r->hwnd = hwnd;
    }
    if (id) set_identity(r, id);
    r->count = count;
    return FALSE;
}

BOOL as_attention_on_title(HWND hwnd, const AsAppIdentity *id, const wchar_t *title, ULONGLONG now)
{
    if (!hwnd) return FALSE;
    int n = as_attention_parse_title_count(title);
    return window_record_set(AS_ATT_SRC_TITLE, hwnd, id, n > 0, n > 0 ? n : -1, now);
}

BOOL as_attention_on_window_destroyed(HWND hwnd)
{
    if (!hwnd) return FALSE;
    BOOL changed = FALSE;
    for (int i = 0; i < AS_ATT_MAX_RECORDS; i++) {
        AttRecord *r = &g_rec[i];
        if (!r->used || r->source == AS_ATT_SRC_TRAY || r->hwnd != hwnd) continue;
        if (r->active) {
            log_record("off(destroyed)", r);
            changed = TRUE;
        }
        memset(r, 0, sizeof(*r));
    }
    if (changed) bump();
    return changed;
}

BOOL as_attention_tick(ULONGLONG now)
{
    BOOL changed = FALSE;
    BOOL tray_frame_changed = FALSE;
    for (int i = 0; i < AS_ATT_MAX_RECORDS; i++) {
        AttRecord *r = &g_rec[i];
        if (!r->used) continue;
        if (r->source == AS_ATT_SRC_TRAY) {
            BOOL was_visible = rec_visible(r);
            if (as_tray_blink_tick(&r->blink, now)) {
                r->active = r->blink.active;
                if (!r->active) r->seen = FALSE;
                else r->since = now;
                /* Tray rendering depends on the raw blink even after acknowledgement. */
                tray_frame_changed = TRUE;
            }
            if (was_visible != rec_visible(r)) {
                log_record(rec_visible(r) ? "on" : "off(stopped)", r);
                changed = TRUE;
            }
        } else if (r->hwnd && !IsWindow(r->hwnd)) {
            if (r->active) {
                log_record("off(destroyed)", r);
                changed = TRUE;
            }
            memset(r, 0, sizeof(*r));
        }
    }
    if (changed || tray_frame_changed) bump();
    return changed;
}

BOOL as_attention_needs_tick(ULONGLONG now)
{
    for (int i = 0; i < AS_ATT_MAX_RECORDS; i++) {
        const AttRecord *r = &g_rec[i];
        if (!r->used) continue;
        if (r->source == AS_ATT_SRC_TRAY) {
            if (as_tray_blink_busy(&r->blink, now)) return TRUE;
        } else if (r->active) {
            return TRUE;
        }
    }
    return FALSE;
}

static void merge_record(AsAttentionState *st, const AttRecord *r, BOOL *any)
{
    st->sources |= r->source;
    if (r->count > st->count) st->count = r->count;
    if (!*any || r->since < st->since_ms) st->since_ms = r->since;
    *any = TRUE;
}

BOOL as_attention_get_for_identity(const AsAppIdentity *id, AsAttentionState *out)
{
    if (!out) return FALSE;
    memset(out, 0, sizeof(*out));
    out->count = -1;
    out->generation = g_generation;
    if (!id) return FALSE;
    as_attention_make_app_key(id, out->app_key, ARRAYSIZE(out->app_key));
    BOOL any = FALSE;
    for (int i = 0; i < AS_ATT_MAX_RECORDS; i++) {
        const AttRecord *r = &g_rec[i];
        if (!r->used) continue;
        BOOL matched = (r->source == AS_ATT_SRC_TRAY)
            ? as_attention_match(&r->id, id)
            : as_attention_match_strict(&r->id, id);
        if (!matched) continue;
        if (r->source == AS_ATT_SRC_TRAY && r->active && r->seen) out->tray_seen = TRUE;
        if (!rec_counts(r)) continue;
        merge_record(out, r, &any);
    }
    return any;
}

BOOL as_attention_tray_flashing(DWORD tray_serial, UINT32 *out_steady_hash)
{
    const AttRecord *r = find_tray(tray_serial);
    if (!r || !r->blink.active) return FALSE;
    if (out_steady_hash) *out_steady_hash = r->blink.has_steady ? r->blink.steady_hash : r->blink.cur_hash;
    return TRUE;
}

BOOL as_attention_tray_steady_hash(DWORD tray_serial, UINT32 *out_hash)
{
    const AttRecord *r = find_tray(tray_serial);
    if (!r || !r->blink.has_steady || !out_hash) return FALSE;
    *out_hash = r->blink.steady_hash;
    return TRUE;
}

BOOL as_attention_get_for_tray(DWORD tray_serial, AsAttentionState *out)
{
    if (!out) return FALSE;
    const AttRecord *t = find_tray(tray_serial);
    if (!t) {
        memset(out, 0, sizeof(*out));
        out->count = -1;
        out->generation = g_generation;
        return FALSE;
    }
    AsAppIdentity id = t->id;
    return as_attention_get_for_identity(&id, out);
}

UINT as_attention_generation(void)
{
    return g_generation;
}

int as_attention_snapshot(AsAttentionEntryInfo *out, int cap)
{
    int n = 0;
    for (int i = 0; i < AS_ATT_MAX_RECORDS; i++) {
        const AttRecord *r = &g_rec[i];
        if (!rec_counts(r)) continue;
        if (out && n < cap) {
            out[n].id = r->id;
            out[n].source = r->source;
            out[n].count = r->count;
            out[n].since_ms = r->since;
        }
        n++;
    }
    return n;
}
