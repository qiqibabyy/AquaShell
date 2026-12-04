#include "window_scan.h"
#include "app_catalog.h"
#include "pin_resolve.h"
#include "shortcut_reader.h"
#include "../core/config.h"
#include "../core/log.h"
#include <dwmapi.h>
#include <objbase.h>
#include <shobjidl.h>
#include <propsys.h>
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#ifndef EVENT_OBJECT_CLOAKED
#define EVENT_OBJECT_CLOAKED 0x8017
#endif
#ifndef EVENT_OBJECT_UNCLOAKED
#define EVENT_OBJECT_UNCLOAKED 0x8018
#endif

/* CLSID_VirtualDesktopManager & IID_IVirtualDesktopManager */
static const GUID k_clsid_vdm = {
    0xAA509086u, 0x5CA9u, 0x4C25u, { 0x8Fu, 0x95u, 0x58u, 0x9Du, 0x3Cu, 0x07u, 0xB4u, 0x8Au }
};
static const GUID k_iid_vdm = {
    0xA5CD92FFu, 0x29BEu, 0x454Cu, { 0x8Du, 0x04u, 0xD8u, 0x28u, 0x79u, 0xFBu, 0x3Fu, 0x1Bu }
};
/* PKEY_AppUserModel_ID = {9F4C2855-9F79-4B39-A8D0-E1D42DE1D5F3}, 5 */
static const PROPERTYKEY k_pkey_aumid = {
    { 0x9F4C2855u, 0x9F79u, 0x4B39u, { 0xA8u, 0xD0u, 0xE1u, 0xD4u, 0x2Du, 0xE1u, 0xD5u, 0xF3u } },
    5u
};

typedef LONG (WINAPI *PFN_GetApplicationUserModelId)(HANDLE hProcess, UINT32 *len, PWSTR buf);

typedef struct {
    HWND hwnd;
    DWORD pid;
    BOOL minimized;
    BOOL other_desktop;
    wchar_t exe_path[AS_PATH_CAP];
    wchar_t aumid[160];
    wchar_t title[160];
} TrackedWindow;

typedef struct {
    DWORD pid;
    BOOL alive;
    wchar_t exe_path[AS_PATH_CAP];
    wchar_t aumid[160];
    wchar_t friendly_name[128];
} ProcCacheEntry;

typedef struct {
    HWND hwnd;
    BOOL alive;
    BOOL has_aumid;
    wchar_t aumid[160];
} WndAumidEntry;

typedef struct {
    wchar_t key[AS_PATH_CAP];
    wchar_t pin_id[260];
    wchar_t pin_kind[24];
    wchar_t label[128];
    wchar_t target[AS_PATH_CAP];
    wchar_t args[256];
    wchar_t working_dir[AS_PATH_CAP];
    wchar_t exe_path[AS_PATH_CAP];
    wchar_t aumid[160];
    wchar_t shortcut_path[AS_PATH_CAP];
    wchar_t cache_key[AS_PATH_CAP];
    wchar_t icon_file[AS_PATH_CAP];
    wchar_t folder_path[AS_PATH_CAP];
    const wchar_t *panel;
    const wchar_t *asset;
    int icon_index;
} DockItemBacking;

static IVirtualDesktopManager *g_vdm = NULL;
static PFN_GetApplicationUserModelId g_get_proc_aumid = NULL;
static HWINEVENTHOOK g_hooks[4];
static HWND g_notify_hwnd = NULL;
static UINT g_msg_windows_dirty = 0;
static UINT g_msg_foreground_dirty = 0;

typedef struct {
    wchar_t pin_id[260];
    wchar_t pin_target[AS_PATH_CAP];
    wchar_t pin_aumid[160];
    wchar_t resolved_exe[AS_PATH_CAP];
    wchar_t resolved_aumid[160];
    BOOL shortcut_has_args;
} PinMatchCacheEntry;

static TrackedWindow g_windows[AS_MAX_TRACKED_WINDOWS];
static int g_window_count = 0;

static ProcCacheEntry g_proc_cache[256];
static int g_proc_cache_count = 0;

static WndAumidEntry g_wnd_aumid_cache[320];
static int g_wnd_aumid_count = 0;

static PinMatchCacheEntry g_pin_match_cache[AS_MAX_PINNED_APPS];
static int g_pin_match_cache_count = 0;

/* Preserves insertion order of unpinned running apps (PRD A2 / ShellHost.DockItems) */
static wchar_t g_running_order[AS_MAX_DOCK_ITEMS][AS_PATH_CAP];
static int g_running_order_count = 0;

static DockItemBacking g_backing[AS_MAX_DOCK_ITEMS];
static AsDockItem g_items[AS_MAX_DOCK_ITEMS];
static wchar_t g_prev_keys[AS_MAX_DOCK_ITEMS][AS_PATH_CAP];
static HWND g_prev_hwnd[AS_MAX_DOCK_ITEMS];
static int g_prev_win_count[AS_MAX_DOCK_ITEMS];
static BOOL g_prev_other_desk[AS_MAX_DOCK_ITEMS];
static int g_item_count = 0;
static BOOL g_prev_trash_full = FALSE;
static ULONGLONG g_prev_folder_sig[AS_MAX_DOCK_ITEMS];
static int g_prev_badge_count[AS_MAX_DOCK_ITEMS];
static BOOL g_prev_badge_dot[AS_MAX_DOCK_ITEMS];

static void ensure_proc_aumid_fn(void)
{
    static BOOL s_tried;
    if (g_get_proc_aumid || s_tried) return;
    s_tried = TRUE;
    HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
    if (k32) {
        g_get_proc_aumid = (PFN_GetApplicationUserModelId)(void *)GetProcAddress(k32, "GetApplicationUserModelId");
    }
}

BOOL as_apps_should_keep_cloaked_window(DWORD cloaked_flags, BOOL has_desktop_id,
    BOOL is_empty_guid, BOOL on_current_desktop)
{
    if (cloaked_flags == 0) return TRUE;
    if (!has_desktop_id || is_empty_guid) return FALSE;
    /* Cloaked on the CURRENT desktop = hidden/suspended shell surface -> skip.
     * Cloaked on ANOTHER virtual desktop = active app on another desktop -> KEEP! */
    return !on_current_desktop;
}

static BOOL is_ignored_window_class(const wchar_t *cls)
{
    static const wchar_t *k_ignored[] = {
        L"Progman",
        L"WorkerW",
        L"Shell_TrayWnd",
        L"Shell_SecondaryTrayWnd",
        L"Windows.UI.Core.CoreWindow",
        L"XamlExplorerHostIslandWindow",
        L"ForegroundStaging",
        L"MultitaskingViewFrame",
        L"TaskListThumbnailWnd",
        L"Shell_InputSwitchTopLevelWindow",
        L"NotifyIconOverflowWindow",
        L"TopLevelWindowForOverflowXamlIsland",
        L"AquaShell.MenuBar",
        L"AquaShell.Dock",
        L"AquaShell.PopupMenu",
        L"AquaShell.ConfirmDialog",
        L"AquaShell.ControlCenter",
        L"AquaShell.Calendar",
        L"AquaShell.Launchpad",
        L"AquaShell.Spotlight"
    };
    for (unsigned i = 0; i < ARRAYSIZE(k_ignored); i++) {
        if (wcscmp(cls, k_ignored[i]) == 0) return TRUE;
    }
    return FALSE;
}

static BOOL is_tracked_hwnd(HWND hwnd)
{
    for (int i = 0; i < g_window_count; i++) {
        if (g_windows[i].hwnd == hwnd) return TRUE;
    }
    return FALSE;
}

static void CALLBACK on_tracker_winevent(HWINEVENTHOOK hook, DWORD event, HWND hwnd,
    LONG id_object, LONG id_child, DWORD thread, DWORD time)
{
    (void)hook; (void)thread; (void)time;
    if (id_object != OBJID_WINDOW || id_child != 0 || !hwnd || !g_notify_hwnd) return;

    if (event == EVENT_SYSTEM_FOREGROUND) {
        if (g_msg_foreground_dirty) PostMessageW(g_notify_hwnd, g_msg_foreground_dirty, 0, 0);
        if (g_msg_windows_dirty) PostMessageW(g_notify_hwnd, g_msg_windows_dirty, 0, 0);
        return;
    }
    if (event == EVENT_OBJECT_DESTROY) {
        if (is_tracked_hwnd(hwnd) && g_msg_windows_dirty) {
            PostMessageW(g_notify_hwnd, g_msg_windows_dirty, 0, 0);
        }
        return;
    }
    if (GetAncestor(hwnd, GA_ROOT) == hwnd && g_msg_windows_dirty) {
        PostMessageW(g_notify_hwnd, g_msg_windows_dirty, 0, 0);
    }
}

BOOL as_apps_tracker_init(HWND notify_hwnd, UINT msg_windows_dirty, UINT msg_foreground_dirty)
{
    g_notify_hwnd = notify_hwnd;
    g_msg_windows_dirty = msg_windows_dirty;
    g_msg_foreground_dirty = msg_foreground_dirty;

    ensure_proc_aumid_fn();

    if (!g_vdm) {
        CoCreateInstance(&k_clsid_vdm, NULL, CLSCTX_INPROC_SERVER, &k_iid_vdm, (void **)&g_vdm);
    }

    DWORD flags = WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS;
    g_hooks[0] = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, NULL, on_tracker_winevent, 0, 0, flags);
    g_hooks[1] = SetWinEventHook(EVENT_SYSTEM_MINIMIZESTART, EVENT_SYSTEM_MINIMIZEEND, NULL, on_tracker_winevent, 0, 0, flags);
    /* Start at EVENT_OBJECT_DESTROY (skipping noisy EVENT_OBJECT_CREATE for child controls/DOM nodes) */
    g_hooks[2] = SetWinEventHook(EVENT_OBJECT_DESTROY, EVENT_OBJECT_HIDE, NULL, on_tracker_winevent, 0, 0, flags);
    g_hooks[3] = SetWinEventHook(EVENT_OBJECT_CLOAKED, EVENT_OBJECT_UNCLOAKED, NULL, on_tracker_winevent, 0, 0, flags);

    return TRUE;
}

void as_apps_tracker_shutdown(void)
{
    for (unsigned i = 0; i < ARRAYSIZE(g_hooks); i++) {
        if (g_hooks[i]) {
            UnhookWinEvent(g_hooks[i]);
            g_hooks[i] = NULL;
        }
    }
    if (g_vdm) {
        g_vdm->lpVtbl->Release(g_vdm);
        g_vdm = NULL;
    }
    g_notify_hwnd = NULL;
    g_window_count = 0;
    g_proc_cache_count = 0;
    g_wnd_aumid_count = 0;
    g_pin_match_cache_count = 0;
}

int as_apps_tracker_window_count(void)
{
    return g_window_count;
}

typedef struct {
    DWORD frame_pid;
    DWORD core_pid;
} CoreWindowSearch;

static BOOL CALLBACK find_core_window_cb(HWND child, LPARAM lparam)
{
    CoreWindowSearch *s = (CoreWindowSearch *)lparam;
    DWORD cpid = 0;
    GetWindowThreadProcessId(child, &cpid);
    if (cpid && cpid != s->frame_pid) {
        wchar_t cls[64] = {0};
        if (GetClassNameW(child, cls, ARRAYSIZE(cls)) > 0 &&
            wcscmp(cls, L"Windows.UI.Core.CoreWindow") == 0) {
            s->core_pid = cpid;
            return FALSE;
        }
    }
    return TRUE;
}

static void expand_short_exe_path(wchar_t *exe, size_t cap)
{
    if (exe[0] == 0 || exe[1] != L':' || !wcschr(exe, L'~')) return;
    wchar_t expanded[AS_PATH_CAP];
    DWORD n = GetLongPathNameW(exe, expanded, ARRAYSIZE(expanded));
    if (n > 0 && n < ARRAYSIZE(expanded)) lstrcpynW(exe, expanded, (int)cap);
}

static const ProcCacheEntry *lookup_or_add_proc_info(DWORD pid)
{
    ensure_proc_aumid_fn();
    for (int i = 0; i < g_proc_cache_count; i++) {
        if (g_proc_cache[i].pid == pid) {
            g_proc_cache[i].alive = TRUE;
            return &g_proc_cache[i];
        }
    }

    if (g_proc_cache_count >= (int)ARRAYSIZE(g_proc_cache)) {
        return NULL;
    }

    ProcCacheEntry *entry = &g_proc_cache[g_proc_cache_count++];
    memset(entry, 0, sizeof(*entry));
    entry->pid = pid;
    entry->alive = TRUE;

    HANDLE hproc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (hproc) {
        DWORD sz = ARRAYSIZE(entry->exe_path);
        if (QueryFullProcessImageNameW(hproc, 0, entry->exe_path, &sz)) {
            expand_short_exe_path(entry->exe_path, ARRAYSIZE(entry->exe_path));
            const wchar_t *base = wcsrchr(entry->exe_path, L'\\');
            base = base ? base + 1 : entry->exe_path;
            if (_wcsicmp(base, L"explorer.exe") == 0) {
                lstrcpynW(entry->friendly_name, L"\x6587\x4EF6\x8D44\x6E90\x7BA1\x7406\x5668", ARRAYSIZE(entry->friendly_name));
            } else {
                as_shortcut_friendly_exe_name(entry->exe_path, entry->friendly_name, ARRAYSIZE(entry->friendly_name));
            }
        }
        if (g_get_proc_aumid) {
            UINT32 alen = ARRAYSIZE(entry->aumid);
            if (g_get_proc_aumid(hproc, &alen, entry->aumid) != ERROR_SUCCESS) {
                entry->aumid[0] = 0;
            }
        }
        CloseHandle(hproc);
    }
    return entry;
}

static const wchar_t *lookup_window_aumid(HWND hwnd)
{
    for (int i = 0; i < g_wnd_aumid_count; i++) {
        if (g_wnd_aumid_cache[i].hwnd == hwnd) {
            g_wnd_aumid_cache[i].alive = TRUE;
            return g_wnd_aumid_cache[i].has_aumid ? g_wnd_aumid_cache[i].aumid : NULL;
        }
    }

    if (g_wnd_aumid_count >= (int)ARRAYSIZE(g_wnd_aumid_cache)) return NULL;
    WndAumidEntry *we = &g_wnd_aumid_cache[g_wnd_aumid_count++];
    memset(we, 0, sizeof(*we));
    we->hwnd = hwnd;
    we->alive = TRUE;

    IPropertyStore *store = NULL;
    if (SUCCEEDED(SHGetPropertyStoreForWindow(hwnd, &IID_IPropertyStore, (void **)&store)) && store) {
        PROPVARIANT pv;
        PropVariantInit(&pv);
        if (SUCCEEDED(store->lpVtbl->GetValue(store, &k_pkey_aumid, &pv))) {
            if (pv.vt == VT_LPWSTR && pv.pwszVal && pv.pwszVal[0]) {
                lstrcpynW(we->aumid, pv.pwszVal, ARRAYSIZE(we->aumid));
                we->has_aumid = TRUE;
            }
            PropVariantClear(&pv);
        }
        store->lpVtbl->Release(store);
    }
    return we->has_aumid ? we->aumid : NULL;
}

static BOOL is_guid_empty(const GUID *g)
{
    static const GUID zero = {0};
    return memcmp(g, &zero, sizeof(GUID)) == 0;
}

static BOOL inspect_top_window(HWND hwnd, TrackedWindow *out_win)
{
    if (!IsWindowVisible(hwnd)) return FALSE;

    LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    BOOL app_window = (ex & WS_EX_APPWINDOW) != 0;
    if (!app_window) {
        if ((ex & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE)) != 0) return FALSE;
        if (GetWindow(hwnd, GW_OWNER) != NULL) return FALSE;
    }

    wchar_t cls[96] = {0};
    if (GetClassNameW(hwnd, cls, ARRAYSIZE(cls)) <= 0 || is_ignored_window_class(cls)) {
        return FALSE;
    }

    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (!pid || pid == GetCurrentProcessId()) return FALSE;

    DWORD cloaked = 0;
    BOOL other_desktop = FALSE;
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked != 0) {
        BOOL has_id = FALSE;
        BOOL empty_guid = TRUE;
        BOOL on_current = TRUE;
        if (g_vdm) {
            GUID desk_id = {0};
            if (SUCCEEDED(g_vdm->lpVtbl->GetWindowDesktopId(g_vdm, hwnd, &desk_id))) {
                has_id = TRUE;
                empty_guid = is_guid_empty(&desk_id);
            }
            BOOL cur = TRUE;
            if (SUCCEEDED(g_vdm->lpVtbl->IsWindowOnCurrentVirtualDesktop(g_vdm, hwnd, &cur))) {
                on_current = cur;
            }
        }
        if (!as_apps_should_keep_cloaked_window(cloaked, has_id, empty_guid, on_current)) {
            return FALSE;
        }
        other_desktop = TRUE;
    }

    wchar_t title[160] = {0};
    if (GetWindowTextW(hwnd, title, ARRAYSIZE(title)) <= 0) return FALSE;
    const wchar_t *tp = title;
    while (*tp == L' ' || *tp == L'\t') tp++;
    if (!*tp) return FALSE;

    BOOL minimized = IsIconic(hwnd);
    if (!minimized) {
        RECT rc = {0};
        if (GetWindowRect(hwnd, &rc) && (rc.right <= rc.left || rc.bottom <= rc.top)) {
            return FALSE;
        }
    }

    DWORD app_pid = pid;
    if (wcscmp(cls, L"ApplicationFrameWindow") == 0) {
        CoreWindowSearch search = { pid, 0 };
        EnumChildWindows(hwnd, find_core_window_cb, (LPARAM)&search);
        if (search.core_pid != 0) app_pid = search.core_pid;
    }

    const ProcCacheEntry *pinfo = lookup_or_add_proc_info(app_pid);
    const wchar_t *wnd_aumid = lookup_window_aumid(hwnd);
    const wchar_t *effective_aumid = wnd_aumid ? wnd_aumid : ((pinfo && pinfo->aumid[0]) ? pinfo->aumid : NULL);

    /* Suspended UWP frame with no CoreWindow child and no AUMID */
    if (wcscmp(cls, L"ApplicationFrameWindow") == 0 && app_pid == pid && !effective_aumid) {
        return FALSE;
    }

    memset(out_win, 0, sizeof(*out_win));
    out_win->hwnd = hwnd;
    out_win->pid = app_pid;
    out_win->minimized = minimized;
    out_win->other_desktop = other_desktop;
    if (pinfo && pinfo->exe_path[0]) {
        lstrcpynW(out_win->exe_path, pinfo->exe_path, ARRAYSIZE(out_win->exe_path));
    }
    if (effective_aumid) {
        lstrcpynW(out_win->aumid, effective_aumid, ARRAYSIZE(out_win->aumid));
    }
    lstrcpynW(out_win->title, title, ARRAYSIZE(out_win->title));
    return TRUE;
}

static BOOL CALLBACK enum_windows_cb(HWND hwnd, LPARAM lparam)
{
    (void)lparam;
    if (g_window_count >= AS_MAX_TRACKED_WINDOWS) return FALSE;
    TrackedWindow tw;
    if (inspect_top_window(hwnd, &tw)) {
        g_windows[g_window_count++] = tw;
    }
    return TRUE;
}

static void refresh_tracked_windows(void)
{
    for (int i = 0; i < g_proc_cache_count; i++) g_proc_cache[i].alive = FALSE;
    for (int i = 0; i < g_wnd_aumid_count; i++) g_wnd_aumid_cache[i].alive = FALSE;

    g_window_count = 0;
    EnumWindows(enum_windows_cb, 0);

    /* Prune dead PID and HWND caches */
    int pc_out = 0;
    for (int i = 0; i < g_proc_cache_count; i++) {
        if (g_proc_cache[i].alive) {
            if (pc_out != i) g_proc_cache[pc_out] = g_proc_cache[i];
            pc_out++;
        }
    }
    g_proc_cache_count = pc_out;

    int wc_out = 0;
    for (int i = 0; i < g_wnd_aumid_count; i++) {
        if (g_wnd_aumid_cache[i].alive) {
            if (wc_out != i) g_wnd_aumid_cache[wc_out] = g_wnd_aumid_cache[i];
            wc_out++;
        }
    }
    g_wnd_aumid_count = wc_out;
}

static BOOL is_aumid_pin(const AsPinnedApp *pin)
{
    return !_wcsicmp(pin->kind, L"aumid") || !_wcsicmp(pin->kind, L"uwp");
}

static void resolve_pin_match(const AsPinnedApp *pin, wchar_t *out_exe, size_t exe_cap,
    wchar_t *out_aumid, size_t aumid_cap, BOOL *requires_aumid)
{
    out_exe[0] = 0;
    out_aumid[0] = 0;
    BOOL explicit_launch = is_aumid_pin(pin) || pin->args[0];
    if (requires_aumid) *requires_aumid = explicit_launch;
    BOOL shortcut_has_args = FALSE;

    for (int i = 0; i < g_pin_match_cache_count; i++) {
        const PinMatchCacheEntry *ce = &g_pin_match_cache[i];
        if (wcscmp(ce->pin_id, pin->id) == 0 &&
            wcscmp(ce->pin_target, pin->target) == 0 &&
            wcscmp(ce->pin_aumid, pin->app_user_model_id) == 0) {
            lstrcpynW(out_exe, ce->resolved_exe, (int)exe_cap);
            lstrcpynW(out_aumid, ce->resolved_aumid, (int)aumid_cap);
            if (requires_aumid && ce->shortcut_has_args) *requires_aumid = TRUE;
            return;
        }
    }

    if (pin->app_user_model_id[0]) {
        lstrcpynW(out_aumid, pin->app_user_model_id, (int)aumid_cap);
    }

    wchar_t target[AS_PATH_CAP] = {0};
    DWORD exp = ExpandEnvironmentStringsW(pin->target, target, ARRAYSIZE(target));
    if (!exp || exp >= ARRAYSIZE(target)) {
        lstrcpynW(target, pin->target, ARRAYSIZE(target));
    }

    if (_wcsicmp(pin->kind, L"exe") == 0 || _wcsicmp(pin->kind, L"shell") == 0) {
        if (wcschr(target, L'\\') || wcschr(target, L':')) {
            lstrcpynW(out_exe, target, (int)exe_cap);
        } else if (target[0]) {
            wchar_t cand[AS_PATH_CAP];
            DWORD sys_len = ExpandEnvironmentStringsW(L"%SystemRoot%\\System32", cand, ARRAYSIZE(cand));
            if (sys_len > 0 && sys_len + wcslen(target) + 2 < ARRAYSIZE(cand)) {
                wcscat(cand, L"\\");
                wcscat(cand, target);
                if (GetFileAttributesW(cand) != INVALID_FILE_ATTRIBUTES) {
                    lstrcpynW(out_exe, cand, (int)exe_cap);
                }
            }
            if (!out_exe[0]) {
                DWORD win_len = ExpandEnvironmentStringsW(L"%SystemRoot%", cand, ARRAYSIZE(cand));
                if (win_len > 0 && win_len + wcslen(target) + 2 < ARRAYSIZE(cand)) {
                    wcscat(cand, L"\\");
                    wcscat(cand, target);
                    if (GetFileAttributesW(cand) != INVALID_FILE_ATTRIBUTES) {
                        lstrcpynW(out_exe, cand, (int)exe_cap);
                    }
                }
            }
        }
    } else if (_wcsicmp(pin->kind, L"lnk") == 0) {
        AsShortcutInfo sc;
        if (as_shortcut_read_lnk(target, &sc)) {
            shortcut_has_args = sc.args[0] != 0;
            if (sc.target[0]) lstrcpynW(out_exe, sc.target, (int)exe_cap);
            if (!out_aumid[0] && sc.aumid[0]) lstrcpynW(out_aumid, sc.aumid, (int)aumid_cap);
        }
    } else if (is_aumid_pin(pin)) {
        if (!out_aumid[0]) {
            const wchar_t *prefix = L"shell:AppsFolder\\";
            size_t plen = wcslen(prefix);
            if (_wcsnicmp(target, prefix, plen) == 0) {
                lstrcpynW(out_aumid, target + plen, (int)aumid_cap);
            } else {
                lstrcpynW(out_aumid, target, (int)aumid_cap);
            }
        }
        const AsAppEntry *ce = as_catalog_find_by_aumid(out_aumid);
        if (ce && ce->exe_path[0]) {
            lstrcpynW(out_exe, ce->exe_path, (int)exe_cap);
        }
    }

    expand_short_exe_path(out_exe, exe_cap);
    if (requires_aumid && shortcut_has_args) *requires_aumid = TRUE;

    if (!is_aumid_pin(pin) || as_catalog_count() > 0) {
        if (g_pin_match_cache_count >= (int)ARRAYSIZE(g_pin_match_cache)) {
            g_pin_match_cache_count = 0;
        }
        PinMatchCacheEntry *slot = &g_pin_match_cache[g_pin_match_cache_count++];
        memset(slot, 0, sizeof(*slot));
        lstrcpynW(slot->pin_id, pin->id, ARRAYSIZE(slot->pin_id));
        lstrcpynW(slot->pin_target, pin->target, ARRAYSIZE(slot->pin_target));
        lstrcpynW(slot->pin_aumid, pin->app_user_model_id, ARRAYSIZE(slot->pin_aumid));
        lstrcpynW(slot->resolved_exe, out_exe, ARRAYSIZE(slot->resolved_exe));
        lstrcpynW(slot->resolved_aumid, out_aumid, ARRAYSIZE(slot->resolved_aumid));
        slot->shortcut_has_args = shortcut_has_args;
    }
}

int as_apps_find_existing_pin(const AsConfig *cfg, const AsPinnedApp *pin)
{
    if (!cfg || !pin || !pin->id[0]) return -1;
    wchar_t exe[AS_PATH_CAP], aumid[160];
    resolve_pin_match(pin, exe, ARRAYSIZE(exe), aumid, ARRAYSIZE(aumid), NULL);
    for (int i = 0; i < cfg->dock.pinned_count; i++) {
        const AsPinnedApp *current = &cfg->dock.pinned[i];
        if (!_wcsicmp(current->id, pin->id)) return i;
        if (wcscmp(current->args, pin->args)) continue;
        wchar_t other_exe[AS_PATH_CAP], other_aumid[160];
        resolve_pin_match(current, other_exe, ARRAYSIZE(other_exe), other_aumid, ARRAYSIZE(other_aumid), NULL);
        if (aumid[0] && other_aumid[0]) {
            if (!_wcsicmp(aumid, other_aumid)) return i;
        } else if (!_wcsicmp(current->target, pin->target) ||
            (exe[0] && other_exe[0] && !_wcsicmp(exe, other_exe))) {
            return i;
        }
    }
    return -1;
}

int as_apps_pin_window_match_rank(const wchar_t *pin_exe, const wchar_t *pin_aumid,
    BOOL requires_aumid, const wchar_t *window_exe, const wchar_t *window_aumid)
{
    if (pin_aumid[0] && window_aumid[0]) {
        if (_wcsicmp(pin_aumid, window_aumid) == 0) return 2;
        if (requires_aumid || wcschr(pin_aumid, L'!') || wcschr(window_aumid, L'!')) return 0;
        /* A plain desktop launcher may have an installation-wide ID, such as
         * Chrome, while its windows append a profile suffix to that ID. */
        size_t prefix_len = wcslen(pin_aumid);
        if (_wcsnicmp(pin_aumid, window_aumid, prefix_len) != 0 ||
            window_aumid[prefix_len] != L'.') return 0;
    }
    return pin_exe[0] && window_exe[0] && _wcsicmp(pin_exe, window_exe) == 0 ? 1 : 0;
}

static void assign_pin_windows(const AsConfig *cfg, int *owners)
{
    int ranks[AS_MAX_TRACKED_WINDOWS] = {0};
    for (int w = 0; w < g_window_count; w++) owners[w] = -1;
    for (int p = 0; p < cfg->dock.pinned_count; p++) {
        const AsPinnedApp *pin = &cfg->dock.pinned[p];
        if (as_pin_is_files_zone(pin) || _wcsicmp(pin->kind, L"internal") == 0) continue;
        wchar_t exe[AS_PATH_CAP], aumid[160];
        BOOL requires_aumid;
        resolve_pin_match(pin, exe, ARRAYSIZE(exe), aumid, ARRAYSIZE(aumid), &requires_aumid);
        for (int w = 0; w < g_window_count; w++) {
            const TrackedWindow *window = &g_windows[w];
            int rank = as_apps_pin_window_match_rank(exe, aumid, requires_aumid, window->exe_path, window->aumid);
            if (rank > ranks[w]) {
                ranks[w] = rank;
                owners[w] = p;
            }
        }
    }
}

typedef struct {
    wchar_t key[AS_PATH_CAP];
    wchar_t label[128];
    wchar_t target[AS_PATH_CAP];
    wchar_t exe_path[AS_PATH_CAP];
    wchar_t aumid[160];
    wchar_t shortcut_path[AS_PATH_CAP];
    wchar_t cache_key[AS_PATH_CAP];
    HWND windows[AS_MAX_ITEM_WINDOWS];
    BOOL window_other_desktop[AS_MAX_ITEM_WINDOWS];
    int window_count;
    BOOL any_other_desktop;
} RunningGroup;

static BOOL path_is_rooted_w(const wchar_t *p)
{
    if (!p || !p[0]) return FALSE;
    if (p[0] == L'\\' || p[0] == L'/') return TRUE;
    if (p[1] == L':') return TRUE;
    return FALSE;
}

static BOOL path_exists_w(const wchar_t *p)
{
    if (!p || !p[0]) return FALSE;
    wchar_t exp[AS_PATH_CAP];
    DWORD n = ExpandEnvironmentStringsW(p, exp, ARRAYSIZE(exp));
    const wchar_t *check = (n > 0 && n < ARRAYSIZE(exp)) ? exp : p;
    return GetFileAttributesW(check) != INVALID_FILE_ATTRIBUTES;
}

BOOL as_apps_is_explorer_path(const wchar_t *path)
{
    if (!path || !path[0]) return FALSE;
    const wchar_t *base = wcsrchr(path, L'\\');
    const wchar_t *slash = wcsrchr(path, L'/');
    if (slash && (!base || slash > base)) base = slash;
    base = base ? base + 1 : path;
    return _wcsicmp(base, L"explorer.exe") == 0;
}

BOOL as_apps_item_is_explorer(const AsDockItem *item)
{
    if (!item) return FALSE;
    if (as_apps_is_explorer_path(item->exe_path) || as_apps_is_explorer_path(item->target)) {
        return TRUE;
    }
    for (int i = 0; i < item->window_count; i++) {
        HWND hw = item->windows[i];
        for (int w = 0; w < g_window_count; w++) {
            if (g_windows[w].hwnd == hw && as_apps_is_explorer_path(g_windows[w].exe_path)) {
                return TRUE;
            }
        }
    }
    return FALSE;
}

BOOL as_apps_get_window_title(HWND hwnd, wchar_t *out_title, size_t cap)
{
    if (!out_title || cap < 2) return FALSE;
    out_title[0] = 0;
    if (hwnd && IsWindow(hwnd)) {
        if (GetWindowTextW(hwnd, out_title, (int)cap) > 0 && out_title[0]) {
            return TRUE;
        }
    }
    for (int w = 0; w < g_window_count; w++) {
        if (g_windows[w].hwnd == hwnd && g_windows[w].title[0]) {
            lstrcpynW(out_title, g_windows[w].title, (int)cap);
            return TRUE;
        }
    }
    lstrcpynW(out_title, L"\x7A97\x53E3", (int)cap); /* 窗口 */
    return TRUE;
}

BOOL as_apps_target_exists(const AsPinnedApp *pin)
{
    if (!pin) return FALSE;
    if (_wcsicmp(pin->kind, L"internal") == 0 ||
        is_aumid_pin(pin) ||
        _wcsicmp(pin->kind, L"shell") == 0) {
        return TRUE;
    }
    wchar_t expanded[AS_PATH_CAP] = {0};
    DWORD n = ExpandEnvironmentStringsW(pin->target, expanded, ARRAYSIZE(expanded));
    const wchar_t *t = (n > 0 && n < ARRAYSIZE(expanded)) ? expanded : pin->target;
    if (!t[0]) return FALSE;
    if (_wcsnicmp(t, L"shell:", 6) == 0) return TRUE;
    if (!path_is_rooted_w(t)) return TRUE;
    if (GetFileAttributesW(t) == INVALID_FILE_ATTRIBUTES) return FALSE;
    if (_wcsicmp(pin->kind, L"lnk") == 0) {
        /* A shortcut whose target was deleted stays pinned but is shown as unavailable */
        wchar_t exe[AS_PATH_CAP], aumid[160];
        resolve_pin_match(pin, exe, ARRAYSIZE(exe), aumid, ARRAYSIZE(aumid), NULL);
        if (!aumid[0] && exe[0] && path_is_rooted_w(exe) && !(exe[0] == L'\\' && exe[1] == L'\\')) {
            return GetFileAttributesW(exe) != INVALID_FILE_ATTRIBUTES;
        }
    }
    return TRUE;
}

const wchar_t *as_apps_pin_file_kind(const wchar_t *path)
{
    if (!path) return NULL;
    const wchar_t *ext = wcsrchr(path, L'.');
    if (!ext || ext == path) return NULL;
    if (!_wcsicmp(ext, L".exe")) return L"exe";
    if (!_wcsicmp(ext, L".lnk")) return L"lnk";
    if (!_wcsicmp(ext, L".url")) return L"url";
    if (!_wcsicmp(ext, L".appref-ms")) return L"appref-ms";
    return NULL;
}

BOOL as_apps_build_pin_from_file(const wchar_t *path, AsPinnedApp *out_pin)
{
    const wchar_t *kind = as_apps_pin_file_kind(path);
    if (!kind || !out_pin) return FALSE;

    memset(out_pin, 0, sizeof(*out_pin));
    out_pin->show_in_launchpad = TRUE;
    lstrcpynW(out_pin->kind, kind, ARRAYSIZE(out_pin->kind));
    lstrcpynW(out_pin->target, path, ARRAYSIZE(out_pin->target));

    /* id = "file:" + lowercased path (matches ShellHost.Pins.PinFromFile) */
    wchar_t lowered[AS_PATH_CAP];
    lstrcpynW(lowered, path, ARRAYSIZE(lowered));
    _wcslwr(lowered);
    if (swprintf(out_pin->id, ARRAYSIZE(out_pin->id), L"file:%ls", lowered) < 0) {
        UINT64 hash = 14695981039346656037ULL;
        for (const wchar_t *p = lowered; *p; p++) {
            hash = (hash ^ (UINT16)*p) * 1099511628211ULL;
        }
        swprintf(out_pin->id, ARRAYSIZE(out_pin->id), L"file:%016llx", (unsigned long long)hash);
    }

    if (_wcsicmp(kind, L"exe") != 0) {
        const wchar_t *base = wcsrchr(path, L'\\');
        base = base ? base + 1 : path;
        lstrcpynW(out_pin->name, base, ARRAYSIZE(out_pin->name));
        wchar_t *dot = wcsrchr(out_pin->name, L'.');
        if (dot) *dot = 0;

        AsShortcutInfo sc;
        if (!_wcsicmp(kind, L"lnk") && as_shortcut_read_lnk(path, &sc) && sc.aumid[0]) {
            lstrcpynW(out_pin->app_user_model_id, sc.aumid, ARRAYSIZE(out_pin->app_user_model_id));
        }
    } else {
        as_shortcut_friendly_exe_name(path, out_pin->name, ARRAYSIZE(out_pin->name));
        const wchar_t *sep = wcsrchr(path, L'\\');
        if (sep && sep > path) {
            size_t dlen = (size_t)(sep - path);
            if (dlen >= ARRAYSIZE(out_pin->working_directory)) dlen = ARRAYSIZE(out_pin->working_directory) - 1;
            wcsncpy(out_pin->working_directory, path, dlen);
            out_pin->working_directory[dlen] = 0;
        }
    }

    lstrcpynW(out_pin->icon_cache_key, path, ARRAYSIZE(out_pin->icon_cache_key));
    return TRUE;
}

BOOL as_apps_build_pin_from_aumid(const wchar_t *aumid, const wchar_t *name, AsPinnedApp *out_pin)
{
    if (!out_pin || !aumid || !aumid[0] || wcslen(aumid) >= ARRAYSIZE(out_pin->app_user_model_id) ||
        wcspbrk(aumid, L"\\/:")) return FALSE;
    memset(out_pin, 0, sizeof(*out_pin));
    out_pin->show_in_launchpad = TRUE;
    swprintf(out_pin->id, ARRAYSIZE(out_pin->id), L"pin:uwp:%ls", aumid);
    lstrcpynW(out_pin->name, name && name[0] ? name : aumid, ARRAYSIZE(out_pin->name));
    lstrcpynW(out_pin->kind, L"aumid", ARRAYSIZE(out_pin->kind));
    swprintf(out_pin->target, ARRAYSIZE(out_pin->target), L"shell:AppsFolder\\%ls", aumid);
    lstrcpynW(out_pin->app_user_model_id, aumid, ARRAYSIZE(out_pin->app_user_model_id));
    lstrcpynW(out_pin->icon_cache_key, out_pin->target, ARRAYSIZE(out_pin->icon_cache_key));
    return TRUE;
}

BOOL as_apps_build_pin_from_dock_item(const AsDockItem *item, AsPinnedApp *out_pin)
{
    if (!item || !out_pin || item->is_trash || item->is_internal) return FALSE;

    const AsAppEntry *ce = (item->aumid && item->aumid[0]) ? as_catalog_find_by_aumid(item->aumid) : NULL;
    if (!ce && item->exe_path && item->exe_path[0]) {
        ce = as_catalog_find_by_exe(item->exe_path);
    }
    if (ce) {
        as_catalog_pin_from_entry(ce, out_pin);
        return TRUE;
    }
    if (item->aumid && wcschr(item->aumid, L'!')) {
        return as_apps_build_pin_from_aumid(item->aumid, item->label, out_pin);
    }

    if (item->exe_path && item->exe_path[0]) {
        if (!as_apps_build_pin_from_file(item->exe_path, out_pin)) return FALSE;
        if (item->label && item->label[0]) {
            lstrcpynW(out_pin->name, item->label, ARRAYSIZE(out_pin->name));
        }
        if (item->aumid && item->aumid[0]) {
            lstrcpynW(out_pin->app_user_model_id, item->aumid, ARRAYSIZE(out_pin->app_user_model_id));
        }
        return TRUE;
    }

    return as_apps_build_pin_from_aumid(item->aumid, item->label, out_pin);
}

BOOL as_apps_find_reveal_path(const AsDockItem *item, wchar_t *out_path, size_t cap)
{
    if (!item || !out_path || cap < 4 || item->is_internal || item->is_trash) return FALSE;
    out_path[0] = 0;

    const wchar_t *candidates[3] = { item->shortcut_path, item->exe_path, item->target };
    for (int i = 0; i < 3; i++) {
        const wchar_t *cand = candidates[i];
        if (!cand || !cand[0] || _wcsnicmp(cand, L"shell:", 6) == 0) continue;
        wchar_t exp[AS_PATH_CAP];
        DWORD n = ExpandEnvironmentStringsW(cand, exp, ARRAYSIZE(exp));
        const wchar_t *resolved = (n > 0 && n < ARRAYSIZE(exp)) ? exp : cand;
        if (path_is_rooted_w(resolved) && path_exists_w(resolved)) {
            lstrcpynW(out_path, resolved, (int)cap);
            return TRUE;
        }
    }
    return FALSE;
}

void as_apps_invalidate_pin_cache(void)
{
    g_pin_match_cache_count = 0;
}

void as_apps_dock_item_identity(const AsDockItem *item, AsAppIdentity *out)
{
    if (!out) return;
    memset(out, 0, sizeof(*out));
    if (!item) return;
    if (item->aumid && item->aumid[0]) lstrcpynW(out->aumid, item->aumid, ARRAYSIZE(out->aumid));
    if (item->exe_path && item->exe_path[0]) lstrcpynW(out->exe_path, item->exe_path, ARRAYSIZE(out->exe_path));
}

static BOOL compute_badges(int count)
{
    BOOL changed = FALSE;
    UINT gen = as_attention_generation();
    for (int i = 0; i < count && i < AS_MAX_DOCK_ITEMS; i++) {
        AsDockItem *it = &g_items[i];
        int badge = 0;
        BOOL dot = FALSE;
        if (!it->is_internal && !it->is_trash && !it->is_file_zone) {
            AsAppIdentity id;
            as_apps_dock_item_identity(it, &id);
            AsAttentionState st;
            if ((id.aumid[0] || id.exe_path[0]) && as_attention_get_for_identity(&id, &st)) {
                if (st.count > 0) badge = st.count;
                else dot = TRUE;
            }
        }
        it->badge_count = badge;
        it->badge_dot = dot;
        it->badge_gen = gen;
        if (badge != g_prev_badge_count[i] || dot != g_prev_badge_dot[i]) changed = TRUE;
        g_prev_badge_count[i] = badge;
        g_prev_badge_dot[i] = dot;
    }
    return changed;
}

AsDockChange as_apps_refresh_badges(const AsDockItem **out_items, int *out_count)
{
    BOOL changed = compute_badges(g_item_count);
    if (out_items) *out_items = g_items;
    if (out_count) *out_count = g_item_count;
    return changed ? AS_DOCK_INDICATORS_CHANGED : AS_DOCK_UNCHANGED;
}

static void fill_pinned_item(const AsPinnedApp *pin, int slot, BOOL *claimed,
    const int *owners, int pin_index, wchar_t *key_out)
{
    DockItemBacking *bk = &g_backing[slot];
    AsDockItem *it = &g_items[slot];
    memset(bk, 0, sizeof(*bk));
    memset(it, 0, sizeof(*it));

    swprintf(key_out, AS_PATH_CAP, L"pin:%ls", pin->id);
    lstrcpynW(bk->key, key_out, ARRAYSIZE(bk->key));
    lstrcpynW(bk->pin_id, pin->id, ARRAYSIZE(bk->pin_id));
    lstrcpynW(bk->pin_kind, pin->kind, ARRAYSIZE(bk->pin_kind));
    lstrcpynW(bk->label, pin->name[0] ? pin->name : pin->id, ARRAYSIZE(bk->label));

    it->key = bk->key;
    it->pin_id = bk->pin_id;
    it->pin_kind = bk->pin_kind;
    it->label = bk->label;
    it->is_pinned = TRUE;

    if (_wcsicmp(pin->kind, L"internal") == 0) {
        it->is_internal = TRUE;
        if (_wcsicmp(pin->target, L"launchpad") == 0) {
            bk->panel = L"internal:launchpad";
            bk->asset = L"launchpad.png";
        } else if (_wcsicmp(pin->target, AS_DOCK_NOTES_TARGET) == 0) {
            bk->panel = AS_DOCK_NOTES_PANEL;
            bk->asset = L"notes.png";
        } else {
            bk->panel = L"--native-settings";
            bk->asset = L"settings.png";
            /* Detect transition-period Settings window if open */
            for (int w = 0; w < g_window_count; w++) {
                if (!claimed[w] && wcscmp(g_windows[w].title, L"AquaShell \x8BBE\x7F6E") == 0) {
                    claimed[w] = TRUE;
                    if (it->window_count < AS_MAX_ITEM_WINDOWS) {
                        it->window_other_desktop[it->window_count] = g_windows[w].other_desktop;
                        it->windows[it->window_count++] = g_windows[w].hwnd;
                    }
                    if (g_windows[w].other_desktop) it->on_other_desktop = TRUE;
                }
            }
        }
        it->panel = bk->panel;
        it->asset = bk->asset;
        it->window = it->window_count > 0 ? it->windows[0] : NULL;
        return;
    }

    it->is_file_zone = as_pin_is_files_zone(pin);
    it->is_broken = !as_apps_target_exists(pin);
    wchar_t m_exe[AS_PATH_CAP] = {0}, m_aumid[160] = {0};
    if (!it->is_file_zone) {
        resolve_pin_match(pin, m_exe, ARRAYSIZE(m_exe), m_aumid, ARRAYSIZE(m_aumid), NULL);
        for (int w = 0; w < g_window_count; w++) {
            if (!claimed[w] && owners[w] == pin_index) {
                claimed[w] = TRUE;
                if (it->window_count < AS_MAX_ITEM_WINDOWS) {
                    it->window_other_desktop[it->window_count] = g_windows[w].other_desktop;
                    it->windows[it->window_count++] = g_windows[w].hwnd;
                }
                if (g_windows[w].other_desktop) it->on_other_desktop = TRUE;
            }
        }
    }
    it->window = it->window_count > 0 ? it->windows[0] : NULL;

    lstrcpynW(bk->target, pin->target, ARRAYSIZE(bk->target));
    lstrcpynW(bk->args, pin->args, ARRAYSIZE(bk->args));
    lstrcpynW(bk->working_dir, pin->working_directory, ARRAYSIZE(bk->working_dir));
    if (m_exe[0]) lstrcpynW(bk->exe_path, m_exe, ARRAYSIZE(bk->exe_path));
    if (m_aumid[0]) lstrcpynW(bk->aumid, m_aumid, ARRAYSIZE(bk->aumid));

    const AsAppEntry *ce = m_aumid[0] ? as_catalog_find_by_aumid(m_aumid) : NULL;
    if (!ce && m_exe[0]) ce = as_catalog_find_by_exe(m_exe);
    if (ce && ce->shortcut_path[0]) {
        lstrcpynW(bk->shortcut_path, ce->shortcut_path, ARRAYSIZE(bk->shortcut_path));
    } else if (_wcsicmp(pin->kind, L"lnk") == 0) {
        lstrcpynW(bk->shortcut_path, pin->target, ARRAYSIZE(bk->shortcut_path));
    }

    if (pin->icon_cache_key[0] &&
        (_wcsnicmp(pin->icon_cache_key, L"shell:", 6) == 0 ||
         _wcsnicmp(pin->icon_cache_key, L"::", 2) == 0 ||
         wcschr(pin->icon_cache_key, L'\\') != NULL ||
         wcschr(pin->icon_cache_key, L'%') != NULL)) {
        lstrcpynW(bk->cache_key, pin->icon_cache_key, ARRAYSIZE(bk->cache_key));
    } else if (is_aumid_pin(pin) && m_aumid[0]) {
        swprintf(bk->cache_key, ARRAYSIZE(bk->cache_key), L"shell:AppsFolder\\%ls", m_aumid);
    } else if (m_exe[0]) {
        lstrcpynW(bk->cache_key, m_exe, ARRAYSIZE(bk->cache_key));
    } else {
        lstrcpynW(bk->cache_key, pin->target, ARRAYSIZE(bk->cache_key));
    }

    if (m_exe[0]) lstrcpynW(bk->icon_file, m_exe, ARRAYSIZE(bk->icon_file));
    it->target = bk->target;
    it->args = bk->args[0] ? bk->args : NULL;
    it->working_dir = bk->working_dir[0] ? bk->working_dir : NULL;
    it->exe_path = bk->exe_path[0] ? bk->exe_path : NULL;
    it->aumid = bk->aumid[0] ? bk->aumid : NULL;
    it->shortcut_path = bk->shortcut_path[0] ? bk->shortcut_path : NULL;
    it->cache_key = bk->cache_key;
    it->icon_file = bk->icon_file[0] ? bk->icon_file : NULL;

    /* Detect real filesystem directory for pinned folders (including .lnk shortcuts to folders) */
    if (it->is_file_zone && !it->is_broken && _wcsicmp(pin->kind, L"shellitem") != 0 &&
        _wcsicmp(pin->kind, L"url") != 0) {
        wchar_t candidate[AS_PATH_CAP] = {0};
        if (_wcsicmp(pin->kind, L"lnk") == 0) {
            AsShortcutInfo sc;
            if (as_shortcut_read_lnk(pin->target, &sc) && sc.target[0]) {
                lstrcpynW(candidate, sc.target, ARRAYSIZE(candidate));
            }
        } else {
            DWORD n = ExpandEnvironmentStringsW(pin->target, candidate, ARRAYSIZE(candidate));
            if (n == 0 || n >= ARRAYSIZE(candidate)) {
                lstrcpynW(candidate, pin->target, ARRAYSIZE(candidate));
            }
        }
        if (candidate[0]) {
            DWORD attrs = GetFileAttributesW(candidate);
            if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0) {
                lstrcpynW(bk->folder_path, candidate, ARRAYSIZE(bk->folder_path));
                it->is_folder = TRUE;
                it->folder_path = bk->folder_path;
                it->folder_display = as_dock_folder_parse_display(pin->folder_display);
                it->folder_sort = as_dock_folder_parse_sort(pin->folder_sort);
                it->folder_color = as_dock_folder_parse_color(pin->folder_color);
                it->folder_click = as_dock_folder_parse_click(pin->folder_click);
                it->folder_stamp = as_dock_folder_write_stamp(bk->folder_path);
            }
        }
    }
}

AsDockChange as_apps_refresh_dock_items(const AsDockItem **out_items, int *out_count)
{
    refresh_tracked_windows();

    const AsConfig *cfg = as_config_store_get();
    BOOL claimed[AS_MAX_TRACKED_WINDOWS] = {0};
    int owners[AS_MAX_TRACKED_WINDOWS];
    assign_pin_windows(cfg, owners);

    wchar_t new_keys[AS_MAX_DOCK_ITEMS][AS_PATH_CAP];
    int next_count = 0;

    /* 1. Pinned apps (left zone) from config.json */
    for (int p = 0; p < cfg->dock.pinned_count && next_count < AS_MAX_DOCK_ITEMS - 1; p++) {
        if (as_pin_is_files_zone(&cfg->dock.pinned[p])) continue;
        fill_pinned_item(&cfg->dock.pinned[p], next_count, claimed, owners, p, new_keys[next_count]);
        next_count++;
    }

    /* 2. Group unpinned running apps (one icon per app, preserving appearance order, no 8-app cap!) */
    RunningGroup groups[AS_MAX_DOCK_ITEMS];
    int group_count = 0;

    if (cfg->dock.show_unpinned_running_apps) {
        for (int w = 0; w < g_window_count; w++) {
            if (claimed[w]) continue;
            const TrackedWindow *tw = &g_windows[w];
            const AsAppEntry *ce = tw->aumid[0] ? as_catalog_find_by_aumid(tw->aumid) : NULL;
            if (!ce && tw->exe_path[0]) ce = as_catalog_find_by_exe(tw->exe_path);

            wchar_t gkey[AS_PATH_CAP];
            if (ce) {
                swprintf(gkey, ARRAYSIZE(gkey), L"run:%ls", ce->id);
            } else if (tw->aumid[0]) {
                swprintf(gkey, ARRAYSIZE(gkey), L"run:%ls", tw->aumid);
            } else if (tw->exe_path[0]) {
                swprintf(gkey, ARRAYSIZE(gkey), L"run:%ls", tw->exe_path);
            } else {
                swprintf(gkey, ARRAYSIZE(gkey), L"run:pid:%lu", (unsigned long)tw->pid);
            }

            int g_idx = -1;
            for (int g = 0; g < group_count; g++) {
                if (_wcsicmp(groups[g].key, gkey) == 0) {
                    g_idx = g;
                    break;
                }
            }

            if (g_idx < 0 && group_count < (int)ARRAYSIZE(groups)) {
                g_idx = group_count++;
                RunningGroup *ng = &groups[g_idx];
                memset(ng, 0, sizeof(*ng));
                lstrcpynW(ng->key, gkey, ARRAYSIZE(ng->key));

                if (ce && ce->name[0]) {
                    lstrcpynW(ng->label, ce->name, ARRAYSIZE(ng->label));
                } else {
                    const ProcCacheEntry *pc = lookup_or_add_proc_info(tw->pid);
                    if (pc && pc->friendly_name[0]) {
                        lstrcpynW(ng->label, pc->friendly_name, ARRAYSIZE(ng->label));
                    } else {
                        lstrcpynW(ng->label, tw->title, ARRAYSIZE(ng->label));
                    }
                }

                if (ce && ce->launch_target[0]) {
                    lstrcpynW(ng->target, ce->launch_target, ARRAYSIZE(ng->target));
                } else if (tw->exe_path[0]) {
                    lstrcpynW(ng->target, tw->exe_path, ARRAYSIZE(ng->target));
                } else if (tw->aumid[0]) {
                    swprintf(ng->target, ARRAYSIZE(ng->target), L"shell:AppsFolder\\%ls", tw->aumid);
                }

                if (tw->exe_path[0]) {
                    lstrcpynW(ng->exe_path, tw->exe_path, ARRAYSIZE(ng->exe_path));
                } else if (ce && ce->exe_path[0]) {
                    lstrcpynW(ng->exe_path, ce->exe_path, ARRAYSIZE(ng->exe_path));
                }
                if (tw->aumid[0]) {
                    lstrcpynW(ng->aumid, tw->aumid, ARRAYSIZE(ng->aumid));
                } else if (ce && ce->aumid[0]) {
                    lstrcpynW(ng->aumid, ce->aumid, ARRAYSIZE(ng->aumid));
                }
                if (ce && ce->shortcut_path[0]) {
                    lstrcpynW(ng->shortcut_path, ce->shortcut_path, ARRAYSIZE(ng->shortcut_path));
                }

                if (ce && ce->icon_source[0]) {
                    lstrcpynW(ng->cache_key, ce->icon_source, ARRAYSIZE(ng->cache_key));
                } else if (tw->aumid[0] && !tw->exe_path[0]) {
                    swprintf(ng->cache_key, ARRAYSIZE(ng->cache_key), L"shell:AppsFolder\\%ls", tw->aumid);
                } else {
                    lstrcpynW(ng->cache_key, tw->exe_path, ARRAYSIZE(ng->cache_key));
                }
            }

            if (g_idx >= 0) {
                RunningGroup *rg = &groups[g_idx];
                if (rg->window_count < AS_MAX_ITEM_WINDOWS) {
                    rg->window_other_desktop[rg->window_count] = tw->other_desktop;
                    rg->windows[rg->window_count++] = tw->hwnd;
                }
                if (tw->other_desktop) rg->any_other_desktop = TRUE;
            }
        }
    }

    /* Reconcile g_running_order so existing unpinned icons keep stable positions */
    int kept_order = 0;
    for (int o = 0; o < g_running_order_count; o++) {
        BOOL still_alive = FALSE;
        for (int g = 0; g < group_count; g++) {
            if (_wcsicmp(g_running_order[o], groups[g].key) == 0) {
                still_alive = TRUE;
                break;
            }
        }
        if (still_alive) {
            if (kept_order != o) {
                lstrcpynW(g_running_order[kept_order], g_running_order[o], AS_PATH_CAP);
            }
            kept_order++;
        }
    }
    g_running_order_count = kept_order;

    for (int g = 0; g < group_count; g++) {
        BOOL present = FALSE;
        for (int o = 0; o < g_running_order_count; o++) {
            if (_wcsicmp(g_running_order[o], groups[g].key) == 0) {
                present = TRUE;
                break;
            }
        }
        if (!present && g_running_order_count < AS_MAX_DOCK_ITEMS) {
            lstrcpynW(g_running_order[g_running_order_count++], groups[g].key, AS_PATH_CAP);
        }
    }

    int reserve_for_trash = (cfg->dock.show_recycle_bin ? 1 : 0) + as_pins_zone_count(cfg, TRUE);
    BOOL first_unpinned = TRUE;
    for (int o = 0; o < g_running_order_count && next_count < AS_MAX_DOCK_ITEMS - reserve_for_trash; o++) {
        const RunningGroup *rg = NULL;
        for (int g = 0; g < group_count; g++) {
            if (_wcsicmp(groups[g].key, g_running_order[o]) == 0) {
                rg = &groups[g];
                break;
            }
        }
        if (!rg) continue;

        DockItemBacking *bk = &g_backing[next_count];
        AsDockItem *it = &g_items[next_count];
        memset(bk, 0, sizeof(*bk));
        memset(it, 0, sizeof(*it));

        lstrcpynW(new_keys[next_count], rg->key, AS_PATH_CAP);
        lstrcpynW(bk->key, rg->key, ARRAYSIZE(bk->key));
        lstrcpynW(bk->label, rg->label, ARRAYSIZE(bk->label));
        lstrcpynW(bk->target, rg->target, ARRAYSIZE(bk->target));
        lstrcpynW(bk->exe_path, rg->exe_path, ARRAYSIZE(bk->exe_path));
        lstrcpynW(bk->aumid, rg->aumid, ARRAYSIZE(bk->aumid));
        lstrcpynW(bk->shortcut_path, rg->shortcut_path, ARRAYSIZE(bk->shortcut_path));
        lstrcpynW(bk->cache_key, rg->cache_key, ARRAYSIZE(bk->cache_key));
        lstrcpynW(bk->icon_file, rg->target, ARRAYSIZE(bk->icon_file));

        it->key = bk->key;
        it->label = bk->label;
        it->target = bk->target[0] ? bk->target : NULL;
        it->exe_path = bk->exe_path[0] ? bk->exe_path : NULL;
        it->aumid = bk->aumid[0] ? bk->aumid : NULL;
        it->shortcut_path = bk->shortcut_path[0] ? bk->shortcut_path : NULL;
        it->cache_key = bk->cache_key[0] ? bk->cache_key : NULL;
        it->icon_file = bk->icon_file[0] ? bk->icon_file : NULL;
        it->window_count = rg->window_count;
        for (int k = 0; k < rg->window_count; k++) {
            it->windows[k] = rg->windows[k];
            it->window_other_desktop[k] = rg->window_other_desktop[k];
        }
        it->window = rg->window_count > 0 ? rg->windows[0] : NULL;
        it->on_other_desktop = rg->any_other_desktop;
        it->separator_before = first_unpinned && (next_count > 0);
        first_unpinned = FALSE;
        next_count++;
    }

    /* 3. Pinned documents, folders and web addresses (right zone) */
    BOOL any_files = FALSE;
    int reserve_trash_slot = cfg->dock.show_recycle_bin ? 1 : 0;
    for (int p = 0; p < cfg->dock.pinned_count && next_count < AS_MAX_DOCK_ITEMS - reserve_trash_slot; p++) {
        if (!as_pin_is_files_zone(&cfg->dock.pinned[p])) continue;
        fill_pinned_item(&cfg->dock.pinned[p], next_count, claimed, owners, p, new_keys[next_count]);
        g_items[next_count].separator_before = !any_files && next_count > 0;
        any_files = TRUE;
        next_count++;
    }

    /* 4. Optional Recycle Bin */
    BOOL trash_full = FALSE;
    if (cfg->dock.show_recycle_bin && next_count < AS_MAX_DOCK_ITEMS) {
        SHQUERYRBINFO rb = { sizeof(rb), 0, 0 };
        trash_full = SUCCEEDED(SHQueryRecycleBinW(NULL, &rb)) && rb.i64NumItems > 0;

        DockItemBacking *bk = &g_backing[next_count];
        AsDockItem *it = &g_items[next_count];
        memset(bk, 0, sizeof(*bk));
        memset(it, 0, sizeof(*it));

        lstrcpynW(new_keys[next_count], L"trash", AS_PATH_CAP);
        lstrcpynW(bk->key, L"trash", ARRAYSIZE(bk->key));
        lstrcpynW(bk->label, L"\x56DE\x6536\x7AD9", ARRAYSIZE(bk->label));
        lstrcpynW(bk->target, L"shell:RecycleBinFolder", ARRAYSIZE(bk->target));
        lstrcpynW(bk->icon_file, L"%SystemRoot%\\System32\\imageres.dll", ARRAYSIZE(bk->icon_file));
        bk->asset = trash_full ? L"trash-full.png" : L"trash-empty.png";
        bk->icon_index = -54;

        it->key = bk->key;
        it->label = bk->label;
        it->target = bk->target;
        it->asset = bk->asset;
        it->icon_file = bk->icon_file;
        it->icon_index = bk->icon_index;
        it->is_trash = TRUE;
        it->trash_full = trash_full;
        it->separator_before = (next_count > 0) && !any_files;
        next_count++;
    }

    /* Determine whether layout (item keys/order/trash icon) or running indicators changed */
    BOOL layout_changed = (next_count != g_item_count) || (trash_full != g_prev_trash_full);
    BOOL indicators_changed = compute_badges(next_count);

    for (int i = 0; i < next_count; i++) {
        ULONGLONG fsig = 0;
        if (g_items[i].is_folder) {
            fsig = (g_items[i].folder_stamp ^ ((ULONGLONG)g_items[i].folder_display << 56) ^
                ((ULONGLONG)g_items[i].folder_sort << 52) ^ ((ULONGLONG)g_items[i].folder_color << 44) ^
                ((ULONGLONG)g_items[i].folder_click << 40)) | 1ULL;
        }
        if (!layout_changed && (_wcsicmp(new_keys[i], g_prev_keys[i]) != 0 || fsig != g_prev_folder_sig[i])) {
            layout_changed = TRUE;
        }
        if (!layout_changed &&
            (g_items[i].window != g_prev_hwnd[i] ||
             g_items[i].window_count != g_prev_win_count[i] ||
             g_items[i].on_other_desktop != g_prev_other_desk[i])) {
            indicators_changed = TRUE;
        }
        g_prev_folder_sig[i] = fsig;
    }

    for (int i = 0; i < next_count; i++) {
        lstrcpynW(g_prev_keys[i], new_keys[i], AS_PATH_CAP);
        g_prev_hwnd[i] = g_items[i].window;
        g_prev_win_count[i] = g_items[i].window_count;
        g_prev_other_desk[i] = g_items[i].on_other_desktop;
    }
    g_prev_trash_full = trash_full;
    g_item_count = next_count;

    if (out_items) *out_items = g_items;
    if (out_count) *out_count = g_item_count;

    return layout_changed ? AS_DOCK_LAYOUT_CHANGED :
           (indicators_changed ? AS_DOCK_INDICATORS_CHANGED : AS_DOCK_UNCHANGED);
}

static HWND g_front_hwnd;
static wchar_t g_front_name[128] = L"\x684C\x9762";
static wchar_t g_front_exe[AS_PATH_CAP];
static BOOL g_front_is_desktop = TRUE;
static BOOL g_front_is_explorer;

BOOL as_apps_refresh_active_name(wchar_t *buf, size_t cap)
{
    if (!buf || cap < 8) return FALSE;

    HWND active = GetForegroundWindow();
    if (!active) {
        g_front_hwnd = NULL;
        g_front_exe[0] = 0;
        g_front_is_desktop = TRUE;
        g_front_is_explorer = FALSE;
        lstrcpynW(g_front_name, L"\x684C\x9762", ARRAYSIZE(g_front_name));
        if (wcscmp(buf, L"\x684C\x9762") == 0) return FALSE;
        lstrcpynW(buf, L"\x684C\x9762", (int)cap);
        return TRUE;
    }

    wchar_t cls[96] = {0};
    GetClassNameW(active, cls, ARRAYSIZE(cls));
    if (wcscmp(cls, L"AquaShell.MenuBar") == 0 || wcscmp(cls, L"AquaShell.Dock") == 0 ||
        wcscmp(cls, L"AquaShell.PopupMenu") == 0 || wcscmp(cls, L"AquaShell.ConfirmDialog") == 0 ||
        wcscmp(cls, L"AquaShell.ControlCenter") == 0 || wcscmp(cls, L"AquaShell.Calendar") == 0 ||
        wcscmp(cls, L"AquaShell.Launchpad") == 0 || wcscmp(cls, L"AquaShell.Spotlight") == 0) {
        return FALSE;
    }

    if (wcscmp(cls, L"Progman") == 0 || wcscmp(cls, L"WorkerW") == 0 ||
        wcscmp(cls, L"Shell_TrayWnd") == 0 || wcscmp(cls, L"Shell_SecondaryTrayWnd") == 0) {
        g_front_hwnd = NULL;
        g_front_exe[0] = 0;
        g_front_is_desktop = TRUE;
        g_front_is_explorer = FALSE;
        lstrcpynW(g_front_name, L"\x684C\x9762", ARRAYSIZE(g_front_name));
        if (wcscmp(buf, L"\x684C\x9762") == 0) return FALSE;
        lstrcpynW(buf, L"\x684C\x9762", (int)cap);
        return TRUE;
    }

    DWORD pid = 0;
    GetWindowThreadProcessId(active, &pid);
    if (pid == GetCurrentProcessId()) {
        return FALSE;
    }

    HWND root_owner = GetAncestor(active, GA_ROOTOWNER);
    if (root_owner && IsWindow(root_owner)) active = root_owner;

    DWORD app_pid = pid;
    if (wcscmp(cls, L"ApplicationFrameWindow") == 0) {
        CoreWindowSearch search = { pid, 0 };
        EnumChildWindows(active, find_core_window_cb, (LPARAM)&search);
        if (search.core_pid != 0) app_pid = search.core_pid;
    }

    const ProcCacheEntry *pc = app_pid ? lookup_or_add_proc_info(app_pid) : NULL;
    const wchar_t *wnd_aumid = lookup_window_aumid(active);
    const wchar_t *aumid = wnd_aumid ? wnd_aumid : ((pc && pc->aumid[0]) ? pc->aumid : NULL);

    BOOL is_expl = FALSE;
    wchar_t resolved[128] = {0};
    if (pc && pc->exe_path[0]) {
        const wchar_t *base = wcsrchr(pc->exe_path, L'\\');
        base = base ? base + 1 : pc->exe_path;
        if (_wcsicmp(base, L"explorer.exe") == 0) {
            is_expl = TRUE;
            lstrcpynW(resolved, L"\x6587\x4EF6\x8D44\x6E90\x7BA1\x7406\x5668", ARRAYSIZE(resolved));
        }
    }

    if (!resolved[0]) {
        const AsAppEntry *ce = aumid ? as_catalog_find_by_aumid(aumid) : NULL;
        if (!ce && pc && pc->exe_path[0]) ce = as_catalog_find_by_exe(pc->exe_path);
        if (ce && ce->name[0]) {
            lstrcpynW(resolved, ce->name, ARRAYSIZE(resolved));
        }
    }

    if (!resolved[0] && pc && pc->friendly_name[0]) {
        lstrcpynW(resolved, pc->friendly_name, ARRAYSIZE(resolved));
    }
    if (!resolved[0]) {
        lstrcpynW(resolved, L"\x684C\x9762", ARRAYSIZE(resolved));
    }

    g_front_hwnd = active;
    g_front_is_desktop = (wcscmp(resolved, L"\x684C\x9762") == 0);
    g_front_is_explorer = is_expl;
    lstrcpynW(g_front_name, resolved, ARRAYSIZE(g_front_name));
    if (pc && pc->exe_path[0]) lstrcpynW(g_front_exe, pc->exe_path, ARRAYSIZE(g_front_exe));
    else g_front_exe[0] = 0;

    if (wcscmp(resolved, buf) == 0) return FALSE;
    lstrcpynW(buf, resolved, (int)cap);
    return TRUE;
}

void as_apps_get_front_app_info(AsFrontAppInfo *out)
{
    if (!out) return;
    memset(out, 0, sizeof(*out));
    lstrcpynW(out->name, g_front_name, ARRAYSIZE(out->name));
    out->is_explorer = g_front_is_explorer;
    if (g_front_is_desktop || !g_front_hwnd || !IsWindow(g_front_hwnd)) {
        out->is_desktop = TRUE;
        lstrcpynW(out->name, L"\x684C\x9762", ARRAYSIZE(out->name));
        return;
    }

    out->hwnd = g_front_hwnd;
    out->is_desktop = FALSE;

    /* Collect sibling tracked windows matching the same app */
    out->sibling_windows[out->sibling_count++] = g_front_hwnd;
    for (int i = 0; i < g_window_count && out->sibling_count < AS_MAX_ITEM_WINDOWS; i++) {
        HWND w = g_windows[i].hwnd;
        if (!w || w == g_front_hwnd || !IsWindow(w)) continue;
        if (g_front_exe[0] && g_windows[i].exe_path[0] &&
            _wcsicmp(g_windows[i].exe_path, g_front_exe) == 0) {
            out->sibling_windows[out->sibling_count++] = w;
        }
    }
}

BOOL as_apps_identity_for_window(HWND hwnd, AsAppIdentity *out)
{
    if (!out) return FALSE;
    memset(out, 0, sizeof(*out));
    if (!hwnd || !IsWindow(hwnd)) return FALSE;
    HWND root = GetAncestor(hwnd, GA_ROOTOWNER);
    if (!root) root = hwnd;

    DWORD pid = 0;
    GetWindowThreadProcessId(root, &pid);
    if (!pid || pid == GetCurrentProcessId()) return FALSE;

    DWORD app_pid = pid;
    wchar_t cls[96] = {0};
    GetClassNameW(root, cls, ARRAYSIZE(cls));
    if (wcscmp(cls, L"ApplicationFrameWindow") == 0) {
        CoreWindowSearch search = { pid, 0 };
        EnumChildWindows(root, find_core_window_cb, (LPARAM)&search);
        if (search.core_pid != 0) app_pid = search.core_pid;
    }

    const ProcCacheEntry *pc = lookup_or_add_proc_info(app_pid);
    const wchar_t *wnd_aumid = lookup_window_aumid(root);
    const wchar_t *aumid = wnd_aumid ? wnd_aumid : ((pc && pc->aumid[0]) ? pc->aumid : NULL);
    if (aumid) lstrcpynW(out->aumid, aumid, ARRAYSIZE(out->aumid));
    if (pc && pc->exe_path[0]) lstrcpynW(out->exe_path, pc->exe_path, ARRAYSIZE(out->exe_path));
    out->pid = app_pid;
    return TRUE;
}

void as_apps_tray_owner_aumid(HWND owner, DWORD pid, wchar_t *out, size_t cap)
{
    if (!out || cap == 0) return;
    out[0] = 0;
    if (owner && IsWindow(owner)) {
        IPropertyStore *store = NULL;
        if (SUCCEEDED(SHGetPropertyStoreForWindow(owner, &IID_IPropertyStore, (void **)&store)) && store) {
            PROPVARIANT pv;
            PropVariantInit(&pv);
            if (SUCCEEDED(store->lpVtbl->GetValue(store, &k_pkey_aumid, &pv))) {
                if (pv.vt == VT_LPWSTR && pv.pwszVal && pv.pwszVal[0]) lstrcpynW(out, pv.pwszVal, (int)cap);
                PropVariantClear(&pv);
            }
            store->lpVtbl->Release(store);
        }
    }
    if (out[0] || !pid) return;
    ensure_proc_aumid_fn();
    if (!g_get_proc_aumid) return;
    HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!proc) return;
    UINT32 len = (UINT32)cap;
    if (g_get_proc_aumid(proc, &len, out) != ERROR_SUCCESS) out[0] = 0;
    CloseHandle(proc);
}

BOOL as_apps_is_user_window(HWND hwnd)
{
    if (!hwnd || !IsWindow(hwnd) || !IsWindowVisible(hwnd)) return FALSE;
    LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if ((ex & WS_EX_TOOLWINDOW) && !(ex & WS_EX_APPWINDOW)) return FALSE;
    wchar_t cls[96] = {0};
    if (GetClassNameW(hwnd, cls, ARRAYSIZE(cls)) <= 0) return FALSE;
    if (wcscmp(cls, L"#32768") == 0 || is_ignored_window_class(cls)) return FALSE;
    return TRUE;
}

void as_apps_minimize_all_tracked(void)
{
    for (int i = 0; i < g_window_count; i++) {
        HWND w = g_windows[i].hwnd;
        if (w && IsWindow(w) && IsWindowVisible(w) && !IsIconic(w)) {
            ShowWindowAsync(w, SW_MINIMIZE);
        }
    }
}
