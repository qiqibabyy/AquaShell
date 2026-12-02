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

BOOL as_launchpad_storage_root(const wchar_t *store, const wchar_t *custom, wchar_t *out)
{
    if (custom && custom[0]) {
        if (!full_path(custom, out)) return FALSE;
        PathRemoveBackslashW(out);
        return TRUE;
    }
    return private_root(store, out);
}

BOOL as_launchpad_storage_root_allowed(const wchar_t *desktop, const wchar_t *root)
{
    wchar_t d[AS_PATH_CAP], r[AS_PATH_CAP];
    if (!full_path(desktop, d) || !full_path(root, r)) return FALSE;
    PathRemoveBackslashW(d);
    PathRemoveBackslashW(r);
    size_t n = wcslen(d);
    return !(_wcsnicmp(r, d, n) == 0 && (r[n] == 0 || r[n] == L'\\'));
}

static BOOL ensure_dir(const wchar_t *dir)
{
    int rc = SHCreateDirectoryExW(NULL, dir, NULL);
    return rc == ERROR_SUCCESS || rc == ERROR_ALREADY_EXISTS || rc == ERROR_FILE_EXISTS;
}

/* First free "name", "name (2)", ... in dir; folders keep dots in their names. */
static BOOL unique_child(const wchar_t *dir, const wchar_t *name, BOOL is_dir, wchar_t *out)
{
    wchar_t stem[AS_PATH_CAP];
    lstrcpynW(stem, name, ARRAYSIZE(stem));
    const wchar_t *ext = is_dir ? L"" : PathFindExtensionW(name);
    if (!is_dir) *PathFindExtensionW(stem) = 0;
    for (int suffix = 1; suffix <= 999; suffix++) {
        int n = suffix == 1 ? swprintf(out, AS_PATH_CAP, L"%ls\\%ls%ls", dir, stem, ext) :
            swprintf(out, AS_PATH_CAP, L"%ls\\%ls (%d)%ls", dir, stem, suffix, ext);
        if (n <= 0 || n >= AS_PATH_CAP) return FALSE;
        if (GetFileAttributesW(out) == INVALID_FILE_ATTRIBUTES) return TRUE;
    }
    return FALSE;
}

static BOOL make_private_path(const wchar_t *root, const wchar_t *name, BOOL is_dir, wchar_t *file)
{
    return ensure_dir(root) && unique_child(root, name, is_dir, file);
}

/* Older stores kept each owned item alone in a {GUID} holder folder. */
static BOOL guid_name(const wchar_t *name)
{
    IID iid;
    return wcslen(name) == 38 && name[0] == L'{' && SUCCEEDED(IIDFromString(name, &iid));
}

static void parent_of(const wchar_t *path, wchar_t *out)
{
    lstrcpynW(out, path, AS_PATH_CAP);
    PathRemoveFileSpecW(out);
}

static void drop_legacy_holder(const wchar_t *file)
{
    wchar_t holder[AS_PATH_CAP];
    parent_of(file, holder);
    if (guid_name(PathFindFileNameW(holder))) RemoveDirectoryW(holder);
}

/* Renames in place on one volume; across volumes the shell copies then deletes, showing progress for big trees. */
static BOOL move_tree(const wchar_t *from, const wchar_t *to)
{
    if (GetFileAttributesW(to) != INVALID_FILE_ATTRIBUTES) {
        SetLastError(ERROR_ALREADY_EXISTS);
        return FALSE;
    }
    if (MoveFileExW(from, to, 0)) return TRUE;
    if (GetLastError() != ERROR_NOT_SAME_DEVICE) return FALSE;
    wchar_t src[AS_PATH_CAP + 1] = {0}, dst[AS_PATH_CAP + 1] = {0};
    lstrcpynW(src, from, AS_PATH_CAP);
    lstrcpynW(dst, to, AS_PATH_CAP);
    SHFILEOPSTRUCTW op = {0};
    op.wFunc = FO_MOVE;
    op.pFrom = src;
    op.pTo = dst;
    op.fFlags = FOF_NOCONFIRMATION | FOF_NOCONFIRMMKDIR | FOF_NOERRORUI;
    if (SHFileOperationW(&op) == 0 && !op.fAnyOperationsAborted &&
        GetFileAttributesW(from) == INVALID_FILE_ATTRIBUTES) return TRUE;
    SetLastError(ERROR_GEN_FAILURE);
    return FALSE;
}

static void discard_private_file(const wchar_t *file)
{
    DeleteFileW(file);
    drop_legacy_holder(file);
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
static BOOL import_desktop_folder(const wchar_t *store, const wchar_t *root, const wchar_t *path,
    AsLaunchpadItem **items, int *count)
{
    int index = import_slot(*items, *count, path);
    int new_count = *count + (index == *count);
    if (new_count > AS_LAUNCHPAD_STORE_MAX_ITEMS) return FALSE;

    AsLaunchpadItem item;
    wchar_t stored[AS_PATH_CAP];
    if (!as_launchpad_store_resolve_path(path, &item) ||
        !make_private_path(root, PathFindFileNameW(path), TRUE, stored)) return FALSE;
    AsLaunchpadItem *next = (AsLaunchpadItem *)malloc((size_t)new_count * sizeof(*next));
    if (!next) return FALSE;
    if (*count > 0) memcpy(next, *items, (size_t)*count * sizeof(*next));
    lstrcpynW(item.target, stored, ARRAYSIZE(item.target));
    lstrcpynW(item.icon_source, stored, ARRAYSIZE(item.icon_source));
    lstrcpynW(item.desktop_shortcut, stored, ARRAYSIZE(item.desktop_shortcut));
    next[index] = item;

    BOOL moved = FALSE;
    if (as_launchpad_store_save(store, next, new_count)) {
        moved = move_tree(path, stored);
        if (!moved && !as_launchpad_store_save(store, *items, *count)) {
            as_log_warn("Launchpad folder move failed and the store could not be rolled back");
        }
    }
    if (!moved) {
        free(next);
        return FALSE;
    }
    free(*items);
    *items = next;
    *count = new_count;
    SHChangeNotify(SHCNE_RMDIR, SHCNF_PATHW, path, NULL);
    return TRUE;
}

BOOL as_launchpad_store_import_desktop_shortcut(const wchar_t *store, const wchar_t *storage,
    const wchar_t *desktop, const wchar_t *source, AsLaunchpadItem **items, int *count)
{
    if (!items || !count || *count < 0 || *count > AS_LAUNCHPAD_STORE_MAX_ITEMS ||
        !as_launchpad_is_desktop_shortcut(desktop, source)) return FALSE;

    AsLaunchpadItem item;
    wchar_t path[AS_PATH_CAP], root[AS_PATH_CAP];
    if (!full_path(source, path) || !as_launchpad_storage_root(store, storage, root) ||
        !as_launchpad_storage_root_allowed(desktop, root)) return FALSE;
    if (plain_directory(path)) return import_desktop_folder(store, root, path, items, count);

    int index = import_slot(*items, *count, path);
    int new_count = *count + (index == *count);
    if (new_count > AS_LAUNCHPAD_STORE_MAX_ITEMS) return FALSE;
    AsLaunchpadItem *next = (AsLaunchpadItem *)malloc((size_t)new_count * sizeof(*next));
    if (!next) return FALSE;
    if (*count > 0) memcpy(next, *items, (size_t)*count * sizeof(*next));

    BY_HANDLE_FILE_INFORMATION before, after;
    HANDLE guard = open_source(path, 0, &before);
    HANDLE remove_source = INVALID_HANDLE_VALUE;
    wchar_t stored[AS_PATH_CAP] = {0};
    BOOL staged = FALSE;
    BOOL committed = FALSE;

    if (guard != INVALID_HANDLE_VALUE &&
        as_launchpad_store_resolve_path(path, &item) &&
        make_private_path(root, PathFindFileNameW(path), FALSE, stored) &&
        CopyFileW(path, stored, TRUE)) {
        staged = TRUE;
        remove_source = open_source(path, DELETE, &after);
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
        if (staged) DeleteFileW(stored);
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
        if (move_tree(source, dest)) return TRUE;
        DWORD err = GetLastError();
        if (err != ERROR_FILE_EXISTS && err != ERROR_ALREADY_EXISTS) return FALSE;
    }
    return FALSE;
}

static void cleanup_exported_original(const wchar_t *file)
{
    wchar_t full[AS_PATH_CAP];
    if (file[0] && full_path(file, full)) discard_private_file(full);
}

BOOL as_launchpad_store_discard_owned(const AsLaunchpadItem *item)
{
    wchar_t full[AS_PATH_CAP + 1] = {0};
    if (!item || !item->desktop_shortcut[0] || !full_path(item->desktop_shortcut, full) || plain_directory(full)) return FALSE;
    SHFILEOPSTRUCTW op = {0};
    op.wFunc = FO_DELETE;
    op.pFrom = full;
    op.fFlags = FOF_ALLOWUNDO | FOF_NO_UI;
    BOOL ok = SHFileOperationW(&op) == 0 && !op.fAnyOperationsAborted;
    if (ok) drop_legacy_holder(full);
    return ok;
}

BOOL as_launchpad_store_export_to_desktop(const wchar_t *store, const wchar_t *desktop,
    AsLaunchpadItem *items, int *count, int index)
{
    if (!items || !count || index < 0 || index >= *count || !desktop || !desktop[0]) return FALSE;
    const AsLaunchpadItem item = items[index];
    const wchar_t *source = item.desktop_shortcut;
    wchar_t stem[256], dest[AS_PATH_CAP], stage[AS_PATH_CAP];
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
            wchar_t temp[AS_PATH_CAP];
            DWORD tn = GetTempPathW(ARRAYSIZE(temp), temp);
            if (tn == 0 || tn >= ARRAYSIZE(temp)) return FALSE;
            PathRemoveBackslashW(temp);
            if (!unique_child(temp, L"AquaShell Launchpad.lnk", FALSE, stage)) return FALSE;
            if (!make_shell_link(&item, stage)) {
                DeleteFileW(stage);
                return FALSE;
            }
            source = stage;
            generated = TRUE;
        }
    }

    BOOL written = folder ? move_folder_to_desktop(desktop, source, dest) :
        write_to_desktop(desktop, source, stem, PathFindExtensionW(source), dest);
    if (generated) DeleteFileW(stage);
    if (!written) return FALSE;

    as_launchpad_store_remove_at(items, count, index);
    if (!as_launchpad_store_save(store, items, *count)) {
        if (folder && !move_tree(dest, source)) {
            as_log_warn("Launchpad folder export could not publish the removal or move the folder back");
        }
        memmove(items + index + 1, items + index, (size_t)(*count - index) * sizeof(*items));
        items[index] = item;
        (*count)++;
        /* Keep both copies when the catalog cannot publish the removal. */
        return FALSE;
    }

    cleanup_exported_original(item.desktop_shortcut);
    SHChangeNotify(folder ? SHCNE_MKDIR : SHCNE_CREATE, SHCNF_PATHW, dest, NULL);
    return TRUE;
}

static void rebase_path(wchar_t *field, size_t cap, const wchar_t *old_path, const wchar_t *new_path)
{
    wchar_t full[AS_PATH_CAP];
    if (field[0] && full_path(field, full) && !_wcsicmp(full, old_path)) lstrcpynW(field, new_path, (int)cap);
}

/* Each item is saved as soon as it lands, so a later failure never strands an earlier one. */
BOOL as_launchpad_store_relocate(const wchar_t *store, const wchar_t *new_root, BOOL legacy_only,
    int *out_moved, int *out_failed)
{
    if (out_moved) *out_moved = 0;
    if (out_failed) *out_failed = 0;
    wchar_t root[AS_PATH_CAP];
    if (!full_path(new_root, root)) return FALSE;
    PathRemoveBackslashW(root);
    if (!legacy_only && !ensure_dir(root)) return FALSE;

    AsLaunchpadItem *items = NULL;
    int count = 0;
    if (!as_launchpad_store_load(store, &items, &count)) return FALSE;
    int moved = 0, failed = 0;
    for (int i = 0; i < count; i++) {
        wchar_t old_file[AS_PATH_CAP], parent[AS_PATH_CAP], new_file[AS_PATH_CAP];
        if (!items[i].desktop_shortcut[0] || !full_path(items[i].desktop_shortcut, old_file) ||
            GetFileAttributesW(old_file) == INVALID_FILE_ATTRIBUTES) continue;
        parent_of(old_file, parent);
        BOOL legacy = guid_name(PathFindFileNameW(parent));
        if (legacy_only ? !legacy : (!legacy && !_wcsicmp(parent, root))) continue;
        BOOL is_dir = plain_directory(old_file);
        if (!make_private_path(root, PathFindFileNameW(old_file), is_dir, new_file) ||
            !move_tree(old_file, new_file)) {
            failed++;
            continue;
        }
        AsLaunchpadItem before = items[i];
        rebase_path(items[i].desktop_shortcut, ARRAYSIZE(items[i].desktop_shortcut), old_file, new_file);
        rebase_path(items[i].target, ARRAYSIZE(items[i].target), old_file, new_file);
        rebase_path(items[i].icon_source, ARRAYSIZE(items[i].icon_source), old_file, new_file);
        if (!as_launchpad_store_save(store, items, count)) {
            if (!move_tree(new_file, old_file)) {
                as_log_warn("Launchpad relocation could not save the store or move an item back");
            }
            items[i] = before;
            failed++;
            continue;
        }
        if (legacy) RemoveDirectoryW(parent);
        moved++;
    }
    free(items);
    if (out_moved) *out_moved = moved;
    if (out_failed) *out_failed = failed;
    return TRUE;
}
