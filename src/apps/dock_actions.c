#include "dock_actions.h"
#include "pin_resolve.h"
#include "../core/log.h"
#include "../shell/virtual_desktop.h"
#include <objbase.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

BOOL as_window_activate(HWND hwnd)
{
    if (!hwnd || !IsWindow(hwnd)) return FALSE;

    BOOL on_other_desktop = as_vdesk_is_window_on_other_desktop(hwnd, NULL);
    if (on_other_desktop) {
        if (!as_vdesk_switch_to_window_desktop(hwnd)) {
            as_log_warn("Best-effort virtual desktop switch could not move to hwnd=0x%p", (void *)hwnd);
        }
    }

    if (IsIconic(hwnd)) {
        /* Same route as as_window_minimize: some apps (Flutter window_manager, e.g. FlClash)
           ignore ShowWindow(SW_RESTORE) but restore on the system-menu command. */
        PostMessageW(hwnd, WM_SYSCOMMAND, SC_RESTORE, 0);
    }
    if (SetForegroundWindow(hwnd)) return TRUE;

    HWND fg = GetForegroundWindow();
    DWORD fg_thread = fg ? GetWindowThreadProcessId(fg, NULL) : 0;
    DWORD me = GetCurrentThreadId();
    BOOL attached = (fg_thread != 0 && fg_thread != me) && AttachThreadInput(me, fg_thread, TRUE);
    BringWindowToTop(hwnd);
    BOOL ok = SetForegroundWindow(hwnd);
    if (attached) AttachThreadInput(me, fg_thread, FALSE);
    if (!ok && on_other_desktop) {
        SwitchToThisWindow(hwnd, TRUE);
        ok = (GetForegroundWindow() == hwnd);
    }
    if (!ok) {
        as_log_warn("SetForegroundWindow refused for hwnd=0x%p (otherDesktop=%d)",
            (void *)hwnd, on_other_desktop ? 1 : 0);
    }
    return ok;
}

void as_window_minimize(HWND hwnd)
{
    if (hwnd && IsWindow(hwnd)) {
        PostMessageW(hwnd, WM_SYSCOMMAND, SC_MINIMIZE, 0);
    }
}

void as_window_close_polite(HWND hwnd)
{
    if (hwnd && IsWindow(hwnd)) {
        PostMessageW(hwnd, WM_CLOSE, 0, 0);
    }
}

BOOL as_window_is_foreground(HWND hwnd)
{
    return hwnd != NULL && GetForegroundWindow() == hwnd;
}

int as_dock_click_select_window(AsDockClickState *state, const wchar_t *key, int window_count, ULONGLONG now_ms)
{
    if (!state || !key || !key[0] || window_count <= 0) return -1;

    BOOL repeat = (_wcsicmp(state->last_key, key) == 0) &&
                  (now_ms >= state->last_click_ms) &&
                  ((now_ms - state->last_click_ms) < AS_DOCK_CYCLE_WINDOW_MS);

    lstrcpynW(state->last_key, key, ARRAYSIZE(state->last_key));
    state->last_click_ms = now_ms;

    if (window_count == 1) {
        state->cycle_index = 0;
        return 0;
    }

    if (repeat) {
        state->cycle_index = (state->cycle_index + 1) % window_count;
    } else {
        state->cycle_index = 0;
    }
    return state->cycle_index;
}

typedef struct {
    HWND notify_hwnd;
    UINT msg_result;
    BOOL expand_file;
    wchar_t dock_key[AS_PATH_CAP];
    wchar_t args[512];
    wchar_t working_dir[AS_PATH_CAP];
    wchar_t file[];
} LaunchTask;

static DWORD WINAPI launch_thread_proc(LPVOID param)
{
    LaunchTask *t = (LaunchTask *)param;
    if (!t) return 0;

    HRESULT com_hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);

    wchar_t expanded_file[AS_PATH_CAP] = {0};
    DWORD n = t->expand_file ? ExpandEnvironmentStringsW(t->file, expanded_file, ARRAYSIZE(expanded_file)) : 0;
    const wchar_t *file = (n > 0 && n < ARRAYSIZE(expanded_file)) ? expanded_file : t->file;

    wchar_t expanded_dir[AS_PATH_CAP] = {0};
    const wchar_t *dir = NULL;
    if (t->working_dir[0]) {
        DWORD dn = ExpandEnvironmentStringsW(t->working_dir, expanded_dir, ARRAYSIZE(expanded_dir));
        const wchar_t *cand_dir = (dn > 0 && dn < ARRAYSIZE(expanded_dir)) ? expanded_dir : t->working_dir;
        DWORD attrs = GetFileAttributesW(cand_dir);
        if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0) {
            dir = cand_dir;
        }
    }

    SHELLEXECUTEINFOW sei = {0};
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_FLAG_NO_UI | SEE_MASK_NOASYNC;
    sei.lpVerb = L"open";
    sei.lpFile = file;
    sei.lpParameters = t->args[0] ? t->args : NULL;
    sei.lpDirectory = dir;
    sei.nShow = SW_SHOWNORMAL;

    /* Virtual Shell items (This PC, Control Panel) are stored by parsing name */
    PIDLIST_ABSOLUTE pidl = NULL;
    if (file[0] == L':' && file[1] == L':' && SUCCEEDED(SHParseDisplayName(file, NULL, &pidl, 0, NULL)) && pidl) {
        sei.fMask |= SEE_MASK_IDLIST;
        sei.lpIDList = pidl;
        sei.lpFile = NULL;
        sei.lpVerb = NULL;
    }

    BOOL ok = ShellExecuteExW(&sei);
    if (!ok) {
        DWORD err = GetLastError();
        as_log_warn("ShellExecuteExW failed (err=%lu)", (unsigned long)err);
    }
    if (pidl) CoTaskMemFree(pidl);

    if (SUCCEEDED(com_hr)) CoUninitialize();

    if (t->notify_hwnd && t->msg_result && IsWindow(t->notify_hwnd)) {
        wchar_t *key_copy = NULL;
        if (t->dock_key[0]) {
            size_t len = wcslen(t->dock_key) + 1;
            key_copy = (wchar_t *)malloc(len * sizeof(wchar_t));
            if (key_copy) wmemcpy(key_copy, t->dock_key, len);
        }
        if (!PostMessageW(t->notify_hwnd, t->msg_result, (WPARAM)(ok ? 1 : 0), (LPARAM)key_copy)) {
            free(key_copy);
        }
    }

    free(t);
    return 0;
}

static BOOL launch_async(HWND notify_hwnd, UINT msg_result, const wchar_t *dock_key,
    const wchar_t *file, const wchar_t *args, const wchar_t *working_dir, BOOL expand_file)
{
    if (!file || !file[0]) return FALSE;
    size_t bytes = (wcslen(file) + 1) * sizeof(wchar_t);
    LaunchTask *task = (LaunchTask *)calloc(1, sizeof(LaunchTask) + bytes);
    if (!task) return FALSE;

    task->notify_hwnd = notify_hwnd;
    task->msg_result = msg_result;
    task->expand_file = expand_file;
    if (dock_key) lstrcpynW(task->dock_key, dock_key, ARRAYSIZE(task->dock_key));
    memcpy(task->file, file, bytes);
    if (args) lstrcpynW(task->args, args, ARRAYSIZE(task->args));
    if (working_dir) lstrcpynW(task->working_dir, working_dir, ARRAYSIZE(task->working_dir));

    HANDLE th = CreateThread(NULL, 0, launch_thread_proc, task, 0, NULL);
    if (!th) {
        free(task);
        return FALSE;
    }
    CloseHandle(th);
    return TRUE;
}

BOOL as_launcher_open_async(HWND notify_hwnd, UINT msg_result, const wchar_t *dock_key,
    const wchar_t *file, const wchar_t *args, const wchar_t *working_dir)
{
    return launch_async(notify_hwnd, msg_result, dock_key, file, args, working_dir, TRUE);
}

BOOL as_launcher_open_file_async(HWND notify_hwnd, UINT msg_result, const wchar_t *path)
{
    return launch_async(notify_hwnd, msg_result, NULL, path, NULL, NULL, FALSE);
}

enum { k_open_with_max = 16 };

typedef struct {
    HWND notify_hwnd;
    UINT msg_result;
    wchar_t dock_key[AS_PATH_CAP];
    wchar_t app[AS_PATH_CAP];
    wchar_t app_args[256];
    wchar_t aumid[160];
    wchar_t files[k_open_with_max][AS_PATH_CAP];
    int file_count;
} OpenWithTask;

static const GUID k_clsid_activation_manager = {
    0x45BA127Du, 0x10A8u, 0x46EAu, { 0x8Au, 0xB7u, 0x56u, 0xEAu, 0x90u, 0x78u, 0x94u, 0x3Cu }
};
static const GUID k_iid_activation_manager = {
    0x2E941141u, 0x7F97u, 0x4756u, { 0xBAu, 0x1Du, 0x9Du, 0xECu, 0xDEu, 0x89u, 0x4Au, 0x3Du }
};

static BOOL activate_packaged_app_for_files(const OpenWithTask *t)
{
    IApplicationActivationManager *mgr = NULL;
    if (FAILED(CoCreateInstance(&k_clsid_activation_manager, NULL, CLSCTX_LOCAL_SERVER,
            &k_iid_activation_manager, (void **)&mgr)) || !mgr) return FALSE;
    PIDLIST_ABSOLUTE pidls[k_open_with_max] = {0};
    UINT parsed = 0;
    for (int i = 0; i < t->file_count; i++) {
        if (SUCCEEDED(SHParseDisplayName(t->files[i], NULL, &pidls[parsed], 0, NULL)) && pidls[parsed]) parsed++;
    }
    BOOL ok = FALSE;
    IShellItemArray *items = NULL;
    if (parsed > 0 && SUCCEEDED(SHCreateShellItemArrayFromIDLists(parsed, (PCIDLIST_ABSOLUTE_ARRAY)pidls, &items)) && items) {
        DWORD pid = 0;
        ok = SUCCEEDED(mgr->lpVtbl->ActivateForFile(mgr, t->aumid, items, L"open", &pid));
        items->lpVtbl->Release(items);
    }
    for (UINT i = 0; i < parsed; i++) CoTaskMemFree(pidls[i]);
    mgr->lpVtbl->Release(mgr);
    return ok;
}

static DWORD WINAPI open_with_thread_proc(LPVOID param)
{
    OpenWithTask *t = (OpenWithTask *)param;
    HRESULT com_hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    BOOL ok = FALSE;
    if (t->aumid[0] && !t->app[0]) {
        ok = activate_packaged_app_for_files(t);
    } else {
        size_t cap = ARRAYSIZE(t->app_args) + 2 + (size_t)t->file_count * (AS_PATH_CAP + 3);
        wchar_t *params = (wchar_t *)calloc(cap, sizeof(wchar_t));
        if (params) {
            if (t->app_args[0]) {
                wcscat(params, t->app_args);
                wcscat(params, L" ");
            }
            for (int i = 0; i < t->file_count; i++) {
                wcscat(params, L"\"");
                wcscat(params, t->files[i]);
                wcscat(params, i + 1 < t->file_count ? L"\" " : L"\"");
            }
            wchar_t expanded[AS_PATH_CAP];
            DWORD n = ExpandEnvironmentStringsW(t->app, expanded, ARRAYSIZE(expanded));
            SHELLEXECUTEINFOW sei = {0};
            sei.cbSize = sizeof(sei);
            sei.fMask = SEE_MASK_FLAG_NO_UI | SEE_MASK_NOASYNC;
            sei.lpVerb = L"open";
            sei.lpFile = (n > 0 && n < ARRAYSIZE(expanded)) ? expanded : t->app;
            sei.lpParameters = params;
            sei.nShow = SW_SHOWNORMAL;
            ok = ShellExecuteExW(&sei);
            if (!ok) as_log_warn("Open-with ShellExecuteExW failed (err=%lu)", (unsigned long)GetLastError());
            free(params);
        }
    }
    if (SUCCEEDED(com_hr)) CoUninitialize();

    if (t->notify_hwnd && t->msg_result && IsWindow(t->notify_hwnd)) {
        size_t len = wcslen(t->dock_key) + 1;
        wchar_t *key_copy = (wchar_t *)malloc(len * sizeof(wchar_t));
        if (key_copy) wmemcpy(key_copy, t->dock_key, len);
        if (!PostMessageW(t->notify_hwnd, t->msg_result, (WPARAM)(ok ? 1 : 0), (LPARAM)key_copy)) free(key_copy);
    }
    free(t);
    return 0;
}

BOOL as_launcher_open_with_async(HWND notify_hwnd, UINT msg_result, const wchar_t *dock_key,
    const wchar_t *app, const wchar_t *app_args, const wchar_t *aumid,
    const wchar_t *const *files, int file_count)
{
    if (!files || file_count <= 0 || ((!app || !app[0]) && (!aumid || !aumid[0]))) return FALSE;
    OpenWithTask *t = (OpenWithTask *)calloc(1, sizeof(OpenWithTask));
    if (!t) return FALSE;
    t->notify_hwnd = notify_hwnd;
    t->msg_result = msg_result;
    if (dock_key) lstrcpynW(t->dock_key, dock_key, ARRAYSIZE(t->dock_key));
    if (app) lstrcpynW(t->app, app, ARRAYSIZE(t->app));
    if (app_args) lstrcpynW(t->app_args, app_args, ARRAYSIZE(t->app_args));
    if (aumid) lstrcpynW(t->aumid, aumid, ARRAYSIZE(t->aumid));
    for (int i = 0; i < file_count && t->file_count < k_open_with_max; i++) {
        if (files[i] && files[i][0]) lstrcpynW(t->files[t->file_count++], files[i], AS_PATH_CAP);
    }
    HANDLE th = t->file_count > 0 ? CreateThread(NULL, 0, open_with_thread_proc, t, 0, NULL) : NULL;
    if (!th) {
        free(t);
        return FALSE;
    }
    CloseHandle(th);
    return TRUE;
}

void as_launcher_reveal_in_explorer(const wchar_t *path)
{
    if (!path || !path[0]) return;
    DWORD attrs = GetFileAttributesW(path);
    if (attrs == INVALID_FILE_ATTRIBUTES) {
        as_log_warn("RevealInExplorer skipped: target missing");
        return;
    }
    wchar_t args[AS_PATH_CAP + 32];
    swprintf(args, ARRAYSIZE(args), L"/select,\"%ls\"", path);
    as_launcher_open_async(NULL, 0, NULL, L"explorer.exe", args, NULL);
}

void as_recycle_bin_open(void)
{
    as_launcher_open_async(NULL, 0, NULL, L"shell:RecycleBinFolder", NULL, NULL);
}

typedef struct {
    HWND notify_hwnd;
    UINT msg_done;
} EmptyBinTask;

static DWORD WINAPI empty_bin_thread_proc(LPVOID param)
{
    EmptyBinTask *t = (EmptyBinTask *)param;
    if (!t) return 0;

    HRESULT com_hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    HRESULT hr = SHEmptyRecycleBinW(NULL, NULL, SHERB_NOCONFIRMATION);
    if (FAILED(hr) && hr != E_UNEXPECTED) {
        as_log_warn("SHEmptyRecycleBinW returned hr=0x%08lX", (unsigned long)hr);
    }
    if (SUCCEEDED(com_hr)) CoUninitialize();

    if (t->notify_hwnd && t->msg_done && IsWindow(t->notify_hwnd)) {
        PostMessageW(t->notify_hwnd, t->msg_done, 0, 0);
    }
    free(t);
    return 0;
}

BOOL as_recycle_bin_empty_async(HWND notify_hwnd, UINT msg_done)
{
    EmptyBinTask *task = (EmptyBinTask *)calloc(1, sizeof(EmptyBinTask));
    if (!task) return FALSE;
    task->notify_hwnd = notify_hwnd;
    task->msg_done = msg_done;
    HANDLE th = CreateThread(NULL, 0, empty_bin_thread_proc, task, 0, NULL);
    if (!th) {
        free(task);
        return FALSE;
    }
    CloseHandle(th);
    return TRUE;
}

#ifndef FOFX_RECYCLEONDELETE
#define FOFX_RECYCLEONDELETE 0x00080000
#endif

static const GUID k_clsid_file_operation = {
    0x3AD05575u, 0x8857u, 0x4850u, { 0x92u, 0x77u, 0x11u, 0xB8u, 0x5Bu, 0xDBu, 0x8Eu, 0x09u }
};
static const GUID k_iid_file_operation = {
    0x947AAB5Fu, 0x0A5Cu, 0x4C13u, { 0xB4u, 0xD6u, 0x4Bu, 0xF7u, 0x83u, 0x6Fu, 0xC9u, 0xF8u }
};

typedef enum {
    FILE_OP_RECYCLE = 0,
    FILE_OP_MOVE,
    FILE_OP_COPY
} DockFileOpKind;

typedef struct {
    HWND notify_hwnd;
    UINT msg_done;
    DockFileOpKind kind;
    wchar_t dock_key[AS_PATH_CAP];
    wchar_t dest_dir[AS_PATH_CAP];
    wchar_t files[k_open_with_max][AS_PATH_CAP];
    int file_count;
} DockFileOpTask;

static DWORD WINAPI dock_file_op_thread_proc(LPVOID param)
{
    DockFileOpTask *t = (DockFileOpTask *)param;
    if (!t) return 0;

    HRESULT com_hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    BOOL ok = FALSE;

    IFileOperation *op = NULL;
    if (SUCCEEDED(CoCreateInstance(&k_clsid_file_operation, NULL, CLSCTX_INPROC_SERVER,
            &k_iid_file_operation, (void **)&op)) && op) {
        DWORD flags = FOF_ALLOWUNDO;
        if (t->kind == FILE_OP_RECYCLE) {
            flags |= FOF_NOCONFIRMATION | FOFX_RECYCLEONDELETE;
        }
        op->lpVtbl->SetOperationFlags(op, flags);

        IShellItem *dest_item = NULL;
        BOOL dest_ready = TRUE;
        if (t->kind != FILE_OP_RECYCLE) {
            dest_ready = SUCCEEDED(SHCreateItemFromParsingName(t->dest_dir, NULL,
                &IID_IShellItem, (void **)&dest_item)) && dest_item != NULL;
        }

        int queued = 0;
        if (dest_ready) {
            for (int i = 0; i < t->file_count; i++) {
                IShellItem *src_item = NULL;
                if (FAILED(SHCreateItemFromParsingName(t->files[i], NULL,
                        &IID_IShellItem, (void **)&src_item)) || !src_item) {
                    continue;
                }
                HRESULT qhr = E_FAIL;
                if (t->kind == FILE_OP_RECYCLE) {
                    qhr = op->lpVtbl->DeleteItem(op, src_item, NULL);
                } else if (t->kind == FILE_OP_COPY) {
                    qhr = op->lpVtbl->CopyItem(op, src_item, dest_item, NULL, NULL);
                } else {
                    qhr = op->lpVtbl->MoveItem(op, src_item, dest_item, NULL, NULL);
                }
                src_item->lpVtbl->Release(src_item);
                if (SUCCEEDED(qhr)) queued++;
            }
        }

        if (queued > 0) {
            HRESULT phr = op->lpVtbl->PerformOperations(op);
            BOOL aborted = FALSE;
            op->lpVtbl->GetAnyOperationsAborted(op, &aborted);
            ok = SUCCEEDED(phr) && !aborted;
            if (!ok) {
                as_log_warn("Dock IFileOperation kind=%d failed or aborted (hr=0x%08lX aborted=%d)",
                    (int)t->kind, (unsigned long)phr, aborted ? 1 : 0);
            }
        }
        if (dest_item) dest_item->lpVtbl->Release(dest_item);
        op->lpVtbl->Release(op);
    }

    if (SUCCEEDED(com_hr)) CoUninitialize();

    if (t->notify_hwnd && t->msg_done && IsWindow(t->notify_hwnd)) {
        wchar_t *key_copy = NULL;
        if (t->dock_key[0]) {
            size_t len = wcslen(t->dock_key) + 1;
            key_copy = (wchar_t *)malloc(len * sizeof(wchar_t));
            if (key_copy) wmemcpy(key_copy, t->dock_key, len);
        }
        if (!PostMessageW(t->notify_hwnd, t->msg_done, (WPARAM)(ok ? 1 : 0), (LPARAM)key_copy)) {
            free(key_copy);
        }
    }
    free(t);
    return 0;
}

static BOOL start_dock_file_op_async(HWND notify_hwnd, UINT msg_done, DockFileOpKind kind,
    const wchar_t *dock_key, const wchar_t *dest_dir, const wchar_t *const *files, int file_count)
{
    if (!files || file_count <= 0) return FALSE;
    if (kind != FILE_OP_RECYCLE && (!dest_dir || !dest_dir[0])) return FALSE;

    DockFileOpTask *t = (DockFileOpTask *)calloc(1, sizeof(DockFileOpTask));
    if (!t) return FALSE;
    t->notify_hwnd = notify_hwnd;
    t->msg_done = msg_done;
    t->kind = kind;
    if (dock_key) lstrcpynW(t->dock_key, dock_key, ARRAYSIZE(t->dock_key));
    if (dest_dir) lstrcpynW(t->dest_dir, dest_dir, ARRAYSIZE(t->dest_dir));
    for (int i = 0; i < file_count && t->file_count < k_open_with_max; i++) {
        if (files[i] && files[i][0]) lstrcpynW(t->files[t->file_count++], files[i], AS_PATH_CAP);
    }
    HANDLE th = t->file_count > 0 ? CreateThread(NULL, 0, dock_file_op_thread_proc, t, 0, NULL) : NULL;
    if (!th) {
        free(t);
        return FALSE;
    }
    CloseHandle(th);
    return TRUE;
}

BOOL as_dock_recycle_files_async(HWND notify_hwnd, UINT msg_done,
    const wchar_t *const *files, int file_count)
{
    return start_dock_file_op_async(notify_hwnd, msg_done, FILE_OP_RECYCLE, L"trash", NULL, files, file_count);
}

BOOL as_dock_transfer_files_async(HWND notify_hwnd, UINT msg_done, const wchar_t *dock_key,
    const wchar_t *dest_dir, const wchar_t *const *files, int file_count, BOOL is_copy)
{
    return start_dock_file_op_async(notify_hwnd, msg_done, is_copy ? FILE_OP_COPY : FILE_OP_MOVE,
        dock_key, dest_dir, files, file_count);
}

BOOL as_pins_reorder(AsConfig *cfg, const wchar_t *const *ordered_ids, int id_count)
{
    if (!cfg || !ordered_ids || id_count <= 0 || cfg->dock.pinned_count <= 1) return FALSE;

    AsPinnedApp reordered[AS_MAX_PINNED_APPS];
    BOOL used[AS_MAX_PINNED_APPS] = {0};
    int out_count = 0;

    for (int i = 0; i < id_count && out_count < AS_MAX_PINNED_APPS; i++) {
        if (!ordered_ids[i] || !ordered_ids[i][0]) continue;
        for (int p = 0; p < cfg->dock.pinned_count; p++) {
            if (!used[p] && _wcsicmp(cfg->dock.pinned[p].id, ordered_ids[i]) == 0) {
                reordered[out_count++] = cfg->dock.pinned[p];
                used[p] = TRUE;
                break;
            }
        }
    }

    for (int p = 0; p < cfg->dock.pinned_count && out_count < AS_MAX_PINNED_APPS; p++) {
        if (!used[p]) {
            reordered[out_count++] = cfg->dock.pinned[p];
        }
    }

    BOOL changed = (out_count != cfg->dock.pinned_count);
    if (!changed) {
        for (int i = 0; i < out_count; i++) {
            if (_wcsicmp(reordered[i].id, cfg->dock.pinned[i].id) != 0) {
                changed = TRUE;
                break;
            }
        }
    }
    if (!changed) return FALSE;

    memcpy(cfg->dock.pinned, reordered, (size_t)out_count * sizeof(AsPinnedApp));
    cfg->dock.pinned_count = out_count;
    return TRUE;
}

BOOL as_pins_remove_by_id(AsConfig *cfg, const wchar_t *pin_id)
{
    if (!cfg || !pin_id || !pin_id[0]) return FALSE;
    int found = -1;
    for (int i = 0; i < cfg->dock.pinned_count; i++) {
        if (_wcsicmp(cfg->dock.pinned[i].id, pin_id) == 0) {
            found = i;
            break;
        }
    }
    if (found < 0) return FALSE;

    for (int i = found; i < cfg->dock.pinned_count - 1; i++) {
        cfg->dock.pinned[i] = cfg->dock.pinned[i + 1];
    }
    cfg->dock.pinned_count--;
    return TRUE;
}

BOOL as_pins_insert(AsConfig *cfg, const AsPinnedApp *pin, int insert_index)
{
    if (!cfg || !pin || !pin->id[0]) return FALSE;
    if (cfg->dock.pinned_count >= AS_MAX_PINNED_APPS) return FALSE;

    for (int i = 0; i < cfg->dock.pinned_count; i++) {
        if (_wcsicmp(cfg->dock.pinned[i].id, pin->id) == 0) {
            return FALSE;
        }
    }

    int pos = insert_index;
    if (pos < 0 || pos > cfg->dock.pinned_count) {
        pos = cfg->dock.pinned_count;
    }

    AsPinnedApp prepared = *pin;
    if (!as_pin_prepare_shortcut(&prepared, NULL)) {
        as_log_warn("Could not save a copy of the pinned shortcut");
        return FALSE;
    }
    for (int i = cfg->dock.pinned_count; i > pos; i--) {
        cfg->dock.pinned[i] = cfg->dock.pinned[i - 1];
    }
    cfg->dock.pinned[pos] = prepared;
    cfg->dock.pinned_count++;
    return TRUE;
}
