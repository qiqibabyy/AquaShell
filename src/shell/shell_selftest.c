#include "shell_selftest.h"
#include "shell_messages.h"
#include "dock_window_transition.h"
#include "hotkeys.h"
#include "monitors.h"
#include "tray_host.h"
#include "virtual_desktop.h"
#include "../core/paths.h"
#include "../core/log.h"
#include "../core/config.h"
#include "../core/recovery.h"
#include "../apps/app_catalog.h"
#include "../apps/icon_cache.h"
#include "../apps/window_scan.h"
#include "../apps/dock_actions.h"
#include "../apps/pin_resolve.h"
#include "../apps/jumplist.h"
#include "../apps/login_items.h"
#include "../panels/control_center.h"
#include "../panels/calendar_panel.h"
#include "../panels/launchpad_panel.h"
#include "../panels/spotlight_panel.h"
#include "../panels/notes_panel.h"
#include "../panels/quick_look_panel.h"
#include "../panels/settings_panel.h"
#include "../search/calculator.h"
#include "../search/file_index.h"
#include "../status/menu_status.h"
#include "../render/render.h"
#include "../ui/popup_menu.h"
#include "../ui/confirm_dialog.h"
#include "../ui/menubar_view.h"
#include "../ui/surface_env.h"
#include <ole2.h>
#include <psapi.h>
#include <shlobj.h>
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#ifndef WS_EX_NOREDIRECTIONBITMAP
#define WS_EX_NOREDIRECTIONBITMAP 0x00200000L
#endif

static const wchar_t k_stress_class[] = L"AquaShell.StressTest";

static SIZE_T current_private_bytes(void)
{
    PROCESS_MEMORY_COUNTERS_EX pmc = {0};
    pmc.cb = sizeof(pmc);
    if (K32GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS *)&pmc, sizeof(pmc))) {
        return pmc.PrivateUsage;
    }
    return 0;
}

/* R-AC6: 1000-cycle DirectComposition window + visual + surface create/destroy leak check */
static int run_dcomp_leak_stress_1000(HINSTANCE instance)
{
    WNDCLASSW wc = {0};
    wc.hInstance = instance;
    wc.lpszClassName = k_stress_class;
    wc.lpfnWndProc = DefWindowProcW;
    if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return 21;
    }

    AsRenderStats before = as_render_get_stats();
    SIZE_T mem_before = 0;

    for (int i = 0; i < 1000; i++) {
        HWND hwnd = CreateWindowExW(
            WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_NOREDIRECTIONBITMAP,
            k_stress_class, L"", WS_POPUP, 0, 0, 96, 32, NULL, NULL, instance, NULL);
        if (!hwnd) return 22;

        AsWindow *w = as_window_attach(hwnd);
        if (!w) {
            DestroyWindow(hwnd);
            return 23;
        }
        AsVisual *v = as_visual_create(w);
        if (!v || !as_visual_render_solid_bar(v, 96, 32, as_rgba(30, 30, 30, 200), as_rgba(255, 255, 255, 40))) {
            as_window_destroy(w);
            DestroyWindow(hwnd);
            return 24;
        }
        as_window_commit(w);
        as_window_destroy(w);
        DestroyWindow(hwnd);

        MSG msg;
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }

        if (i == 25) {
            mem_before = current_private_bytes();
        }
    }

    AsRenderStats after = as_render_get_stats();
    if (after.live_windows != before.live_windows ||
        after.live_visuals != before.live_visuals ||
        after.live_bitmaps != before.live_bitmaps) {
        as_log_warn("SelfTest DComp stress counts changed: windows %d to %d, visuals %d to %d, bitmaps %d to %d",
            before.live_windows, after.live_windows, before.live_visuals, after.live_visuals,
            before.live_bitmaps, after.live_bitmaps);
        return 25;
    }

    SIZE_T mem_after = current_private_bytes();
    if (mem_before > 0 && mem_after > mem_before) {
        SIZE_T drift = mem_after - mem_before;
        if (drift > (SIZE_T)(20u * 1024u * 1024u)) {
            return 26;
        }
    }
    return 0;
}

/* Milestone 2 SelfTest: Config atomic IO, corrupt backup, redaction, unified taskbar JSON */
static int run_m2_config_and_recovery_selftest(void)
{
    wchar_t temp_dir[AS_PATH_CAP];
    DWORD tlen = GetTempPathW(ARRAYSIZE(temp_dir), temp_dir);
    if (!tlen || tlen >= ARRAYSIZE(temp_dir)) return 30;

    wchar_t box[AS_PATH_CAP];
    swprintf(box, ARRAYSIZE(box), L"%lsAquaShellM2SelfTest_%lu", temp_dir, (unsigned long)GetCurrentProcessId());
    CreateDirectoryW(box, NULL);

    wchar_t cfg_path[AS_PATH_CAP];
    swprintf(cfg_path, ARRAYSIZE(cfg_path), L"%ls\\config.json", box);

    HANDLE h = CreateFileW(cfg_path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return 31;
    const char *bad = "{ broken json :::";
    DWORD wr = 0;
    WriteFile(h, bad, (DWORD)strlen(bad), &wr, NULL);
    CloseHandle(h);

    AsConfig *loaded = (AsConfig *)calloc(1, sizeof(AsConfig));
    AsConfig *roundtrip = (AsConfig *)calloc(1, sizeof(AsConfig));
    if (!loaded || !roundtrip) {
        free(loaded);
        free(roundtrip);
        return 31;
    }

    BOOL fresh = FALSE;
    wchar_t backup_path[AS_PATH_CAP] = {0};
    if (!as_config_load_from_path(cfg_path, loaded, &fresh, backup_path, ARRAYSIZE(backup_path))) {
        free(loaded); free(roundtrip);
        return 32;
    }
    if (!backup_path[0] || GetFileAttributesW(backup_path) == INVALID_FILE_ATTRIBUTES) {
        free(loaded); free(roundtrip);
        return 33;
    }
    if (loaded->dock.icon_size != 48 || loaded->menu_bar.height != 28) {
        free(loaded); free(roundtrip);
        return 34;
    }

    loaded->dock.icon_size = 64;
    loaded->menu_bar.height = 99;
    for (int i = 0; i < 25; i++) {
        wchar_t id[32];
        swprintf(id, ARRAYSIZE(id), L"app.test.%d", i);
        as_config_recent_push(loaded, id);
    }
    if (!as_config_save_to_path(cfg_path, loaded)) {
        free(loaded); free(roundtrip);
        return 35;
    }

    if (!as_config_load_from_path(cfg_path, roundtrip, &fresh, NULL, 0)) {
        free(loaded); free(roundtrip);
        return 36;
    }
    if (roundtrip->dock.icon_size != 64 || roundtrip->menu_bar.height != 40 || roundtrip->recent.count != 20) {
        free(loaded); free(roundtrip);
        return 37;
    }
    free(loaded);
    free(roundtrip);

    char redacted[256];
    as_log_redact_utf8("Failed opening C:\\Users\\dongrui\\AppData\\Roaming\\AquaShell\\config.json",
        redacted, sizeof(redacted));
    if (strstr(redacted, "dongrui") != NULL || strstr(redacted, "%USERPROFILE%") == NULL) {
        return 38;
    }

    char state_json[256];
    if (as_recovery_format_state_json(ABS_ALWAYSONTOP, state_json, sizeof(state_json)) == 0) return 39;
    DWORD decoded_state = 0xFFFFu;
    if (!as_recovery_parse_wpf_json(state_json, strlen(state_json), &decoded_state) ||
        decoded_state != ABS_ALWAYSONTOP) {
        return 40;
    }

    DeleteFileW(backup_path);
    DeleteFileW(cfg_path);
    RemoveDirectoryW(box);
    return 0;
}

static int run_m3_apps_and_cache_selftest(const AsShellSelftestHost *host)
{
    if (as_catalog_count() < 3) return 50;
    if (!as_catalog_is_junk(L"Uninstall Foo", L"C:\\Program Files\\Foo\\unins000.exe")) return 51;
    if (as_catalog_is_junk(L"\x8BB0\x4E8B\x672C", L"C:\\Windows\\System32\\notepad.exe")) return 52;

    if (!as_apps_should_keep_cloaked_window(0, FALSE, TRUE, TRUE)) return 53;
    if (as_apps_should_keep_cloaked_window(2, TRUE, FALSE, TRUE)) return 54;
    if (!as_apps_should_keep_cloaked_window(2, TRUE, FALSE, FALSE)) return 55;

    wchar_t cpath1[AS_PATH_CAP] = {0}, cpath2[AS_PATH_CAP] = {0};
    if (!as_icon_cache_build_path(L"C:\\Windows\\Explorer.EXE", 256, cpath1, ARRAYSIZE(cpath1)) ||
        !as_icon_cache_build_path(L"c:\\windows\\explorer.exe", 256, cpath2, ARRAYSIZE(cpath2)) ||
        wcscmp(cpath1, cpath2) != 0) {
        return 56;
    }

    AsConfig *fresh_cfg = (AsConfig *)calloc(1, sizeof(AsConfig));
    if (!fresh_cfg) return 57;
    as_config_init_defaults(fresh_cfg);
    int base_pin_count = fresh_cfg->dock.pinned_count;
    if (!as_catalog_resolve_default_pins(fresh_cfg) ||
        !fresh_cfg->general.first_run_completed ||
        fresh_cfg->dock.pinned_count < base_pin_count ||
        fresh_cfg->dock.pinned_count > base_pin_count + 1 ||
        !as_config_is_notes_pin(&fresh_cfg->dock.pinned[fresh_cfg->dock.pinned_count - 2])) {
        free(fresh_cfg);
        return 58;
    }
    free(fresh_cfg);

    AsBitmap *sys_bmp = as_bitmap_load_shell(L"C:\\Windows\\explorer.exe", NULL, 0, 256);
    if (!sys_bmp) return 59;
    wchar_t temp_dir[AS_PATH_CAP], png_path[AS_PATH_CAP];
    if (!GetTempPathW(ARRAYSIZE(temp_dir), temp_dir)) {
        as_bitmap_destroy(sys_bmp);
        return 60;
    }
    swprintf(png_path, ARRAYSIZE(png_path), L"%lsAquaShellM3Icon_%lu.png", temp_dir, (unsigned long)GetCurrentProcessId());
    BOOL saved = as_bitmap_save_png_file(sys_bmp, png_path);
    as_bitmap_destroy(sys_bmp);
    if (!saved) return 61;

    AsBitmap *reloaded = as_bitmap_load_file(png_path);
    DeleteFileW(png_path);
    if (!reloaded) return 62;
    as_bitmap_destroy(reloaded);

    AsDockItem synthetic[24];
    memset(synthetic, 0, sizeof(synthetic));
    for (int i = 0; i < 24; i++) {
        synthetic[i].key = (i == 23) ? L"trash" : L"syn:item";
        synthetic[i].label = L"TestApp";
        synthetic[i].asset = (i == 0) ? L"launchpad.png" : (i == 23 ? L"trash-empty.png" : L"settings.png");
        synthetic[i].is_pinned = (i < 5);
        synthetic[i].is_trash = (i == 23);
        synthetic[i].separator_before = (i == 5 || i == 23);
        synthetic[i].window = (i >= 5 && i < 23) ? host->dock_hwnd : NULL;
    }
    HMONITOR primary = host->primary_shell_monitor();
    MONITORINFO mi = {0};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(primary, &mi);

    as_dock_view_set_items(synthetic, 24);
    as_dock_view_layout(host->dock_hwnd, &mi.rcWork, *host->dock_dpi, *host->dark, FALSE);

    as_dock_view_set_items(*host->items, *host->item_count);
    as_dock_view_layout(host->dock_hwnd, &mi.rcWork, *host->dock_dpi, *host->dark, FALSE);
    return 0;
}

static BOOL selftest_transition_refresh(HINSTANCE instance, const AsShellSelftestHost *host)
{
    MONITORINFO mi = { .cbSize = sizeof(mi) };
    if (!GetMonitorInfoW(host->primary_shell_monitor(), &mi)) return FALSE;
    int x = mi.rcWork.left + 36;
    int y = mi.rcWork.top + 36;
    HWND fixture = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, L"STATIC", L"",
        WS_POPUP, x, y, 320, 200, NULL, NULL, instance, NULL);
    if (!fixture) return FALSE;
    ShowWindow(fixture, SW_SHOWNOACTIVATE);
    RECT icon = { x + 100, y + 240, x + 148, y + 288 };
    BOOL ok = as_dock_transition_begin(fixture, icon, AS_DOCK_TRANSITION_OPEN, AS_DOCK_WINDOW_ANIMATION_GENIE);
    if (ok) {
        double start = as_render_qpc_seconds();
        SendMessageW(host->menu_hwnd, WM_TIMER, host->timer_window_debounce, 0);
        as_log_info("SelfTest Dock refresh during transition: dispatchMs=%.3f deferred=%d",
            (as_render_qpc_seconds() - start) * 1000.0, *host->dock_refresh_deferred);
        SendMessageW(host->menu_hwnd, AS_MSG_SHELL_WINDOWS_DIRTY, 0, 0);
        host->schedule_deferred_dock_refresh();
        ok = *host->dock_refresh_deferred && !*host->window_debounce_armed;
        as_dock_transition_finish();
        host->schedule_deferred_dock_refresh();
        ok = ok && *host->window_debounce_armed;
        SendMessageW(host->menu_hwnd, WM_TIMER, host->timer_window_debounce, 0);
        ok = ok && !*host->dock_refresh_deferred && !*host->window_debounce_armed;
    }
    as_dock_transition_shutdown();
    DestroyWindow(fixture);
    return ok;
}

/* Milestone 4 SelfTest: Custom Acrylic PopupMenu, ConfirmDialog, multi-window cycle, pin drag/drop/unpin */
static int run_m4_dock_selftest(HINSTANCE instance, const AsShellSelftestHost *host)
{
    if (!as_popup_menu_selftest(instance, host->dock_hwnd, *host->dock_dpi, *host->dark)) return 70;
    if (!as_confirm_dialog_selftest(instance, host->dock_hwnd, *host->dock_dpi, *host->dark)) return 71;
    if (!as_dock_transition_selftest(instance)) return 203;
    if (!selftest_transition_refresh(instance, host)) return 204;
    as_log_info("SelfTest Dock window transitions: expand, minimize, restore and cleanup");

    AsDockClickState cs = {0};
    if (as_dock_click_select_window(&cs, L"pin:app.notepad", 3, 1000) != 0) return 72;
    if (as_dock_click_select_window(&cs, L"pin:app.notepad", 3, 1200) != 1) return 73;
    if (as_dock_click_select_window(&cs, L"pin:app.notepad", 3, 1450) != 2) return 74;
    if (as_dock_click_select_window(&cs, L"pin:app.notepad", 3, 2200) != 0) return 75;

    if (!as_apps_is_explorer_path(L"C:\\Windows\\explorer.exe") ||
        as_apps_is_explorer_path(L"C:\\Windows\\System32\\notepad.exe")) {
        return 76;
    }

    AsConfig *cfg = (AsConfig *)calloc(1, sizeof(AsConfig));
    if (!cfg) return 77;
    as_config_init_defaults(cfg);
    AsPinnedApp dropped = {0};
    if (!as_apps_build_pin_from_file(L"C:\\Windows\\System32\\notepad.exe", &dropped)) {
        free(cfg);
        return 78;
    }
    if (!as_pins_insert(cfg, &dropped, 1)) {
        free(cfg);
        return 79;
    }
    /* Reorder: move 3rd item to 1st position (A-AC6) */
    wchar_t id0[260], id1[260], id2[260], id3[260];
    lstrcpynW(id0, cfg->dock.pinned[0].id, ARRAYSIZE(id0));
    lstrcpynW(id1, cfg->dock.pinned[1].id, ARRAYSIZE(id1));
    lstrcpynW(id2, cfg->dock.pinned[2].id, ARRAYSIZE(id2));
    lstrcpynW(id3, cfg->dock.pinned[3].id, ARRAYSIZE(id3));
    const wchar_t *order[4] = { id2, id0, id1, id3 };
    if (!as_pins_reorder(cfg, order, 4) || wcscmp(cfg->dock.pinned[0].id, id2) != 0) {
        free(cfg);
        return 80;
    }
    if (!as_pins_remove_by_id(cfg, dropped.id)) {
        free(cfg);
        return 81;
    }
    free(cfg);
    return 0;
}

static int find_pin_by_target(const wchar_t *target)
{
    const AsConfig *cfg = as_config_store_get();
    for (int i = 0; i < cfg->dock.pinned_count; i++) {
        if (!_wcsicmp(cfg->dock.pinned[i].target, target)) return i;
    }
    return -1;
}

/* One OLE drag through the registered IDropTarget; returns the effect Drop reported */
static DWORD selftest_drag_drop(IDropTarget *target, IDataObject *data, POINTL pt, DWORD allowed, BOOL *saw_drag)
{
    DWORD effect = allowed;
    target->lpVtbl->DragEnter(target, data, MK_LBUTTON, pt, &effect);
    *saw_drag = as_dock_view_is_external_drag() && !as_dock_view_is_hidden();
    effect = allowed;
    target->lpVtbl->DragOver(target, MK_LBUTTON, pt, &effect);
    effect = allowed;
    target->lpVtbl->Drop(target, data, 0, pt, &effect);
    return effect;
}

/* A1 SelfTest: pin anything through the real drop target (read-only config, temp files only) */
static int run_a1_dock_drop_selftest(const AsShellSelftestHost *host)
{
    if (as_config_store_get()->dock.pinned_count + 2 > AS_MAX_PINNED_APPS) return 0;
    wchar_t tmp[MAX_PATH], dir[AS_PATH_CAP], txt[AS_PATH_CAP];
    if (!GetTempPathW(ARRAYSIZE(tmp), tmp)) return 130;
    swprintf(dir, ARRAYSIZE(dir), L"%lsaquashell-a1-selftest-%lu", tmp, GetCurrentProcessId());
    swprintf(txt, ARRAYSIZE(txt), L"%ls\\notes.txt", dir);
    CreateDirectoryW(dir, NULL);
    HANDLE fh = CreateFileW(txt, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (fh == INVALID_HANDLE_VALUE) return 131;
    DWORD wrote = 0;
    WriteFile(fh, "a1", 2, &wrote, NULL);
    CloseHandle(fh);

    int rc = 0;
    if (!as_dock_drop_register(host->dock_hwnd, host->on_dock_files_dropped, host->on_dock_drag_over, NULL)) rc = 132;
    IDropTarget *target = (IDropTarget *)as_dock_drop_registered_target();
    if (!rc && !target) rc = 133;

    /* The first drag starts at the auto-hide hot strip and must reveal the Dock */
    RECT client = {0};
    GetClientRect(host->dock_hwnd, &client);
    AsDockPosition dock_pos = as_dock_view_get_position();
    POINT hot = { (client.right - client.left) / 2, client.bottom - 1 };
    if (dock_pos == AS_DOCK_POS_LEFT) {
        hot = (POINT){ 1, (client.bottom - client.top) / 2 };
    } else if (dock_pos == AS_DOCK_POS_RIGHT) {
        hot = (POINT){ client.right - 1, (client.bottom - client.top) / 2 };
    }
    ClientToScreen(host->dock_hwnd, &hot);
    as_dock_view_set_hidden(TRUE);
    as_dock_view_step(1.0);

    int before = as_config_store_get()->dock.pinned_count;
    const wchar_t *files[1] = { txt };
    for (int round = 0; round < 2 && !rc; round++) {
        IDataObject *data = (IDataObject *)as_dock_drop_make_test_object(0, files, 1, NULL);
        if (!data) {
            rc = 134;
            break;
        }
        BOOL saw_drag = FALSE;
        DWORD effect = selftest_drag_drop(target, data, (POINTL){ hot.x, hot.y },
            DROPEFFECT_COPY | DROPEFFECT_MOVE, &saw_drag);
        data->lpVtbl->Release(data);
        if (effect != DROPEFFECT_COPY) rc = 135;
        else if (!saw_drag) rc = 136;
        else if (as_dock_view_is_external_drag()) rc = 137;
        else if (as_config_store_get()->dock.pinned_count != before + 1) rc = 138 + round;
    }
    int doc = rc ? -1 : find_pin_by_target(txt);
    if (!rc && (doc < 0 || !as_pin_is_files_zone(&as_config_store_get()->dock.pinned[doc]))) rc = 140;
    if (!rc) {
        BOOL found = FALSE;
        const AsDockItem *items = *host->items;
        int item_count = *host->item_count;
        for (int i = 0; i < item_count; i++) {
            if (items[i].is_file_zone && items[i].target && !_wcsicmp(items[i].target, txt)) {
                found = items[i].separator_before || (i > 0 && items[i - 1].is_file_zone);
            }
        }
        if (!found) rc = 141;
    }
    if (!rc && GetFileAttributesW(txt) == INVALID_FILE_ATTRIBUTES) rc = 142;

    const wchar_t *url = L"https://www.example.com/aquashell-a1-selftest";
    if (!rc) {
        IDataObject *data = (IDataObject *)as_dock_drop_make_test_object(2, &url, 1, L"A1 Selftest");
        BOOL saw_drag = FALSE;
        DWORD effect = data ? selftest_drag_drop(target, data, (POINTL){ hot.x, hot.y },
            DROPEFFECT_LINK | DROPEFFECT_COPY | DROPEFFECT_MOVE, &saw_drag) : DROPEFFECT_NONE;
        if (data) data->lpVtbl->Release(data);
        int at = find_pin_by_target(url);
        if (effect != DROPEFFECT_LINK) rc = 143;
        else if (at < 0 || !as_pin_is_files_zone(&as_config_store_get()->dock.pinned[at]) ||
            wcscmp(as_config_store_get()->dock.pinned[at].name, L"A1 Selftest") != 0) rc = 144;
    }

    if (!rc) {
        AsRenderStats before_rs = as_render_get_stats();
        AsMacFolderStyle fstyle;
        as_dock_folder_build_style(dir, L"\u5DE5\u4F5C\u8D44\u6599", AS_FOLDER_COLOR_AUTO, &fstyle);
        AsBitmap *fbmp = as_bitmap_render_mac_folder(256, &fstyle);
        AsBitmap *card = as_bitmap_load_shell_thumb(txt, 160);
        const AsBitmap *cards[3] = { card, fbmp, card };
        AsBitmap *sbmp = (fbmp && card) ? as_bitmap_render_folder_stack(256, cards, 3, &fstyle) : NULL;
        if (!fbmp || !card || !sbmp) rc = 145;
        if (sbmp) as_bitmap_destroy(sbmp);
        if (card) as_bitmap_destroy(card);
        if (fbmp) as_bitmap_destroy(fbmp);
        AsRenderStats after_rs = as_render_get_stats();
        if (!rc && after_rs.live_bitmaps != before_rs.live_bitmaps) rc = 146;
    }

    for (int pass = 0; pass < 2; pass++) {
        int idx = find_pin_by_target(pass == 0 ? txt : url);
        if (idx >= 0) {
            wchar_t id[260];
            lstrcpynW(id, as_config_store_get()->dock.pinned[idx].id, ARRAYSIZE(id));
            host->unpin_by_id(id);
        }
    }
    as_dock_drop_revoke(host->dock_hwnd);
    as_dock_view_set_hidden(FALSE);
    as_dock_view_step(1.0);
    DeleteFileW(txt);
    RemoveDirectoryW(dir);
    if (rc) as_log_warn("SelfTest A1 dock drop failed rc=%d", rc);
    else as_log_info("SelfTest A1 dock drop: document, duplicate and URL pinned via IDropTarget; source kept");
    return rc;
}

/* A2 SelfTest: menu bar cycles all six materials, fallbacks resolve, and a shadowed noisy plate renders */
static int run_a2_surface_selftest(HINSTANCE instance, const AsShellSelftestHost *host)
{
    static const AsMaterial k_mats[AS_MAT_COUNT] = {
        AS_MAT_SOLID, AS_MAT_TRANSLUCENT, AS_MAT_BLUR, AS_MAT_ACRYLIC, AS_MAT_LIQUID_GLASS, AS_MAT_CLEAR
    };
    static const int k_states[AS_MAT_COUNT] = { 0, 0, 3, 4, 3, 0 };
    int rc = 0;
    AsSurfaceEnv env;
    as_surface_env_defaults(&env, *host->dark);
    AsSurfaceResolved res;
    int state = -1;

    for (int i = 0; i < AS_MAT_COUNT && !rc; i++) {
        AsSurfaceStyle s;
        as_surface_style_defaults(&s, FALSE);
        s.material = k_mats[i];
        s.noise = 20;
        s.highlight = 70;
        s.edge_thickness = 60;
        as_menubar_set_surface(&s, &env);
        as_menubar_commit_updates();
        as_menubar_get_surface(&res, &state);
        BOOL fell_back = res.fallback_reason != NULL && state == 0;
        if (res.effective != k_mats[i] && !fell_back) rc = 150 + i;
        else if (state != k_states[i] && !fell_back) rc = 160 + i;
    }

    if (!rc) {
        AsSurfaceStyle s;
        as_surface_style_defaults(&s, FALSE);
        env.transparency_enabled = FALSE;
        as_menubar_set_surface(&s, &env);
        as_menubar_commit_updates();
        as_menubar_get_surface(&res, &state);
        if (res.effective != AS_MAT_SOLID || state != 0 || res.fill.a != 255 || !res.fallback_reason) rc = 170;
    }

    if (!rc) {
        WNDCLASSW wc = {0};
        wc.hInstance = instance;
        wc.lpszClassName = k_stress_class;
        wc.lpfnWndProc = DefWindowProcW;
        if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) rc = 171;
        HWND hwnd = rc ? NULL : CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_NOREDIRECTIONBITMAP,
            k_stress_class, L"", WS_POPUP, 0, 0, 320, 120, NULL, NULL, instance, NULL);
        AsWindow *w = hwnd ? as_window_attach(hwnd) : NULL;
        AsVisual *v = w ? as_visual_create(w) : NULL;
        if (!rc && !v) rc = 172;
        if (!rc) {
            AsPlateSpec plate;
            memset(&plate, 0, sizeof(plate));
            plate.radius = 20.0f;
            plate.fill = as_rgba(30, 30, 30, 192);
            plate.border = as_rgba(255, 255, 255, 56);
            plate.border_px = 1.0f;
            plate.shadow_alpha = 0.3f;
            plate.shadow_blur_px = 24.0f;
            plate.shadow_offset_y = 6.0f;
            plate.noise = 0.2f;
            plate.highlight = 0.7f;
            plate.edge = 0.6f;
            plate.dp = 1.0f;
            plate.dark = TRUE;
            if (!as_visual_render_plate(v, 320, 120, 30.0f, 20.0f, 260.0f, 64.0f, &plate)) rc = 173;
            AsBackdropSpec spec = { 3, as_rgba(0, 0, 0, 0), TRUE, AS_CORNER_DO_NOT_ROUND };
            if (!rc && as_window_set_backdrop(w, &spec) && as_window_backdrop_state(w) != 3) rc = 174;
            spec.accent_state = 0;
            if (!rc && (!as_window_set_backdrop(w, &spec) || as_window_backdrop_state(w) != 0)) rc = 175;
            as_window_commit(w);
        }
        if (w) as_window_destroy(w);
        if (hwnd) DestroyWindow(hwnd);
    }

    host->refresh_menubar_surface(FALSE);
    if (IsRectEmpty(host->menu_surface_rect)) {
        as_menubar_set_surface(&as_config_store_get()->appearance.menu_bar, NULL);
        as_menubar_commit_updates();
    }
    if (rc) as_log_warn("SelfTest A2 surface failed rc=%d", rc);
    else as_log_info("SelfTest A2 surface: 6 materials applied to menu bar, transparency-off fallback, plate with shadow/noise");
    return rc;
}

static int run_a3_dock_surface_selftest(const AsShellSelftestHost *host)
{
    MONITORINFO mi = {0};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(host->primary_shell_monitor(), &mi)) return 180;
    int rc = as_dock_view_surface_selftest(host->dock_hwnd, &mi.rcWork);
    host->refresh_dock_surface(FALSE);
    if (!rc) as_log_info("SelfTest A3 dock surface: 6 materials, backdrop tracks plate, fallback, 32/96 icons, 2.5x, highlight");
    return rc;
}

static int run_a6_appearance_regression(HINSTANCE instance, const AsShellSelftestHost *host)
{
    if (!as_tray_host_update_selftest()) return 202;
    WNDCLASSW fixture = {0};
    fixture.lpfnWndProc = DefWindowProcW;
    fixture.hInstance = instance;
    fixture.lpszClassName = AS_SETTINGS_PANEL_CLASS;
    if (!RegisterClassW(&fixture)) return 190;
    HWND sender = CreateWindowW(AS_SETTINGS_PANEL_CLASS, L"A6 preview fixture", WS_POPUP, 0, 0, 1, 1,
        NULL, NULL, instance, NULL);
    if (!sender) {
        UnregisterClassW(AS_SETTINGS_PANEL_CLASS, instance);
        return 190;
    }

    int rc = 0;
    AsConfig *cfg = as_config_store_begin_edit();
    AsAppearancePreview p;
    as_settings_preview_capture(cfg, AS_PREVIEW_DOCK | AS_PREVIEW_MENU | AS_PREVIEW_SIZE, &p);
    p.menu_bar.material = p.dock.material = AS_MAT_SOLID;
    p.menu_bar.opacity = p.dock.opacity = 94;
    p.menu_height = 39;
    p.dock_size = 52;
    COPYDATASTRUCT data = {AS_APPEARANCE_COPYDATA, sizeof(p), &p};
    AsSurfaceResolved res;
    if (!SendMessageW(host->menu_hwnd, WM_COPYDATA, (WPARAM)sender, (LPARAM)&data)) rc = 191;
    as_dock_view_get_surface(&res, NULL);
    if (!rc && (res.effective != AS_MAT_SOLID || host->effective_dock_size(cfg) != 52 ||
            host->effective_menu_height(cfg) != 39 || cfg->dock.icon_size == 52)) rc = 192;
    SendMessageW(host->menu_hwnd, WM_TIMER, host->timer_appearance_preview, 0);
    if (!rc && (host->has_preview(AS_PREVIEW_DOCK) || host->effective_dock_size(cfg) != cfg->dock.icon_size ||
            host->effective_menu_height(cfg) != cfg->menu_bar.height)) rc = 193;
    DestroyWindow(sender);
    UnregisterClassW(AS_SETTINGS_PANEL_CLASS, instance);
    if (rc) return rc;

    AsSurfaceStyle saved = cfg->appearance.menu_bar;
    BOOL original_floating = cfg->menu_bar.floating;
    cfg->menu_bar.floating = TRUE;
    cfg->appearance.menu_bar.material = AS_MAT_ACRYLIC;
    cfg->appearance.menu_bar.corner_radius = 12;
    cfg->appearance.menu_bar.shadow = 35;
    int normal_windows = as_render_get_stats().live_windows;
    host->position_bars();
    ShowWindow(host->menu_hwnd, SW_SHOWNOACTIVATE);
    as_menubar_commit_updates();
    RECT actual, backdrop;
    int state = 0;
    as_menubar_get_surface(&res, &state);
    if (res.shadow_alpha > 0.001f && as_render_get_stats().live_windows != normal_windows + 1) rc = 201;
    if (!GetWindowRect(host->menu_hwnd, &actual) || actual.left != host->menu_surface_rect->left ||
        actual.top != host->menu_surface_rect->top ||
        actual.bottom - actual.top != host->menu_px(cfg->menu_bar.height)) rc = 194;
    if (!rc && res.accent_state && (!state || !as_menubar_backdrop_rect(&backdrop) ||
            !EqualRect(&actual, &backdrop))) rc = 195;
    if (!rc) {
        HWND app = CreateWindowExW(WS_EX_NOACTIVATE, L"STATIC", L"Menu Bar overlap fixture", WS_POPUP,
            actual.left, actual.top, 320, 180, NULL, NULL, instance, NULL);
        if (!app) return 204;
        as_menubar_yield_to(app);
        as_menubar_layout(actual, *host->menu_dpi, *host->dark, TRUE);
        if (!IsWindowVisible(host->menu_hwnd) || GetWindow(host->menu_hwnd, GW_HWNDPREV) != app ||
            (GetWindowLongPtrW(host->menu_hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST)) rc = 204;
        if (!rc && res.accent_state) {
            HWND layer = GetWindow(host->menu_hwnd, GW_HWNDNEXT);
            wchar_t cls[64] = {0};
            if (!layer || !GetClassNameW(layer, cls, ARRAYSIZE(cls)) || wcscmp(cls, L"AquaShell.RoundedBackdrop") ||
                (GetWindowLongPtrW(layer, GWL_EXSTYLE) & WS_EX_TOPMOST)) rc = 204;
        }
        as_menubar_yield_to(NULL);
        if (!rc && !(GetWindowLongPtrW(host->menu_hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST)) rc = 205;
        DestroyWindow(app);
        if (!rc) as_log_info("SelfTest Menu Bar overlap: preserve bounds and visibility, yield and restore stacked layers");
    }
    host->apply_menu_fullscreen(TRUE);
    if (!rc && (as_menubar_backdrop_rect(NULL) || IsWindowVisible(host->menu_hwnd))) rc = 196;
    host->apply_menu_fullscreen(FALSE);
    ShowWindow(host->menu_hwnd, SW_SHOWNOACTIVATE);
    as_menubar_commit_updates();
    if (!rc && res.accent_state && (!as_menubar_backdrop_rect(&backdrop) || !EqualRect(&actual, &backdrop))) rc = 197;

    if (!rc && res.accent_state) {
        as_menubar_hide_backdrop();
        host->restore_surface_positions_after_explorer();
        if (!as_menubar_backdrop_rect(&backdrop) || !EqualRect(&actual, &backdrop)) rc = 199;
    }
    if (!rc && res.accent_state) {
        const UINT dpi[] = {96, 144};
        for (size_t i = 0; i < ARRAYSIZE(dpi); i++) {
            RECT changed = actual;
            changed.left += as_dpi_scale(8, dpi[i]);
            changed.bottom = actual.top + as_dpi_scale(28, dpi[i]);
            as_menubar_layout(changed, dpi[i], *host->dark, TRUE);
            if (!as_menubar_backdrop_rect(&backdrop) || !EqualRect(&changed, &backdrop)) { rc = 200; break; }
        }
    }

    cfg->menu_bar.floating = original_floating;
    cfg->appearance.menu_bar = saved;
    host->position_bars();
    if (!original_floating && !rc && as_menubar_backdrop_rect(NULL)) rc = 198;
    if (!rc) as_log_info("SelfTest A6: preview apply/timeout, floating backdrop bounds, fullscreen hide/restore, mixed DPI and Explorer recovery");
    return rc;
}

/* Milestone 9 SelfTest: Per-bar fullscreen, mixed DPI, unplug fallback, virtual desktop safety & compositor clock pacing */
static int run_m9_multiscreen_fs_vdesk_selftest(const AsShellSelftestHost *host)
{
    HMONITOR primary = host->primary_shell_monitor();
    AsMonitorDesc pdesc = {0};
    if (!as_monitor_get_desc(primary, &pdesc) || !pdesc.valid || pdesc.dpi < 72) return 110;

    /* 1. Independent mixed DPI: MenuBar @ 100% (96 DPI -> 28px) while Dock @ 150% (144 DPI) */
    RECT m96 = { pdesc.bounds.left, pdesc.bounds.top, pdesc.bounds.right, pdesc.bounds.top + as_dpi_scale(28, 96) };
    as_menubar_layout(m96, 96, *host->dark, TRUE);
    as_dock_view_layout(host->dock_hwnd, &pdesc.work, 144, *host->dark, FALSE);
    RECT got_m96 = {0};
    if (!GetWindowRect(host->menu_hwnd, &got_m96) || (got_m96.bottom - got_m96.top) != 28) return 111;

    /* Swap: MenuBar @ 150% (144 DPI -> 42px) while Dock @ 100% (96 DPI) */
    RECT m144 = { pdesc.bounds.left, pdesc.bounds.top, pdesc.bounds.right, pdesc.bounds.top + as_dpi_scale(28, 144) };
    as_menubar_layout(m144, 144, *host->dark, TRUE);
    as_dock_view_layout(host->dock_hwnd, &pdesc.work, 96, *host->dark, FALSE);
    RECT got_m144 = {0};
    if (!GetWindowRect(host->menu_hwnd, &got_m144) || (got_m144.bottom - got_m144.top) != 42) return 112;

    /* Restore real monitor layout */
    host->position_bars();

    /* 2. Per-bar independent fullscreen suppression (F-AC2 & multi-monitor) */
    host->apply_menu_fullscreen(TRUE);
    if ((GetWindowLongPtrW(host->menu_hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0 || IsWindowVisible(host->menu_hwnd)) return 113;
    if ((GetWindowLongPtrW(host->dock_hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST) == 0) return 114;

    host->apply_dock_fullscreen(TRUE);
    if ((GetWindowLongPtrW(host->dock_hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0 || IsWindowVisible(host->dock_hwnd)) return 115;

    host->apply_menu_fullscreen(FALSE);
    host->apply_dock_fullscreen(FALSE);
    if ((GetWindowLongPtrW(host->menu_hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST) == 0 ||
        (GetWindowLongPtrW(host->dock_hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST) == 0) {
        return 116;
    }

    /* 3. Hot-unplug fallback & clamp check (F-AC3) */
    AsMonitorDesc two[2];
    memset(two, 0, sizeof(two));
    two[0].bounds = (RECT){ 0, 0, 2560, 1440 };
    two[0].work = (RECT){ 0, 0, 2560, 1400 };
    two[0].dpi = 144;
    two[0].is_primary = TRUE;
    two[0].valid = TRUE;
    two[1].bounds = (RECT){ 2560, 0, 4480, 1080 };
    two[1].work = (RECT){ 2560, 0, 4480, 1040 };
    two[1].dpi = 96;
    two[1].is_primary = FALSE;
    two[1].valid = TRUE;
    if (as_monitor_pick_index(two, 2, AS_MONITOR_CURSOR, (POINT){ 3000, 500 }, 0) != 1) return 117;
    two[1].valid = FALSE; /* Unplugged! */
    if (as_monitor_pick_index(two, 2, AS_MONITOR_CURSOR, (POINT){ 3000, 500 }, 1) != 0) return 118;

    /* 4. Virtual desktop COM safety & read-only probe */
    GUID g = {0};
    if (as_vdesk_is_window_on_other_desktop(NULL, &g)) return 119;
    int vd_cnt = 0;
    BOOL vd_api = as_vdesk_probe_internal_api(&vd_cnt);
    as_log_info("SelfTest M9 VirtualDesktop probe: internalApi=%d desktopCount=%d", vd_api ? 1 : 0, vd_cnt);

    /* 5. Compositor clock pacing check (R-AC2: 60/120/165 Hz vsync cadence) */
    double intervals[24];
    double prev = as_render_qpc_seconds();
    for (int i = 0; i < 24; i++) {
        as_render_wait_frame(32);
        double now = as_render_qpc_seconds();
        intervals[i] = (now - prev) * 1000.0;
        prev = now;
    }
    for (int i = 0; i < 24; i++) {
        for (int j = i + 1; j < 24; j++) {
            if (intervals[j] < intervals[i]) {
                double tmp = intervals[i];
                intervals[i] = intervals[j];
                intervals[j] = tmp;
            }
        }
    }
    double median_ms = (intervals[11] + intervals[12]) * 0.5;
    AsRenderStats rs = as_render_get_stats();
    as_log_info("SelfTest M9 CompositorClock: dcompClock=%d hwGpu=%d medianFrameMs=%.2f (%.1f Hz)",
        rs.using_dcomp_clock ? 1 : 0, rs.using_hardware_gpu ? 1 : 0,
        median_ms, median_ms > 0.1 ? (1000.0 / median_ms) : 0.0);
    if (median_ms > 25.0) return 120;

    return 0;
}

int as_shell_run_selftest(HINSTANCE instance, const AsShellSelftestHost *host)
{
    if (!host || !IsWindow(host->menu_hwnd) || !IsWindow(host->dock_hwnd)) return 10;

    LONG_PTR menu_ex = GetWindowLongPtrW(host->menu_hwnd, GWL_EXSTYLE);
    LONG_PTR dock_ex = GetWindowLongPtrW(host->dock_hwnd, GWL_EXSTYLE);
    LONG_PTR required = WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST | WS_EX_NOREDIRECTIONBITMAP;
    if ((menu_ex & required) != required || (dock_ex & required) != required) {
        return 11;
    }

    HMONITOR primary = host->primary_shell_monitor();
    MONITORINFO mi = {0};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(primary, &mi)) return 12;

    RECT menu_rc = {0}, dock_rc = {0};
    if (!GetWindowRect(host->menu_hwnd, &menu_rc) || !GetWindowRect(host->dock_hwnd, &dock_rc)) return 13;

    if (menu_rc.top < mi.rcMonitor.top || menu_rc.bottom <= menu_rc.top) return 14;
    if (dock_rc.bottom > mi.rcMonitor.bottom || dock_rc.bottom <= dock_rc.top) return 15;

    if (!as_menubar_verify_contrast()) return 16;
    if (!as_dock_view_selftest(host->dock_hwnd, &mi.rcWork)) return 17;

    host->apply_fullscreen_state(TRUE);
    if ((GetWindowLongPtrW(host->menu_hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0 ||
        (GetWindowLongPtrW(host->dock_hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0 ||
        IsWindowVisible(host->menu_hwnd) || IsWindowVisible(host->dock_hwnd)) {
        return 18;
    }

    host->apply_fullscreen_state(FALSE);
    if ((GetWindowLongPtrW(host->menu_hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST) == 0 ||
        (GetWindowLongPtrW(host->dock_hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST) == 0) {
        return 19;
    }

    int m2_rc = run_m2_config_and_recovery_selftest();
    if (m2_rc != 0) return m2_rc;

    int m3_rc = run_m3_apps_and_cache_selftest(host);
    if (m3_rc != 0) return m3_rc;

    int m4_rc = run_m4_dock_selftest(instance, host);
    if (m4_rc == 0) m4_rc = run_a1_dock_drop_selftest(host);
    if (m4_rc == 0) m4_rc = run_a2_surface_selftest(instance, host);
    if (m4_rc == 0) m4_rc = run_a3_dock_surface_selftest(host);
    wchar_t startup_test_dir[AS_PATH_CAP];
    if (as_paths_has_data_override() && (!as_paths_local_dir(startup_test_dir, ARRAYSIZE(startup_test_dir), TRUE) ||
            !as_login_item_selftest(startup_test_dir) || !as_jump_list_selftest(startup_test_dir))) return 117;
    if (m4_rc != 0) return m4_rc;

    /* Milestone 5: Native Control Center, Calendar, Ethernet/Audio status & MenuBar order */
    if (!as_panel_control_center_selftest(instance, *host->menu_dpi, *host->dark)) return 80;
    if (!as_panel_calendar_selftest(instance, *host->menu_dpi, *host->dark)) return 81;
    if (as_status_volume_glyph_for(0.0f, TRUE) != 0xE74F ||
        as_status_volume_glyph_for(0.8f, FALSE) != 0xE995) {
        return 82;
    }
    if (!as_status_is_virtual_adapter_name(L"Hyper-V Virtual Ethernet Adapter") ||
        as_status_is_virtual_adapter_name(L"Realtek PCIe GbE Family Controller")) {
        return 83;
    }

    /* Milestone 6: Native Launchpad (grid layout, paging, pinyin search, zero leaks) */
    {
        int lp_cols = 0, lp_rows = 0;
        as_launchpad_compute_grid(2560, 1200, 144, 7, 5, &lp_cols, &lp_rows);
        if (lp_cols != 7 || lp_rows != 5) return 85;
        if (as_launchpad_page_count(71, 7, 5) != 3) return 86;
        if (!as_panel_launchpad_selftest(instance, *host->dock_dpi, *host->dark)) return 87;
    }

    /* Milestone 7: Native Spotlight (hotkey parser, calculator, file index filter, TSF/DComp zero-leak) */
    {
        UINT mods = 0, vk = 0;
        if (!as_hotkey_parse("Alt+Space", &mods, &vk) || mods != MOD_ALT || vk != VK_SPACE) return 90;
        if (as_hotkey_parse("Space", &mods, &vk)) return 91;

        double cv = 0.0;
        if (!as_calc_try_evaluate(L"12*8+3", &cv) || cv != 99.0) return 92;
        if (as_calc_try_evaluate(L"2026", &cv)) return 93;

        if (!as_file_index_is_excluded_dir(L"node_modules") ||
            !as_file_index_is_excluded_dir(L".git") ||
            as_file_index_is_excluded_dir(L"Documents")) {
            return 94;
        }
        if (!as_panel_spotlight_selftest(instance, *host->menu_dpi, *host->dark)) return 95;
    }

    /* Milestone 8: native Settings (6 pages, about notice, page routing, runtime status codec) */
    {
        if (as_settings_parse_page("about") != AS_SETTINGS_PAGE_ABOUT ||
            as_settings_parse_page("spotlight") != AS_SETTINGS_PAGE_SEARCH ||
            as_settings_parse_page(NULL) != AS_SETTINGS_PAGE_GENERAL) {
            return 100;
        }
        if (!wcsstr(as_settings_about_notice_text(), L"Apple Inc.")) return 101;
        if (!as_panel_settings_selftest(instance, *host->menu_dpi, *host->dark)) return 102;
        if (!as_panel_settings_selftest(instance, 144, !*host->dark)) return 103;
    }

    /* Milestone 9: Fullscreen, mixed DPI, hot-unplug fallback, virtual desktop & compositor clock */
    if (!as_notes_panel_selftest(instance, *host->dark)) return 104;
    BOOL preview_ok = as_quick_look_panel_selftest(host->menu_hwnd);
    as_log_info("Quick Look panel self-test: %s", preview_ok ? "pass" : "fail");
    if (!preview_ok) return 121;
    int m9_rc = run_m9_multiscreen_fs_vdesk_selftest(host);
    if (m9_rc != 0) return m9_rc;

    int appearance_rc = run_a6_appearance_regression(instance, host);
    if (appearance_rc) return appearance_rc;

    int stress_rc = run_dcomp_leak_stress_1000(instance);
    if (stress_rc != 0) return stress_rc;

    return 0;
}
