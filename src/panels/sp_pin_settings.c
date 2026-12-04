#define COBJMACROS
#include "sp_widgets.h"
#include "../apps/app_catalog.h"
#include "../apps/dock_actions.h"
#include "../apps/icon_cache.h"
#include "../apps/pin_resolve.h"
#include "../apps/pin_resolve_shell.h"
#include "../apps/window_scan.h"
#include "../core/paths.h"
#include "../core/log.h"
#include "../ui/dock_drop.h"
#include <objbase.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <shlwapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    AsPinnedApp pin;
    AsBitmap *bitmap;
    volatile LONG ready;
    BOOL available;
} SpIconRow;

typedef struct SpPinIcons {
    volatile LONG refs, cancelled;
    HWND hwnd;
    int count, px;
    AsSettingsPage page;
    SpIconRow rows[];
} SpPinIcons;

static void release_icons(SpPinIcons *icons)
{
    if (!icons || InterlockedDecrement(&icons->refs) != 0) return;
    for (int i = 0; i < icons->count; i++) as_bitmap_destroy(icons->rows[i].bitmap);
    free(icons);
}

static AsBitmap *load_pin_icon(const AsPinnedApp *pin, int px)
{
    wchar_t source[AS_PATH_CAP] = {0};
    if (_wcsicmp(pin->kind, L"internal") == 0) {
        const wchar_t *name = _wcsicmp(pin->target, L"launchpad") == 0 ? L"launchpad.png" : L"settings.png";
        if (as_paths_asset_file(name, source, ARRAYSIZE(source))) return as_bitmap_load_file_sta(source);
        return NULL;
    }
    if (_wcsicmp(pin->kind, L"url") == 0 && PathIsURLW(pin->target)) {
        DWORD n = ARRAYSIZE(source);
        if (FAILED(AssocQueryStringW(ASSOCF_IS_PROTOCOL, ASSOCSTR_EXECUTABLE, L"https", NULL, source, &n))) return NULL;
    } else if (pin->target[0]) {
        lstrcpynW(source, pin->target, ARRAYSIZE(source));
    } else if (pin->app_user_model_id[0]) {
        swprintf(source, ARRAYSIZE(source), L"shell:AppsFolder\\%ls", pin->app_user_model_id);
    }
    return source[0] ? as_icon_cache_load_sta(source, NULL, 0, px) : NULL;
}

static AsBitmap *load_live_tray_icon(HWND settings, const wchar_t *key, int px)
{
    HWND core = sp_core_hwnd();
    if (!core) return NULL;
    AsSettingsTrayIconRequest req = {0};
    lstrcpynW(req.key, key, ARRAYSIZE(req.key));
    COPYDATASTRUCT copy = {AS_TRAY_ICON_COPYDATA, sizeof(req), &req};
    DWORD_PTR result = 0;
    if (!SendMessageTimeoutW(core, WM_COPYDATA, (WPARAM)settings, (LPARAM)&copy, SMTO_ABORTIFHUNG, 30, &result) ||
        !result) return NULL;
    HICON icon = CopyIcon((HICON)result);
    if (!icon) return NULL;
    AsBitmap *bitmap = as_bitmap_from_hicon_sta(icon, px);
    DestroyIcon(icon);
    return bitmap;
}

static DWORD WINAPI icon_worker(void *ctx)
{
    SpPinIcons *icons = (SpPinIcons *)ctx;
    ULONGLONG started = GetTickCount64();
    int loaded = 0;
    HRESULT hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    if (SUCCEEDED(hr)) {
        for (int i = 0; i < icons->count && !InterlockedCompareExchange(&icons->cancelled, 0, 0); i++) {
            SpIconRow *r = &icons->rows[i];
            r->available = icons->page == AS_SETTINGS_PAGE_MENUBAR || as_apps_target_exists(&r->pin);
            if (icons->page == AS_SETTINGS_PAGE_MENUBAR)
                r->bitmap = load_live_tray_icon(icons->hwnd, r->pin.id, icons->px);
            if (!r->bitmap) r->bitmap = load_pin_icon(&r->pin, icons->px);
            if (r->bitmap) loaded++;
            InterlockedExchange(&r->ready, 1);
            PostMessageW(icons->hwnd, k_sp_msg_icons_ready, 0, 0);
        }
        CoUninitialize();
        if (!InterlockedCompareExchange(&icons->cancelled, 0, 0))
            as_log_info("Settings list icons: page=%d loaded=%d/%d in %llu ms",
                (int)icons->page, loaded, icons->count, (unsigned long long)(GetTickCount64() - started));
    }
    release_icons(icons);
    return 0;
}

void sp_icons_close(SpState *st)
{
    if (!st->pin_icons) return;
    InterlockedExchange(&st->pin_icons->cancelled, 1);
    release_icons(st->pin_icons);
    st->pin_icons = NULL;
}

void sp_icons_request(SpState *st)
{
    if (st->selftest || !st->hwnd) return;
    BOOL dock = st->page == AS_SETTINGS_PAGE_DOCK;
    if (!dock && st->page != AS_SETTINGS_PAGE_MENUBAR) {
        sp_icons_close(st);
        return;
    }
    int count = dock ? st->cfg.dock.pinned_count : st->cfg.menu_bar.tray_layout_count;
    int px = as_dpi_scale(28, st->dpi);
    SpPinIcons *old = st->pin_icons;
    if (old && old->count == count && old->px == px && old->page == st->page) {
        BOOL same = TRUE;
        for (int i = 0; i < count && same; i++) {
            const AsPinnedApp *p = &old->rows[i].pin;
            const wchar_t *id = dock ? st->cfg.dock.pinned[i].id : st->cfg.menu_bar.tray_layout[i].key;
            const wchar_t *target = dock ? st->cfg.dock.pinned[i].target : st->cfg.menu_bar.tray_layout[i].path;
            same = wcscmp(p->id, id) == 0 && wcscmp(p->target, target) == 0;
        }
        if (same) return;
    }
    sp_icons_close(st);
    if (count <= 0) return;
    SpPinIcons *icons = (SpPinIcons *)calloc(1, sizeof(*icons) + count * sizeof(SpIconRow));
    if (!icons) return;
    icons->refs = 2;
    icons->hwnd = st->hwnd;
    icons->page = st->page;
    icons->px = px;
    icons->count = count;
    for (int i = 0; i < count; i++) {
        if (dock) {
            icons->rows[i].pin = st->cfg.dock.pinned[i];
        } else {
            const AsTrayLayoutItem *tray = &st->cfg.menu_bar.tray_layout[i];
            lstrcpynW(icons->rows[i].pin.id, tray->key, ARRAYSIZE(icons->rows[i].pin.id));
            lstrcpynW(icons->rows[i].pin.target, tray->path, ARRAYSIZE(icons->rows[i].pin.target));
        }
    }
    HANDLE thread = CreateThread(NULL, 0, icon_worker, icons, 0, NULL);
    if (!thread) { free(icons); return; }
    CloseHandle(thread);
    st->pin_icons = icons;
}

static SpIconRow *ready_icon(const SpState *st, int row)
{
    SpPinIcons *icons = st->pin_icons;
    if (!icons || icons->page != st->page || row < 0 || row >= icons->count) return NULL;
    SpIconRow *r = &icons->rows[row];
    return InterlockedCompareExchange(&r->ready, 0, 0) ? r : NULL;
}

const AsBitmap *sp_list_icon(const SpState *st, int row)
{
    SpIconRow *r = ready_icon(st, row);
    return r ? r->bitmap : NULL;
}

BOOL sp_pin_is_available(const SpState *st, int row)
{
    if (st->selftest) return st->pin_ok[row];
    SpIconRow *r = ready_icon(st, row);
    return !r || r->available;
}

static BOOL insert_pin(SpState *st, const AsPinCandidate *candidate)
{
    AsConfig *cfg = &st->cfg;
    if (cfg->dock.pinned_count == AS_MAX_PINNED_APPS ||
        as_pin_find_duplicate(cfg, candidate) >= 0 || as_apps_find_existing_pin(cfg, &candidate->pin) >= 0) return FALSE;
    BOOL files = as_pin_is_files_zone(&candidate->pin);
    return as_pins_insert(cfg, &candidate->pin, as_pins_zone_insert_index(cfg, files, as_pins_zone_count(cfg, files)));
}

static void report_added(SpState *st, int added)
{
    if (!added) {
        sp_notice(st, L"\u6ca1\u6709\u65b0\u589e\u9879\u76ee\u3002\u8bf7\u68c0\u67e5\u7f51\u5740\u3001\u91cd\u590d\u9879\u76ee\u6216 Dock \u5bb9\u91cf\u3002");
        return;
    }
    sp_commit(st);
    wchar_t msg[48];
    swprintf(msg, ARRAYSIZE(msg), L"\u5df2\u56fa\u5b9a %d \u9879", added);
    sp_notice(st, msg);
}

static void pin_drop_over(POINT pt, const AsPinCandidate *items, int count,
    DWORD key_state, DWORD allowed, AsDockDropFeedback *out, void *ctx)
{
    (void)key_state;
    (void)allowed;
    SpState *st = (SpState *)ctx;
    BOOL over = st->page == AS_SETTINGS_PAGE_DOCK && count > 0 && PtInRect(&st->pin_drop_rect, pt);
    if (over != st->pin_drag_hover) {
        st->pin_drag_hover = over;
        sp_invalidate(st);
    }
    if (!over) return;
    if (st->cfg.dock.pinned_count >= AS_MAX_PINNED_APPS) {
        out->action = AS_DOCK_DROP_FULL;
        return;
    }
    out->action = AS_DOCK_DROP_DUPLICATE;
    for (int i = 0; i < count; i++)
        if (as_pin_find_duplicate(&st->cfg, &items[i]) < 0) { out->action = AS_DOCK_DROP_PIN; break; }
}

static void pin_drop(const AsPinCandidate *items, int count, POINT pt, AsDockDropAction action, void *ctx)
{
    (void)action;
    SpState *st = (SpState *)ctx;
    st->pin_drag_hover = FALSE;
    sp_invalidate(st);
    if (st->page != AS_SETTINGS_PAGE_DOCK || !PtInRect(&st->pin_drop_rect, pt)) return;
    int added = 0;
    for (int i = 0; i < count; i++) added += insert_pin(st, &items[i]);
    report_added(st, added);
}

void sp_register_pin_drop(SpState *st)
{
    if (!st->selftest) as_dock_drop_register(st->hwnd, pin_drop, pin_drop_over, st);
}

void sp_revoke_pin_drop(SpState *st)
{
    if (!st->selftest) as_dock_drop_revoke(st->hwnd);
}

static int pick_items(SpState *st, BOOL folder, AsPinCandidate *out, int cap)
{
    IFileOpenDialog *dlg = NULL;
    if (FAILED(CoCreateInstance(&CLSID_FileOpenDialog, NULL, CLSCTX_INPROC_SERVER, &IID_IFileOpenDialog, (void **)&dlg))) return 0;
    IFileOpenDialog_SetOptions(dlg, FOS_ALLOWMULTISELECT | FOS_PATHMUSTEXIST | FOS_NODEREFERENCELINKS |
        (folder ? FOS_PICKFOLDERS : (FOS_ALLNONSTORAGEITEMS | FOS_FILEMUSTEXIST)));
    IFileOpenDialog_SetTitle(dlg, folder ? L"\u9009\u62e9\u6587\u4ef6\u5939" : L"\u9009\u62e9\u6587\u4ef6\u6216\u5feb\u6377\u65b9\u5f0f");
    int n = 0;
    if (SUCCEEDED(IFileOpenDialog_Show(dlg, st->hwnd))) {
        IShellItemArray *items = NULL;
        if (SUCCEEDED(IFileOpenDialog_GetResults(dlg, &items))) {
            DWORD count = 0;
            IShellItemArray_GetCount(items, &count);
            for (DWORD i = 0; i < count && n < cap; i++) {
                IShellItem *item = NULL;
                if (SUCCEEDED(IShellItemArray_GetItemAt(items, i, &item))) {
                    if (as_pin_resolve_item(item, &out[n])) n++;
                    IShellItem_Release(item);
                }
            }
            IShellItemArray_Release(items);
        }
    }
    IFileOpenDialog_Release(dlg);
    return n;
}

void sp_relink_pin(SpState *st, int index)
{
    if (st->selftest || index < 0 || index >= st->cfg.dock.pinned_count) return;
    AsPinnedApp *old = &st->cfg.dock.pinned[index];
    AsPinCandidate candidate;
    if (!pick_items(st, _wcsicmp(old->kind, L"folder") == 0, &candidate, 1)) return;
    int duplicate = as_pin_find_duplicate(&st->cfg, &candidate);
    int existing = as_apps_find_existing_pin(&st->cfg, &candidate.pin);
    if ((duplicate >= 0 && duplicate != index) || (existing >= 0 && existing != index)) {
        sp_notice(st, L"\u8be5\u9879\u76ee\u5df2\u5728 Dock \u4e2d");
        return;
    }
    if (as_pin_is_files_zone(old) == as_pin_is_files_zone(&candidate.pin)) {
        *old = candidate.pin;
    } else {
        AsPinnedApp saved = *old;
        BOOL files = as_pin_is_files_zone(&candidate.pin);
        if (!as_pins_remove_by_id(&st->cfg, saved.id)) return;
        int at = as_pins_zone_insert_index(&st->cfg, files, as_pins_zone_count(&st->cfg, files));
        if (!as_pins_insert(&st->cfg, &candidate.pin, at)) {
            as_pins_insert(&st->cfg, &saved, index);
            sp_notice(st, L"\u65e0\u6cd5\u66ff\u6362\u56fa\u5b9a\u9879\u76ee");
            return;
        }
    }
    sp_commit(st);
    sp_notice(st, L"\u5df2\u66f4\u65b0\u56fa\u5b9a\u9879\u76ee");
}

static int pin_menu(SpState *st, const wchar_t *const *labels, int count)
{
    HMENU popup = CreatePopupMenu();
    if (!popup) return 0;
    for (int i = 0; i < count; i++) AppendMenuW(popup, MF_STRING, (UINT_PTR)i + 1, labels[i]);
    POINT pt = st->mouse;
    if (!pt.x && !pt.y && st->focus_rc_valid) {
        pt.x = (LONG)st->focus_rc[0];
        pt.y = (LONG)(st->focus_rc[1] + st->focus_rc[3]);
    }
    ClientToScreen(st->hwnd, &pt);
    int result = (int)TrackPopupMenu(popup, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON,
        pt.x, pt.y, 0, st->hwnd, NULL);
    DestroyMenu(popup);
    return result;
}

typedef struct {
    AsAppEntry *apps;
    AsBitmap **icons;
    BOOL *icon_loaded, *chosen;
    int count;
} SpAppPicker;

static HWND app_control(HWND dlg, const wchar_t *cls, const wchar_t *caption, DWORD style, int id,
    int x, int y, int w, int h)
{
    RECT r = {x, y, x + w, y + h};
    MapDialogRect(dlg, &r);
    HWND control = CreateWindowExW(0, cls, caption, WS_CHILD | WS_VISIBLE | style,
        r.left, r.top, r.right - r.left, r.bottom - r.top, dlg, (HMENU)(INT_PTR)id, NULL, NULL);
    SendMessageW(control, WM_SETFONT, (WPARAM)GetStockObject(DEFAULT_GUI_FONT), TRUE);
    return control;
}

static void app_picker_filter(HWND dlg, SpAppPicker *picker)
{
    HWND list = GetDlgItem(dlg, 101);
    wchar_t filter[128];
    GetDlgItemTextW(dlg, 100, filter, ARRAYSIZE(filter));
    SendMessageW(list, WM_SETREDRAW, FALSE, 0);
    SendMessageW(list, LB_RESETCONTENT, 0, 0);
    for (int i = 0; i < picker->count; i++) {
        if (filter[0] && !StrStrIW(picker->apps[i].name, filter)) continue;
        LRESULT row = SendMessageW(list, LB_ADDSTRING, 0, (LPARAM)picker->apps[i].name);
        if (row >= 0) {
            SendMessageW(list, LB_SETITEMDATA, row, i);
            if (picker->chosen[i]) SendMessageW(list, LB_SETSEL, TRUE, row);
        }
    }
    SendMessageW(list, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(list, NULL, TRUE);
}

static void app_picker_selection(HWND dlg, SpAppPicker *picker)
{
    HWND list = GetDlgItem(dlg, 101);
    LRESULT count = SendMessageW(list, LB_GETCOUNT, 0, 0);
    for (LRESULT row = 0; row < count; row++) {
        LRESULT idx = SendMessageW(list, LB_GETITEMDATA, row, 0);
        if (idx >= 0 && idx < picker->count)
            picker->chosen[idx] = SendMessageW(list, LB_GETSEL, row, 0) > 0;
    }
}

static INT_PTR CALLBACK app_picker_proc(HWND dlg, UINT msg, WPARAM wp, LPARAM lp)
{
    SpAppPicker *picker = (SpAppPicker *)GetWindowLongPtrW(dlg, DWLP_USER);
    if (msg == WM_INITDIALOG) {
        picker = (SpAppPicker *)lp;
        SetWindowLongPtrW(dlg, DWLP_USER, lp);
        SetWindowTextW(dlg, L"\u4ece\u5df2\u5b89\u88c5\u5e94\u7528\u4e2d\u9009\u62e9");
        HWND search = app_control(dlg, WC_EDITW, L"", WS_TABSTOP | WS_BORDER | ES_AUTOHSCROLL, 100, 10, 9, 278, 16);
        SendMessageW(search, 0x1501, TRUE, (LPARAM)L"\u641c\u7d22\u5e94\u7528");
        HWND list = app_control(dlg, WC_LISTBOXW, L"", WS_TABSTOP | WS_BORDER | WS_VSCROLL | LBS_NOINTEGRALHEIGHT |
            LBS_OWNERDRAWFIXED | LBS_HASSTRINGS | LBS_EXTENDEDSEL | LBS_NOTIFY, 101, 10, 30, 278, 165);
        SendMessageW(list, LB_SETITEMHEIGHT, 0, as_dpi_scale(27, GetDpiForWindow(dlg)));
        app_control(dlg, WC_BUTTONW, L"\u53d6\u6d88", WS_TABSTOP, IDCANCEL, 178, 202, 50, 17);
        app_control(dlg, WC_BUTTONW, L"\u6dfb\u52a0", WS_TABSTOP | BS_DEFPUSHBUTTON, IDOK, 238, 202, 50, 17);
        app_picker_filter(dlg, picker);
        return TRUE;
    }
    if (msg == WM_DRAWITEM && wp == 101 && picker) {
        const DRAWITEMSTRUCT *row = (const DRAWITEMSTRUCT *)lp;
        if (row->itemID == (UINT)-1 || row->itemData >= (ULONG_PTR)picker->count) return TRUE;
        int idx = (int)row->itemData;
        BOOL selected = (row->itemState & ODS_SELECTED) != 0;
        FillRect(row->hDC, &row->rcItem, GetSysColorBrush(selected ? COLOR_HIGHLIGHT : COLOR_WINDOW));
        int px = as_dpi_scale(18, GetDpiForWindow(dlg));
        int x = row->rcItem.left + px / 3;
        if (!picker->icon_loaded[idx]) {
            const AsAppEntry *a = &picker->apps[idx];
            const wchar_t *source = a->icon_source[0] ? a->icon_source : a->launch_target;
            picker->icons[idx] = as_icon_cache_load(source, NULL, 0, px);
            picker->icon_loaded[idx] = TRUE;
        }
        const AsBitmap *icon = picker->icons[idx];
        if (icon) as_bitmap_draw_gdi(row->hDC, icon, x, (row->rcItem.top + row->rcItem.bottom - px) / 2);
        RECT text = row->rcItem;
        text.left = x + px * 3 / 2;
        SetTextColor(row->hDC, GetSysColor(selected ? COLOR_HIGHLIGHTTEXT : COLOR_WINDOWTEXT));
        SetBkMode(row->hDC, TRANSPARENT);
        DrawTextW(row->hDC, picker->apps[idx].name, -1, &text, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
        if (row->itemState & ODS_FOCUS) DrawFocusRect(row->hDC, &row->rcItem);
        return TRUE;
    }
    if (msg == WM_COMMAND && picker) {
        if (LOWORD(wp) == 100 && HIWORD(wp) == EN_CHANGE) {
            app_picker_filter(dlg, picker);
            return TRUE;
        }
        if (LOWORD(wp) == 101 && HIWORD(wp) == LBN_SELCHANGE) {
            app_picker_selection(dlg, picker);
            return TRUE;
        }
        if (LOWORD(wp) == IDOK) {
            app_picker_selection(dlg, picker);
            EndDialog(dlg, IDOK);
            return TRUE;
        }
    }
    if ((msg == WM_COMMAND && LOWORD(wp) == IDCANCEL) || msg == WM_CLOSE) {
        EndDialog(dlg, IDCANCEL);
        return TRUE;
    }
    return FALSE;
}

static void sp_pick_catalog_apps(SpState *st)
{
    SpAppPicker picker = {0};
    wchar_t path[AS_PATH_CAP];
    BOOL all = st->cfg.launchpad.show_all_shortcuts;
    if (!as_paths_app_catalog_cache(path, ARRAYSIZE(path), FALSE) ||
        !as_catalog_load_cache(path, all, &picker.apps, &picker.count)) {
        as_catalog_scan_snapshot(all, &picker.apps, &picker.count);
    }
    if (!picker.count) {
        free(picker.apps);
        sp_notice(st, L"\u5f53\u524d\u6ca1\u6709\u53ef\u6dfb\u52a0\u7684\u5df2\u5b89\u88c5\u5e94\u7528");
        return;
    }
    picker.icons = (AsBitmap **)calloc(picker.count, sizeof(*picker.icons));
    picker.icon_loaded = (BOOL *)calloc(picker.count, sizeof(*picker.icon_loaded));
    picker.chosen = (BOOL *)calloc(picker.count, sizeof(*picker.chosen));
    struct { DLGTEMPLATE dlg; WORD menu, cls, title; } tpl = {0};
    tpl.dlg.style = WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME | DS_CENTER;
    tpl.dlg.cx = 298;
    tpl.dlg.cy = 230;
    if (picker.icons && picker.icon_loaded && picker.chosen &&
        DialogBoxIndirectParamW(st->instance, &tpl.dlg, st->hwnd, app_picker_proc, (LPARAM)&picker) == IDOK) {
        int added = 0;
        for (int i = 0; i < picker.count; i++) {
            if (!picker.chosen[i]) continue;
            AsPinCandidate c = {0};
            as_catalog_pin_from_entry(&picker.apps[i], &c.pin);
            as_pin_identity_for_pin(&c.pin, c.identity, ARRAYSIZE(c.identity));
            added += insert_pin(st, &c);
        }
        report_added(st, added);
    }
    if (picker.icons)
        for (int i = 0; i < picker.count; i++) as_bitmap_destroy(picker.icons[i]);
    free(picker.icons);
    free(picker.icon_loaded);
    free(picker.chosen);
    free(picker.apps);
}

void sp_add_pins_menu(SpState *st)
{
    static const wchar_t *const labels[] = {L"\u4ece\u5df2\u5b89\u88c5\u5e94\u7528\u4e2d\u9009\u62e9\u2026", L"\u9009\u62e9\u6587\u4ef6\u2026", L"\u9009\u62e9\u6587\u4ef6\u5939\u2026", L"\u6dfb\u52a0\u7f51\u5740\u2026"};
    int choice = pin_menu(st, labels, ARRAYSIZE(labels));
    if (!choice) return;
    if (choice == 1) {
        sp_pick_catalog_apps(st);
    } else if (choice == 4) {
        wchar_t name[128] = {0}, url[AS_PATH_CAP] = L"https://";
        AsPinCandidate candidate;
        if (sp_prompt_fields(st, L"\u6dfb\u52a0\u7f51\u5740", L"\u540d\u79f0\uff08\u53ef\u9009\uff09", name, ARRAYSIZE(name), L"\u7f51\u5740", url, ARRAYSIZE(url)))
            report_added(st, as_pin_resolve_url(url, name, &candidate) && insert_pin(st, &candidate));
    } else {
        AsPinCandidate *items = (AsPinCandidate *)calloc(AS_MAX_PINNED_APPS, sizeof(*items));
        if (!items) return;
        int n = pick_items(st, choice == 3, items, AS_MAX_PINNED_APPS), added = 0;
        for (int i = 0; i < n; i++) added += insert_pin(st, &items[i]);
        free(items);
        if (n) report_added(st, added);
    }
}
