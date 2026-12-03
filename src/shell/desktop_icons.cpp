#include "desktop_icons.h"
#include "../core/log.h"
#include "../core/paths.h"
#include <exdisp.h>
#include <objbase.h>
#include <servprov.h>
#include <shlguid.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <shobjidl.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

namespace {

struct DesktopView {
    IFolderView2 *view = nullptr;
    IShellFolder *folder = nullptr;
    HWND view_hwnd = nullptr;
    POINT origin = {0, 0};
    BOOL com_init = FALSE;

    ~DesktopView() {
        if (folder) folder->Release();
        if (view) view->Release();
        if (com_init) CoUninitialize();
    }
};

struct DesktopSnapshot {
    AsDesktopIconPos pos[AS_MAX_DESKTOP_ICONS];
    PITEMID_CHILD pidls[AS_MAX_DESKTOP_ICONS];
    int count;
};

static DesktopSnapshot *snapshot_alloc(void)
{
    return (DesktopSnapshot *)calloc(1, sizeof(DesktopSnapshot));
}

static void snapshot_free(DesktopSnapshot *snap)
{
    if (!snap) return;
    for (int i = 0; i < snap->count; ++i) {
        if (snap->pidls[i]) CoTaskMemFree(snap->pidls[i]);
    }
    free(snap);
}

static BOOL open_desktop_view(DesktopView &out)
{
    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (SUCCEEDED(hr)) out.com_init = TRUE;
    else if (hr != RPC_E_CHANGED_MODE) return FALSE;

    IShellWindows *windows = nullptr;
    hr = CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_LOCAL_SERVER,
                          IID_IShellWindows, reinterpret_cast<void **>(&windows));
    if (FAILED(hr) || !windows) return FALSE;

    VARIANT empty = {};
    LONG desktop_hwnd = 0;
    IDispatch *dispatch = nullptr;
    hr = windows->FindWindowSW(&empty, &empty, SWC_DESKTOP, &desktop_hwnd,
                               SWFO_NEEDDISPATCH, &dispatch);
    windows->Release();
    if (FAILED(hr) || !dispatch) return FALSE;

    IServiceProvider *provider = nullptr;
    hr = dispatch->QueryInterface(IID_IServiceProvider, reinterpret_cast<void **>(&provider));
    dispatch->Release();
    if (FAILED(hr) || !provider) return FALSE;

    IShellBrowser *browser = nullptr;
    hr = provider->QueryService(SID_STopLevelBrowser, IID_IShellBrowser,
                                reinterpret_cast<void **>(&browser));
    provider->Release();
    if (FAILED(hr) || !browser) return FALSE;

    IShellView *shell_view = nullptr;
    hr = browser->QueryActiveShellView(&shell_view);
    browser->Release();
    if (FAILED(hr) || !shell_view) return FALSE;

    HWND view_hwnd = nullptr;
    if (SUCCEEDED(shell_view->GetWindow(&view_hwnd)) && view_hwnd) {
        out.view_hwnd = view_hwnd;
        HWND list = FindWindowExW(view_hwnd, nullptr, L"SysListView32", nullptr);
        POINT pt = {0, 0};
        if (ClientToScreen(list ? list : view_hwnd, &pt)) out.origin = pt;
    }

    hr = shell_view->QueryInterface(IID_IFolderView2, reinterpret_cast<void **>(&out.view));
    shell_view->Release();
    if (FAILED(hr) || !out.view) return FALSE;

    hr = out.view->GetFolder(IID_IShellFolder, reinterpret_cast<void **>(&out.folder));
    if (FAILED(hr) || !out.folder) return FALSE;
    return TRUE;
}

static BOOL is_auto_arrange_enabled(IFolderView2 *view)
{
    DWORD flags = 0;
    if (!view || FAILED(view->GetCurrentFolderFlags(&flags))) return FALSE;
    return (flags & FWF_AUTOARRANGE) != 0;
}

static BOOL is_desktop_inline_editing(HWND view_hwnd)
{
    if (!view_hwnd) return FALSE;
    HWND list = FindWindowExW(view_hwnd, nullptr, L"SysListView32", nullptr);
    if (!list) return FALSE;
    HWND edit = FindWindowExW(list, nullptr, L"Edit", nullptr);
    return edit && IsWindowVisible(edit);
}

static ULONG g_watch_id = 0;
static BOOL g_known_initialized = FALSE;
static int g_known_count = 0;
static wchar_t g_known_ids[AS_MAX_DESKTOP_ICONS][260];

static int known_find(const wchar_t *id)
{
    if (!id || !id[0]) return -1;
    for (int i = 0; i < g_known_count; ++i) {
        if (_wcsicmp(g_known_ids[i], id) == 0) return i;
    }
    return -1;
}

static void known_rebuild(const DesktopSnapshot &snap)
{
    g_known_count = 0;
    for (int i = 0; i < snap.count && g_known_count < AS_MAX_DESKTOP_ICONS; ++i) {
        lstrcpynW(g_known_ids[g_known_count++], snap.pos[i].id, ARRAYSIZE(g_known_ids[0]));
    }
    g_known_initialized = TRUE;
}

static BOOL known_replace(const wchar_t *old_id, const wchar_t *new_id)
{
    int idx = known_find(old_id);
    if (idx < 0 || !new_id || !new_id[0]) return FALSE;
    lstrcpynW(g_known_ids[idx], new_id, ARRAYSIZE(g_known_ids[0]));
    return TRUE;
}

static void get_grid_spacing(IFolderView2 *view, UINT dpi, int *out_w, int *out_h)
{
    POINT sp = {0, 0};
    if (view && SUCCEEDED(view->GetSpacing(&sp)) && sp.x >= 32 && sp.y >= 32) {
        *out_w = sp.x;
        *out_h = sp.y;
        return;
    }
    UINT eff = dpi ? dpi : USER_DEFAULT_SCREEN_DPI;
    *out_w = as_dpi_scale(75, eff);
    *out_h = as_dpi_scale(100, eff);
}

static BOOL capture_snapshot(const DesktopView &dv, DesktopSnapshot &snap)
{
    IEnumIDList *en = nullptr;
    HRESULT hr = dv.view->Items(SVGIO_ALLVIEW, IID_IEnumIDList, reinterpret_cast<void **>(&en));
    if (FAILED(hr) || !en) return FALSE;

    PITEMID_CHILD pidl = nullptr;
    ULONG fetched = 0;
    while (snap.count < AS_MAX_DESKTOP_ICONS && en->Next(1, &pidl, &fetched) == S_OK && fetched == 1) {
        POINT pt = {0, 0};
        STRRET str = {};
        wchar_t name[260] = {0};
        if (SUCCEEDED(dv.view->GetItemPosition(pidl, &pt)) &&
            SUCCEEDED(dv.folder->GetDisplayNameOf(pidl, SHGDN_FORPARSING, &str)) &&
            SUCCEEDED(StrRetToBufW(&str, pidl, name, ARRAYSIZE(name))) && name[0]) {
            int idx = snap.count++;
            lstrcpynW(snap.pos[idx].id, name, ARRAYSIZE(snap.pos[idx].id));
            snap.pos[idx].x = pt.x + dv.origin.x;
            snap.pos[idx].y = pt.y + dv.origin.y;
            snap.pidls[idx] = pidl;
        } else {
            CoTaskMemFree(pidl);
        }
        pidl = nullptr;
    }
    en->Release();
    return TRUE;
}

static BOOL apply_positions(const DesktopView &dv, const DesktopSnapshot &snap,
    const AsDesktopIconPos *next_pos, const BOOL *moved)
{
    LPCITEMIDLIST pidls[AS_MAX_DESKTOP_ICONS];
    POINT pts[AS_MAX_DESKTOP_ICONS];
    UINT n = 0;
    for (int i = 0; i < snap.count; ++i) {
        if (!moved[i]) continue;
        pidls[n] = snap.pidls[i];
        pts[n].x = next_pos[i].x - dv.origin.x;
        pts[n].y = next_pos[i].y - dv.origin.y;
        ++n;
    }
    if (n == 0) return TRUE;
    HRESULT hr = dv.view->SelectAndPositionItems(n, pidls, pts, SVSI_POSITIONITEM);
    return SUCCEEDED(hr);
}

static int load_shift_file(const wchar_t *path, AsDesktopIconShift *out, int cap)
{
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return 0;
    LARGE_INTEGER sz = {};
    int count = 0;
    if (GetFileSizeEx(h, &sz) && sz.QuadPart > 0 && sz.QuadPart < 2 * 1024 * 1024) {
        size_t len = (size_t)sz.QuadPart;
        char *buf = (char *)malloc(len + 1);
        if (buf) {
            DWORD rd = 0;
            if (ReadFile(h, buf, (DWORD)len, &rd, nullptr) && rd > 0) {
                buf[rd] = 0;
                count = as_desktop_icons_parse_shifts(buf, rd, out, cap);
            }
            free(buf);
        }
    }
    CloseHandle(h);
    return count;
}

static BOOL save_shift_file(const wchar_t *path, const AsDesktopIconShift *records, int count)
{
    size_t need = as_desktop_icons_serialize_shifts(records, count, nullptr, 0);
    char *buf = (char *)malloc(need + 16);
    if (!buf) return FALSE;
    size_t len = as_desktop_icons_serialize_shifts(records, count, buf, need + 16);

    wchar_t tmp[AS_PATH_CAP];
    swprintf(tmp, ARRAYSIZE(tmp), L"%ls.tmp", path);
    HANDLE h = CreateFileW(tmp, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    BOOL ok = FALSE;
    if (h != INVALID_HANDLE_VALUE) {
        DWORD wr = 0;
        ok = WriteFile(h, buf, (DWORD)len, &wr, nullptr) && wr == (DWORD)len;
        CloseHandle(h);
        if (ok) ok = MoveFileExW(tmp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
        if (!ok) DeleteFileW(tmp);
    }
    free(buf);
    return ok;
}

static int merge_shift_records(AsDesktopIconShift *records, int rec_count, int cap,
    const AsDesktopIconPos *before, const AsDesktopIconPos *after, const BOOL *moved, int count)
{
    for (int i = 0; i < count; ++i) {
        if (!moved[i]) continue;
        int found = -1;
        for (int r = 0; r < rec_count; ++r) {
            if (_wcsicmp(records[r].id, before[i].id) == 0) {
                found = r;
                break;
            }
        }
        if (found >= 0) {
            records[found].moved_x = after[i].x;
            records[found].moved_y = after[i].y;
        } else if (rec_count < cap) {
            AsDesktopIconShift *s = &records[rec_count++];
            lstrcpynW(s->id, before[i].id, ARRAYSIZE(s->id));
            s->orig_x = before[i].x;
            s->orig_y = before[i].y;
            s->moved_x = after[i].x;
            s->moved_y = after[i].y;
        }
    }
    return rec_count;
}

} // namespace

extern "C" AsDesktopIconsStatus as_desktop_icons_apply_left_avoidance(RECT mon_bounds, int safe_left,
    UINT dpi, int *out_moved)
{
    if (out_moved) *out_moved = 0;
    DesktopView dv;
    if (!open_desktop_view(dv)) return AS_DESKTOP_ICONS_UNAVAILABLE;
    if (is_auto_arrange_enabled(dv.view)) return AS_DESKTOP_ICONS_AUTO_ARRANGE;

    DesktopSnapshot *snap = snapshot_alloc();
    if (!snap) return AS_DESKTOP_ICONS_UNAVAILABLE;
    if (!capture_snapshot(dv, *snap) || snap->count == 0) {
        snapshot_free(snap);
        return AS_DESKTOP_ICONS_NO_CHANGE;
    }

    int cell_w = 0, cell_h = 0;
    get_grid_spacing(dv.view, dpi, &cell_w, &cell_h);

    AsDesktopIconPos *next_pos = (AsDesktopIconPos *)calloc((size_t)snap->count, sizeof(*next_pos));
    BOOL *moved = (BOOL *)calloc((size_t)snap->count, sizeof(*moved));
    if (!next_pos || !moved) {
        free(next_pos);
        free(moved);
        snapshot_free(snap);
        return AS_DESKTOP_ICONS_UNAVAILABLE;
    }

    int moved_n = as_desktop_icons_plan_left_avoidance(snap->pos, snap->count,
        mon_bounds, safe_left, cell_w, cell_h, next_pos, moved);
    if (moved_n <= 0) {
        free(next_pos);
        free(moved);
        snapshot_free(snap);
        return AS_DESKTOP_ICONS_NO_CHANGE;
    }

    wchar_t path[AS_PATH_CAP];
    AsDesktopIconShift *records = (AsDesktopIconShift *)calloc(AS_MAX_DESKTOP_ICONS, sizeof(*records));
    int rec_count = 0;
    if (records && as_paths_desktop_icon_shift_file(path, ARRAYSIZE(path), TRUE)) {
        rec_count = load_shift_file(path, records, AS_MAX_DESKTOP_ICONS);
        rec_count = merge_shift_records(records, rec_count, AS_MAX_DESKTOP_ICONS,
            snap->pos, next_pos, moved, snap->count);
    }

    BOOL ok = apply_positions(dv, *snap, next_pos, moved);
    if (ok && records && rec_count > 0 && path[0]) {
        /* Read back actual snapped coordinates so restore tolerance stays tight */
        DesktopSnapshot *after = snapshot_alloc();
        if (after && capture_snapshot(dv, *after)) {
            for (int r = 0; r < rec_count; ++r) {
                for (int i = 0; i < after->count; ++i) {
                    if (_wcsicmp(after->pos[i].id, records[r].id) == 0) {
                        records[r].moved_x = after->pos[i].x;
                        records[r].moved_y = after->pos[i].y;
                        break;
                    }
                }
            }
        }
        snapshot_free(after);
        save_shift_file(path, records, rec_count);
    }
    if (ok) {
        if (out_moved) *out_moved = moved_n;
        as_log_info("Desktop icons: shifted %d icon(s) right of x=%d for left Dock", moved_n, safe_left);
    }

    free(records);
    free(next_pos);
    free(moved);
    snapshot_free(snap);
    return ok ? AS_DESKTOP_ICONS_OK : AS_DESKTOP_ICONS_UNAVAILABLE;
}

static AsDesktopIconsStatus restore_from_file(const wchar_t *path, BOOL force, int *out_restored)
{
    if (out_restored) *out_restored = 0;
    if (!path || !path[0] || GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES) {
        return AS_DESKTOP_ICONS_NO_BACKUP;
    }

    AsDesktopIconShift *records = (AsDesktopIconShift *)calloc(AS_MAX_DESKTOP_ICONS, sizeof(*records));
    if (!records) return AS_DESKTOP_ICONS_UNAVAILABLE;
    int rec_count = load_shift_file(path, records, AS_MAX_DESKTOP_ICONS);
    if (rec_count <= 0) {
        free(records);
        DeleteFileW(path);
        return AS_DESKTOP_ICONS_NO_BACKUP;
    }

    DesktopView dv;
    if (!open_desktop_view(dv)) {
        free(records);
        return AS_DESKTOP_ICONS_UNAVAILABLE;
    }
    if (is_auto_arrange_enabled(dv.view)) {
        free(records);
        DeleteFileW(path);
        return AS_DESKTOP_ICONS_AUTO_ARRANGE;
    }

    DesktopSnapshot *snap = snapshot_alloc();
    if (!snap || !capture_snapshot(dv, *snap)) {
        snapshot_free(snap);
        free(records);
        return AS_DESKTOP_ICONS_UNAVAILABLE;
    }

    int cell_w = 0, cell_h = 0;
    get_grid_spacing(dv.view, USER_DEFAULT_SCREEN_DPI, &cell_w, &cell_h);
    AsDesktopIconPos *next_pos = (AsDesktopIconPos *)calloc((size_t)(snap->count + 1), sizeof(*next_pos));
    BOOL *moved = (BOOL *)calloc((size_t)(snap->count + 1), sizeof(*moved));
    if (!next_pos || !moved) {
        free(next_pos);
        free(moved);
        snapshot_free(snap);
        free(records);
        return AS_DESKTOP_ICONS_UNAVAILABLE;
    }

    int restored = as_desktop_icons_plan_restore(snap->pos, snap->count, records, rec_count,
        cell_w / 2, cell_h / 2, force, next_pos, moved);
    BOOL ok = restored == 0 || apply_positions(dv, *snap, next_pos, moved);
    if (ok) {
        DeleteFileW(path);
        if (out_restored) *out_restored = restored;
        if (restored > 0) as_log_info("Desktop icons: restored %d icon(s) to original positions", restored);
    }

    free(next_pos);
    free(moved);
    snapshot_free(snap);
    free(records);
    return ok ? (restored > 0 ? AS_DESKTOP_ICONS_OK : AS_DESKTOP_ICONS_NO_CHANGE) : AS_DESKTOP_ICONS_UNAVAILABLE;
}

extern "C" AsDesktopIconsStatus as_desktop_icons_restore_left_avoidance(int *out_restored)
{
    wchar_t path[AS_PATH_CAP];
    if (!as_paths_desktop_icon_shift_file(path, ARRAYSIZE(path), FALSE)) {
        return AS_DESKTOP_ICONS_NO_BACKUP;
    }
    return restore_from_file(path, FALSE, out_restored);
}

static BOOL all_moves_within_snap_tolerance(const AsDesktopIconPos *before, const AsDesktopIconPos *after,
    const BOOL *moved, int count, int cell_w, int cell_h)
{
    int tol_x = cell_w / 3;
    int tol_y = cell_h / 3;
    if (tol_x < 16) tol_x = 16;
    if (tol_y < 16) tol_y = 16;
    for (int i = 0; i < count; ++i) {
        if (!moved[i]) continue;
        int dx = before[i].x - after[i].x;
        int dy = before[i].y - after[i].y;
        if (dx < 0) dx = -dx;
        if (dy < 0) dy = -dy;
        if (dx > tol_x || dy > tol_y) return FALSE;
    }
    return TRUE;
}

static AsDesktopIconsStatus arrange_right_internal(RECT mon_bounds, RECT work_bounds, UINT dpi,
    BOOL save_backup, int *out_moved)
{
    if (out_moved) *out_moved = 0;
    if (save_backup) {
        /* Restore any temporary left-avoidance shift first so the macOS backup captures original coords */
        as_desktop_icons_restore_left_avoidance(nullptr);
    }

    DesktopView dv;
    if (!open_desktop_view(dv)) return AS_DESKTOP_ICONS_UNAVAILABLE;
    if (is_auto_arrange_enabled(dv.view)) return AS_DESKTOP_ICONS_AUTO_ARRANGE;
    if (!save_backup && is_desktop_inline_editing(dv.view_hwnd)) return AS_DESKTOP_ICONS_DEFERRED;

    DesktopSnapshot *snap = snapshot_alloc();
    if (!snap || !capture_snapshot(dv, *snap) || snap->count == 0) {
        snapshot_free(snap);
        return AS_DESKTOP_ICONS_NO_CHANGE;
    }

    int cell_w = 0, cell_h = 0;
    get_grid_spacing(dv.view, dpi, &cell_w, &cell_h);
    UINT eff_dpi = dpi ? dpi : USER_DEFAULT_SCREEN_DPI;
    int top_margin = as_dpi_scale(16, eff_dpi);
    int right_margin = as_dpi_scale(16, eff_dpi);

    BOOL single_mon = (GetSystemMetrics(SM_CMONITORS) <= 1);
    AsDesktopIconPos *plan_in = (AsDesktopIconPos *)calloc((size_t)snap->count, sizeof(*plan_in));
    AsDesktopIconPos *next_pos = (AsDesktopIconPos *)calloc((size_t)snap->count, sizeof(*next_pos));
    BOOL *moved = (BOOL *)calloc((size_t)snap->count, sizeof(*moved));
    if (!plan_in || !next_pos || !moved) {
        free(plan_in);
        free(next_pos);
        free(moved);
        snapshot_free(snap);
        return AS_DESKTOP_ICONS_UNAVAILABLE;
    }

    memcpy(plan_in, snap->pos, (size_t)snap->count * sizeof(*plan_in));
    if (!single_mon) {
        /* Rescue icons stranded off every active monitor (e.g. after resolution shrink) back to primary */
        for (int i = 0; i < snap->count; ++i) {
            POINT pt = { plan_in[i].x + cell_w / 2, plan_in[i].y + cell_h / 2 };
            if (!MonitorFromPoint(pt, MONITOR_DEFAULTTONULL)) {
                plan_in[i].x = mon_bounds.right - right_margin - cell_w;
                plan_in[i].y = work_bounds.top + top_margin;
            }
        }
    }

    int moved_n = as_desktop_icons_plan_arrange_right(plan_in, snap->count,
        mon_bounds, work_bounds, single_mon, cell_w, cell_h, top_margin, right_margin, next_pos, moved);
    if (moved_n <= 0 || (!save_backup && all_moves_within_snap_tolerance(snap->pos, next_pos, moved, snap->count, cell_w, cell_h))) {
        known_rebuild(*snap);
        free(plan_in);
        free(next_pos);
        free(moved);
        snapshot_free(snap);
        return AS_DESKTOP_ICONS_NO_CHANGE;
    }

    wchar_t path[AS_PATH_CAP] = {0};
    AsDesktopIconShift *records = nullptr;
    int rec_count = 0;
    if (save_backup) {
        records = (AsDesktopIconShift *)calloc(AS_MAX_DESKTOP_ICONS, sizeof(*records));
        if (records && as_paths_desktop_icon_backup_file(path, ARRAYSIZE(path), TRUE)) {
            rec_count = load_shift_file(path, records, AS_MAX_DESKTOP_ICONS);
            rec_count = merge_shift_records(records, rec_count, AS_MAX_DESKTOP_ICONS,
                snap->pos, next_pos, moved, snap->count);
        }
    }

    BOOL ok = apply_positions(dv, *snap, next_pos, moved);
    if (ok && save_backup && records && rec_count > 0 && path[0]) {
        save_shift_file(path, records, rec_count);
    }
    if (ok) {
        known_rebuild(*snap);
        if (out_moved) *out_moved = moved_n;
        as_log_info("Desktop icons: %s %d icon(s) on right side (macOS style, monitors=%d, origin=%ld,%ld)",
            save_backup ? "arranged" : "re-synced", moved_n, GetSystemMetrics(SM_CMONITORS),
            (long)dv.origin.x, (long)dv.origin.y);
    }

    free(records);
    free(plan_in);
    free(next_pos);
    free(moved);
    snapshot_free(snap);
    return ok ? AS_DESKTOP_ICONS_OK : AS_DESKTOP_ICONS_UNAVAILABLE;
}

extern "C" AsDesktopIconsStatus as_desktop_icons_arrange_right(RECT mon_bounds, RECT work_bounds,
    UINT dpi, int *out_moved)
{
    return arrange_right_internal(mon_bounds, work_bounds, dpi, TRUE, out_moved);
}

extern "C" AsDesktopIconsStatus as_desktop_icons_sync_right_layout(RECT mon_bounds, RECT work_bounds,
    UINT dpi, int *out_moved)
{
    return arrange_right_internal(mon_bounds, work_bounds, dpi, FALSE, out_moved);
}

extern "C" AsDesktopIconsStatus as_desktop_icons_restore_macos_backup(int *out_restored)
{
    wchar_t path[AS_PATH_CAP];
    if (!as_paths_desktop_icon_backup_file(path, ARRAYSIZE(path), FALSE)) {
        return AS_DESKTOP_ICONS_NO_BACKUP;
    }
    AsDesktopIconsStatus rc = restore_from_file(path, TRUE, out_restored);
    if (rc == AS_DESKTOP_ICONS_OK || rc == AS_DESKTOP_ICONS_NO_CHANGE) {
        as_desktop_icons_clear_display_sig();
    }
    return rc;
}

extern "C" BOOL as_desktop_icons_has_macos_backup(void)
{
    wchar_t path[AS_PATH_CAP];
    if (!as_paths_desktop_icon_backup_file(path, ARRAYSIZE(path), FALSE)) return FALSE;
    return GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES;
}

extern "C" BOOL as_desktop_icons_display_sig_matches(const char *sig_utf8)
{
    if (!sig_utf8 || !sig_utf8[0]) return FALSE;
    wchar_t path[AS_PATH_CAP];
    if (!as_paths_desktop_icon_display_file(path, ARRAYSIZE(path), FALSE)) return FALSE;
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return FALSE;
    char buf[256] = {0};
    DWORD rd = 0;
    BOOL ok = ReadFile(h, buf, sizeof(buf) - 1, &rd, nullptr) && rd > 0;
    CloseHandle(h);
    if (!ok) return FALSE;
    while (rd > 0 && (buf[rd - 1] == '\r' || buf[rd - 1] == '\n' || buf[rd - 1] == ' ')) {
        buf[--rd] = 0;
    }
    return strcmp(buf, sig_utf8) == 0;
}

extern "C" BOOL as_desktop_icons_save_display_sig(const char *sig_utf8)
{
    if (!sig_utf8 || !sig_utf8[0]) return FALSE;
    wchar_t path[AS_PATH_CAP];
    if (!as_paths_desktop_icon_display_file(path, ARRAYSIZE(path), TRUE)) return FALSE;
    HANDLE h = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return FALSE;
    DWORD len = (DWORD)strlen(sig_utf8);
    DWORD wr = 0;
    BOOL ok = WriteFile(h, sig_utf8, len, &wr, nullptr) && wr == len;
    CloseHandle(h);
    return ok;
}

extern "C" void as_desktop_icons_clear_display_sig(void)
{
    wchar_t path[AS_PATH_CAP];
    if (as_paths_desktop_icon_display_file(path, ARRAYSIZE(path), FALSE)) {
        DeleteFileW(path);
    }
}

extern "C" BOOL as_desktop_icons_watch_resync_known(void)
{
    DesktopView dv;
    if (!open_desktop_view(dv)) return FALSE;
    DesktopSnapshot *snap = snapshot_alloc();
    if (!snap) return FALSE;
    BOOL ok = capture_snapshot(dv, *snap);
    if (ok) known_rebuild(*snap);
    snapshot_free(snap);
    return ok;
}

extern "C" BOOL as_desktop_icons_watch_start(HWND notify_hwnd, UINT notify_msg)
{
    if (g_watch_id != 0) return TRUE;
    if (!notify_hwnd || !IsWindow(notify_hwnd)) return FALSE;

    static const int k_csidls[3] = {
        CSIDL_DESKTOP,
        CSIDL_DESKTOPDIRECTORY,
        CSIDL_COMMON_DESKTOPDIRECTORY
    };
    SHChangeNotifyEntry entries[3] = {};
    PIDLIST_ABSOLUTE pidls[3] = {};
    int entry_count = 0;
    for (int i = 0; i < 3; ++i) {
        if (SUCCEEDED(SHGetSpecialFolderLocation(nullptr, k_csidls[i], &pidls[entry_count])) && pidls[entry_count]) {
            entries[entry_count].pidl = pidls[entry_count];
            entries[entry_count].fRecursive = FALSE;
            ++entry_count;
        }
    }
    if (entry_count == 0) return FALSE;

    LONG events = SHCNE_CREATE | SHCNE_MKDIR | SHCNE_RENAMEITEM | SHCNE_RENAMEFOLDER |
                  SHCNE_DELETE | SHCNE_RMDIR | SHCNE_UPDATEDIR;
    g_watch_id = SHChangeNotifyRegister(notify_hwnd,
        SHCNRF_ShellLevel | SHCNRF_InterruptLevel | SHCNRF_NewDelivery,
        events, notify_msg, entry_count, entries);

    for (int i = 0; i < entry_count; ++i) {
        if (pidls[i]) CoTaskMemFree(pidls[i]);
    }
    if (g_watch_id == 0) {
        as_log_warn("Desktop icons: SHChangeNotifyRegister failed");
        return FALSE;
    }

    as_desktop_icons_watch_resync_known();
    as_log_info("Desktop icons: watcher started (%d baseline icon(s))", g_known_count);
    return TRUE;
}

extern "C" void as_desktop_icons_watch_stop(void)
{
    if (g_watch_id != 0) {
        SHChangeNotifyDeregister(g_watch_id);
        g_watch_id = 0;
        as_log_info("Desktop icons: watcher stopped");
    }
    g_known_initialized = FALSE;
    g_known_count = 0;
}

extern "C" BOOL as_desktop_icons_watch_is_active(void)
{
    return g_watch_id != 0;
}

extern "C" BOOL as_desktop_icons_watch_on_notify(WPARAM wParam, LPARAM lParam)
{
    PIDLIST_ABSOLUTE *ppidl = nullptr;
    LONG event = 0;
    HANDLE lock = SHChangeNotification_Lock(reinterpret_cast<HANDLE>(wParam), (DWORD)lParam, &ppidl, &event);
    if (!lock) return FALSE;

    BOOL need_sync = FALSE;
    if ((event & (SHCNE_RENAMEITEM | SHCNE_RENAMEFOLDER)) != 0) {
        wchar_t old_path[260] = {0};
        wchar_t new_path[260] = {0};
        BOOL got_old = ppidl && ppidl[0] && SHGetPathFromIDListW(ppidl[0], old_path) && old_path[0];
        BOOL got_new = ppidl && ppidl[1] && SHGetPathFromIDListW(ppidl[1], new_path) && new_path[0];
        if (got_old && got_new && known_replace(old_path, new_path)) {
            /* User renamed an already-known desktop item; keep it where it is */
            need_sync = FALSE;
        } else {
            /* Unknown temp/download file renamed to final desktop file: treat as new */
            need_sync = TRUE;
        }
    } else if ((event & (SHCNE_CREATE | SHCNE_MKDIR | SHCNE_DELETE | SHCNE_RMDIR | SHCNE_UPDATEDIR)) != 0) {
        need_sync = TRUE;
    }

    SHChangeNotification_Unlock(lock);
    return need_sync;
}

extern "C" AsDesktopIconsStatus as_desktop_icons_place_new_right(RECT work_bounds, UINT dpi, int *out_moved)
{
    if (out_moved) *out_moved = 0;
    DesktopView dv;
    if (!open_desktop_view(dv)) return AS_DESKTOP_ICONS_UNAVAILABLE;
    if (is_auto_arrange_enabled(dv.view)) return AS_DESKTOP_ICONS_AUTO_ARRANGE;
    if (is_desktop_inline_editing(dv.view_hwnd)) return AS_DESKTOP_ICONS_DEFERRED;

    DesktopSnapshot *snap = snapshot_alloc();
    if (!snap || !capture_snapshot(dv, *snap)) {
        snapshot_free(snap);
        return AS_DESKTOP_ICONS_UNAVAILABLE;
    }

    if (!g_known_initialized) {
        known_rebuild(*snap);
        snapshot_free(snap);
        return AS_DESKTOP_ICONS_NO_CHANGE;
    }

    BOOL is_new[AS_MAX_DESKTOP_ICONS] = {};
    int new_count = 0;
    for (int i = 0; i < snap->count; ++i) {
        if (known_find(snap->pos[i].id) < 0) {
            is_new[i] = TRUE;
            ++new_count;
        }
    }

    if (new_count == 0) {
        known_rebuild(*snap);
        snapshot_free(snap);
        return AS_DESKTOP_ICONS_NO_CHANGE;
    }

    int cell_w = 0, cell_h = 0;
    get_grid_spacing(dv.view, dpi, &cell_w, &cell_h);
    UINT eff_dpi = dpi ? dpi : USER_DEFAULT_SCREEN_DPI;
    int top_margin = as_dpi_scale(16, eff_dpi);
    int right_margin = as_dpi_scale(16, eff_dpi);

    AsDesktopIconPos *next_pos = (AsDesktopIconPos *)calloc((size_t)snap->count, sizeof(*next_pos));
    BOOL *moved = (BOOL *)calloc((size_t)snap->count, sizeof(*moved));
    if (!next_pos || !moved) {
        free(next_pos);
        free(moved);
        snapshot_free(snap);
        return AS_DESKTOP_ICONS_UNAVAILABLE;
    }

    int moved_n = as_desktop_icons_plan_place_new_right(snap->pos, snap->count, is_new,
        work_bounds, cell_w, cell_h, top_margin, right_margin, next_pos, moved);
    BOOL ok = moved_n == 0 || apply_positions(dv, *snap, next_pos, moved);
    if (ok) {
        known_rebuild(*snap);
        if (out_moved) *out_moved = moved_n;
        if (moved_n > 0) {
            as_log_info("Desktop icons: placed %d new icon(s) on right side", moved_n);
        }
    }

    free(next_pos);
    free(moved);
    snapshot_free(snap);
    return ok ? (moved_n > 0 ? AS_DESKTOP_ICONS_OK : AS_DESKTOP_ICONS_NO_CHANGE) : AS_DESKTOP_ICONS_UNAVAILABLE;
}
