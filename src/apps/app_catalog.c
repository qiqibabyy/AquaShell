#include "app_catalog.h"
#include "shortcut_reader.h"
#include "../core/log.h"
#include <objbase.h>
#include <shobjidl.h>
#include <shlobj.h>
#include <propsys.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

/* FOLDERID_Programs, FOLDERID_CommonPrograms, BHID_EnumItems, PKEY_ParsingName */
static const GUID k_folderid_programs = {
    0xA77F5D77u, 0x2E2Bu, 0x44C3u, { 0xA6u, 0xA2u, 0xABu, 0xA6u, 0x01u, 0x05u, 0x4Au, 0x51u }
};
static const GUID k_folderid_common_programs = {
    0x0139D44Eu, 0x6AFEu, 0x49F2u, { 0x86u, 0x90u, 0x3Du, 0xAFu, 0xCAu, 0xE6u, 0xFFu, 0xB8u }
};
static const GUID k_bhid_enum_items = {
    0x94F60519u, 0x2850u, 0x4924u, { 0xAAu, 0x5Au, 0xD1u, 0x5Eu, 0x84u, 0x86u, 0x80u, 0x39u }
};
/* PKEY_ParsingName = {28636AA6-953D-11D2-B5D6-00C04FD918D0}, 24 */
static const PROPERTYKEY k_pkey_parsing_name = {
    { 0x28636AA6u, 0x953Du, 0x11D2u, { 0xB5u, 0xD6u, 0x00u, 0xC0u, 0x4Fu, 0xD9u, 0x18u, 0xD0u } },
    24u
};

static AsAppEntry *g_entries = NULL;
static int g_entry_count = 0;
static int g_entry_cap = 0;

static BOOL looks_like_fs_path(const wchar_t *s)
{
    if (!s || wcslen(s) < 3) return FALSE;
    return (s[1] == L':' && (s[2] == L'\\' || s[2] == L'/')) ||
           (s[0] == L'\\' && s[1] == L'\\');
}

static BOOL wide_contains_ci(const wchar_t *haystack, const wchar_t *needle)
{
    if (!haystack || !needle || !needle[0]) return FALSE;
    size_t nlen = wcslen(needle);
    size_t hlen = wcslen(haystack);
    if (nlen > hlen) return FALSE;
    for (size_t i = 0; i + nlen <= hlen; i++) {
        if (_wcsnicmp(haystack + i, needle, nlen) == 0) return TRUE;
    }
    return FALSE;
}

static BOOL wide_ends_with_ci(const wchar_t *s, const wchar_t *suffix)
{
    if (!s || !suffix) return FALSE;
    size_t slen = wcslen(s);
    size_t xlen = wcslen(suffix);
    if (xlen > slen) return FALSE;
    return _wcsicmp(s + slen - xlen, suffix) == 0;
}

BOOL as_catalog_is_junk(const wchar_t *name, const wchar_t *target)
{
    if (!name || !name[0]) return TRUE;

    static const wchar_t *k_junk_words[] = {
        L"uninstall", L"\x5378\x8F7D",
        L"help", L"\x5E2E\x52A9",
        L"readme", L"read me",
        L"release notes", L"documentation",
        L"manual", L"\x624B\x518C",
        L"website", L"\x5B98\x7F51",
        L"license", L"\x8BB8\x53EF\x534F\x8BAE",
        L"what's new", L"faq",
        L"support", L"\x53CD\x9988",
        L"\x4FEE\x590D", L"repair"
    };

    for (unsigned i = 0; i < ARRAYSIZE(k_junk_words); i++) {
        if (wide_contains_ci(name, k_junk_words[i])) return TRUE;
    }

    if (target && target[0]) {
        if (_wcsnicmp(target, L"http:", 5) == 0 || _wcsnicmp(target, L"https:", 6) == 0) {
            return TRUE;
        }
        if (looks_like_fs_path(target)) {
            const wchar_t *slash = wcsrchr(target, L'\\');
            const wchar_t *fslash = wcsrchr(target, L'/');
            if (fslash && (!slash || fslash > slash)) slash = fslash;
            const wchar_t *dot = wcsrchr(slash ? slash : target, L'.');
            if (dot && dot[1]) {
                static const wchar_t *k_launchable_ext[] = {
                    L".exe", L".msc", L".cpl", L".bat", L".cmd", L".appref-ms"
                };
                BOOL allowed = FALSE;
                for (unsigned i = 0; i < ARRAYSIZE(k_launchable_ext); i++) {
                    if (_wcsicmp(dot, k_launchable_ext[i]) == 0) {
                        allowed = TRUE;
                        break;
                    }
                }
                if (!allowed) return TRUE;
            }
        }
    }
    return FALSE;
}

BOOL as_catalog_extract_exe_from_command(const wchar_t *cmd_line, wchar_t *out_exe, size_t cap)
{
    if (!out_exe || cap == 0) return FALSE;
    out_exe[0] = 0;
    if (!cmd_line) return FALSE;

    const wchar_t *p = cmd_line;
    while (*p == L' ' || *p == L'\t') p++;
    if (!*p) return FALSE;

    if (*p == L'"') {
        p++;
        const wchar_t *end = wcschr(p, L'"');
        if (!end || end <= p) return FALSE;
        size_t len = (size_t)(end - p);
        if (len >= cap) return FALSE;
        memcpy(out_exe, p, len * sizeof(wchar_t));
        out_exe[len] = 0;
        return TRUE;
    }

    /* Unquoted command line: scan up to .exe */
    size_t total = wcslen(p);
    for (size_t i = 0; i + 4 <= total; i++) {
        if (_wcsnicmp(p + i, L".exe", 4) == 0 &&
            (p[i + 4] == 0 || p[i + 4] == L' ' || p[i + 4] == L'\t')) {
            size_t len = i + 4;
            if (len >= cap) return FALSE;
            memcpy(out_exe, p, len * sizeof(wchar_t));
            out_exe[len] = 0;
            return TRUE;
        }
    }
    return FALSE;
}

BOOL as_catalog_resolve_known_folder_prefix(const wchar_t *raw_path, wchar_t *out_path, size_t cap)
{
    if (!raw_path || !out_path || cap < 8) return FALSE;
    size_t len = wcslen(raw_path);
    if (len > 38 && raw_path[0] == L'{' && raw_path[37] == L'}') {
        wchar_t guid_str[39];
        memcpy(guid_str, raw_path, 38 * sizeof(wchar_t));
        guid_str[38] = 0;

        GUID folder_id;
        if (SUCCEEDED(CLSIDFromString(guid_str, &folder_id))) {
            PWSTR root = NULL;
            if (SUCCEEDED(SHGetKnownFolderPath(&folder_id, KF_FLAG_DEFAULT, NULL, &root)) && root) {
                const wchar_t *rest = raw_path + 38;
                while (*rest == L'\\' || *rest == L'/') rest++;
                int n = swprintf(out_path, cap, L"%ls\\%ls", root, rest);
                CoTaskMemFree(root);
                if (n > 0 && (size_t)n < cap) return TRUE;
            }
        }
    }
    lstrcpynW(out_path, raw_path, (int)cap);
    return TRUE;
}

typedef struct {
    AsShortcutInfo *items;
    int count;
    int cap;
} ShortcutVec;

static void shortcut_vec_push(ShortcutVec *v, const AsShortcutInfo *sc)
{
    if (v->count == v->cap) {
        int next = v->cap ? v->cap * 2 : 128;
        if (next > 2048) return;
        AsShortcutInfo *grown = (AsShortcutInfo *)realloc(v->items, (size_t)next * sizeof(AsShortcutInfo));
        if (!grown) return;
        v->items = grown;
        v->cap = next;
    }
    v->items[v->count++] = *sc;
}

static void scan_lnk_dir_recursive(const wchar_t *dir, int depth, ShortcutVec *out_vec)
{
    if (depth > 6 || !dir || !dir[0]) return;

    wchar_t pattern[AS_PATH_CAP];
    if (swprintf(pattern, ARRAYSIZE(pattern), L"%ls\\*", dir) <= 0) return;

    WIN32_FIND_DATAW fd = {0};
    HANDLE h = FindFirstFileW(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return;

    do {
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) continue;

        wchar_t full[AS_PATH_CAP];
        if (swprintf(full, ARRAYSIZE(full), L"%ls\\%ls", dir, fd.cFileName) <= 0) continue;

        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            scan_lnk_dir_recursive(full, depth + 1, out_vec);
        } else if (wide_ends_with_ci(fd.cFileName, L".lnk")) {
            AsShortcutInfo sc;
            if (as_shortcut_read_lnk(full, &sc)) {
                shortcut_vec_push(out_vec, &sc);
            }
        }
    } while (FindNextFileW(h, &fd));

    FindClose(h);
}

static void file_stem(const wchar_t *path, wchar_t *out, size_t cap)
{
    const wchar_t *base = wcsrchr(path, L'\\');
    base = base ? base + 1 : path;
    lstrcpynW(out, base, (int)cap);
    wchar_t *dot = wcsrchr(out, L'.');
    if (dot && dot > out) *dot = 0;
}

static const AsShortcutInfo *find_shortcut_match(const ShortcutVec *vec,
    const wchar_t *resolved_path, BOOL is_path, const wchar_t *raw_path, const wchar_t *display_name)
{
    if (is_path && resolved_path && resolved_path[0]) {
        for (int i = 0; i < vec->count; i++) {
            if (vec->items[i].target[0] && _wcsicmp(vec->items[i].target, resolved_path) == 0) {
                return &vec->items[i];
            }
        }
    } else if (raw_path && raw_path[0]) {
        for (int i = 0; i < vec->count; i++) {
            if (vec->items[i].aumid[0] && _wcsicmp(vec->items[i].aumid, raw_path) == 0) {
                return &vec->items[i];
            }
        }
    }

    if (display_name && display_name[0]) {
        wchar_t stem[128];
        for (int i = 0; i < vec->count; i++) {
            file_stem(vec->items[i].lnk_path, stem, ARRAYSIZE(stem));
            if (_wcsicmp(stem, display_name) == 0) {
                return &vec->items[i];
            }
        }
    }
    return NULL;
}

typedef struct {
    wchar_t (*keys)[AS_PATH_CAP];
    int count;
    int cap;
} SeenSet;

static BOOL seen_contains(const SeenSet *s, const wchar_t *key)
{
    if (!key || !key[0]) return FALSE;
    for (int i = 0; i < s->count; i++) {
        if (_wcsicmp(s->keys[i], key) == 0) return TRUE;
    }
    return FALSE;
}

static void seen_add(SeenSet *s, const wchar_t *key)
{
    if (!key || !key[0] || seen_contains(s, key)) return;
    if (s->count == s->cap) {
        int next = s->cap ? s->cap * 2 : 256;
        wchar_t (*grown)[AS_PATH_CAP] = (wchar_t (*)[AS_PATH_CAP])realloc(s->keys, (size_t)next * sizeof(*s->keys));
        if (!grown) return;
        s->keys = grown;
        s->cap = next;
    }
    lstrcpynW(s->keys[s->count++], key, AS_PATH_CAP);
}

typedef struct {
    AsAppEntry *items;
    int count;
    int cap;
} EntryVec;

static void entry_vec_push(EntryVec *v, const AsAppEntry *entry)
{
    if (v->count == v->cap) {
        int next = v->cap ? v->cap * 2 : 128;
        if (next > 2048) return;
        AsAppEntry *grown = (AsAppEntry *)realloc(v->items, (size_t)next * sizeof(AsAppEntry));
        if (!grown) return;
        v->items = grown;
        v->cap = next;
    }
    v->items[v->count++] = *entry;
}

static int compare_app_entries_zh(const void *a, const void *b)
{
    const AsAppEntry *ea = (const AsAppEntry *)a;
    const AsAppEntry *eb = (const AsAppEntry *)b;
    int r = CompareStringEx(L"zh-CN", NORM_IGNORECASE, ea->name, -1, eb->name, -1, NULL, NULL, 0);
    if (r == CSTR_LESS_THAN) return -1;
    if (r == CSTR_GREATER_THAN) return 1;
    return _wcsicmp(ea->id, eb->id);
}

BOOL as_catalog_scan_snapshot(BOOL show_all_shortcuts, AsAppEntry **out_entries, int *out_count)
{
    if (!out_entries || !out_count) return FALSE;
    *out_entries = NULL;
    *out_count = 0;

    EntryVec vec = {0};
    ShortcutVec shortcuts = {0};
    PWSTR common_prog = NULL, user_prog = NULL;
    if (SUCCEEDED(SHGetKnownFolderPath(&k_folderid_common_programs, KF_FLAG_DEFAULT, NULL, &common_prog)) && common_prog) {
        scan_lnk_dir_recursive(common_prog, 0, &shortcuts);
        CoTaskMemFree(common_prog);
    }
    if (SUCCEEDED(SHGetKnownFolderPath(&k_folderid_programs, KF_FLAG_DEFAULT, NULL, &user_prog)) && user_prog) {
        scan_lnk_dir_recursive(user_prog, 0, &shortcuts);
        CoTaskMemFree(user_prog);
    }

    SeenSet seen = {0};

    /* 1. Enumerate shell:AppsFolder (Win32 + UWP/MSIX Store apps) */
    IShellItem *apps_folder = NULL;
    if (SUCCEEDED(SHCreateItemFromParsingName(L"shell:AppsFolder", NULL, &IID_IShellItem, (void **)&apps_folder)) && apps_folder) {
        IEnumShellItems *enumerator = NULL;
        if (SUCCEEDED(apps_folder->lpVtbl->BindToHandler(apps_folder, NULL, &k_bhid_enum_items, &IID_IEnumShellItems, (void **)&enumerator)) && enumerator) {
            IShellItem *item = NULL;
            ULONG fetched = 0;
            while (enumerator->lpVtbl->Next(enumerator, 1, &item, &fetched) == S_OK && fetched == 1 && item) {
                PWSTR disp_name = NULL;
                wchar_t raw_path[AS_PATH_CAP] = {0};

                IShellItem2 *item2 = NULL;
                if (SUCCEEDED(item->lpVtbl->QueryInterface(item, &IID_IShellItem2, (void **)&item2)) && item2) {
                    PWSTR parsing_rel = NULL;
                    if (SUCCEEDED(item2->lpVtbl->GetString(item2, &k_pkey_parsing_name, &parsing_rel)) && parsing_rel) {
                        lstrcpynW(raw_path, parsing_rel, ARRAYSIZE(raw_path));
                        CoTaskMemFree(parsing_rel);
                    }
                    item2->lpVtbl->Release(item2);
                }

                if (!raw_path[0]) {
                    PWSTR abs_parse = NULL;
                    if (SUCCEEDED(item->lpVtbl->GetDisplayName(item, SIGDN_DESKTOPABSOLUTEPARSING, &abs_parse)) && abs_parse) {
                        const wchar_t *last_sep = wcsrchr(abs_parse, L'\\');
                        if (last_sep && _wcsnicmp(abs_parse, L"::{", 3) == 0) {
                            lstrcpynW(raw_path, last_sep + 1, ARRAYSIZE(raw_path));
                        } else {
                            lstrcpynW(raw_path, abs_parse, ARRAYSIZE(raw_path));
                        }
                        CoTaskMemFree(abs_parse);
                    }
                }

                if (SUCCEEDED(item->lpVtbl->GetDisplayName(item, SIGDN_NORMALDISPLAY, &disp_name)) &&
                    disp_name && disp_name[0] && raw_path[0] &&
                    _wcsnicmp(raw_path, L"http", 4) != 0) {

                    BOOL is_packaged = (wcschr(raw_path, L'!') != NULL) && (wcschr(raw_path, L'\\') == NULL);
                    wchar_t resolved[AS_PATH_CAP] = {0};
                    as_catalog_resolve_known_folder_prefix(raw_path, resolved, ARRAYSIZE(resolved));
                    BOOL is_path = looks_like_fs_path(resolved);

                    const AsShortcutInfo *lnk = find_shortcut_match(&shortcuts, resolved, is_path, raw_path, disp_name);
                    const wchar_t *exe_cand = NULL;
                    if (is_path) {
                        exe_cand = resolved;
                    } else if (lnk && lnk->target[0] && wide_ends_with_ci(lnk->target, L".exe")) {
                        exe_cand = lnk->target;
                    }

                    const wchar_t *junk_target = is_path ? resolved : (lnk ? lnk->target : NULL);
                    if ((show_all_shortcuts || !as_catalog_is_junk(disp_name, junk_target)) &&
                        !seen_contains(&seen, raw_path)) {

                        seen_add(&seen, raw_path);
                        if (exe_cand) seen_add(&seen, exe_cand);
                        if (lnk) {
                            seen_add(&seen, lnk->lnk_path);
                            if (lnk->aumid[0]) seen_add(&seen, lnk->aumid);
                        }

                        AsAppEntry e = {0};
                        swprintf(e.id, ARRAYSIZE(e.id), L"af:%ls", raw_path);
                        lstrcpynW(e.name, disp_name, ARRAYSIZE(e.name));
                        lstrcpynW(e.kind, is_packaged ? L"uwp" : (lnk ? L"lnk" : (is_path ? L"exe" : L"uwp")), ARRAYSIZE(e.kind));

                        if (lnk && !is_packaged) {
                            lstrcpynW(e.launch_target, lnk->lnk_path, ARRAYSIZE(e.launch_target));
                        } else if (is_path) {
                            lstrcpynW(e.launch_target, resolved, ARRAYSIZE(e.launch_target));
                        } else {
                            swprintf(e.launch_target, ARRAYSIZE(e.launch_target), L"shell:AppsFolder\\%ls", raw_path);
                        }

                        if (exe_cand) lstrcpynW(e.exe_path, exe_cand, ARRAYSIZE(e.exe_path));
                        if (is_path) {
                            if (lnk && lnk->aumid[0]) lstrcpynW(e.aumid, lnk->aumid, ARRAYSIZE(e.aumid));
                        } else {
                            lstrcpynW(e.aumid, raw_path, ARRAYSIZE(e.aumid));
                        }
                        if (lnk) {
                            lstrcpynW(e.shortcut_path, lnk->lnk_path, ARRAYSIZE(e.shortcut_path));
                            lstrcpynW(e.args, lnk->args, ARRAYSIZE(e.args));
                            lstrcpynW(e.working_dir, lnk->working_dir, ARRAYSIZE(e.working_dir));
                        }
                        swprintf(e.icon_source, ARRAYSIZE(e.icon_source), L"shell:AppsFolder\\%ls", raw_path);

                        entry_vec_push(&vec, &e);
                    }
                }

                if (disp_name) CoTaskMemFree(disp_name);
                item->lpVtbl->Release(item);
                item = NULL;
            }
            enumerator->lpVtbl->Release(enumerator);
        }
        apps_folder->lpVtbl->Release(apps_folder);
    }

    /* 2. Add Start Menu shortcuts not already covered by shell:AppsFolder */
    for (int i = 0; i < shortcuts.count; i++) {
        const AsShortcutInfo *sc = &shortcuts.items[i];
        wchar_t name[128] = {0};
        file_stem(sc->lnk_path, name, ARRAYSIZE(name));
        if (!name[0]) continue;
        if (!show_all_shortcuts && as_catalog_is_junk(name, sc->target)) continue;

        const wchar_t *key = sc->target[0] ? sc->target : sc->lnk_path;
        if (seen_contains(&seen, sc->lnk_path) ||
            seen_contains(&seen, key) ||
            (sc->aumid[0] && seen_contains(&seen, sc->aumid))) {
            continue;
        }

        BOOL dup_name = FALSE;
        for (int k = 0; k < vec.count; k++) {
            if (_wcsicmp(vec.items[k].name, name) == 0) {
                dup_name = TRUE;
                break;
            }
        }
        if (dup_name) continue;

        seen_add(&seen, key);

        AsAppEntry e = {0};
        swprintf(e.id, ARRAYSIZE(e.id), L"lnk:%ls", sc->lnk_path);
        lstrcpynW(e.name, name, ARRAYSIZE(e.name));
        lstrcpynW(e.kind, L"lnk", ARRAYSIZE(e.kind));
        lstrcpynW(e.launch_target, sc->lnk_path, ARRAYSIZE(e.launch_target));
        if (sc->target[0] && wide_ends_with_ci(sc->target, L".exe")) {
            lstrcpynW(e.exe_path, sc->target, ARRAYSIZE(e.exe_path));
        }
        lstrcpynW(e.aumid, sc->aumid, ARRAYSIZE(e.aumid));
        lstrcpynW(e.shortcut_path, sc->lnk_path, ARRAYSIZE(e.shortcut_path));
        lstrcpynW(e.args, sc->args, ARRAYSIZE(e.args));
        lstrcpynW(e.working_dir, sc->working_dir, ARRAYSIZE(e.working_dir));
        lstrcpynW(e.icon_source, sc->lnk_path, ARRAYSIZE(e.icon_source));

        entry_vec_push(&vec, &e);
    }

    if (vec.count > 1) {
        qsort(vec.items, (size_t)vec.count, sizeof(vec.items[0]), compare_app_entries_zh);
    }

    free(seen.keys);
    free(shortcuts.items);
    *out_entries = vec.items;
    *out_count = vec.count;
    return vec.count > 0;
}

void as_catalog_replace_snapshot(AsAppEntry *entries, int count)
{
    free(g_entries);
    g_entries = entries;
    g_entry_count = entries ? count : 0;
    g_entry_cap = g_entry_count;
}

BOOL as_catalog_refresh(BOOL show_all_shortcuts)
{
    AsAppEntry *snap = NULL;
    int count = 0;
    as_catalog_scan_snapshot(show_all_shortcuts, &snap, &count);
    as_catalog_replace_snapshot(snap, count);
    return g_entry_count > 0;
}

void as_catalog_shutdown(void)
{
    free(g_entries);
    g_entries = NULL;
    g_entry_count = 0;
    g_entry_cap = 0;
}

int as_catalog_count(void)
{
    return g_entry_count;
}

const AsAppEntry *as_catalog_entries(void)
{
    return g_entries;
}

const AsAppEntry *as_catalog_find_by_aumid(const wchar_t *aumid)
{
    if (!aumid || !aumid[0]) return NULL;
    for (int i = 0; i < g_entry_count; i++) {
        if (g_entries[i].aumid[0] && _wcsicmp(g_entries[i].aumid, aumid) == 0) {
            return &g_entries[i];
        }
    }
    return NULL;
}

const AsAppEntry *as_catalog_find_by_exe(const wchar_t *exe_path)
{
    if (!exe_path || !exe_path[0]) return NULL;
    for (int i = 0; i < g_entry_count; i++) {
        if (g_entries[i].exe_path[0] && _wcsicmp(g_entries[i].exe_path, exe_path) == 0) {
            return &g_entries[i];
        }
    }
    return NULL;
}

const AsAppEntry *as_catalog_find_by_name(const wchar_t *name1, const wchar_t *name2)
{
    for (int i = 0; i < g_entry_count; i++) {
        if (name1 && name1[0] && _wcsicmp(g_entries[i].name, name1) == 0) return &g_entries[i];
        if (name2 && name2[0] && _wcsicmp(g_entries[i].name, name2) == 0) return &g_entries[i];
    }
    return NULL;
}

void as_catalog_pin_from_entry(const AsAppEntry *e, AsPinnedApp *out_pin)
{
    if (!e || !out_pin) return;
    memset(out_pin, 0, sizeof(*out_pin));
    swprintf(out_pin->id, ARRAYSIZE(out_pin->id), L"pin:%ls", e->id);
    lstrcpynW(out_pin->name, e->name, ARRAYSIZE(out_pin->name));
    lstrcpynW(out_pin->kind, !_wcsicmp(e->kind, L"uwp") ? L"aumid" : e->kind, ARRAYSIZE(out_pin->kind));
    lstrcpynW(out_pin->target, e->launch_target, ARRAYSIZE(out_pin->target));
    if (!wide_ends_with_ci(e->launch_target, L".lnk")) {
        lstrcpynW(out_pin->args, e->args, ARRAYSIZE(out_pin->args));
    }
    lstrcpynW(out_pin->working_directory, e->working_dir, ARRAYSIZE(out_pin->working_directory));
    lstrcpynW(out_pin->app_user_model_id, e->aumid, ARRAYSIZE(out_pin->app_user_model_id));
    lstrcpynW(out_pin->icon_cache_key, e->icon_source, ARRAYSIZE(out_pin->icon_cache_key));
    out_pin->show_in_launchpad = TRUE;
}

static const AsAppEntry *find_default_browser_entry(void)
{
    wchar_t prog_id[128] = {0};
    DWORD cb = sizeof(prog_id);
    if (RegGetValueW(
            HKEY_CURRENT_USER,
            L"Software\\Microsoft\\Windows\\Shell\\Associations\\UrlAssociations\\https\\UserChoice",
            L"ProgId",
            RRF_RT_REG_SZ,
            NULL,
            prog_id,
            &cb) == ERROR_SUCCESS && prog_id[0]) {

        wchar_t subkey[200];
        if (swprintf(subkey, ARRAYSIZE(subkey), L"%ls\\shell\\open\\command", prog_id) > 0) {
            wchar_t cmd_line[AS_PATH_CAP * 2] = {0};
            DWORD cmd_cb = sizeof(cmd_line);
            if (RegGetValueW(HKEY_CLASSES_ROOT, subkey, NULL, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ,
                    NULL, cmd_line, &cmd_cb) == ERROR_SUCCESS && cmd_line[0]) {
                wchar_t exe[AS_PATH_CAP] = {0};
                if (as_catalog_extract_exe_from_command(cmd_line, exe, ARRAYSIZE(exe))) {
                    const AsAppEntry *found = as_catalog_find_by_exe(exe);
                    if (found) return found;
                }
            }
        }
        if (_wcsnicmp(prog_id, L"MSEdge", 6) == 0) {
            const AsAppEntry *edge = as_catalog_find_by_aumid(L"MSEdge");
            if (!edge) edge = as_catalog_find_by_name(L"Microsoft Edge", NULL);
            if (edge) return edge;
        }
    }

    const AsAppEntry *fallback = as_catalog_find_by_aumid(L"MSEdge");
    if (!fallback) fallback = as_catalog_find_by_name(L"Microsoft Edge", NULL);
    return fallback;
}

static const AsAppEntry *find_notepad_entry(void)
{
    for (int i = 0; i < g_entry_count; i++) {
        if (g_entries[i].aumid[0] && wide_contains_ci(g_entries[i].aumid, L"WindowsNotepad")) {
            return &g_entries[i];
        }
    }
    return as_catalog_find_by_name(L"\x8BB0\x4E8B\x672C", L"Notepad");
}

static BOOL pin_already_present(const AsDockConfig *dock, const AsPinnedApp *cand)
{
    for (int i = 0; i < dock->pinned_count; i++) {
        if (_wcsicmp(dock->pinned[i].id, cand->id) == 0) return TRUE;
        if (cand->app_user_model_id[0] && dock->pinned[i].app_user_model_id[0] &&
            _wcsicmp(dock->pinned[i].app_user_model_id, cand->app_user_model_id) == 0) {
            return TRUE;
        }
        if (cand->target[0] && dock->pinned[i].target[0] &&
            _wcsicmp(dock->pinned[i].target, cand->target) == 0) {
            return TRUE;
        }
    }
    return FALSE;
}

static void insert_pin_at(AsDockConfig *dock, int index, const AsPinnedApp *pin)
{
    if (dock->pinned_count >= AS_MAX_PINNED_APPS) return;
    if (index < 0) index = 0;
    if (index > dock->pinned_count) index = dock->pinned_count;
    for (int i = dock->pinned_count; i > index; i--) {
        dock->pinned[i] = dock->pinned[i - 1];
    }
    dock->pinned[index] = *pin;
    dock->pinned_count++;
}

BOOL as_catalog_resolve_default_pins(AsConfig *cfg)
{
    if (!cfg || cfg->general.first_run_completed) return FALSE;
    if (g_entry_count == 0) return FALSE;

    int insert_pos = 0;
    for (int i = 0; i < cfg->dock.pinned_count; i++) {
        if (_wcsicmp(cfg->dock.pinned[i].id, L"app.explorer") == 0) {
            insert_pos = i + 1;
            break;
        }
    }
    if (insert_pos == 0 && cfg->dock.pinned_count > 0) insert_pos = 1;

    BOOL modified = FALSE;

    const AsAppEntry *browser = find_default_browser_entry();
    if (browser) {
        AsPinnedApp pin;
        as_catalog_pin_from_entry(browser, &pin);
        if (!pin_already_present(&cfg->dock, &pin)) {
            insert_pin_at(&cfg->dock, insert_pos++, &pin);
            modified = TRUE;
        }
    }

    const AsAppEntry *notepad = find_notepad_entry();
    if (notepad) {
        AsPinnedApp pin;
        as_catalog_pin_from_entry(notepad, &pin);
        if (!pin_already_present(&cfg->dock, &pin)) {
            insert_pin_at(&cfg->dock, insert_pos++, &pin);
            modified = TRUE;
        }
    } else {
        wchar_t sys_notepad[AS_PATH_CAP] = {0};
        DWORD len = ExpandEnvironmentStringsW(L"%SystemRoot%\\System32\\notepad.exe", sys_notepad, ARRAYSIZE(sys_notepad));
        if (len > 0 && len < ARRAYSIZE(sys_notepad) && GetFileAttributesW(sys_notepad) != INVALID_FILE_ATTRIBUTES) {
            AsPinnedApp pin = {0};
            lstrcpynW(pin.id, L"app.notepad", ARRAYSIZE(pin.id));
            lstrcpynW(pin.name, L"\x8BB0\x4E8B\x672C", ARRAYSIZE(pin.name));
            lstrcpynW(pin.kind, L"exe", ARRAYSIZE(pin.kind));
            lstrcpynW(pin.target, sys_notepad, ARRAYSIZE(pin.target));
            lstrcpynW(pin.icon_cache_key, sys_notepad, ARRAYSIZE(pin.icon_cache_key));
            pin.show_in_launchpad = TRUE;
            if (!pin_already_present(&cfg->dock, &pin)) {
                insert_pin_at(&cfg->dock, insert_pos++, &pin);
                modified = TRUE;
            }
        }
    }

    cfg->general.first_run_completed = TRUE;
    return modified || TRUE;
}

typedef struct {
    DWORD magic;
    DWORD version;
    DWORD entry_size;
    DWORD show_all;
    DWORD count;
} AsCatalogCacheHeader;

enum {
    AS_CATALOG_CACHE_MAGIC = 0x43415341u, /* 'ASAC' */
    AS_CATALOG_CACHE_VERSION = 1u
};

BOOL as_catalog_save_cache(const wchar_t *cache_path, const AsAppEntry *entries, int count, BOOL show_all_shortcuts)
{
    if (!cache_path || !cache_path[0] || count < 0 || count > 4096) return FALSE;
    if (count > 0 && !entries) return FALSE;

    wchar_t tmp_path[AS_PATH_CAP + 16];
    swprintf(tmp_path, ARRAYSIZE(tmp_path), L"%ls.tmp.%lu", cache_path, (unsigned long)GetCurrentProcessId());

    HANDLE h = CreateFileW(tmp_path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return FALSE;

    AsCatalogCacheHeader hdr;
    hdr.magic = AS_CATALOG_CACHE_MAGIC;
    hdr.version = AS_CATALOG_CACHE_VERSION;
    hdr.entry_size = (DWORD)sizeof(AsAppEntry);
    hdr.show_all = show_all_shortcuts ? 1u : 0u;
    hdr.count = (DWORD)count;

    DWORD wr = 0;
    BOOL ok = WriteFile(h, &hdr, (DWORD)sizeof(hdr), &wr, NULL) && wr == sizeof(hdr);
    if (ok && count > 0) {
        DWORD body_bytes = (DWORD)((size_t)count * sizeof(AsAppEntry));
        ok = WriteFile(h, entries, body_bytes, &wr, NULL) && wr == body_bytes;
    }
    CloseHandle(h);

    if (!ok) {
        DeleteFileW(tmp_path);
        return FALSE;
    }
    if (!MoveFileExW(tmp_path, cache_path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(tmp_path);
        return FALSE;
    }
    return TRUE;
}

BOOL as_catalog_load_cache(const wchar_t *cache_path, BOOL expected_show_all, AsAppEntry **out_entries, int *out_count)
{
    if (out_entries) *out_entries = NULL;
    if (out_count) *out_count = 0;
    if (!cache_path || !cache_path[0] || !out_entries || !out_count) return FALSE;

    HANDLE h = CreateFileW(cache_path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE,
        NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return FALSE;

    AsCatalogCacheHeader hdr = {0};
    DWORD rd = 0;
    if (!ReadFile(h, &hdr, (DWORD)sizeof(hdr), &rd, NULL) || rd != sizeof(hdr) ||
        hdr.magic != AS_CATALOG_CACHE_MAGIC ||
        hdr.version != AS_CATALOG_CACHE_VERSION ||
        hdr.entry_size != (DWORD)sizeof(AsAppEntry) ||
        hdr.show_all != (expected_show_all ? 1u : 0u) ||
        hdr.count > 4096u) {
        CloseHandle(h);
        return FALSE;
    }

    if (hdr.count == 0) {
        CloseHandle(h);
        return TRUE;
    }

    size_t body_bytes = (size_t)hdr.count * sizeof(AsAppEntry);
    AsAppEntry *arr = (AsAppEntry *)malloc(body_bytes);
    if (!arr) {
        CloseHandle(h);
        return FALSE;
    }

    BOOL ok = ReadFile(h, arr, (DWORD)body_bytes, &rd, NULL) && rd == (DWORD)body_bytes;
    CloseHandle(h);
    if (!ok) {
        free(arr);
        return FALSE;
    }

    /* Guarantee NUL termination on strings in case of external tampering */
    for (DWORD i = 0; i < hdr.count; i++) {
        arr[i].id[ARRAYSIZE(arr[i].id) - 1] = 0;
        arr[i].name[ARRAYSIZE(arr[i].name) - 1] = 0;
        arr[i].kind[ARRAYSIZE(arr[i].kind) - 1] = 0;
        arr[i].launch_target[ARRAYSIZE(arr[i].launch_target) - 1] = 0;
        arr[i].exe_path[ARRAYSIZE(arr[i].exe_path) - 1] = 0;
        arr[i].aumid[ARRAYSIZE(arr[i].aumid) - 1] = 0;
        arr[i].shortcut_path[ARRAYSIZE(arr[i].shortcut_path) - 1] = 0;
        arr[i].args[ARRAYSIZE(arr[i].args) - 1] = 0;
        arr[i].working_dir[ARRAYSIZE(arr[i].working_dir) - 1] = 0;
        arr[i].icon_source[ARRAYSIZE(arr[i].icon_source) - 1] = 0;
    }

    *out_entries = arr;
    *out_count = (int)hdr.count;
    return TRUE;
}
