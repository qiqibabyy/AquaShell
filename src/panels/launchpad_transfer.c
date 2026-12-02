#include "launchpad_store.h"
#include "../core/log.h"
#include <objbase.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlguid.h>
#include <shlwapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

static BOOL shortcut_extension(const wchar_t *path)
{
    const wchar_t *ext = PathFindExtensionW(path);
    return !_wcsicmp(ext, L".lnk") || !_wcsicmp(ext, L".url") || !_wcsicmp(ext, L".appref-ms");
}

static BOOL full_path(const wchar_t *path, wchar_t *out)
{
    if (!path || !path[0]) return FALSE;
    DWORD n = GetFullPathNameW(path, AS_PATH_CAP, out, NULL);
    return n > 0 && n < AS_PATH_CAP;
}

static BOOL plain_directory(const wchar_t *path)
{
    DWORD attrs = GetFileAttributesW(path);
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) &&
        !(attrs & FILE_ATTRIBUTE_REPARSE_POINT);
}

BOOL as_launchpad_is_desktop_shortcut(const wchar_t *desktop, const wchar_t *file)
{
    wchar_t dir[AS_PATH_CAP], path[AS_PATH_CAP];
    if (!full_path(desktop, dir) || !full_path(file, path) ||
        !(plain_directory(path) || shortcut_extension(path))) return FALSE;
    wchar_t *last = wcsrchr(path, L'\\');
    if (!last || !last[1]) return FALSE;
    *last = 0;
    PathRemoveBackslashW(dir);
    return _wcsicmp(path, dir) == 0;
}

static BOOL private_root(const wchar_t *store, wchar_t *root)
{
    if (!full_path(store, root)) return FALSE;
    wchar_t *last = wcsrchr(root, L'\\');
    const wchar_t leaf[] = L"\\launchpad-shortcuts";
    if (!last || (size_t)(last - root) + ARRAYSIZE(leaf) > AS_PATH_CAP) return FALSE;
    wcscpy(last, leaf);
    return TRUE;
}

static BOOL make_private_path(const wchar_t *store, const wchar_t *name, wchar_t *dir, wchar_t *file)
{
    wchar_t root[AS_PATH_CAP], guid_text[40];
    GUID guid;
    if (!private_root(store, root) ||
        FAILED(CoCreateGuid(&guid)) || !StringFromGUID2(&guid, guid_text, ARRAYSIZE(guid_text))) return FALSE;
    int dn = swprintf(dir, AS_PATH_CAP, L"%ls\\%ls", root, guid_text);
    if (dn <= 0 || dn >= AS_PATH_CAP) return FALSE;
    int fn = swprintf(file, AS_PATH_CAP, L"%ls\\%ls", dir, name);
    if (fn <= 0 || fn >= AS_PATH_CAP) return FALSE;
    if (!CreateDirectoryW(root, NULL) && GetLastError() != ERROR_ALREADY_EXISTS) return FALSE;
    return CreateDirectoryW(dir, NULL);
}

static void discard_private_file(const wchar_t *file, const wchar_t *dir)
{
    DeleteFileW(file);
    RemoveDirectoryW(dir);
}

static HANDLE open_source(const wchar_t *path, DWORD access, BY_HANDLE_FILE_INFORMATION *info)
{
    DWORD share = FILE_SHARE_READ | (access & DELETE ? 0 : FILE_SHARE_DELETE);
    HANDLE h = CreateFileW(path, access | FILE_READ_ATTRIBUTES,
        share, NULL, OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (h != INVALID_HANDLE_VALUE &&
        (!GetFileInformationByHandle(h, info) ||
         (info->dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))) {
        CloseHandle(h);
        h = INVALID_HANDLE_VALUE;
    }
    return h;
}

static BOOL same_file(const BY_HANDLE_FILE_INFORMATION *a, const BY_HANDLE_FILE_INFORMATION *b)
{
    return a->dwVolumeSerialNumber == b->dwVolumeSerialNumber &&
        a->nFileIndexHigh == b->nFileIndexHigh && a->nFileIndexLow == b->nFileIndexLow;
}

static int import_slot(const AsLaunchpadItem *items, int count, const wchar_t *path)
{
    for (int i = 0; i < count; i++) {
        if (!items[i].desktop_shortcut[0] && _wcsicmp(items[i].icon_source, path) == 0) return i;
    }
    return count;
}

/* The catalog row is published before the rename so a failed save never hides the folder. */
static BOOL import_desktop_folder(const wchar_t *store, const wchar_t *path,
    AsLaunchpadItem **items, int *count)
{
    int index = import_slot(*items, *count, path);
    int new_count = *count + (index == *count);
    if (new_count > AS_LAUNCHPAD_STORE_MAX_ITEMS) return FALSE;

    AsLaunchpadItem item;
    wchar_t private_dir[AS_PATH_CAP], stored[AS_PATH_CAP];
    if (!as_launchpad_store_resolve_path(path, &item) ||
        !make_private_path(store, PathFindFileNameW(path), private_dir, stored)) return FALSE;
    AsLaunchpadItem *next = (AsLaunchpadItem *)malloc((size_t)new_count * sizeof(*next));
    if (!next) {
        RemoveDirectoryW(private_dir);
        return FALSE;
    }
    if (*count > 0) memcpy(next, *items, (size_t)*count * sizeof(*next));
    lstrcpynW(item.target, stored, ARRAYSIZE(item.target));
    lstrcpynW(item.icon_source, stored, ARRAYSIZE(item.icon_source));
    lstrcpynW(item.desktop_shortcut, stored, ARRAYSIZE(item.desktop_shortcut));
    next[index] = item;

    BOOL moved = FALSE;
    if (as_launchpad_store_save(store, next, new_count)) {
        moved = MoveFileExW(path, stored, 0);
        if (!moved && !as_launchpad_store_save(store, *items, *count)) {
            as_log_warn("Launchpad folder move failed and the store could not be rolled back");
        }
    }
    if (!moved) {
        RemoveDirectoryW(private_dir);
        free(next);
        return FALSE;
    }
    free(*items);
    *items = next;
    *count = new_count;
    SHChangeNotify(SHCNE_RMDIR, SHCNF_PATHW, path, NULL);
    return TRUE;
}

BOOL as_launchpad_store_import_desktop_shortcut(const wchar_t *store, const wchar_t *desktop,
    const wchar_t *source, AsLaunchpadItem **items, int *count)
{
    if (!items || !count || *count < 0 || *count > AS_LAUNCHPAD_STORE_MAX_ITEMS ||
        !as_launchpad_is_desktop_shortcut(desktop, source)) return FALSE;

    AsLaunchpadItem item;
    wchar_t path[AS_PATH_CAP];
    if (!full_path(source, path)) return FALSE;
    if (plain_directory(path)) return import_desktop_folder(store, path, items, count);

    int index = import_slot(*items, *count, path);
    int new_count = *count + (index == *count);
    if (new_count > AS_LAUNCHPAD_STORE_MAX_ITEMS) return FALSE;
    AsLaunchpadItem *next = (AsLaunchpadItem *)malloc((size_t)new_count * sizeof(*next));
    if (!next) return FALSE;
    if (*count > 0) memcpy(next, *items, (size_t)*count * sizeof(*next));

    BY_HANDLE_FILE_INFORMATION before, after;
    HANDLE guard = open_source(path, 0, &before);
    HANDLE remove_source = INVALID_HANDLE_VALUE;
    wchar_t private_dir[AS_PATH_CAP] = {0}, stored[AS_PATH_CAP] = {0};
    BOOL staged = FALSE;
    BOOL committed = FALSE;

    if (guard != INVALID_HANDLE_VALUE &&
        as_launchpad_store_resolve_path(path, &item) &&
        make_private_path(store, PathFindFileNameW(path), private_dir, stored)) {
        staged = TRUE;
        if (CopyFileW(path, stored, TRUE)) {
            remove_source = open_source(path, DELETE, &after);
        }
    }
    if (remove_source != INVALID_HANDLE_VALUE && same_file(&before, &after)) {
        lstrcpynW(item.desktop_shortcut, stored, ARRAYSIZE(item.desktop_shortcut));
        lstrcpynW(item.icon_source, stored, ARRAYSIZE(item.icon_source));
        if (!_wcsicmp(item.target, path)) lstrcpynW(item.target, stored, ARRAYSIZE(item.target));
        next[index] = item;
        if (as_launchpad_store_save(store, next, new_count)) {
            FILE_DISPOSITION_INFO disposition = { TRUE };
            if (SetFileInformationByHandle(remove_source, FileDispositionInfo, &disposition, sizeof(disposition))) {
                committed = TRUE;
            } else if (!as_launchpad_store_save(store, *items, *count)) {
                /* The copy and the published row are valid even when the original could not be removed. */
                as_log_warn("Launchpad shortcut move could not remove original or roll back the store");
                committed = TRUE;
            }
        }
    }

    if (remove_source != INVALID_HANDLE_VALUE) CloseHandle(remove_source);
    if (guard != INVALID_HANDLE_VALUE) CloseHandle(guard);
    if (!committed) {
        if (staged) discard_private_file(stored, private_dir);
        free(next);
        return FALSE;
    }
    free(*items);
    *items = next;
    *count = new_count;
    SHChangeNotify(SHCNE_DELETE, SHCNF_PATHW, path, NULL);
    return TRUE;
}

static BOOL make_shell_link(const AsLaunchpadItem *item, const wchar_t *dest)
{
    IShellLinkW *link = NULL;
    if (FAILED(CoCreateInstance(&CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER, &IID_IShellLinkW, (void **)&link))) return FALSE;

    HRESULT hr;
    if (!_wcsnicmp(item->target, L"shell:", 6) || !_wcsnicmp(item->target, L"::", 2)) {
        PIDLIST_ABSOLUTE pidl = NULL;
        hr = SHParseDisplayName(item->target, NULL, &pidl, 0, NULL);
        if (SUCCEEDED(hr)) hr = link->lpVtbl->SetIDList(link, pidl);
        CoTaskMemFree(pidl);
    } else {
        hr = link->lpVtbl->SetPath(link, item->target);
    }
    if (SUCCEEDED(hr) && item->args[0]) hr = link->lpVtbl->SetArguments(link, item->args);
    if (SUCCEEDED(hr) && item->working_dir[0]) hr = link->lpVtbl->SetWorkingDirectory(link, item->working_dir);
    IPersistFile *persist = NULL;
    if (SUCCEEDED(hr)) hr = link->lpVtbl->QueryInterface(link, &IID_IPersistFile, (void **)&persist);
    if (SUCCEEDED(hr)) {
        hr = persist->lpVtbl->Save(persist, dest, TRUE);
        persist->lpVtbl->Release(persist);
    }
    link->lpVtbl->Release(link);
    return SUCCEEDED(hr);
}

static void safe_shortcut_stem(const wchar_t *name, wchar_t *out, size_t cap)
{
    lstrcpynW(out, name, (int)cap);
    for (wchar_t *c = out; *c; c++) {
        if (*c < 32 || wcschr(L"<>:\"/\\|?*", *c)) *c = L'_';
    }
    size_t n = wcslen(out);
    while (n > 0 && (out[n - 1] == L'.' || out[n - 1] == L' ')) out[--n] = 0;
    if (!n) lstrcpynW(out, L"Shortcut", (int)cap);
}

static BOOL write_to_desktop(const wchar_t *desktop, const wchar_t *source,
    const wchar_t *stem, const wchar_t *ext, wchar_t *dest)
{
    for (int suffix = 1; suffix <= 999; suffix++) {
        int n = suffix == 1 ? swprintf(dest, AS_PATH_CAP, L"%ls\\%ls%ls", desktop, stem, ext) :
            swprintf(dest, AS_PATH_CAP, L"%ls\\%ls (%d)%ls", desktop, stem, suffix, ext);
        if (n <= 0 || n >= AS_PATH_CAP) return FALSE;
        if (CopyFileW(source, dest, TRUE)) return TRUE;
        DWORD err = GetLastError();
        if (err != ERROR_FILE_EXISTS && err != ERROR_ALREADY_EXISTS &&
            GetFileAttributesW(dest) == INVALID_FILE_ATTRIBUTES) return FALSE;
    }
    return FALSE;
}

static BOOL move_folder_to_desktop(const wchar_t *desktop, const wchar_t *source, wchar_t *dest)
{
    const wchar_t *name = PathFindFileNameW(source);
    for (int suffix = 1; suffix <= 999; suffix++) {
        int n = suffix == 1 ? swprintf(dest, AS_PATH_CAP, L"%ls\\%ls", desktop, name) :
            swprintf(dest, AS_PATH_CAP, L"%ls\\%ls (%d)", desktop, name, suffix);
        if (n <= 0 || n >= AS_PATH_CAP) return FALSE;
        if (MoveFileExW(source, dest, 0)) return TRUE;
        DWORD err = GetLastError();
        if (err != ERROR_FILE_EXISTS && err != ERROR_ALREADY_EXISTS) return FALSE;
    }
    return FALSE;
}

static void cleanup_exported_original(const wchar_t *store, const wchar_t *file)
{
    wchar_t root[AS_PATH_CAP], dir[AS_PATH_CAP];
    if (!file[0] || !private_root(store, root) || !full_path(file, dir)) return;
    size_t len = wcslen(root);
    if (_wcsnicmp(root, dir, len) != 0 || dir[len] != L'\\' || dir[len + 1] != L'{') return;
    wchar_t *leaf = wcsrchr(dir, L'\\');
    if (leaf - (dir + len + 1) != 38 || leaf[-1] != L'}') return;
    *leaf = 0;
    discard_private_file(file, dir);
}

BOOL as_launchpad_store_export_to_desktop(const wchar_t *store, const wchar_t *desktop,
    AsLaunchpadItem *items, int *count, int index)
{
    if (!items || !count || index < 0 || index >= *count || !desktop || !desktop[0]) return FALSE;
    const AsLaunchpadItem item = items[index];
    const wchar_t *source = item.desktop_shortcut;
    wchar_t stem[256], dest[AS_PATH_CAP], stage[AS_PATH_CAP], stage_dir[AS_PATH_CAP];
    BOOL generated = FALSE;
    const BOOL folder = source[0] && plain_directory(source);

    if (folder) {
        stem[0] = 0;
    } else if (source[0]) {
        lstrcpynW(stem, PathFindFileNameW(source), ARRAYSIZE(stem));
        *PathFindExtensionW(stem) = 0;
    } else {
        safe_shortcut_stem(item.name, stem, ARRAYSIZE(stem));
        if (shortcut_extension(item.icon_source) && GetFileAttributesW(item.icon_source) != INVALID_FILE_ATTRIBUTES) {
            source = item.icon_source;
        } else if (shortcut_extension(item.target)) {
            source = item.target;
        } else {
            if (!make_private_path(store, L"Shortcut.lnk", stage_dir, stage)) return FALSE;
            if (!make_shell_link(&item, stage)) {
                discard_private_file(stage, stage_dir);
                return FALSE;
            }
            source = stage;
            generated = TRUE;
        }
    }

    BOOL written = folder ? move_folder_to_desktop(desktop, source, dest) :
        write_to_desktop(desktop, source, stem, PathFindExtensionW(source), dest);
    if (generated) discard_private_file(stage, stage_dir);
    if (!written) return FALSE;

    as_launchpad_store_remove_at(items, count, index);
    if (!as_launchpad_store_save(store, items, *count)) {
        if (folder && !MoveFileExW(dest, source, 0)) {
            as_log_warn("Launchpad folder export could not publish the removal or move the folder back");
        }
        memmove(items + index + 1, items + index, (size_t)(*count - index) * sizeof(*items));
        items[index] = item;
        (*count)++;
        /* Keep both copies when the catalog cannot publish the removal. */
        return FALSE;
    }

    cleanup_exported_original(store, item.desktop_shortcut);
    SHChangeNotify(folder ? SHCNE_MKDIR : SHCNE_CREATE, SHCNF_PATHW, dest, NULL);
    return TRUE;
}
