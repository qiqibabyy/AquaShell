#include "settings_panel.h"
#include "../core/paths.h"
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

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

AsSettingsPage as_settings_parse_page(const char *name)
{
    if (!name || !name[0]) return AS_SETTINGS_PAGE_GENERAL;
    if (ascii_icmp(name, "dock") == 0) return AS_SETTINGS_PAGE_DOCK;
    if (ascii_icmp(name, "menubar") == 0 || ascii_icmp(name, "menu") == 0) return AS_SETTINGS_PAGE_MENUBAR;
    if (ascii_icmp(name, "launchpad") == 0) return AS_SETTINGS_PAGE_LAUNCHPAD;
    if (ascii_icmp(name, "search") == 0 || ascii_icmp(name, "spotlight") == 0) return AS_SETTINGS_PAGE_SEARCH;
    if (ascii_icmp(name, "about") == 0) return AS_SETTINGS_PAGE_ABOUT;
    if (ascii_icmp(name, "appearance") == 0) return AS_SETTINGS_PAGE_APPEARANCE;
    if (ascii_icmp(name, "widgets") == 0) return AS_SETTINGS_PAGE_WIDGETS;
    return AS_SETTINGS_PAGE_GENERAL;
}

const char *as_settings_page_name(AsSettingsPage page)
{
    switch (page) {
    case AS_SETTINGS_PAGE_DOCK:      return "dock";
    case AS_SETTINGS_PAGE_MENUBAR:   return "menubar";
    case AS_SETTINGS_PAGE_LAUNCHPAD: return "launchpad";
    case AS_SETTINGS_PAGE_SEARCH:    return "search";
    case AS_SETTINGS_PAGE_ABOUT:     return "about";
    case AS_SETTINGS_PAGE_APPEARANCE: return "appearance";
    case AS_SETTINGS_PAGE_WIDGETS:   return "widgets";
    default:                         return "general";
    }
}

BOOL as_settings_menubar_has_item(const AsMenuBarConfig *mb, const char *id)
{
    if (!mb || !id || !id[0]) return FALSE;
    for (int i = 0; i < mb->item_count && i < AS_MAX_MENUBAR_ITEMS; i++) {
        if (ascii_icmp(mb->items[i], id) == 0) return TRUE;
    }
    return FALSE;
}

static const char *const k_menubar_catalog[] = {
    "input", "focus", "bluetooth", "volume", "network", "battery", "control", "settings", "clock"
};
static const char *const k_cc_catalog[] = { "wifi", "bluetooth", "focus", "dark", "brightness", "volume" };

const char *const *as_settings_menubar_catalog(int *out_count)
{
    if (out_count) *out_count = (int)(sizeof(k_menubar_catalog) / sizeof(k_menubar_catalog[0]));
    return k_menubar_catalog;
}

const char *const *as_settings_cc_catalog(int *out_count)
{
    if (out_count) *out_count = (int)(sizeof(k_cc_catalog) / sizeof(k_cc_catalog[0]));
    return k_cc_catalog;
}

static int item_index(char (*items)[24], int count, const char *id)
{
    for (int i = 0; i < count; i++) {
        if (ascii_icmp(items[i], id) == 0) return i;
    }
    return -1;
}

BOOL as_settings_toggle_menubar_item(AsMenuBarConfig *mb, const char *id, BOOL enable)
{
    if (!mb || !id || !id[0]) return FALSE;
    int at = item_index(mb->items, mb->item_count, id);
    if (!enable) {
        if (at < 0) return TRUE;
        for (int i = at; i + 1 < mb->item_count; i++) memcpy(mb->items[i], mb->items[i + 1], sizeof(mb->items[i]));
        mb->item_count--;
        return TRUE;
    }
    if (at >= 0) return TRUE;
    if (mb->item_count >= AS_MAX_MENUBAR_ITEMS) return FALSE;
    int clock = item_index(mb->items, mb->item_count, "clock");
    int insert = clock == mb->item_count - 1 ? clock : mb->item_count;
    for (int i = mb->item_count; i > insert; i--) memcpy(mb->items[i], mb->items[i - 1], sizeof(mb->items[i]));
    strncpy(mb->items[insert], id, sizeof(mb->items[insert]) - 1);
    mb->items[insert][sizeof(mb->items[insert]) - 1] = 0;
    mb->item_count++;
    return TRUE;
}

int as_settings_item_layout(char (*items)[24], int count, const char *const *catalog, int catalog_count,
    const char **out_ids, BOOL *out_visible)
{
    int n = 0;
    for (int i = 0; i < count; i++) {
        for (int k = 0; k < catalog_count; k++) {
            if (ascii_icmp(items[i], catalog[k]) != 0) continue;
            BOOL dup = FALSE;
            for (int j = 0; j < n; j++) dup = dup || out_ids[j] == catalog[k];
            if (!dup) {
                out_ids[n] = catalog[k];
                out_visible[n] = TRUE;
                n++;
            }
            break;
        }
    }
    for (int k = 0; k < catalog_count; k++) {
        if (item_index(items, count, catalog[k]) >= 0) continue;
        out_ids[n] = catalog[k];
        out_visible[n] = FALSE;
        n++;
    }
    return n;
}

void as_settings_item_move(const char **ids, BOOL *visible, int n, int from, int to)
{
    if (from < 0 || from >= n || to < 0 || to >= n || from == to) return;
    const char *id = ids[from];
    BOOL vis = visible[from];
    int step = to > from ? 1 : -1;
    for (int i = from; i != to; i += step) {
        ids[i] = ids[i + step];
        visible[i] = visible[i + step];
    }
    ids[to] = id;
    visible[to] = vis;
}

void as_settings_item_apply(char (*items)[24], int *count, int cap, const char *const *ids, const BOOL *visible, int n)
{
    int out = 0;
    for (int i = 0; i < n && out < cap; i++) {
        if (!visible[i]) continue;
        strncpy(items[out], ids[i], 23);
        items[out][23] = 0;
        out++;
    }
    *count = out;
}

int as_settings_move_pin(AsConfig *cfg, int index, int delta)
{
    if (!cfg || cfg->dock.pinned_count <= 1) return index;
    if (index < 0 || index >= cfg->dock.pinned_count) return index;
    int target = index + delta;
    if (target < 0) target = 0;
    if (target >= cfg->dock.pinned_count) target = cfg->dock.pinned_count - 1;
    if (target == index) return index;

    AsPinnedApp item = cfg->dock.pinned[index];
    if (target < index) {
        for (int i = index; i > target; i--) {
            cfg->dock.pinned[i] = cfg->dock.pinned[i - 1];
        }
    } else {
        for (int i = index; i < target; i++) {
            cfg->dock.pinned[i] = cfg->dock.pinned[i + 1];
        }
    }
    cfg->dock.pinned[target] = item;
    return target;
}

BOOL as_settings_add_spotlight_path(AsSpotlightConfig *sp, const wchar_t *path)
{
    if (!sp || !path || !path[0]) return FALSE;
    if (sp->path_count >= AS_MAX_SPOTLIGHT_PATHS) return FALSE;
    for (int i = 0; i < sp->path_count; i++) {
        if (_wcsicmp(sp->paths[i], path) == 0) return FALSE;
    }
    lstrcpynW(sp->paths[sp->path_count], path, ARRAYSIZE(sp->paths[sp->path_count]));
    sp->path_count++;
    return TRUE;
}

BOOL as_settings_remove_spotlight_path(AsSpotlightConfig *sp, int index)
{
    if (!sp || index < 0 || index >= sp->path_count) return FALSE;
    for (int i = index; i + 1 < sp->path_count; i++) {
        lstrcpynW(sp->paths[i], sp->paths[i + 1], ARRAYSIZE(sp->paths[i]));
    }
    sp->path_count--;
    sp->paths[sp->path_count][0] = 0;
    return TRUE;
}

static void wide_to_utf8_line(const wchar_t *src, char *dst, size_t cap)
{
    if (!dst || cap == 0) return;
    dst[0] = 0;
    if (!src || !src[0]) return;
    int n = WideCharToMultiByte(CP_UTF8, 0, src, -1, dst, (int)cap, NULL, NULL);
    if (n <= 0) {
        dst[cap - 1] = 0;
        return;
    }
    for (size_t i = 0; dst[i]; i++) {
        if (dst[i] == '\r' || dst[i] == '\n') dst[i] = ' ';
    }
}

BOOL as_settings_write_runtime_status(const wchar_t *path_or_null, const AsRuntimeStatus *st)
{
    if (!st) return FALSE;
    wchar_t path[AS_PATH_CAP];
    if (path_or_null && path_or_null[0]) {
        lstrcpynW(path, path_or_null, ARRAYSIZE(path));
    } else if (!as_paths_runtime_status_file(path, ARRAYSIZE(path), TRUE)) {
        return FALSE;
    }

    wchar_t tmp[AS_PATH_CAP];
    int tn = swprintf(tmp, ARRAYSIZE(tmp), L"%ls.tmp", path);
    if (tn <= 0 || (size_t)tn >= ARRAYSIZE(tmp)) return FALSE;

    char tp_utf8[512];
    char bak_utf8[1024];
    char *tray_utf8 = (char *)calloc(1, 12288);
    char *buf = (char *)calloc(1, 16384);
    if (!tray_utf8 || !buf) {
        free(tray_utf8);
        free(buf);
        return FALSE;
    }
    wide_to_utf8_line(st->taskbar_problem, tp_utf8, sizeof(tp_utf8));
    wide_to_utf8_line(st->corrupt_backup, bak_utf8, sizeof(bak_utf8));
    wide_to_utf8_line(st->running_tray_keys, tray_utf8, 12288);

    int n = snprintf(buf, 16384,
        "activeSpotlightHotkey=%s\n"
        "activeLaunchpadHotkey=%s\n"
        "activeNotesHotkey=%s\n"
        "taskbarProblem=%s\n"
        "corruptBackup=%s\n"
        "catalogCount=%d\n"
        "fileIndexCount=%d\n"
        "fileIndexTruncated=%d\n"
        "runningTrayKeys=%s\n",
        st->active_spotlight_hotkey,
        st->active_launchpad_hotkey,
        st->active_notes_hotkey,
        tp_utf8,
        bak_utf8,
        st->catalog_count,
        st->file_index_count,
        st->file_index_truncated ? 1 : 0,
        tray_utf8);
    free(tray_utf8);
    if (n <= 0 || n >= 16384) {
        free(buf);
        return FALSE;
    }

    HANDLE h = CreateFileW(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        free(buf);
        return FALSE;
    }
    DWORD written = 0;
    BOOL ok = WriteFile(h, buf, (DWORD)n, &written, NULL) && written == (DWORD)n;
    CloseHandle(h);
    free(buf);
    if (!ok) {
        DeleteFileW(tmp);
        return FALSE;
    }
    if (!MoveFileExW(tmp, path, MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileW(tmp);
        return FALSE;
    }
    return TRUE;
}

BOOL as_settings_read_runtime_status(const wchar_t *path_or_null, AsRuntimeStatus *out_st)
{
    if (!out_st) return FALSE;
    memset(out_st, 0, sizeof(*out_st));

    wchar_t path[AS_PATH_CAP];
    if (path_or_null && path_or_null[0]) {
        lstrcpynW(path, path_or_null, ARRAYSIZE(path));
    } else if (!as_paths_runtime_status_file(path, ARRAYSIZE(path), FALSE)) {
        return FALSE;
    }

    HANDLE h = CreateFileW(path, GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return FALSE;

    char *buf = (char *)calloc(1, 16384);
    if (!buf) {
        CloseHandle(h);
        return FALSE;
    }
    DWORD rd = 0;
    BOOL ok = ReadFile(h, buf, 16383, &rd, NULL);
    CloseHandle(h);
    if (!ok || rd == 0) {
        free(buf);
        return FALSE;
    }
    buf[rd] = 0;

    char *p = buf;
    while (*p) {
        char *line = p;
        while (*p && *p != '\n' && *p != '\r') p++;
        if (*p) {
            *p++ = 0;
            while (*p == '\n' || *p == '\r') p++;
        }
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = 0;
        const char *k = line;
        const char *v = eq + 1;

        if (strcmp(k, "activeSpotlightHotkey") == 0) {
            strncpy(out_st->active_spotlight_hotkey, v, sizeof(out_st->active_spotlight_hotkey) - 1);
        } else if (strcmp(k, "activeLaunchpadHotkey") == 0) {
            strncpy(out_st->active_launchpad_hotkey, v, sizeof(out_st->active_launchpad_hotkey) - 1);
        } else if (strcmp(k, "activeNotesHotkey") == 0) {
            strncpy(out_st->active_notes_hotkey, v, sizeof(out_st->active_notes_hotkey) - 1);
        } else if (strcmp(k, "taskbarProblem") == 0) {
            MultiByteToWideChar(CP_UTF8, 0, v, -1, out_st->taskbar_problem, ARRAYSIZE(out_st->taskbar_problem));
        } else if (strcmp(k, "corruptBackup") == 0) {
            MultiByteToWideChar(CP_UTF8, 0, v, -1, out_st->corrupt_backup, ARRAYSIZE(out_st->corrupt_backup));
        } else if (strcmp(k, "catalogCount") == 0) {
            out_st->catalog_count = (int)strtol(v, NULL, 10);
        } else if (strcmp(k, "fileIndexCount") == 0) {
            out_st->file_index_count = (int)strtol(v, NULL, 10);
        } else if (strcmp(k, "fileIndexTruncated") == 0) {
            out_st->file_index_truncated = (strtol(v, NULL, 10) != 0);
        } else if (strcmp(k, "runningTrayKeys") == 0) {
            MultiByteToWideChar(CP_UTF8, 0, v, -1, out_st->running_tray_keys, ARRAYSIZE(out_st->running_tray_keys));
        }
    }
    free(buf);
    return TRUE;
}

const wchar_t *as_settings_about_notice_text(void)
{
    return L"AquaShell \x662F\x4E00\x4E2A\x72EC\x7ACB\x7684\x5F00\x6E90\x9879\x76EE\xFF0C"
           L"\x7528\x4E8E\x5728 Windows \x4E0A\x63D0\x4F9B\x63A5\x8FD1 macOS \x7684\x684C\x9762\x4EA4\x4E92\x3002"
           L"\x5B83\x4E0E Apple Inc. \x6CA1\x6709\x4EFB\x4F55\x4ECE\x5C5E\x6216\x5408\x4F5C\x5173\x7CFB\x3002"
           L"macOS\x3001Mac \x548C Apple \x662F Apple Inc. \x7684\x5546\x6807\x3002"
           L"\x672C\x5E94\x7528\x4E0D\x5305\x542B Apple \x7684\x4E13\x6709\x5B57\x4F53\x3001\x56FE\x6807\x6216\x7CFB\x7EDF\x7EC4\x4EF6\x3002";
}

/* ---------- control math ---------- */

double as_sp_slider_snap(double value, double min, double max, double step)
{
    if (max < min) { double t = min; min = max; max = t; }
    if (value != value) value = min;
    if (step > 0.0) value = min + floor((value - min) / step + 0.5) * step;
    if (value < min) value = min;
    if (value > max) value = max;
    /* Strip binary noise such as 1.7000000000000002 */
    return floor(value * 1e6 + 0.5) / 1e6;
}

float as_sp_slider_fraction(double value, double min, double max)
{
    if (max <= min) return 0.0f;
    double f = (value - min) / (max - min);
    if (f < 0.0) f = 0.0;
    if (f > 1.0) f = 1.0;
    return (float)f;
}

double as_sp_slider_value_at(double min, double max, double step, float track_x, float track_w, float px)
{
    if (track_w <= 0.0f) return as_sp_slider_snap(min, min, max, step);
    double f = (double)(px - track_x) / (double)track_w;
    if (f < 0.0) f = 0.0;
    if (f > 1.0) f = 1.0;
    return as_sp_slider_snap(min + f * (max - min), min, max, step);
}

double as_sp_slider_key_step(double value, double min, double max, double step, int dir, BOOL big)
{
    double s = step > 0.0 ? step : (max - min) / 100.0;
    if (big) {
        double tenth = (max - min) / 10.0;
        s = s * 10.0 < tenth ? tenth : s * 10.0;
        if (step > 0.0) s = floor(s / step + 0.5) * step;
    }
    return as_sp_slider_snap(value + (dir < 0 ? -s : s), min, max, step);
}

void as_sp_hsv_to_rgb(float h, float s, float v, uint8_t *r, uint8_t *g, uint8_t *b)
{
    if (s < 0.0f) s = 0.0f;
    if (s > 1.0f) s = 1.0f;
    if (v < 0.0f) v = 0.0f;
    if (v > 1.0f) v = 1.0f;
    h = fmodf(h, 360.0f);
    if (h < 0.0f) h += 360.0f;
    float c = v * s;
    float hp = h / 60.0f;
    float x = c * (1.0f - fabsf(fmodf(hp, 2.0f) - 1.0f));
    float rf = 0, gf = 0, bf = 0;
    switch ((int)hp) {
    case 0: rf = c; gf = x; break;
    case 1: rf = x; gf = c; break;
    case 2: gf = c; bf = x; break;
    case 3: gf = x; bf = c; break;
    case 4: rf = x; bf = c; break;
    default: rf = c; bf = x; break;
    }
    float m = v - c;
    if (r) *r = (uint8_t)floorf((rf + m) * 255.0f + 0.5f);
    if (g) *g = (uint8_t)floorf((gf + m) * 255.0f + 0.5f);
    if (b) *b = (uint8_t)floorf((bf + m) * 255.0f + 0.5f);
}

void as_sp_rgb_to_hsv(uint8_t r, uint8_t g, uint8_t b, float *h, float *s, float *v)
{
    float rf = r / 255.0f, gf = g / 255.0f, bf = b / 255.0f;
    float mx = rf > gf ? (rf > bf ? rf : bf) : (gf > bf ? gf : bf);
    float mn = rf < gf ? (rf < bf ? rf : bf) : (gf < bf ? gf : bf);
    float d = mx - mn;
    float hh = 0.0f;
    if (d > 0.0f) {
        if (mx == rf) hh = 60.0f * fmodf((gf - bf) / d, 6.0f);
        else if (mx == gf) hh = 60.0f * ((bf - rf) / d + 2.0f);
        else hh = 60.0f * ((rf - gf) / d + 4.0f);
        if (hh < 0.0f) hh += 360.0f;
    }
    if (h) *h = hh;
    if (s) *s = mx > 0.0f ? d / mx : 0.0f;
    if (v) *v = mx;
}

static int hex_nibble(wchar_t c)
{
    if (c >= L'0' && c <= L'9') return c - L'0';
    if (c >= L'a' && c <= L'f') return c - L'a' + 10;
    if (c >= L'A' && c <= L'F') return c - L'A' + 10;
    return -1;
}

BOOL as_sp_parse_hex_w(const wchar_t *text, uint8_t *r, uint8_t *g, uint8_t *b)
{
    if (!text) return FALSE;
    while (*text == L' ') text++;
    if (*text == L'#') text++;
    int n[6];
    for (int i = 0; i < 6; i++) {
        n[i] = hex_nibble(text[i]);
        if (n[i] < 0) return FALSE;
    }
    const wchar_t *tail = text + 6;
    while (*tail == L' ') tail++;
    if (*tail) return FALSE;
    if (r) *r = (uint8_t)(n[0] * 16 + n[1]);
    if (g) *g = (uint8_t)(n[2] * 16 + n[3]);
    if (b) *b = (uint8_t)(n[4] * 16 + n[5]);
    return TRUE;
}

int as_sp_recent_colors_push(char (*list)[24], int count, int cap, const char *hex)
{
    if (!list || !hex || cap <= 0) return count;
    if (count > cap) count = cap;
    if (count < 0) count = 0;
    char item[24];
    memset(item, 0, sizeof(item));
    strncpy(item, hex, sizeof(item) - 1);
    int found = -1;
    for (int i = 0; i < count; i++) {
        if (ascii_icmp(list[i], item) == 0) { found = i; break; }
    }
    int last = found >= 0 ? found : (count < cap ? count : cap - 1);
    for (int i = last; i > 0; i--) memcpy(list[i], list[i - 1], sizeof(item));
    memcpy(list[0], item, sizeof(item));
    if (found < 0 && count < cap) count++;
    return count;
}

int as_sp_list_drop_index(float list_top, float row_h, float pointer_y, int lo, int hi)
{
    if (hi < lo) return lo;
    if (row_h <= 0.0f) return lo;
    int idx = (int)floorf((pointer_y - list_top) / row_h);
    if (idx < lo) idx = lo;
    if (idx > hi) idx = hi;
    return idx;
}

void as_settings_preview_capture(const AsConfig *cfg, unsigned flags, AsAppearancePreview *out)
{
    memset(out, 0, sizeof(*out));
    out->version = 1;
    out->flags = flags;
    out->menu_bar = cfg->appearance.menu_bar;
    out->dock = cfg->appearance.dock;
    out->menu_height = cfg->menu_bar.height;
    out->dock_size = cfg->dock.icon_size;
    out->dock_scale = cfg->dock.magnification_max_scale;
    out->dock_padding = cfg->dock.padding;
}

BOOL as_settings_preview_decode(const void *data, size_t len, AsAppearancePreview *out)
{
    if (!data || !out || len != sizeof(*out)) return FALSE;
    AsAppearancePreview p;
    memcpy(&p, data, sizeof(p));
    if (p.version != 1 || !(p.flags & (AS_PREVIEW_MENU | AS_PREVIEW_DOCK)) ||
        (p.flags & ~(AS_PREVIEW_MENU | AS_PREVIEW_DOCK | AS_PREVIEW_SIZE)) ||
        !isfinite(p.dock_scale) || p.dock_scale < 1.0 || p.dock_scale > 2.5 ||
        p.menu_height < 24 || p.menu_height > 40 || p.dock_size < 32 || p.dock_size > 96 ||
        p.dock_padding < AS_DOCK_PADDING_COMPACT || p.dock_padding > AS_DOCK_PADDING_ROOMY) return FALSE;
    as_surface_style_normalize(&p.menu_bar);
    as_surface_style_normalize(&p.dock);
    *out = p;
    return TRUE;
}

void as_settings_capture_preset(const AsConfig *cfg, AsAppearancePreset *out)
{
    memset(out, 0, sizeof(*out));
    out->menu_bar = cfg->appearance.menu_bar;
    out->dock = cfg->appearance.dock;
    out->dock_icon_size = cfg->dock.icon_size;
    out->dock_magnification_max_scale = cfg->dock.magnification_max_scale;
    out->menu_bar_height = cfg->menu_bar.height;
    snprintf(out->dock_padding, sizeof(out->dock_padding), "%s",
        cfg->dock.padding == AS_DOCK_PADDING_COMPACT ? "compact" :
        (cfg->dock.padding == AS_DOCK_PADDING_ROOMY ? "roomy" : "standard"));
}

void as_settings_apply_preset(AsConfig *cfg, const AsAppearancePreset *preset)
{
    cfg->appearance.menu_bar = preset->menu_bar;
    cfg->appearance.dock = preset->dock;
    cfg->appearance.linked = cfg->appearance.linked && as_surface_style_equal(&preset->menu_bar, &preset->dock);
    snprintf(cfg->appearance.preset, sizeof(cfg->appearance.preset), "%s", preset->id[0] ? preset->id : "custom");
    cfg->dock.icon_size = preset->dock_icon_size;
    cfg->dock.magnification_max_scale = preset->dock_magnification_max_scale;
    cfg->menu_bar.height = preset->menu_bar_height;
    cfg->dock.padding = _stricmp(preset->dock_padding, "compact") == 0 ? AS_DOCK_PADDING_COMPACT :
        (_stricmp(preset->dock_padding, "roomy") == 0 ? AS_DOCK_PADDING_ROOMY : AS_DOCK_PADDING_STANDARD);
}

BOOL as_settings_matches_preset(const AsConfig *cfg, const AsAppearancePreset *p)
{
    AsAppearancePreset current;
    as_settings_capture_preset(cfg, &current);
    return as_surface_style_equal(&current.menu_bar, &p->menu_bar) &&
        as_surface_style_equal(&current.dock, &p->dock) &&
        current.dock_icon_size == p->dock_icon_size &&
        fabs(current.dock_magnification_max_scale - p->dock_magnification_max_scale) < 0.00001 &&
        current.menu_bar_height == p->menu_bar_height && strcmp(current.dock_padding, p->dock_padding) == 0;
}

BOOL as_settings_builtin_preset(int index, AsAppearancePreset *p)
{
    static const char *const ids[] = {"macos", "liquid-glass", "windows11", "black", "minimal", "accent"};
    static const wchar_t *const names[] = {L"macOS \u7ecf\u5178", L"\u6db2\u6001\u73bb\u7483", L"Windows 11", L"\u7eaf\u9ed1", L"\u6781\u7b80\u900f\u660e", L"\u5f3a\u8c03\u8272"};
    if (!p || index < 0 || index >= AS_BUILTIN_PRESET_COUNT) return FALSE;
    memset(p, 0, sizeof(*p));
    snprintf(p->id, sizeof(p->id), "%s", ids[index]);
    lstrcpynW(p->name, names[index], ARRAYSIZE(p->name));
    as_surface_style_defaults(&p->menu_bar, FALSE);
    as_surface_style_defaults(&p->dock, TRUE);
    p->dock_icon_size = 48;
    p->dock_magnification_max_scale = 1.8;
    p->menu_bar_height = 28;
    memcpy(p->dock_padding, "standard", sizeof("standard"));
    AsSurfaceStyle *m = &p->menu_bar, *d = &p->dock;
    switch (index) {
    case 0:
        m->opacity = 82; m->noise = 20;
        d->material = AS_MAT_ACRYLIC; d->opacity = 75; d->border = TRUE;
        break;
    case 1:
        m->material = AS_MAT_CLEAR;
        d->material = AS_MAT_LIQUID_GLASS; d->opacity = 18;
        d->highlight = 70; d->edge_thickness = 60; d->cursor_highlight = TRUE;
        break;
    case 2:
        m->opacity = 70;
        d->material = AS_MAT_BLUR; d->opacity = 60; d->corner_radius = 12;
        break;
    case 3:
        m->material = d->material = AS_MAT_SOLID;
        m->tint_mode = d->tint_mode = AS_TINT_CUSTOM;
        m->tint_custom = as_rgba(0, 0, 0, 255);
        d->tint_custom = as_rgba(16, 16, 16, 255);
        m->opacity = 100; d->opacity = 92; m->foreground = AS_FG_LIGHT;
        d->corner_radius = 22; d->border = FALSE;
        break;
    case 4:
        m->material = AS_MAT_CLEAR;
        d->material = AS_MAT_TRANSLUCENT; d->opacity = 35;
        d->border = FALSE; d->shadow = 0;
        break;
    case 5:
        m->material = AS_MAT_BLUR; d->material = AS_MAT_ACRYLIC;
        m->tint_mode = d->tint_mode = AS_TINT_ACCENT;
        m->opacity = 45; d->opacity = 40;
        break;
    }
    return TRUE;
}
