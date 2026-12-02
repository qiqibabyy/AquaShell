#include "pin_resolve_shell.h"
#include "app_catalog.h"
#include "shortcut_reader.h"
#include "window_scan.h"
#include "../core/paths.h"
#include <objbase.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <propsys.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

/* PKEY_AppUserModel_ID = {9F4C2855-9F79-4B39-A8D0-E1D42DE1D5F3}, 5 */
static const PROPERTYKEY k_pkey_aumid = {
    { 0x9F4C2855u, 0x9F79u, 0x4B39u, { 0xA8u, 0xD0u, 0xE1u, 0xD4u, 0x2Du, 0xE1u, 0xD5u, 0xF3u } },
    5u
};

static const wchar_t k_apps_folder_parse[] = L"::{4234D49B-0245-4DF3-B780-3893943456E1}\\";
static const wchar_t k_apps_folder_shell[] = L"shell:AppsFolder\\";

static void file_stem(const wchar_t *path, wchar_t *out, size_t cap)
{
    const wchar_t *base = wcsrchr(path, L'\\');
    base = base ? base + 1 : path;
    lstrcpynW(out, base, (int)cap);
    wchar_t *dot = wcsrchr(out, L'.');
    if (dot && dot > out) *dot = 0;
}

static void lower_id(const wchar_t *prefix, const wchar_t *value, wchar_t *out, size_t cap)
{
    as_pin_make_identity(prefix, value, out, cap);
    if (!out[0]) lstrcpynW(out, prefix, (int)cap);
}

static BOOL path_is_directory(const wchar_t *path)
{
    DWORD attrs = GetFileAttributesW(path);
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

static BOOL path_is_unc(const wchar_t *path)
{
    return path && path[0] == L'\\' && path[1] == L'\\';
}

static void finish_candidate(AsPinCandidate *out, AsPinClass cls)
{
    out->cls = cls;
    as_pin_set_zone(&out->pin, cls);
    if (!out->identity[0]) as_pin_identity_for_pin(&out->pin, out->identity, ARRAYSIZE(out->identity));
    if (!out->pin.id[0]) lstrcpynW(out->pin.id, out->identity, ARRAYSIZE(out->pin.id));
    if (!out->pin.icon_cache_key[0]) lstrcpynW(out->pin.icon_cache_key, out->pin.target, ARRAYSIZE(out->pin.icon_cache_key));
}

static BOOL item_string(IShellItem *item, SIGDN form, wchar_t *out, size_t cap)
{
    out[0] = 0;
    PWSTR s = NULL;
    if (FAILED(item->lpVtbl->GetDisplayName(item, form, &s)) || !s) return FALSE;
    lstrcpynW(out, s, (int)cap);
    CoTaskMemFree(s);
    return out[0] != 0;
}

static BOOL item_aumid(IShellItem *item, wchar_t *out, size_t cap)
{
    out[0] = 0;
    IShellItem2 *item2 = NULL;
    if (FAILED(item->lpVtbl->QueryInterface(item, &IID_IShellItem2, (void **)&item2)) || !item2) return FALSE;
    PWSTR s = NULL;
    if (SUCCEEDED(item2->lpVtbl->GetString(item2, &k_pkey_aumid, &s)) && s) {
        lstrcpynW(out, s, (int)cap);
        CoTaskMemFree(s);
    }
    item2->lpVtbl->Release(item2);
    return out[0] != 0;
}

/* Win32 apps in the Start menu often carry an AUMID like "{KNOWNFOLDERID}\Vendor\App.exe". */
static BOOL known_folder_aumid_path(const wchar_t *aumid, wchar_t *out, size_t cap)
{
    out[0] = 0;
    if (!aumid || aumid[0] != L'{') return FALSE;
    const wchar_t *close = wcschr(aumid, L'}');
    if (!close || close[1] != L'\\' || close - aumid > 40) return FALSE;
    wchar_t guid_text[48];
    swprintf(guid_text, ARRAYSIZE(guid_text), L"%.*ls", (int)(close - aumid + 1), aumid);
    GUID folder;
    if (FAILED(CLSIDFromString(guid_text, &folder))) return FALSE;
    PWSTR base = NULL;
    if (FAILED(SHGetKnownFolderPath(&folder, KF_FLAG_DONT_VERIFY, NULL, &base)) || !base) return FALSE;
    swprintf(out, cap, L"%ls%ls", base, close + 1);
    CoTaskMemFree(base);
    return GetFileAttributesW(out) != INVALID_FILE_ATTRIBUTES;
}

static BOOL resolve_store_app(const wchar_t *aumid, const wchar_t *display, AsPinCandidate *out)
{
    const AsAppEntry *entry = as_catalog_find_by_aumid(aumid);
    if (entry) {
        as_catalog_pin_from_entry(entry, &out->pin);
        if (display && display[0]) lstrcpynW(out->pin.name, display, ARRAYSIZE(out->pin.name));
        finish_candidate(out, AS_PIN_CLASS_APP);
        return TRUE;
    }
    wchar_t exe[AS_PATH_CAP];
    if (known_folder_aumid_path(aumid, exe, ARRAYSIZE(exe)) && as_pin_is_program_extension(exe) &&
        as_apps_build_pin_from_file(exe, &out->pin)) {
        if (display && display[0]) lstrcpynW(out->pin.name, display, ARRAYSIZE(out->pin.name));
        lstrcpynW(out->pin.kind, L"exe", ARRAYSIZE(out->pin.kind));
        lower_id(L"exe", exe, out->identity, ARRAYSIZE(out->identity));
        finish_candidate(out, AS_PIN_CLASS_APP);
        return TRUE;
    }
    lstrcpynW(out->pin.kind, L"aumid", ARRAYSIZE(out->pin.kind));
    swprintf(out->pin.id, ARRAYSIZE(out->pin.id), L"pin:uwp:%ls", aumid);
    swprintf(out->pin.target, ARRAYSIZE(out->pin.target), L"%ls%ls", k_apps_folder_shell, aumid);
    lstrcpynW(out->pin.app_user_model_id, aumid, ARRAYSIZE(out->pin.app_user_model_id));
    lstrcpynW(out->pin.name, display && display[0] ? display : aumid, ARRAYSIZE(out->pin.name));
    lstrcpynW(out->pin.icon_cache_key, out->pin.target, ARRAYSIZE(out->pin.icon_cache_key));
    out->pin.show_in_launchpad = TRUE;
    finish_candidate(out, AS_PIN_CLASS_APP);
    return TRUE;
}

static void fill_file_pin(AsPinCandidate *out, const wchar_t *path, const wchar_t *kind, const wchar_t *name)
{
    lower_id(L"file", path, out->pin.id, ARRAYSIZE(out->pin.id));
    lstrcpynW(out->pin.kind, kind, ARRAYSIZE(out->pin.kind));
    lstrcpynW(out->pin.target, path, ARRAYSIZE(out->pin.target));
    lstrcpynW(out->pin.name, name, ARRAYSIZE(out->pin.name));
    lstrcpynW(out->pin.icon_cache_key, path, ARRAYSIZE(out->pin.icon_cache_key));
    out->pin.show_in_launchpad = TRUE;
}

BOOL as_pin_prepare_shortcut(AsPinnedApp *pin, BOOL *copied)
{
    if (copied) *copied = FALSE;
    const wchar_t *ext = PathFindExtensionW(pin->target);
    wchar_t url[AS_PATH_CAP];
    if (!((_wcsicmp(pin->kind, L"lnk") == 0 && _wcsicmp(ext, L".lnk") == 0) ||
          (_wcsicmp(pin->kind, L"url") == 0 && !as_pin_normalize_url(pin->target, url, ARRAYSIZE(url)) &&
           (_wcsicmp(ext, L".url") == 0 || _wcsicmp(ext, L".website") == 0)) ||
          (_wcsicmp(pin->kind, L"appref-ms") == 0 && _wcsicmp(ext, L".appref-ms") == 0))) {
        return TRUE;
    }

    wchar_t source[AS_PATH_CAP], dir[AS_PATH_CAP], dest[AS_PATH_CAP];
    DWORD len = ExpandEnvironmentStringsW(pin->target, source, ARRAYSIZE(source));
    if (!len || len > ARRAYSIZE(source) || !as_paths_pin_shortcuts_dir(dir, ARRAYSIZE(dir), FALSE)) return FALSE;

    size_t dir_len = wcslen(dir);
    if (_wcsnicmp(source, dir, dir_len) == 0 && source[dir_len] == L'\\' &&
        !wcspbrk(source + dir_len + 1, L"\\/")) return TRUE;

    DWORD attrs = GetFileAttributesW(source);
    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_DIRECTORY)) return FALSE;
    if (!as_paths_pin_shortcuts_dir(dir, ARRAYSIZE(dir), TRUE)) return FALSE;

    GUID guid;
    wchar_t name[40];
    if (FAILED(CoCreateGuid(&guid)) || !StringFromGUID2(&guid, name, ARRAYSIZE(name))) return FALSE;
    int n = swprintf(dest, ARRAYSIZE(dest), L"%ls\\%ls%ls", dir, name, ext);
    if (n <= 0 || n >= (int)ARRAYSIZE(dest) || !CopyFileW(source, dest, TRUE)) return FALSE;

    if (!pin->icon_cache_key[0] || _wcsicmp(pin->icon_cache_key, pin->target) == 0 ||
        _wcsicmp(pin->icon_cache_key, source) == 0) {
        lstrcpynW(pin->icon_cache_key, dest, ARRAYSIZE(pin->icon_cache_key));
    }
    lstrcpynW(pin->target, dest, ARRAYSIZE(pin->target));
    if (copied) *copied = TRUE;
    return TRUE;
}

static BOOL resolve_shortcut(const wchar_t *lnk, AsPinCandidate *out)
{
    wchar_t stem[128];
    file_stem(lnk, stem, ARRAYSIZE(stem));
    fill_file_pin(out, lnk, L"lnk", stem);

    AsShortcutInfo sc;
    if (!as_shortcut_read_lnk(lnk, &sc)) {
        out->target_missing = TRUE;
        lower_id(L"file", lnk, out->identity, ARRAYSIZE(out->identity));
        finish_candidate(out, AS_PIN_CLASS_APP);
        return TRUE;
    }
    if (sc.aumid[0]) {
        lstrcpynW(out->pin.app_user_model_id, sc.aumid, ARRAYSIZE(out->pin.app_user_model_id));
        lower_id(L"aumid", sc.aumid, out->identity, ARRAYSIZE(out->identity));
        finish_candidate(out, AS_PIN_CLASS_APP);
        return TRUE;
    }
    if (!sc.target[0]) {
        /* Advertised (MSI) or virtual-item shortcuts: launch the .lnk itself */
        lower_id(L"file", lnk, out->identity, ARRAYSIZE(out->identity));
        finish_candidate(out, AS_PIN_CLASS_APP);
        return TRUE;
    }
    BOOL unc = path_is_unc(sc.target);
    DWORD attrs = unc ? FILE_ATTRIBUTE_NORMAL : GetFileAttributesW(sc.target);
    if (attrs == INVALID_FILE_ATTRIBUTES) {
        out->target_missing = TRUE;
        lower_id(L"file", lnk, out->identity, ARRAYSIZE(out->identity));
        finish_candidate(out, AS_PIN_CLASS_APP);
        return TRUE;
    }
    if (!unc && (attrs & FILE_ATTRIBUTE_DIRECTORY)) {
        lower_id(L"file", sc.target, out->identity, ARRAYSIZE(out->identity));
        finish_candidate(out, AS_PIN_CLASS_FOLDER);
        return TRUE;
    }
    if (as_pin_is_program_extension(sc.target)) {
        lower_id(L"exe", sc.target, out->identity, ARRAYSIZE(out->identity));
        finish_candidate(out, AS_PIN_CLASS_APP);
        return TRUE;
    }
    lower_id(L"file", sc.target, out->identity, ARRAYSIZE(out->identity));
    finish_candidate(out, AS_PIN_CLASS_DOCUMENT);
    return TRUE;
}

static BOOL resolve_url_file(const wchar_t *path, AsPinCandidate *out)
{
    wchar_t stem[128];
    file_stem(path, stem, ARRAYSIZE(stem));
    fill_file_pin(out, path, L"url", stem);
    out->pin.show_in_launchpad = FALSE;
    wchar_t url[AS_PATH_CAP] = {0};
    wchar_t norm[AS_PATH_CAP];
    GetPrivateProfileStringW(L"InternetShortcut", L"URL", L"", url, ARRAYSIZE(url), path);
    if (url[0] && as_pin_normalize_url(url, norm, ARRAYSIZE(norm))) {
        swprintf(out->identity, ARRAYSIZE(out->identity), L"url:%ls", norm);
    } else {
        lower_id(L"file", path, out->identity, ARRAYSIZE(out->identity));
    }
    finish_candidate(out, AS_PIN_CLASS_URL);
    return TRUE;
}

static BOOL resolve_program(const wchar_t *path, AsPinCandidate *out)
{
    const wchar_t *ext = wcsrchr(path, L'.');
    if (ext && (_wcsicmp(ext, L".exe") == 0 || _wcsicmp(ext, L".appref-ms") == 0)) {
        if (!as_apps_build_pin_from_file(path, &out->pin)) return FALSE;
    } else {
        wchar_t stem[128];
        file_stem(path, stem, ARRAYSIZE(stem));
        fill_file_pin(out, path, L"exe", stem);
        const wchar_t *sep = wcsrchr(path, L'\\');
        if (sep && sep > path) {
            size_t n = (size_t)(sep - path);
            if (n >= ARRAYSIZE(out->pin.working_directory)) n = ARRAYSIZE(out->pin.working_directory) - 1;
            wcsncpy(out->pin.working_directory, path, n);
            out->pin.working_directory[n] = 0;
        }
    }
    lower_id(L"exe", path, out->identity, ARRAYSIZE(out->identity));
    finish_candidate(out, AS_PIN_CLASS_APP);
    return TRUE;
}

static BOOL resolve_filesystem_path(const wchar_t *path, const wchar_t *display, AsPinCandidate *out)
{
    AsPinClass cls = as_pin_class_for_path(path, path_is_directory(path));
    const wchar_t *ext = wcsrchr(path, L'.');
    if (cls == AS_PIN_CLASS_FOLDER) {
        wchar_t name[128];
        if (display && display[0]) lstrcpynW(name, display, ARRAYSIZE(name));
        else file_stem(path, name, ARRAYSIZE(name));
        fill_file_pin(out, path, L"folder", name);
        finish_candidate(out, AS_PIN_CLASS_FOLDER);
        return TRUE;
    }
    if (ext && _wcsicmp(ext, L".lnk") == 0) return resolve_shortcut(path, out);
    if (cls == AS_PIN_CLASS_URL) return resolve_url_file(path, out);
    if (cls == AS_PIN_CLASS_APP) return resolve_program(path, out);
    if (cls == AS_PIN_CLASS_UNSUPPORTED) return FALSE;
    wchar_t name[128];
    if (display && display[0]) lstrcpynW(name, display, ARRAYSIZE(name));
    else file_stem(path, name, ARRAYSIZE(name));
    fill_file_pin(out, path, L"document", name);
    finish_candidate(out, AS_PIN_CLASS_DOCUMENT);
    return TRUE;
}

BOOL as_pin_resolve_item(IShellItem *item, AsPinCandidate *out)
{
    if (!item || !out) return FALSE;
    memset(out, 0, sizeof(*out));

    SFGAOF attrs = 0;
    item->lpVtbl->GetAttributes(item, SFGAO_FOLDER | SFGAO_FILESYSTEM, &attrs);
    wchar_t display[128];
    item_string(item, SIGDN_NORMALDISPLAY, display, ARRAYSIZE(display));

    wchar_t path[AS_PATH_CAP];
    if ((attrs & SFGAO_FILESYSTEM) && item_string(item, SIGDN_FILESYSPATH, path, ARRAYSIZE(path))) {
        return resolve_filesystem_path(path, display, out);
    }

    wchar_t parse[AS_PATH_CAP];
    if (!item_string(item, SIGDN_DESKTOPABSOLUTEPARSING, parse, ARRAYSIZE(parse))) return FALSE;

    wchar_t aumid[160];
    const size_t apps_len = ARRAYSIZE(k_apps_folder_parse) - 1;
    const size_t shell_len = ARRAYSIZE(k_apps_folder_shell) - 1;
    if (item_aumid(item, aumid, ARRAYSIZE(aumid))) return resolve_store_app(aumid, display, out);
    if (_wcsnicmp(parse, k_apps_folder_parse, apps_len) == 0 && parse[apps_len]) {
        return resolve_store_app(parse + apps_len, display, out);
    }
    if (_wcsnicmp(parse, k_apps_folder_shell, shell_len) == 0 && parse[shell_len]) {
        return resolve_store_app(parse + shell_len, display, out);
    }

    lower_id(L"pidl", parse, out->pin.id, ARRAYSIZE(out->pin.id));
    lstrcpynW(out->pin.kind, L"shellitem", ARRAYSIZE(out->pin.kind));
    lstrcpynW(out->pin.target, parse, ARRAYSIZE(out->pin.target));
    lstrcpynW(out->pin.name, display[0] ? display : parse, ARRAYSIZE(out->pin.name));
    lstrcpynW(out->pin.icon_cache_key, parse, ARRAYSIZE(out->pin.icon_cache_key));
    lower_id(L"pidl", parse, out->identity, ARRAYSIZE(out->identity));
    finish_candidate(out, (attrs & SFGAO_FOLDER) ? AS_PIN_CLASS_FOLDER : AS_PIN_CLASS_DOCUMENT);
    return TRUE;
}

BOOL as_pin_resolve_parsing_name(const wchar_t *parsing_name, AsPinCandidate *out)
{
    if (!parsing_name || !parsing_name[0] || !out) return FALSE;
    IShellItem *item = NULL;
    if (FAILED(SHCreateItemFromParsingName(parsing_name, NULL, &IID_IShellItem, (void **)&item)) || !item) {
        memset(out, 0, sizeof(*out));
        return FALSE;
    }
    BOOL ok = as_pin_resolve_item(item, out);
    item->lpVtbl->Release(item);
    return ok;
}

BOOL as_pin_resolve_url(const wchar_t *url, const wchar_t *title, AsPinCandidate *out)
{
    if (!as_pin_build_url_candidate(url, title, out)) return FALSE;
    wchar_t browser[AS_PATH_CAP];
    DWORD len = ARRAYSIZE(browser);
    const wchar_t *scheme = _wcsnicmp(out->pin.target, L"http:", 5) == 0 ? L"http" : L"https";
    if (SUCCEEDED(AssocQueryStringW(ASSOCF_IS_PROTOCOL, ASSOCSTR_EXECUTABLE, scheme, L"open", browser, &len)) &&
        browser[0]) {
        lstrcpynW(out->pin.icon_cache_key, browser, ARRAYSIZE(out->pin.icon_cache_key));
    }
    return TRUE;
}
