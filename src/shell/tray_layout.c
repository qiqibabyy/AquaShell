#include "tray_layout.h"
#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>
#include <wctype.h>

static int ascii_icmp(const char *a, const char *b)
{
    if (!a || !b) return a == b ? 0 : (a ? 1 : -1);
    while (*a && *b) {
        int d = tolower((unsigned char)*a) - tolower((unsigned char)*b);
        if (d != 0) return d;
        a++;
        b++;
    }
    return tolower((unsigned char)*a) - tolower((unsigned char)*b);
}

const wchar_t *as_tray_exe_basename(const wchar_t *exe_path_or_name)
{
    if (!exe_path_or_name || !exe_path_or_name[0]) return L"";
    const wchar_t *s1 = wcsrchr(exe_path_or_name, L'\\');
    const wchar_t *s2 = wcsrchr(exe_path_or_name, L'/');
    const wchar_t *sep = s1 > s2 ? s1 : s2;
    return sep ? sep + 1 : exe_path_or_name;
}

void as_tray_make_base_key(const wchar_t *exe_path_or_name, BOOL has_guid,
    const GUID *guid, UINT uid, wchar_t *out, size_t cap)
{
    if (!out || cap == 0) return;
    out[0] = 0;

    const wchar_t *base = as_tray_exe_basename(exe_path_or_name);
    wchar_t lower_base[96];
    size_t n = 0;
    if (!base || !base[0]) {
        lstrcpynW(lower_base, L"unknown", ARRAYSIZE(lower_base));
    } else {
        while (base[n] && n + 1 < ARRAYSIZE(lower_base)) {
            lower_base[n] = (wchar_t)towlower(base[n]);
            n++;
        }
        lower_base[n] = 0;
    }

    if (has_guid && guid) {
        swprintf(out, cap,
            L"%ls|g:{%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}",
            lower_base,
            (unsigned long)guid->Data1,
            (unsigned)guid->Data2,
            (unsigned)guid->Data3,
            (unsigned)guid->Data4[0], (unsigned)guid->Data4[1],
            (unsigned)guid->Data4[2], (unsigned)guid->Data4[3],
            (unsigned)guid->Data4[4], (unsigned)guid->Data4[5],
            (unsigned)guid->Data4[6], (unsigned)guid->Data4[7]);
    } else {
        swprintf(out, cap, L"%ls|u:%u", lower_base, uid);
    }
    out[cap - 1] = 0;
}

static BOOL key_exists_in_array(const wchar_t *cand,
    const wchar_t *const *existing_keys, int existing_count)
{
    for (int i = 0; i < existing_count; i++) {
        if (existing_keys[i] && _wcsicmp(existing_keys[i], cand) == 0) return TRUE;
    }
    return FALSE;
}

void as_tray_disambiguate_key(const wchar_t *base_key,
    const wchar_t *const *existing_keys, int existing_count,
    wchar_t *out, size_t cap)
{
    if (!out || cap == 0) return;
    out[0] = 0;
    if (!base_key || !base_key[0]) return;

    if (!existing_keys || existing_count <= 0 ||
        !key_exists_in_array(base_key, existing_keys, existing_count)) {
        lstrcpynW(out, base_key, (int)cap);
        return;
    }

    for (int suffix = 2; suffix <= 999; suffix++) {
        wchar_t cand[160];
        swprintf(cand, ARRAYSIZE(cand), L"%ls#%d", base_key, suffix);
        if (!key_exists_in_array(cand, existing_keys, existing_count)) {
            lstrcpynW(out, cand, (int)cap);
            return;
        }
    }
    lstrcpynW(out, base_key, (int)cap);
}

void as_tray_display_name(const wchar_t *tip, const wchar_t *exe_path_or_name,
    wchar_t *out, size_t cap)
{
    if (!out || cap == 0) return;
    out[0] = 0;

    if (tip && tip[0]) {
        const wchar_t *p = tip;
        while (*p) {
            while (*p == L'\r' || *p == L'\n' || *p == L' ' || *p == L'\t') p++;
            if (!*p) break;
            const wchar_t *start = p;
            while (*p && *p != L'\r' && *p != L'\n') p++;
            const wchar_t *end = p;
            while (end > start && (end[-1] == L' ' || end[-1] == L'\t')) end--;
            size_t len = (size_t)(end - start);
            if (len > 0) {
                if (len >= cap) len = cap - 1;
                wmemcpy(out, start, len);
                out[len] = 0;
                return;
            }
        }
    }

    const wchar_t *base = as_tray_exe_basename(exe_path_or_name);
    if (base && base[0]) {
        lstrcpynW(out, base, (int)cap);
        return;
    }
    lstrcpynW(out, L"unknown", (int)cap);
}

void as_tray_today_ymd(char *out, size_t cap)
{
    if (!out || cap == 0) return;
    SYSTEMTIME st;
    GetLocalTime(&st);
    snprintf(out, cap, "%04u-%02u-%02u", (unsigned)st.wYear, (unsigned)st.wMonth, (unsigned)st.wDay);
    out[cap - 1] = 0;
}

static int find_layout_key(const AsTrayLayoutItem *layout, int count, const wchar_t *key)
{
    for (int i = 0; i < count; i++) {
        if (_wcsicmp(layout[i].key, key) == 0) return i;
    }
    return -1;
}

static BOOL is_running_key(const AsTrayRunningInfo *running, int running_count, const wchar_t *key)
{
    for (int i = 0; i < running_count; i++) {
        if (running[i].key[0] && _wcsicmp(running[i].key, key) == 0) return TRUE;
    }
    return FALSE;
}

static int find_oldest_non_running(const AsTrayLayoutItem *layout, int count,
    const AsTrayRunningInfo *running, int running_count)
{
    int victim = -1;
    for (int i = 0; i < count; i++) {
        if (is_running_key(running, running_count, layout[i].key)) continue;
        if (victim < 0 || strcmp(layout[i].last_seen, layout[victim].last_seen) < 0) {
            victim = i;
        }
    }
    return victim;
}

BOOL as_tray_layout_merge(AsTrayLayoutItem *layout, int *layout_count, int max_items,
    const char *new_icon_placement,
    const AsTrayRunningInfo *running, int running_count,
    const char *today_ymd)
{
    if (!layout || !layout_count || max_items <= 0) return FALSE;
    int count = *layout_count;
    if (count < 0) count = 0;
    if (count > max_items) count = max_items;

    BOOL changed = FALSE;
    BOOL place_hidden = (new_icon_placement && ascii_icmp(new_icon_placement, "hidden") == 0);
    const char *today = (today_ymd && today_ymd[0]) ? today_ymd : "";

    /* 1. Update existing entries that are running */
    for (int r = 0; r < running_count; r++) {
        if (!running[r].key[0]) continue;
        int idx = find_layout_key(layout, count, running[r].key);
        if (idx < 0) continue;

        AsTrayLayoutItem *it = &layout[idx];
        const wchar_t *cur_base = as_tray_exe_basename(it->path[0] ? it->path : running[r].path);
        BOOL name_is_fallback = (!it->name[0]) || (cur_base[0] && _wcsicmp(it->name, cur_base) == 0);
        if (name_is_fallback && running[r].name[0] && wcscmp(it->name, running[r].name) != 0) {
            lstrcpynW(it->name, running[r].name, ARRAYSIZE(it->name));
            changed = TRUE;
        }
        if (running[r].path[0] && _wcsicmp(it->path, running[r].path) != 0) {
            lstrcpynW(it->path, running[r].path, ARRAYSIZE(it->path));
            changed = TRUE;
        }
        if (today[0] && strcmp(it->last_seen, today) != 0) {
            strncpy(it->last_seen, today, sizeof(it->last_seen) - 1);
            it->last_seen[sizeof(it->last_seen) - 1] = 0;
            changed = TRUE;
        }
    }

    /* 2. Insert newly discovered running icons */
    int inserted_left = 0;
    for (int r = 0; r < running_count; r++) {
        if (!running[r].key[0]) continue;
        if (find_layout_key(layout, count, running[r].key) >= 0) continue;

        /* Ensure room if already at capacity */
        if (count >= max_items) {
            int victim = find_oldest_non_running(layout, count, running, running_count);
            if (victim < 0) break; /* all max_items are currently running */
            if (victim + 1 < count) {
                memmove(&layout[victim], &layout[victim + 1],
                    (size_t)(count - victim - 1) * sizeof(AsTrayLayoutItem));
            }
            count--;
            if (victim < inserted_left) inserted_left--;
            changed = TRUE;
        }

        AsTrayLayoutItem fresh;
        memset(&fresh, 0, sizeof(fresh));
        lstrcpynW(fresh.key, running[r].key, ARRAYSIZE(fresh.key));
        if (running[r].name[0]) {
            lstrcpynW(fresh.name, running[r].name, ARRAYSIZE(fresh.name));
        } else {
            as_tray_display_name(NULL, running[r].path, fresh.name, ARRAYSIZE(fresh.name));
        }
        lstrcpynW(fresh.path, running[r].path, ARRAYSIZE(fresh.path));
        fresh.hidden = place_hidden ? TRUE : FALSE;
        if (today[0]) {
            strncpy(fresh.last_seen, today, sizeof(fresh.last_seen) - 1);
            fresh.last_seen[sizeof(fresh.last_seen) - 1] = 0;
        }

        if (place_hidden) {
            layout[count++] = fresh;
        } else {
            int pos = inserted_left;
            if (pos < 0) pos = 0;
            if (pos > count) pos = count;
            if (pos < count) {
                memmove(&layout[pos + 1], &layout[pos],
                    (size_t)(count - pos) * sizeof(AsTrayLayoutItem));
            }
            layout[pos] = fresh;
            count++;
            inserted_left++;
        }
        changed = TRUE;
    }

    *layout_count = count;
    return changed;
}

int as_tray_layout_order_zones(const AsTrayLayoutItem *layout, int layout_count,
    const char *new_icon_placement,
    const wchar_t *const *running_keys, int running_count,
    int *out_bar_indices, int *out_bar_count,
    int *out_hidden_indices, int *out_hidden_count)
{
    int bar_n = 0;
    int hid_n = 0;
    if (out_bar_count) *out_bar_count = 0;
    if (out_hidden_count) *out_hidden_count = 0;
    if (!running_keys || running_count <= 0) return 0;

    BOOL used[AS_MAX_TRAY_LAYOUT];
    if (running_count > AS_MAX_TRAY_LAYOUT) running_count = AS_MAX_TRAY_LAYOUT;
    memset(used, 0, sizeof(used));

    BOOL place_hidden = (new_icon_placement && ascii_icmp(new_icon_placement, "hidden") == 0);

    /* Unseen icons placed at visibleLeft go to the leftmost end of bar */
    if (!place_hidden) {
        for (int r = 0; r < running_count; r++) {
            if (!running_keys[r] || !running_keys[r][0]) continue;
            if (layout && find_layout_key(layout, layout_count, running_keys[r]) >= 0) continue;
            if (out_bar_indices) out_bar_indices[bar_n] = r;
            bar_n++;
            used[r] = TRUE;
        }
    }

    /* Known icons follow trayLayout visual left-to-right order */
    for (int i = 0; i < layout_count && layout; i++) {
        if (!layout[i].key[0]) continue;
        for (int r = 0; r < running_count; r++) {
            if (used[r] || !running_keys[r] || !running_keys[r][0]) continue;
            if (_wcsicmp(layout[i].key, running_keys[r]) == 0) {
                if (layout[i].hidden) {
                    if (out_hidden_indices) out_hidden_indices[hid_n] = r;
                    hid_n++;
                } else {
                    if (out_bar_indices) out_bar_indices[bar_n] = r;
                    bar_n++;
                }
                used[r] = TRUE;
                break;
            }
        }
    }

    /* Remaining unseen icons (when place_hidden) go to the end of hidden zone */
    for (int r = 0; r < running_count; r++) {
        if (used[r] || !running_keys[r] || !running_keys[r][0]) continue;
        if (place_hidden) {
            if (out_hidden_indices) out_hidden_indices[hid_n] = r;
            hid_n++;
        } else {
            if (out_bar_indices) out_bar_indices[bar_n] = r;
            bar_n++;
        }
        used[r] = TRUE;
    }

    if (out_bar_count) *out_bar_count = bar_n;
    if (out_hidden_count) *out_hidden_count = hid_n;
    return bar_n + hid_n;
}

int as_tray_layout_move(AsMenuBarConfig *mb, int index, int delta)
{
    if (!mb || mb->tray_layout_count <= 1) return index;
    if (index < 0 || index >= mb->tray_layout_count) return index;
    int target = index + delta;
    if (target < 0) target = 0;
    if (target >= mb->tray_layout_count) target = mb->tray_layout_count - 1;
    if (target == index) return index;

    AsTrayLayoutItem item = mb->tray_layout[index];
    if (target < index) {
        for (int i = index; i > target; i--) {
            mb->tray_layout[i] = mb->tray_layout[i - 1];
        }
    } else {
        for (int i = index; i < target; i++) {
            mb->tray_layout[i] = mb->tray_layout[i + 1];
        }
    }
    mb->tray_layout[target] = item;
    return target;
}

BOOL as_tray_layout_set_hidden(AsMenuBarConfig *mb, int index, BOOL hidden)
{
    if (!mb || index < 0 || index >= mb->tray_layout_count) return FALSE;
    mb->tray_layout[index].hidden = hidden ? TRUE : FALSE;
    return TRUE;
}

BOOL as_tray_layout_is_key_in_list(const wchar_t *tab_separated_keys, const wchar_t *key)
{
    if (!tab_separated_keys || !tab_separated_keys[0] || !key || !key[0]) return FALSE;
    size_t klen = wcslen(key);
    const wchar_t *p = tab_separated_keys;
    while (*p) {
        const wchar_t *end = wcschr(p, L'\t');
        size_t len = end ? (size_t)(end - p) : wcslen(p);
        if (len == klen && _wcsnicmp(p, key, len) == 0) return TRUE;
        if (!end) break;
        p = end + 1;
    }
    return FALSE;
}

BOOL as_tray_layout_apply_drop(AsTrayLayoutItem *layout, int *layout_count, int max_items,
    const wchar_t *drag_key, BOOL target_hidden,
    const wchar_t *insert_before_key, const wchar_t *insert_after_key)
{
    if (!layout || !layout_count || max_items <= 0 || !drag_key || !drag_key[0]) return FALSE;
    int count = *layout_count;
    if (count <= 0) return FALSE;
    if (count > max_items) count = max_items;

    int drag_idx = find_layout_key(layout, count, drag_key);
    if (drag_idx < 0) return FALSE;

    AsTrayLayoutItem moved = layout[drag_idx];
    BOOL old_hidden = moved.hidden ? TRUE : FALSE;
    moved.hidden = target_hidden ? TRUE : FALSE;

    /* Remove dragged item */
    int n = count - 1;
    if (drag_idx < n) {
        memmove(&layout[drag_idx], &layout[drag_idx + 1],
            (size_t)(n - drag_idx) * sizeof(AsTrayLayoutItem));
    }

    /* Locate insertion point */
    int ins = n;
    if (insert_before_key && insert_before_key[0]) {
        int before_idx = find_layout_key(layout, n, insert_before_key);
        if (before_idx >= 0) ins = before_idx;
    } else if (insert_after_key && insert_after_key[0]) {
        int after_idx = find_layout_key(layout, n, insert_after_key);
        if (after_idx >= 0) ins = after_idx + 1;
    }

    if (ins < 0) ins = 0;
    if (ins > n) ins = n;
    if (ins < n) {
        memmove(&layout[ins + 1], &layout[ins],
            (size_t)(n - ins) * sizeof(AsTrayLayoutItem));
    }
    layout[ins] = moved;
    *layout_count = count;

    return (ins != drag_idx) || (old_hidden != moved.hidden);
}

BOOL as_tray_layout_toggle_hidden_by_key(AsTrayLayoutItem *layout, int layout_count,
    const wchar_t *key, BOOL *out_new_hidden)
{
    if (!layout || layout_count <= 0 || !key || !key[0]) return FALSE;
    int idx = find_layout_key(layout, layout_count, key);
    if (idx < 0) return FALSE;
    layout[idx].hidden = layout[idx].hidden ? FALSE : TRUE;
    if (out_new_hidden) *out_new_hidden = layout[idx].hidden;
    return TRUE;
}
