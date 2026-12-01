#include "login_items.h"
extern "C" {
#include "shortcut_reader.h"
#include "app_catalog.h"
}
#include <objbase.h>
#include <propkey.h>
#include <shellapi.h>
#include <shlobj.h>
#include <stdio.h>
#include <wchar.h>

static const wchar_t k_marker[] = L"AquaShell Dock login item";
static const PROPERTYKEY k_appid = {{0x9f4c2855,0x9f79,0x4b39,
    {0xa8,0xd0,0xe1,0xd4,0x2d,0xe1,0xd5,0xf3}},5};

static const wchar_t *effective_path(const AsLoginItem *item)
{
    return item->exe[0] ? item->exe : item->target;
}

static BOOL valid_item(const AsLoginItem *item)
{
    if (!item || !item->target[0]) return FALSE;
    if (!_wcsnicmp(item->target, L"shell:AppsFolder\\", 17)) return item->aumid[0] != 0;
    const wchar_t *path = effective_path(item);
    const wchar_t *ext = wcsrchr(path, L'.');
    return ext && (!_wcsicmp(ext, L".exe") || !_wcsicmp(ext, L".lnk"));
}

static BOOL own_path(const AsLoginItem *item, const wchar_t *directory, wchar_t *out, int cap)
{
    const wchar_t *identity = item->aumid[0] ? item->aumid : effective_path(item);
    wchar_t folded[AS_PATH_CAP];
    lstrcpynW(folded, identity, ARRAYSIZE(folded));
    CharLowerBuffW(folded, static_cast<DWORD>(wcslen(folded)));
    UINT64 hash = 14695981039346656037ULL;
    for (const wchar_t *p = folded; *p; p++) hash = (hash ^ static_cast<UINT16>(*p)) * 1099511628211ULL;
    hash *= 1099511628211ULL;
    for (const wchar_t *p = item->args; *p; p++) hash = (hash ^ static_cast<UINT16>(*p)) * 1099511628211ULL;
    return swprintf(out, cap, L"%ls\\AquaShell-%016llx.lnk", directory, static_cast<unsigned long long>(hash)) > 0;
}

static IShellLinkW *new_link()
{
    IShellLinkW *link = nullptr;
    CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW, reinterpret_cast<void **>(&link));
    return link;
}

static BOOL is_ours(const wchar_t *path)
{
    IShellLinkW *link = new_link();
    if (!link) return FALSE;
    IPersistFile *file = nullptr;
    wchar_t desc[96] = {};
    BOOL ours = SUCCEEDED(link->QueryInterface(IID_IPersistFile, reinterpret_cast<void **>(&file))) &&
        SUCCEEDED(file->Load(path, STGM_READ)) && SUCCEEDED(link->GetDescription(desc, ARRAYSIZE(desc))) &&
        !wcscmp(desc, k_marker);
    if (file) file->Release();
    link->Release();
    return ours;
}

static BOOL path_matches(const AsLoginItem *item, const wchar_t *path)
{
    wchar_t expanded[AS_PATH_CAP];
    DWORD n = ExpandEnvironmentStringsW(path, expanded, ARRAYSIZE(expanded));
    return n && n < ARRAYSIZE(expanded) && !_wcsicmp(expanded, effective_path(item));
}

static BOOL registry_starts(const AsLoginItem *item)
{
    HKEY key;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run",
            0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) return FALSE;
    BOOL found = FALSE;
    for (DWORD i = 0; i < 256 && !found; i++) {
        wchar_t name[512], command[AS_PATH_CAP * 2];
        DWORD name_n = ARRAYSIZE(name), bytes = sizeof(command), type = 0;
        LONG rc = RegEnumValueW(key, i, name, &name_n, nullptr, &type, reinterpret_cast<BYTE *>(command), &bytes);
        if (rc == ERROR_NO_MORE_ITEMS) break;
        if (rc != ERROR_SUCCESS || (type != REG_SZ && type != REG_EXPAND_SZ)) continue;
        command[ARRAYSIZE(command) - 1] = 0;
        if (bytes / sizeof(wchar_t) < ARRAYSIZE(command)) command[bytes / sizeof(wchar_t)] = 0;
        wchar_t exe[AS_PATH_CAP];
        found = as_catalog_extract_exe_from_command(command, exe, ARRAYSIZE(exe)) && path_matches(item, exe);
    }
    RegCloseKey(key);
    return found;
}

static AsLoginState query_directory(const AsLoginItem *item, const wchar_t *directory)
{
    wchar_t our[AS_PATH_CAP], pattern[AS_PATH_CAP];
    if (!valid_item(item) || !own_path(item, directory, our, ARRAYSIZE(our))) return AS_LOGIN_UNAVAILABLE;
    if (GetFileAttributesW(our) != INVALID_FILE_ATTRIBUTES && is_ours(our)) return AS_LOGIN_OWNED;
    if (swprintf(pattern, ARRAYSIZE(pattern), L"%ls\\*.lnk", directory) < 0) return AS_LOGIN_UNAVAILABLE;
    WIN32_FIND_DATAW found;
    HANDLE search = FindFirstFileW(pattern, &found);
    if (search == INVALID_HANDLE_VALUE) return AS_LOGIN_OFF;
    BOOL external = FALSE;
    do {
        if (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        wchar_t path[AS_PATH_CAP];
        if (swprintf(path, ARRAYSIZE(path), L"%ls\\%ls", directory, found.cFileName) < 0) continue;
        AsShortcutInfo shortcut;
        if (!as_shortcut_read_lnk(path, &shortcut)) continue;
        if (item->aumid[0] && shortcut.aumid[0]) external = !_wcsicmp(item->aumid, shortcut.aumid);
        else external = shortcut.target[0] && path_matches(item, shortcut.target);
    } while (!external && FindNextFileW(search, &found));
    FindClose(search);
    return external ? AS_LOGIN_EXTERNAL : AS_LOGIN_OFF;
}

static BOOL write_link(const AsLoginItem *item, const wchar_t *path)
{
    IShellLinkW *link = new_link();
    if (!link) return FALSE;
    BOOL shell = !_wcsnicmp(item->target, L"shell:AppsFolder\\", 17);
    HRESULT hr;
    if (shell) {
        PIDLIST_ABSOLUTE id = nullptr;
        hr = SHParseDisplayName(item->target, nullptr, &id, 0, nullptr);
        if (SUCCEEDED(hr)) hr = link->SetIDList(id);
        CoTaskMemFree(id);
    } else {
        wchar_t expanded[AS_PATH_CAP];
        DWORD n = ExpandEnvironmentStringsW(effective_path(item), expanded, ARRAYSIZE(expanded));
        hr = link->SetPath(n && n < ARRAYSIZE(expanded) ? expanded : effective_path(item));
    }
    if (SUCCEEDED(hr) && item->args[0] && !shell) hr = link->SetArguments(item->args);
    if (SUCCEEDED(hr) && item->working_dir[0] && !shell) hr = link->SetWorkingDirectory(item->working_dir);
    if (SUCCEEDED(hr)) hr = link->SetDescription(k_marker);
    if (SUCCEEDED(hr) && item->aumid[0]) {
        IPropertyStore *store = nullptr;
        hr = link->QueryInterface(IID_IPropertyStore, reinterpret_cast<void **>(&store));
        if (SUCCEEDED(hr)) {
            PROPVARIANT value = {};
            value.vt = VT_LPWSTR;
            value.pwszVal = const_cast<wchar_t *>(item->aumid);
            hr = store->SetValue(k_appid, value);
            if (SUCCEEDED(hr)) hr = store->Commit();
            store->Release();
        }
    }
    IPersistFile *file = nullptr;
    if (SUCCEEDED(hr)) hr = link->QueryInterface(IID_IPersistFile, reinterpret_cast<void **>(&file));
    if (SUCCEEDED(hr)) hr = file->Save(path, FALSE);
    if (file) file->Release();
    link->Release();
    return SUCCEEDED(hr);
}

static BOOL set_directory(const AsLoginItem *item, const wchar_t *directory, BOOL enabled)
{
    wchar_t path[AS_PATH_CAP], temporary[AS_PATH_CAP];
    if (!valid_item(item) || !own_path(item, directory, path, ARRAYSIZE(path))) return FALSE;
    if (GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES) {
        if (!is_ours(path)) return FALSE;
        return enabled || DeleteFileW(path);
    }
    if (!enabled) return TRUE;
    if (swprintf(temporary, ARRAYSIZE(temporary), L"%ls.%lu.tmp", path,
            static_cast<unsigned long>(GetCurrentProcessId())) < 0) return FALSE;
    BOOL ok = write_link(item, temporary) && MoveFileExW(temporary, path, MOVEFILE_WRITE_THROUGH);
    if (!ok) DeleteFileW(temporary);
    return ok;
}

static AsLoginItem resolve_shortcut(const AsLoginItem *item)
{
    AsLoginItem out = *item;
    const wchar_t *ext = wcsrchr(item->target, L'.');
    AsShortcutInfo shortcut;
    if (ext && !_wcsicmp(ext, L".lnk") && as_shortcut_read_lnk(item->target, &shortcut)) {
        if (shortcut.target[0]) lstrcpynW(out.exe, shortcut.target, ARRAYSIZE(out.exe));
        if (!out.args[0]) lstrcpynW(out.args, shortcut.args, ARRAYSIZE(out.args));
        if (!out.working_dir[0]) lstrcpynW(out.working_dir, shortcut.working_dir, ARRAYSIZE(out.working_dir));
        if (!out.aumid[0]) lstrcpynW(out.aumid, shortcut.aumid, ARRAYSIZE(out.aumid));
    }
    return out;
}

extern "C" AsLoginState as_login_item_query(const AsLoginItem *item)
{
    if (!valid_item(item)) return AS_LOGIN_UNAVAILABLE;
    PWSTR directory = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_Startup, 0, nullptr, &directory))) return AS_LOGIN_UNAVAILABLE;
    AsLoginItem resolved = resolve_shortcut(item);
    AsLoginState result = query_directory(&resolved, directory);
    CoTaskMemFree(directory);
    if (result == AS_LOGIN_OFF && registry_starts(&resolved)) result = AS_LOGIN_EXTERNAL;
    return result;
}

extern "C" BOOL as_login_item_set(const AsLoginItem *item, BOOL enabled)
{
    AsLoginState state = as_login_item_query(item);
    if (state == AS_LOGIN_UNAVAILABLE || state == AS_LOGIN_EXTERNAL) return FALSE;
    PWSTR directory = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_Startup, 0, nullptr, &directory))) return FALSE;
    AsLoginItem resolved = resolve_shortcut(item);
    BOOL ok = set_directory(&resolved, directory, enabled);
    CoTaskMemFree(directory);
    return ok;
}

extern "C" BOOL as_login_item_selftest(const wchar_t *directory)
{
    AsLoginItem item = {};
    if (!GetSystemDirectoryW(item.target, ARRAYSIZE(item.target) - 16)) return FALSE;
    wcscat(item.target, L"\\notepad.exe");
    lstrcpynW(item.aumid, L"AquaShell.SelfTest.Notepad", ARRAYSIZE(item.aumid));
    wchar_t path[AS_PATH_CAP];
    if (!own_path(&item, directory, path, ARRAYSIZE(path)) ||
        query_directory(&item, directory) != AS_LOGIN_OFF) return FALSE;
    BOOL written = set_directory(&item, directory, TRUE);
    AsShortcutInfo link;
    BOOL match = written && query_directory(&item, directory) == AS_LOGIN_OWNED &&
        as_shortcut_read_lnk(path, &link) && !_wcsicmp(link.aumid, item.aumid);
    return set_directory(&item, directory, FALSE) && match && query_directory(&item, directory) == AS_LOGIN_OFF;
}
