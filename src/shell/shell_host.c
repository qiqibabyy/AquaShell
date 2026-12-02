#include "shell_host.h"
#include "appbar.h"
#include "fullscreen.h"
#include "hotkeys.h"
#include "monitors.h"
#include "virtual_desktop.h"
#include "../core/paths.h"
#include "../core/log.h"
#include "../core/config.h"
#include "../core/autostart.h"
#include "../core/recovery.h"
#include "../core/watchdog.h"
#include "../apps/app_catalog.h"
#include "../apps/icon_cache.h"
#include "../apps/window_scan.h"
#include "../apps/dock_actions.h"
#include "../apps/pin_resolve.h"
#include "../apps/jumplist.h"
#include "../apps/login_items.h"
#include "../panels/panel_launcher.h"
#include "../panels/control_center.h"
#include "../panels/calendar_panel.h"
#include "../panels/launchpad_panel.h"
#include "../panels/spotlight_panel.h"
#include "../panels/notes_panel.h"
#include "../panels/notes_quick.h"
#include "../panels/settings_panel.h"
#include "../search/calculator.h"
#include "../search/file_index.h"
#include "../status/menu_status.h"
#include "../status/system_controls.h"
#include "../status/input_method.h"
#include "../render/render.h"
#include "../ui/dock_view.h"
#include "../ui/dock_drop.h"
#include "../ui/popup_menu.h"
#include "../ui/confirm_dialog.h"
#include "../ui/menubar_view.h"
#include "../ui/surface_env.h"
#include "../ui/tray_overflow.h"
#include "tray_host.h"
#include "taskband_relay.h"
#include "../apps/attention.h"
#include <windowsx.h>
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

static const wchar_t k_menu_class[] = L"AquaShell.MenuBar";
static const wchar_t k_dock_class[] = L"AquaShell.Dock";
static const wchar_t k_stress_class[] = L"AquaShell.StressTest";
static const wchar_t k_appbar_msg[] = L"AquaShell.AppBarCallback";

enum {
    k_timer_ui_tick = 1,
    k_timer_menu_fs_exit = 3,
    k_timer_config_debounce = 4,
    k_timer_config_reload = 5,
    k_timer_window_debounce = 6,
    k_timer_dock_autohide = 7,
    k_timer_monitor_follow = 8,
    k_timer_catalog_debounce = 9,
    k_timer_file_index_boot = 10,
    k_timer_hotkey_warn = 11,
    k_timer_repair_reapply = 12,
    k_timer_dock_fs_exit = 13,
    k_timer_catalog_boot = 14,
    k_timer_net_boot = 15,
    k_timer_boot_trim = 16,
    k_timer_taskbar_suppress = 17,
    k_timer_tray_drag_poll = 18,
    k_timer_attention = 19,
    k_timer_pin_notice = 20,
    k_timer_pin_preview = 21,
    k_timer_jump_notice = 22,
    k_timer_drop_open_with = 23,
    k_timer_appearance_preview = 24,
    k_timer_performance_begin = 25,
    k_timer_performance_end = 26,
    k_timer_input_poll = 27,
    k_timer_notes_restore = 28,
    k_input_poll_ms = 300,
    k_attention_tick_ms = 250,
    k_drop_open_with_delay_ms = 300,
    k_drop_leave_hide_ms = 600,
    k_fullscreen_exit_delay_ms = 300,
    k_config_debounce_ms = 750,
    k_config_reload_settle_ms = 150,
    k_window_debounce_ms = 80,
    k_dock_autohide_delay_ms = 300,
    k_monitor_follow_ms = 200,
    k_catalog_debounce_ms = 1200,
    k_msg_foreground_changed = WM_APP + 1,
    k_msg_bars_changed = WM_APP + 2,
    k_msg_fullscreen_check = WM_APP + 3,
    k_msg_windows_dirty = WM_APP + 4,
    k_msg_launch_result = WM_APP + 5,
    k_msg_trash_emptied = WM_APP + 6,
    /* WM_APP + 7 is AS_MSG_SHELL_AUDIO_SYNC */
    k_msg_catalog_ready = WM_APP + 8,
    k_msg_file_index_done = WM_APP + 9,
    /* WM_APP + 10 is AS_MSG_SHELL_EXEC_CMD; WM_APP + 13..17 are Settings -> Core (settings_panel.h) */
    k_msg_repair_done = WM_APP + 18,
    k_msg_tray_changed = WM_APP + 19,
    k_msg_attention_changed = WM_APP + 20,
    k_msg_jump_ready = WM_APP + 21,
    k_msg_jump_result = WM_APP + 22,
    k_msg_surface_luma = WM_APP + 23,
    k_msg_quick_state = WM_APP + 24,
    k_msg_open_note = WM_APP + 26
    /* WM_APP + 25 is AS_MSG_SHELL_SETTINGS_MENU (control_center.h) */
};

#ifndef WM_DWMCOLORIZATIONCOLORCHANGED
#define WM_DWMCOLORIZATIONCOLORCHANGED 0x0320
#endif

static const GUID k_guid_power_saving_status =
    { 0xE00958C0, 0xC213, 0x4ACE, { 0xAC, 0x77, 0xFE, 0xCC, 0xED, 0x2E, 0xEE, 0xA5 } };
static HPOWERNOTIFY g_power_saving_notify;
static RECT g_menu_surface_rect;
static RECT g_dock_surface_rect;

enum {
    k_cmd_win_base = 100,
    k_cmd_open_or_show = 200,
    k_cmd_unpin = 201,
    k_cmd_pin = 202,
    k_cmd_reveal = 203,
    k_cmd_quit_app = 204,
    k_cmd_trash_open = 205,
    k_cmd_trash_empty = 206,
    k_cmd_dock_settings = 207,
    k_cmd_quit_shell = 208,
    k_cmd_sys_settings = 209,
    k_cmd_launchpad = 210,
    k_cmd_about = 211,
    k_cmd_spotlight = 212,
    k_cmd_sleep = 213,
    k_cmd_restart = 214,
    k_cmd_shutdown = 215,
    k_cmd_lock = 216,
    k_cmd_shell_settings = 217,
    k_cmd_app_hide = 220,
    k_cmd_app_minimize = 221,
    k_cmd_app_close_win = 222,
    k_cmd_app_quit_all = 223,
    k_cmd_show_desktop = 224,
    k_cmd_open_explorer = 225,
    k_cmd_tray_toggle_hide = 226,
    k_cmd_tray_settings = 227,
    k_cmd_login_item = 228,
    k_cmd_jump_unavailable = 229,
    k_cmd_copy_url = 230,
    k_cmd_input_native = 231,
    k_cmd_input_alpha = 232,
    k_cmd_power_efficiency = 233,
    k_cmd_power_balanced = 234,
    k_cmd_power_performance = 235,
    k_cmd_notes = 236,
    k_cmd_quick_note = 237,
    k_cmd_pin_notes = 238,
    k_cmd_settings_page_base = 240,
    k_cmd_input_layout_base = 300,
    k_cmd_jump_base = 400
};

typedef struct {
    wchar_t key[AS_PATH_CAP];
    int windows_before;
    ULONGLONG started_ms;
} LaunchBounceEntry;

typedef struct {
    int dock_index;
    wchar_t key[AS_PATH_CAP];
    wchar_t pin_id[260];
    wchar_t reveal_path[AS_PATH_CAP];
    wchar_t url[AS_PATH_CAP];
    HWND windows[AS_MAX_ITEM_WINDOWS];
    int window_count;
    POINT anchor;
    AsLoginItem login;
    AsLoginState login_state;
} MenuContextSnapshot;

static HINSTANCE g_instance;
static HWND g_menu;
static HWND g_dock;
static HWINEVENTHOOK g_location_hook;
static UINT g_shellhook_msg;
static BOOL g_shellhook_registered;
static BOOL g_attention_posted;
static BOOL g_attention_timer_on;
static UINT g_attention_seen_gen;
static void configure_attention(void);
static BOOL g_window_debounce_armed;
static HANDLE g_config_watch_handle = INVALID_HANDLE_VALUE;
static UINT g_bar_notification;
static UINT g_taskbar_created;
static BOOL g_reserve_bars;
static BOOL g_menu_fullscreen;
static BOOL g_dock_fullscreen;
static BOOL g_abn_menu_fs_hint;
static BOOL g_abn_dock_fs_hint;
static BOOL g_menu_fs_exit_armed;
static BOOL g_dock_fs_exit_armed;
static BOOL g_fullscreen_check_queued;
static BOOL g_self_test_mode;
static UINT g_menu_dpi = USER_DEFAULT_SCREEN_DPI;
static UINT g_dock_dpi = USER_DEFAULT_SCREEN_DPI;
static BOOL g_dark;
static BOOL g_last_show_all_shortcuts;
static unsigned g_scan_ticks;
static const AsDockItem *g_items;
static int g_item_count;

static AsDockClickState g_click_state;
static LaunchBounceEntry g_bounces[16];
static int g_bounce_count;
static MenuContextSnapshot g_menu_ctx;
static AsMenuEntry g_dock_menu_base[AS_MAX_POPUP_MENU_ITEMS];
static int g_dock_menu_count;
static UINT_PTR g_jump_token;
static AsJumpList *g_dock_jumps;
static AsFrontAppInfo g_front_menu_ctx;
static HMONITOR g_menubar_monitor;
static HMONITOR g_dock_monitor;
static BOOL g_popup_open;
static volatile LONG g_catalog_scan_busy;
static volatile LONG g_file_index_busy;
static char g_active_spotlight_hotkey[32];
static char g_active_launchpad_hotkey[32];
static char g_active_notes_hotkey[32];
static char g_last_spotlight_hotkey_cfg[32];
static char g_last_launchpad_hotkey_cfg[32];
static char g_last_notes_hotkey_cfg[32];
static BOOL g_hotkey_warned;
static BOOL g_last_file_search_enabled;
static int g_last_file_search_depth;
static int g_last_file_max_entries;
static volatile LONG g_file_index_count = -1;
static volatile LONG g_file_index_truncated;
static BOOL g_file_index_rerun;
static BOOL g_hotkeys_suspended;

/* Menu-bar tray drag & Alt+right-click menu state */
static AsTrayDragState g_tray_drag;
static AsTrayDragGeom g_tray_drag_base_geom;
static wchar_t g_tray_alt_rdown_key[160];
static BOOL g_tray_alt_rdown_hidden;
static wchar_t g_tray_menu_key[160];
static char g_note_to_open[40];

static const GUID k_shell_folder_programs = {
    0xA77F5D77u, 0x2E2Bu, 0x44C3u, { 0xA6u, 0xA2u, 0xABu, 0xA6u, 0x01u, 0x05u, 0x4Au, 0x51u }
};
static const GUID k_shell_folder_common_programs = {
    0x0139D44Eu, 0x6AFEu, 0x49F2u, { 0x86u, 0x90u, 0x3Du, 0xAFu, 0xCAu, 0xE6u, 0xFFu, 0xB8u }
};

typedef struct {
    HWND notify_hwnd;
    BOOL show_all;
} ShellCatalogJob;

static DWORD WINAPI shell_catalog_scan_thread(LPVOID param)
{
    ShellCatalogJob *job = (ShellCatalogJob *)param;
    HRESULT hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    AsAppEntry *entries = NULL;
    int count = 0;
    as_catalog_scan_snapshot(job->show_all, &entries, &count);
    if (SUCCEEDED(hr)) CoUninitialize();

    if (job->notify_hwnd && IsWindow(job->notify_hwnd)) {
        if (!PostMessageW(job->notify_hwnd, k_msg_catalog_ready, (WPARAM)count, (LPARAM)entries)) {
            free(entries);
        }
    } else {
        free(entries);
    }
    InterlockedExchange(&g_catalog_scan_busy, 0);
    free(job);
    return 0;
}

static void schedule_catalog_refresh_async(void)
{
    if (!g_menu || g_self_test_mode) return;
    if (InterlockedCompareExchange(&g_catalog_scan_busy, 1, 0) != 0) return;

    ShellCatalogJob *job = (ShellCatalogJob *)calloc(1, sizeof(ShellCatalogJob));
    if (!job) {
        InterlockedExchange(&g_catalog_scan_busy, 0);
        return;
    }
    job->notify_hwnd = g_menu;
    job->show_all = as_config_store_get()->launchpad.show_all_shortcuts;
    HANDLE th = CreateThread(NULL, 0, shell_catalog_scan_thread, job, 0, NULL);
    if (th) {
        CloseHandle(th);
    } else {
        free(job);
        InterlockedExchange(&g_catalog_scan_busy, 0);
    }
}

static void save_catalog_cache_current(BOOL show_all)
{
    wchar_t cache_path[AS_PATH_CAP];
    if (as_paths_app_catalog_cache(cache_path, ARRAYSIZE(cache_path), TRUE)) {
        as_catalog_save_cache(cache_path, as_catalog_entries(), as_catalog_count(), show_all);
    }
}

static DWORD WINAPI shell_file_index_thread(LPVOID param)
{
    AsSpotlightConfig *cfg_copy = (AsSpotlightConfig *)param;
    HRESULT hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    wchar_t cache_path[AS_PATH_CAP];
    int count = 0;
    BOOL truncated = FALSE;
    if (cfg_copy && as_paths_file_index_cache(cache_path, ARRAYSIZE(cache_path), TRUE)) {
        as_file_index_build_and_save_cache(cfg_copy, cache_path, &count, &truncated);
    }
    if (SUCCEEDED(hr)) CoUninitialize();
    free(cfg_copy);
    InterlockedExchange(&g_file_index_count, (LONG)count);
    InterlockedExchange(&g_file_index_truncated, truncated ? 1 : 0);
    InterlockedExchange(&g_file_index_busy, 0);
    if (g_menu) PostMessageW(g_menu, k_msg_file_index_done, 0, 0);
    return 0;
}

static void schedule_file_index_refresh_async(void)
{
    if (g_self_test_mode) return;
    if (InterlockedCompareExchange(&g_file_index_busy, 1, 0) != 0) {
        g_file_index_rerun = TRUE;
        return;
    }

    AsSpotlightConfig *copy = (AsSpotlightConfig *)calloc(1, sizeof(AsSpotlightConfig));
    if (!copy) {
        InterlockedExchange(&g_file_index_busy, 0);
        return;
    }
    *copy = as_config_store_get()->spotlight;
    HANDLE th = CreateThread(NULL, 0, shell_file_index_thread, copy, 0, NULL);
    if (th) {
        CloseHandle(th);
    } else {
        free(copy);
        InterlockedExchange(&g_file_index_busy, 0);
    }
}

static void open_native_launchpad(void)
{
    POINT cursor = {0, 0};
    GetCursorPos(&cursor);
    HWND prev_fg = GetForegroundWindow();
    as_panel_toggle_launchpad(cursor, prev_fg);
}

static void open_native_spotlight(void)
{
    POINT cursor = {0, 0};
    GetCursorPos(&cursor);
    HWND prev_fg = GetForegroundWindow();
    as_panel_toggle_spotlight(cursor, prev_fg);
}

static void open_native_quick_note(void)
{
    as_panel_close_spotlight(FALSE);
    as_panel_close_launchpad(FALSE);
    if (!as_notes_quick_open(g_instance, g_dark))
        as_log_warn("Could not open the quick note window");
}

static void on_confirm_open_search_settings(void *ctx)
{
    (void)ctx;
    as_panel_open_settings(g_menu, "search");
}

/* Publishes live Core state (active hotkeys, catalog/index counts, corrupt backup) for the Settings process */
static void write_runtime_status(void)
{
    if (g_self_test_mode) return;
    AsRuntimeStatus st;
    memset(&st, 0, sizeof(st));
    strncpy(st.active_spotlight_hotkey, g_active_spotlight_hotkey, sizeof(st.active_spotlight_hotkey) - 1);
    strncpy(st.active_launchpad_hotkey, g_active_launchpad_hotkey, sizeof(st.active_launchpad_hotkey) - 1);
    strncpy(st.active_notes_hotkey, g_active_notes_hotkey, sizeof(st.active_notes_hotkey) - 1);
    as_taskbar_third_party_detected(st.taskbar_problem, ARRAYSIZE(st.taskbar_problem));
    const wchar_t *bak = as_config_store_corrupt_backup();
    if (bak && bak[0]) lstrcpynW(st.corrupt_backup, bak, ARRAYSIZE(st.corrupt_backup));
    st.catalog_count = as_catalog_count();
    st.file_index_count = (int)g_file_index_count;
    st.file_index_truncated = g_file_index_truncated != 0;
    as_tray_host_format_running_keys(st.running_tray_keys, ARRAYSIZE(st.running_tray_keys));
    as_settings_write_runtime_status(NULL, &st);
}

static void show_hotkey_conflict_notice(void)
{
    if (g_self_test_mode || !g_menu) return;
    const AsConfig *cfg = as_config_store_get();
    if (_stricmp(g_active_spotlight_hotkey, cfg->spotlight.hotkey) == 0) return;

    wchar_t pref_w[64] = {0}, act_w[64] = {0}, msg[320] = {0};
    MultiByteToWideChar(CP_UTF8, 0, cfg->spotlight.hotkey, -1, pref_w, ARRAYSIZE(pref_w));
    MultiByteToWideChar(CP_UTF8, 0, g_active_spotlight_hotkey, -1, act_w, ARRAYSIZE(act_w));

    if (!act_w[0]) {
        swprintf(msg, ARRAYSIZE(msg),
            L"%ls \x4EE5\x53CA\x5907\x7528\x7EC4\x5408\x952E\x90FD\x88AB\x5176\x4ED6\x7A0B\x5E8F\x5360\x7528\xFF0C\x641C\x7D22\x6682\x65F6\x6CA1\x6709\x5FEB\x6377\x952E\x3002\x53EF\x4EE5\x5728\x8BBE\x7F6E\x4E2D\x4FEE\x6539\x3002",
            pref_w);
    } else {
        swprintf(msg, ARRAYSIZE(msg),
            L"%ls \x5DF2\x88AB\x5176\x4ED6\x7A0B\x5E8F\xFF08\x4F8B\x5982\x8F93\x5165\x6CD5\x6216 PowerToys\xFF09\x5360\x7528\xFF0C\x6682\x65F6\x6539\x7528 %ls\x3002\x53EF\x4EE5\x5728\x8BBE\x7F6E\x4E2D\x4FEE\x6539\x3002",
            pref_w, act_w);
    }
    as_confirm_dialog_show(
        g_instance, g_menu,
        L"\x641C\x7D22\x5FEB\x6377\x952E",
        msg,
        L"\x6253\x5F00\x8BBE\x7F6E",
        FALSE, L"settings.png",
        g_menu_dpi, g_dark,
        on_confirm_open_search_settings, NULL);
}

static void register_shell_hotkeys(BOOL defer_warning)
{
    if (!g_menu || g_self_test_mode || g_hotkeys_suspended) return;
    const AsConfig *cfg = as_config_store_get();
    UnregisterHotKey(g_menu, AS_HOTKEY_ID_NOTES);
    as_hotkeys_register_spotlight(g_menu, cfg->spotlight.hotkey,
        g_active_spotlight_hotkey, sizeof(g_active_spotlight_hotkey));
    as_hotkeys_register_launchpad(g_menu, cfg->launchpad.hotkey,
        g_active_launchpad_hotkey, sizeof(g_active_launchpad_hotkey));
    as_hotkeys_register_notes(g_menu, cfg->notes.hotkey, g_active_notes_hotkey, sizeof(g_active_notes_hotkey));

    strncpy(g_last_spotlight_hotkey_cfg, cfg->spotlight.hotkey, sizeof(g_last_spotlight_hotkey_cfg) - 1);
    g_last_spotlight_hotkey_cfg[sizeof(g_last_spotlight_hotkey_cfg) - 1] = 0;
    strncpy(g_last_launchpad_hotkey_cfg, cfg->launchpad.hotkey, sizeof(g_last_launchpad_hotkey_cfg) - 1);
    g_last_launchpad_hotkey_cfg[sizeof(g_last_launchpad_hotkey_cfg) - 1] = 0;
    strncpy(g_last_notes_hotkey_cfg, cfg->notes.hotkey, sizeof(g_last_notes_hotkey_cfg) - 1);
    g_last_notes_hotkey_cfg[sizeof(g_last_notes_hotkey_cfg) - 1] = 0;

    if (!g_hotkey_warned && _stricmp(g_active_spotlight_hotkey, cfg->spotlight.hotkey) != 0) {
        g_hotkey_warned = TRUE;
        if (defer_warning) {
            SetTimer(g_menu, k_timer_hotkey_warn, 450, NULL);
        } else {
            show_hotkey_conflict_notice();
        }
    }
    write_runtime_status();
}

static void sync_dock_windows_now(void);
static void position_bars(void);

static int menu_px(int logical)
{
    return as_dpi_scale(logical, g_menu_dpi);
}

static int dock_px(int logical)
{
    return as_dpi_scale(logical, g_dock_dpi);
}

static HMONITOR primary_shell_monitor(void)
{
    return as_monitor_primary();
}

static BOOL is_all_bars_fullscreen(void)
{
    return g_menu_fullscreen && g_dock_fullscreen;
}

static BOOL is_any_bar_fullscreen(void)
{
    return g_menu_fullscreen || g_dock_fullscreen;
}

static void shutdown_clean_guard(void)
{
    as_hotkeys_unregister_all(g_menu);
    as_tray_drag_pill_hide();
    as_tray_overflow_close();
    as_tray_host_stop();
    as_popup_menu_close();
    as_confirm_dialog_close();
    as_panel_close_all_native();
    as_notes_quick_shutdown();
    as_notes_panel_shutdown();
    as_status_shutdown();
    as_watchdog_signal_clean_exit();
    as_config_store_flush();
    g_reserve_bars = FALSE;
    as_appbar_remove_all();
    as_taskbar_release_on_exit();
}

static void arm_autohide_if_needed(void)
{
    if (!g_menu || g_self_test_mode || g_dock_fullscreen) return;
    if (as_dock_view_can_autohide() && !as_dock_view_is_hidden()) {
        SetTimer(g_menu, k_timer_dock_autohide, k_dock_autohide_delay_ms, NULL);
    }
}

static void cancel_autohide_timer(void)
{
    if (g_menu) KillTimer(g_menu, k_timer_dock_autohide);
}

static void record_recent_debounced(const AsDockItem *item)
{
    if (!item || g_self_test_mode) return;
    const wchar_t *key = item->cache_key ? item->cache_key : (item->target ? item->target : item->label);
    if (!key || !key[0]) return;

    as_config_store_record_recent(key);
    if (as_config_store_is_dirty() && g_menu) {
        /* Reset 750 ms timer on each launch so rapid clicks coalesce into a single disk write */
        SetTimer(g_menu, k_timer_config_debounce, k_config_debounce_ms, NULL);
    }
}

/* --- Launch bounce & failure shake tracking (PRD A4, A6) --- */

static void remove_bounce_index(int idx)
{
    if (idx < 0 || idx >= g_bounce_count) return;
    for (int i = idx; i < g_bounce_count - 1; i++) g_bounces[i] = g_bounces[i + 1];
    g_bounce_count--;
}

static void start_launch_bounce(const wchar_t *key, int windows_before)
{
    if (!key || !key[0]) return;
    cancel_autohide_timer();

    for (int i = 0; i < g_bounce_count; i++) {
        if (_wcsicmp(g_bounces[i].key, key) == 0) {
            g_bounces[i].windows_before = windows_before;
            g_bounces[i].started_ms = GetTickCount64();
            as_dock_view_start_bounce(key);
            return;
        }
    }
    if (g_bounce_count >= (int)ARRAYSIZE(g_bounces)) {
        remove_bounce_index(0);
    }
    LaunchBounceEntry *e = &g_bounces[g_bounce_count++];
    lstrcpynW(e->key, key, ARRAYSIZE(e->key));
    e->windows_before = windows_before;
    e->started_ms = GetTickCount64();
    as_dock_view_start_bounce(key);
}

static void fail_launch_bounce(const wchar_t *key)
{
    if (!key || !key[0]) return;
    for (int i = 0; i < g_bounce_count; i++) {
        if (_wcsicmp(g_bounces[i].key, key) == 0) {
            remove_bounce_index(i);
            break;
        }
    }
    as_dock_view_shake(key);
    as_log_warn("Dock launch failed; played shake feedback");
    arm_autohide_if_needed();
}

static void check_bounces_after_refresh(void)
{
    ULONGLONG now = GetTickCount64();
    int i = 0;
    while (i < g_bounce_count) {
        BOOL done = FALSE;
        if (now >= g_bounces[i].started_ms && (now - g_bounces[i].started_ms) >= 8000) {
            done = TRUE;
        } else {
            const AsDockItem *found = NULL;
            for (int k = 0; k < g_item_count; k++) {
                if (g_items[k].key && _wcsicmp(g_items[k].key, g_bounces[i].key) == 0) {
                    found = &g_items[k];
                    break;
                }
            }
            if (!found || found->window_count > g_bounces[i].windows_before) {
                done = TRUE;
            }
        }

        if (done) {
            wchar_t key[AS_PATH_CAP];
            lstrcpynW(key, g_bounces[i].key, ARRAYSIZE(key));
            remove_bounce_index(i);
            as_dock_view_stop_bounce(key);
            arm_autohide_if_needed();
        } else {
            i++;
        }
    }
}

static int find_dock_item_by_key(const wchar_t *key)
{
    if (!key || !key[0]) return -1;
    for (int i = 0; i < g_item_count; i++) {
        if (g_items[i].key && _wcsicmp(g_items[i].key, key) == 0) {
            return i;
        }
    }
    return -1;
}

/* --- Dock click / multi-window cycle / launch (PRD A4, A6) --- */

static void open_dock_item(HWND owner, int index)
{
    if (index < 0 || index >= g_item_count) return;
    const AsDockItem *item = &g_items[index];

    if (item->is_trash) {
        as_recycle_bin_open();
        return;
    }

    if (item->is_internal) {
        if (item->panel && wcscmp(item->panel, L"internal:launchpad") == 0) {
            open_native_launchpad();
            return;
        }
        if (item->panel && wcscmp(item->panel, AS_DOCK_NOTES_PANEL) == 0) {
            PostMessageW(g_menu, AS_MSG_SHELL_EXEC_CMD, k_cmd_notes, 0);
            return;
        }
        if (item->window_count > 0 && item->windows[0] && IsWindow(item->windows[0])) {
            as_window_activate(item->windows[0]);
            return;
        }
        as_panel_open(owner, item->panel);
        return;
    }

    if (item->is_file_zone) {
        const wchar_t *fkey = item->key ? item->key : L"";
        if (item->is_broken || !item->target || !item->target[0] ||
            !as_launcher_open_async(g_menu, k_msg_launch_result, fkey, item->target, item->args, item->working_dir)) {
            as_dock_view_shake(fkey);
        }
        return;
    }

    record_recent_debounced(item);
    const wchar_t *key = item->key ? item->key : (item->label ? item->label : L"");

    if (item->window_count == 0) {
        if (!item->target || !item->target[0]) {
            as_panel_open(owner, item->panel);
            return;
        }

        start_launch_bounce(key, 0);
        if (item->is_broken) {
            fail_launch_bounce(key);
            return;
        }

        wchar_t launch_target[AS_PATH_CAP] = {0};
        const wchar_t *args = item->args;
        const wchar_t *wdir = item->working_dir;

        if (item->pin_kind && _wcsicmp(item->pin_kind, L"uwp") == 0) {
            const wchar_t *aumid = (item->aumid && item->aumid[0]) ? item->aumid : item->target;
            if (_wcsnicmp(aumid, L"shell:", 6) == 0) {
                lstrcpynW(launch_target, aumid, ARRAYSIZE(launch_target));
            } else {
                swprintf(launch_target, ARRAYSIZE(launch_target), L"shell:AppsFolder\\%ls", aumid);
            }
            args = NULL;
            wdir = NULL;
        } else if (_wcsnicmp(item->target, L"shell:AppsFolder\\", 17) == 0) {
            lstrcpynW(launch_target, item->target, ARRAYSIZE(launch_target));
            args = NULL;
            wdir = NULL;
        } else {
            lstrcpynW(launch_target, item->target, ARRAYSIZE(launch_target));
        }

        if (!as_launcher_open_async(g_menu, k_msg_launch_result, key, launch_target, args, wdir)) {
            fail_launch_bounce(key);
        }
        return;
    }

    ULONGLONG now_ms = GetTickCount64();
    if (item->window_count == 1) {
        as_dock_click_select_window(&g_click_state, key, 1, now_ms);
        HWND hw = item->windows[0];
        if (as_window_is_foreground(hw) && !IsIconic(hw)) {
            if (as_config_store_get()->dock.click_minimizes_if_frontmost) {
                as_window_minimize(hw);
            }
            return;
        }
        as_window_activate(hw);
        return;
    }

    /* Multiple windows: first click activates most recent, click within 400ms cycles (PRD A4) */
    int pick = as_dock_click_select_window(&g_click_state, key, item->window_count, now_ms);
    if (pick >= 0 && pick < item->window_count) {
        as_window_activate(item->windows[pick]);
    }
}

/* --- Pin config mutation helpers (PRD A1, A8, A-AC2, A-AC6) --- */

static void commit_pin_change_and_refresh(void)
{
    as_config_store_commit_edit(TRUE);
    as_apps_invalidate_pin_cache();
    sync_dock_windows_now();
}

static void unpin_by_id(const wchar_t *pin_id)
{
    if (!pin_id || !pin_id[0]) return;
    AsConfig *cfg = as_config_store_begin_edit();
    if (!cfg) return;
    if (as_pins_remove_by_id(cfg, pin_id)) {
        commit_pin_change_and_refresh();
    }
}

static void reorder_pins_from_drag(const AsDockMouseResult *res)
{
    if (!res || res->reordered_count <= 1) return;
    const wchar_t *ptrs[AS_MAX_PINNED_APPS];
    for (int i = 0; i < res->reordered_count; i++) {
        ptrs[i] = res->reordered_ids[i];
    }
    AsConfig *cfg = as_config_store_begin_edit();
    if (!cfg) return;
    if (as_pins_reorder(cfg, ptrs, res->reordered_count)) {
        commit_pin_change_and_refresh();
    }
}

static void show_pin_limit_notice(void)
{
    if (g_dock_fullscreen) return;
    cancel_autohide_timer();
    as_dock_view_reveal();
    as_dock_view_set_pin_limit_notice(TRUE);
    SetTimer(g_dock, k_timer_pin_notice, 2200, NULL);
}

/* zone_idx counts pins of the pin's own zone; -1 appends to that zone */
static BOOL insert_dock_pin(AsConfig *cfg, const AsPinnedApp *pin, int zone_idx)
{
    if (as_apps_find_existing_pin(cfg, pin) >= 0) return FALSE;
    if (cfg->dock.pinned_count >= AS_MAX_PINNED_APPS) {
        show_pin_limit_notice();
        return FALSE;
    }
    BOOL files_zone = as_pin_is_files_zone(pin);
    if (zone_idx < 0) zone_idx = as_pins_zone_count(cfg, files_zone);
    return as_pins_insert(cfg, pin, as_pins_zone_insert_index(cfg, files_zone, zone_idx));
}

static int find_duplicate_pin(const AsConfig *cfg, const AsPinCandidate *c)
{
    int dup = as_pin_find_duplicate(cfg, c);
    return dup >= 0 ? dup : as_apps_find_existing_pin(cfg, &c->pin);
}

static BOOL has_notes_pin(const AsConfig *cfg)
{
    for (int i = 0; i < cfg->dock.pinned_count; i++) {
        if (as_config_is_notes_pin(&cfg->dock.pinned[i])) return TRUE;
    }
    return FALSE;
}

static void pin_notes_in_dock(void)
{
    AsConfig *cfg = as_config_store_begin_edit();
    if (!cfg || has_notes_pin(cfg)) return;
    AsPinnedApp pin;
    as_config_init_notes_pin(&pin);
    if (insert_dock_pin(cfg, &pin, -1)) commit_pin_change_and_refresh();
}

static void pin_running_item_by_key(const wchar_t *key, int insert_idx)
{
    int idx = find_dock_item_by_key(key);
    if (idx < 0 || idx >= g_item_count) return;
    AsPinnedApp pin;
    if (!as_apps_build_pin_from_dock_item(&g_items[idx], &pin)) return;

    AsConfig *cfg = as_config_store_begin_edit();
    if (!cfg) return;
    if (insert_dock_pin(cfg, &pin, insert_idx)) {
        commit_pin_change_and_refresh();
    }
}

static void preview_launchpad_pin_drop(POINT client_pt)
{
    if (g_dock_fullscreen) return;
    if (!as_dock_view_nchit(client_pt.x, client_pt.y)) {
        as_dock_view_set_pin_drop_hint(-1);
        arm_autohide_if_needed();
        return;
    }
    cancel_autohide_timer();
    as_dock_view_reveal();
    as_dock_view_set_pin_drop_hint(as_dock_view_pin_drop_index(client_pt, FALSE));
}

/* --- Pin anything by dragging onto the Dock (task book P / A1) --- */

static int g_drop_open_with = -1;
static BOOL g_drop_open_with_armed;

static void set_drop_open_with_target(int index)
{
    if (index == g_drop_open_with) return;
    g_drop_open_with = index;
    g_drop_open_with_armed = FALSE;
    as_dock_view_set_open_with_hint(-1);
    if (!g_dock) return;
    KillTimer(g_dock, k_timer_drop_open_with);
    if (index >= 0) SetTimer(g_dock, k_timer_drop_open_with, k_drop_open_with_delay_ms, NULL);
}

static void end_external_drag(void)
{
    set_drop_open_with_target(-1);
    as_dock_view_set_external_drag(FALSE);
    POINT cursor = {0, 0};
    BOOL over_dock = g_dock && GetCursorPos(&cursor) && ScreenToClient(g_dock, &cursor) &&
        as_dock_view_nchit(cursor.x, cursor.y);
    if (g_menu && !over_dock && !g_self_test_mode && !g_dock_fullscreen && as_dock_view_can_autohide() &&
        !as_dock_view_is_hidden()) {
        SetTimer(g_menu, k_timer_dock_autohide, k_drop_leave_hide_ms, NULL);
    }
}

static void on_dock_drag_over(POINT client_pt, const AsPinCandidate *items, int count,
    AsDockDropFeedback *out, void *ctx)
{
    (void)ctx;
    if (!items && client_pt.x == -1 && client_pt.y == -1) {
        end_external_drag();
        return;
    }
    if (!out) return;
    out->action = AS_DOCK_DROP_REJECT;
    out->app_name[0] = 0;
    if (g_dock_fullscreen || !items || count <= 0) return;

    cancel_autohide_timer();
    as_dock_view_set_external_drag(TRUE);
    if (!as_dock_view_external_drag_hit(client_pt)) {
        set_drop_open_with_target(-1);
        as_dock_view_set_drop_gap(FALSE, -1);
        as_dock_view_set_drop_notice(NULL);
        return;
    }
    as_dock_view_move(NULL, client_pt.x, client_pt.y);

    BOOL can_open_with = TRUE;
    for (int i = 0; i < count; i++) {
        if (!as_pin_candidate_can_open_with(&items[i])) can_open_with = FALSE;
    }
    int target = can_open_with ? as_dock_view_open_with_target(client_pt) : -1;
    set_drop_open_with_target(target);
    if (target >= 0 && g_drop_open_with_armed && target < g_item_count) {
        out->action = AS_DOCK_DROP_OPEN_WITH;
        lstrcpynW(out->app_name, g_items[target].label ? g_items[target].label : L"", ARRAYSIZE(out->app_name));
        as_dock_view_set_drop_gap(FALSE, -1);
        as_dock_view_set_drop_notice(NULL);
        return;
    }

    const AsConfig *cfg = as_config_store_get();
    int first_new = -1;
    for (int i = 0; i < count && first_new < 0; i++) {
        if (find_duplicate_pin(cfg, &items[i]) < 0) first_new = i;
    }
    if (first_new < 0) {
        out->action = AS_DOCK_DROP_DUPLICATE;
        as_dock_view_set_drop_gap(FALSE, -1);
        as_dock_view_set_drop_notice(NULL);
        return;
    }
    if (cfg->dock.pinned_count >= AS_MAX_PINNED_APPS) {
        out->action = AS_DOCK_DROP_FULL;
        as_dock_view_set_drop_gap(FALSE, -1);
        as_dock_view_set_drop_notice(L"Dock \u5DF2\u6EE1\uFF0848 \u4E2A\uFF09");
        return;
    }

    BOOL files_zone = as_pin_is_files_zone(&items[first_new].pin);
    BOOL outside = FALSE;
    int zone_idx = as_dock_view_zone_drop_index(client_pt, files_zone, &outside);
    as_dock_view_set_drop_gap(files_zone, zone_idx);
    as_dock_view_set_drop_notice(files_zone && outside ? L"\u6587\u6863\u4F1A\u653E\u5728\u53F3\u4FA7" : NULL);
    out->action = AS_DOCK_DROP_PIN;
}

static void open_drop_with_item(int index, const AsPinCandidate *items, int count)
{
    const AsDockItem *it = &g_items[index];
    const wchar_t *files[AS_PIN_MAX_DROP_ITEMS];
    int n = 0;
    for (int i = 0; i < count && n < AS_PIN_MAX_DROP_ITEMS; i++) {
        if (as_pin_candidate_can_open_with(&items[i])) files[n++] = items[i].pin.target;
    }
    const wchar_t *kind = it->pin_kind ? it->pin_kind : L"";
    BOOL packaged = !_wcsicmp(kind, L"uwp") || !_wcsicmp(kind, L"aumid") ||
        (it->target && !_wcsnicmp(it->target, L"shell:AppsFolder\\", 17));
    const wchar_t *aumid = (packaged && it->aumid && it->aumid[0]) ? it->aumid : NULL;
    const wchar_t *app = NULL;
    const wchar_t *app_args = NULL;
    if (!aumid) {
        if (!_wcsicmp(kind, L"exe") && it->target && it->target[0]) {
            app = it->target;
            app_args = it->args;
        } else if (it->exe_path && it->exe_path[0]) {
            app = it->exe_path;
        } else if (it->target && it->target[0] && _wcsnicmp(it->target, L"shell:", 6) != 0) {
            app = it->target;
            app_args = it->args;
        }
    }
    const wchar_t *key = it->key ? it->key : L"";
    if (n == 0 || (!app && !aumid)) {
        as_dock_view_shake(key);
        return;
    }
    if (it->window_count == 0) start_launch_bounce(key, 0);
    if (!as_launcher_open_with_async(g_menu, k_msg_launch_result, key, app, app_args, aumid, files, n)) {
        fail_launch_bounce(key);
    }
}

static void on_dock_files_dropped(const AsPinCandidate *items, int count, POINT client_pt, void *ctx)
{
    (void)ctx;
    if (!items || count <= 0 || g_dock_fullscreen) return;

    if (g_drop_open_with_armed && g_drop_open_with >= 0 && g_drop_open_with < g_item_count) {
        open_drop_with_item(g_drop_open_with, items, count);
        return;
    }

    AsConfig *cfg = as_config_store_begin_edit();
    if (!cfg) return;
    int apps_idx = as_dock_view_zone_drop_index(client_pt, FALSE, NULL);
    int files_idx = as_dock_view_zone_drop_index(client_pt, TRUE, NULL);
    wchar_t bounce_keys[AS_PIN_MAX_DROP_ITEMS][AS_PATH_CAP];
    int bounce_count = 0;
    BOOL any_added = FALSE;
    BOOL full = FALSE;
    for (int i = 0; i < count; i++) {
        int dup = find_duplicate_pin(cfg, &items[i]);
        if (dup >= 0) {
            if (bounce_count < AS_PIN_MAX_DROP_ITEMS) {
                swprintf(bounce_keys[bounce_count++], AS_PATH_CAP, L"pin:%ls", cfg->dock.pinned[dup].id);
            }
            continue;
        }
        if (cfg->dock.pinned_count >= AS_MAX_PINNED_APPS) {
            full = TRUE;
            break;
        }
        BOOL files_zone = as_pin_is_files_zone(&items[i].pin);
        int *zone_idx = files_zone ? &files_idx : &apps_idx;
        int at_zone = *zone_idx >= 0 ? *zone_idx : as_pins_zone_count(cfg, files_zone);
        if (as_pins_insert(cfg, &items[i].pin, as_pins_zone_insert_index(cfg, files_zone, at_zone))) {
            any_added = TRUE;
            if (*zone_idx >= 0) (*zone_idx)++;
        }
    }
    if (any_added) commit_pin_change_and_refresh();
    for (int b = 0; b < bounce_count; b++) as_dock_view_bounce_once(bounce_keys[b]);
    if (full) show_pin_limit_notice();
}

static BOOL build_launchpad_pin(const AsLaunchpadItem *item, AsPinnedApp *pin)
{
    if (!item->target[0] || !wmemchr(item->target, 0, ARRAYSIZE(item->target)) ||
        !wmemchr(item->name, 0, ARRAYSIZE(item->name)) ||
        !wmemchr(item->args, 0, ARRAYSIZE(item->args)) ||
        !wmemchr(item->working_dir, 0, ARRAYSIZE(item->working_dir)) ||
        !wmemchr(item->icon_source, 0, ARRAYSIZE(item->icon_source)) ||
        !wmemchr(item->desktop_shortcut, 0, ARRAYSIZE(item->desktop_shortcut))) return FALSE;

    if (item->desktop_shortcut[0]) {
        if (!as_apps_build_pin_from_file(item->desktop_shortcut, pin)) return FALSE;
        if (item->name[0]) lstrcpynW(pin->name, item->name, ARRAYSIZE(pin->name));
        return TRUE;
    }

    const wchar_t prefix[] = L"shell:AppsFolder\\";
    const AsAppEntry *entry = NULL;
    const wchar_t *aumid = NULL;
    if (!_wcsnicmp(item->target, prefix, ARRAYSIZE(prefix) - 1)) {
        aumid = item->target + ARRAYSIZE(prefix) - 1;
        entry = as_catalog_find_by_aumid(aumid);
    } else {
        const AsAppEntry *entries = as_catalog_entries();
        for (int i = 0; i < as_catalog_count(); i++) {
            BOOL same_launch = !_wcsicmp(entries[i].launch_target, item->target);
            BOOL same_link = entries[i].shortcut_path[0] && !_wcsicmp(entries[i].shortcut_path, item->icon_source) &&
                !_wcsicmp(entries[i].exe_path, item->target);
            if ((same_launch || same_link) && !wcscmp(entries[i].args, item->args)) {
                entry = &entries[i];
                break;
            }
        }
    }
    if (entry) {
        as_catalog_pin_from_entry(entry, pin);
    } else if (aumid) {
        return as_apps_build_pin_from_aumid(aumid, item->name, pin);
    } else {
        if (!as_apps_build_pin_from_file(item->target, pin)) return FALSE;
        lstrcpynW(pin->args, item->args, ARRAYSIZE(pin->args));
        if (item->working_dir[0]) lstrcpynW(pin->working_directory, item->working_dir, ARRAYSIZE(pin->working_directory));
    }
    if (item->name[0]) lstrcpynW(pin->name, item->name, ARRAYSIZE(pin->name));
    return TRUE;
}

static LRESULT handle_launchpad_dock_request(HWND sender, const COPYDATASTRUCT *copy)
{
    if (g_self_test_mode || !copy || copy->dwData != AS_LP_DOCK_COPYDATA ||
        copy->cbData != sizeof(AsLaunchpadDockRequest) || !copy->lpData ||
        sender != FindWindowW(AS_LAUNCHPAD_PANEL_CLASS, NULL) || !sender) return 0;

    AsLaunchpadDockRequest req;
    memcpy(&req, copy->lpData, sizeof(req));
    POINT pt = req.screen;
    if (g_dock && !g_dock_fullscreen) ScreenToClient(g_dock, &pt);
    if (req.action == AS_LP_DOCK_PREVIEW) {
        preview_launchpad_pin_drop(pt);
        SetTimer(g_dock, k_timer_pin_preview, 450, NULL);
        return 1;
    }
    if (req.action == AS_LP_DOCK_CANCEL || req.action == AS_LP_DOCK_DROP) {
        KillTimer(g_dock, k_timer_pin_preview);
        as_dock_view_set_pin_drop_hint(-1);
        arm_autohide_if_needed();
        if (req.action == AS_LP_DOCK_CANCEL) return 1;
    }
    int insert_idx = -1;
    if (req.action == AS_LP_DOCK_DROP) {
        if (g_dock_fullscreen) return 0;
        insert_idx = as_dock_view_pin_drop_index(pt, FALSE);
        if (insert_idx < 0) return 0;
    }
    if (req.action != AS_LP_DOCK_QUERY) {
        wchar_t own[AS_PATH_CAP], remote[AS_PATH_CAP];
        DWORD pid = 0, length = ARRAYSIZE(remote);
        GetWindowThreadProcessId(sender, &pid);
        HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (!process) return 0;
        BOOL read = QueryFullProcessImageNameW(process, 0, remote, &length);
        CloseHandle(process);
        DWORD own_len = GetModuleFileNameW(NULL, own, ARRAYSIZE(own));
        if (!read || !own_len || own_len >= ARRAYSIZE(own) || _wcsicmp(own, remote)) return 0;
    }
    AsPinnedApp pin;
    if (!build_launchpad_pin(&req.item, &pin)) return 0;
    int existing = as_apps_find_existing_pin(as_config_store_get(), &pin);
    if (req.action == AS_LP_DOCK_QUERY) return existing >= 0 ? AS_LP_DOCK_PINNED : AS_LP_DOCK_AVAILABLE;
    AsConfig *cfg = as_config_store_begin_edit();
    if (!cfg) return 0;
    if (req.action == AS_LP_DOCK_REMOVE && existing >= 0) {
        unpin_by_id(cfg->dock.pinned[existing].id);
        return AS_LP_DOCK_AVAILABLE;
    }
    if (req.action != AS_LP_DOCK_ADD && req.action != AS_LP_DOCK_DROP) return 0;
    if (existing >= 0) return AS_LP_DOCK_PINNED;
    if (!insert_dock_pin(cfg, &pin, insert_idx)) return 0;
    commit_pin_change_and_refresh();
    return AS_LP_DOCK_PINNED;
}

/* --- Custom Rounded Acrylic Context Menu & Confirm Dialog (PRD A7, A10) --- */

static void on_confirm_empty_trash(void *ctx)
{
    (void)ctx;
    as_recycle_bin_empty_async(g_menu, k_msg_trash_emptied);
}

static void on_confirm_sleep(void *ctx)
{
    (void)ctx;
    as_power_sleep();
}

static void on_confirm_restart(void *ctx)
{
    (void)ctx;
    as_power_restart();
}

static void on_confirm_shutdown(void *ctx)
{
    (void)ctx;
    as_power_shutdown();
}

static void on_dock_menu_dismiss(void *ctx)
{
    (void)ctx;
    g_popup_open = FALSE;
    ++g_jump_token;
    as_dock_view_set_menu_open(FALSE);
    arm_autohide_if_needed();
}

static void show_jump_notice(const wchar_t *text)
{
    if (g_dock_fullscreen || !g_dock) return;
    as_tray_drag_pill_show(text, g_menu_ctx.anchor, FALSE);
    SetTimer(g_dock, k_timer_jump_notice, 2400, NULL);
}

static void copy_text_to_clipboard(const wchar_t *text)
{
    if (!text || !text[0]) return;
    size_t bytes = (wcslen(text) + 1) * sizeof(wchar_t);
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!mem) return;
    void *dst = GlobalLock(mem);
    if (!dst) {
        GlobalFree(mem);
        return;
    }
    memcpy(dst, text, bytes);
    GlobalUnlock(mem);
    if (!OpenClipboard(g_dock)) {
        GlobalFree(mem);
        return;
    }
    EmptyClipboard();
    if (!SetClipboardData(CF_UNICODETEXT, mem)) GlobalFree(mem);
    CloseClipboard();
}

typedef struct {
    const wchar_t *title;
    const wchar_t *uri;
} SettingsPageLink;

static const SettingsPageLink k_settings_pages[] = {
    { L"\u663e\u793a", L"ms-settings:display" },
    { L"\u58f0\u97f3", L"ms-settings:sound" },
    { L"\u7f51\u7edc\u548c Internet", L"ms-settings:network" },
    { L"\u84dd\u7259\u548c\u5176\u4ed6\u8bbe\u5907", L"ms-settings:bluetooth" },
    { L"\u7535\u6e90\u548c\u7535\u6c60", L"ms-settings:powersleep" },
    { L"\u901a\u77e5", L"ms-settings:notifications" },
    { L"\u4e2a\u6027\u5316", L"ms-settings:personalization" },
    { L"\u8bed\u8a00\u548c\u533a\u57df", L"ms-settings:regionlanguage" },
};

static HWND g_input_target;
static AsInputLayout g_input_layouts[AS_INPUT_MAX_LAYOUTS];
static int g_input_layout_count;
static int g_quick_focus;     /* AsRadioState */
static int g_quick_bluetooth; /* AsRadioState */
static volatile LONG g_quick_poll_busy;
static volatile LONG g_bt_toggle_busy;

enum { k_quick_failed = 1, k_quick_from_toggle = 2 };

static DWORD WINAPI quick_state_thread(LPVOID param)
{
    int set_bt = (int)(INT_PTR)param;
    HRESULT hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    LPARAM flags = 0;
    if (set_bt >= 0) {
        flags |= k_quick_from_toggle;
        if (!as_ctrl_set_bluetooth_state(set_bt != 0)) flags |= k_quick_failed;
    }
    int focus = as_ctrl_get_focus_state();
    int bt = (set_bt >= 0 || as_menubar_shows(AS_BAR_BLUETOOTH)) ? as_ctrl_get_bluetooth_state() : AS_RADIO_UNKNOWN;
    if (SUCCEEDED(hr)) CoUninitialize();
    InterlockedExchange(set_bt >= 0 ? &g_bt_toggle_busy : &g_quick_poll_busy, 0);
    PostMessageW(g_menu, k_msg_quick_state, MAKEWPARAM(focus, bt), flags);
    return 0;
}

/* set_bt: -1 just polls Do Not Disturb / Bluetooth, 0/1 switches Bluetooth first. */
static void start_quick_state(int set_bt)
{
    volatile LONG *busy = set_bt >= 0 ? &g_bt_toggle_busy : &g_quick_poll_busy;
    if (InterlockedCompareExchange(busy, 1, 0) != 0) return;
    HANDLE th = CreateThread(NULL, 0, quick_state_thread, (LPVOID)(INT_PTR)set_bt, 0, NULL);
    if (th) CloseHandle(th);
    else InterlockedExchange(busy, 0);
}

static void on_quick_state(WPARAM wparam, LPARAM flags)
{
    int focus = (int)LOWORD(wparam);
    int bt = (int)HIWORD(wparam);
    BOOL dirty = FALSE;
    if (focus != AS_RADIO_UNKNOWN) {
        g_quick_focus = focus;
        dirty |= as_menubar_set_focus_state(focus);
    }
    if (bt != AS_RADIO_UNKNOWN && ((flags & k_quick_from_toggle) || !g_bt_toggle_busy)) {
        g_quick_bluetooth = bt;
        dirty |= as_menubar_set_bluetooth_state(bt);
    }
    if (flags & k_quick_failed) show_jump_notice(L"\u65e0\u6cd5\u5207\u6362\u84dd\u7259");
    if (dirty && !g_menu_fullscreen) as_menubar_commit_updates();
}

static void toggle_focus_now(void)
{
    BOOL turn_on = as_ctrl_get_focus_state() != AS_RADIO_ON;
    if (!as_ctrl_set_focus_state(turn_on)) {
        show_jump_notice(L"\u65e0\u6cd5\u5207\u6362\u52ff\u6270\u6a21\u5f0f");
        return;
    }
    g_quick_focus = turn_on ? AS_RADIO_ON : AS_RADIO_OFF;
    if (as_menubar_set_focus_state(g_quick_focus)) as_menubar_commit_updates();
}

static void toggle_bluetooth_async(void)
{
    if (g_quick_bluetooth == AS_RADIO_UNAVAILABLE) {
        show_jump_notice(L"\u672a\u627e\u5230\u84dd\u7259\u9002\u914d\u5668");
        return;
    }
    BOOL turn_on = g_quick_bluetooth != AS_RADIO_ON;
    if (g_bt_toggle_busy) return;
    start_quick_state(turn_on ? 1 : 0);
    if (as_menubar_set_bluetooth_state(turn_on ? AS_RADIO_ON : AS_RADIO_OFF)) as_menubar_commit_updates();
}

static void poll_input_label(void)
{
    if (g_menu_fullscreen || !as_menubar_shows(AS_BAR_INPUT)) return;
    AsInputState state;
    if (as_input_query(NULL, &state) && as_menubar_set_input_label(state.label)) {
        as_menubar_commit_updates();
    }
}

static void on_bar_menu_dismiss(void *ctx)
{
    (void)ctx;
    g_popup_open = FALSE;
}

static void on_popup_menu_select(int command_id, void *ctx)
{
    (void)ctx;
    if (command_id >= k_cmd_jump_base && command_id < k_cmd_jump_base + AS_JUMP_MAX_ENTRIES) {
        if (!as_jump_list_execute_async(g_dock_jumps, command_id - k_cmd_jump_base, g_menu, k_msg_jump_result)) {
            show_jump_notice(L"\u9879\u76EE\u4E0D\u53EF\u7528");
        }
        return;
    }
    if (command_id >= k_cmd_input_layout_base && command_id < k_cmd_input_layout_base + g_input_layout_count) {
        as_input_activate(g_input_target, g_input_layouts[command_id - k_cmd_input_layout_base].hkl);
        return;
    }
    if (command_id >= k_cmd_settings_page_base &&
        command_id < k_cmd_settings_page_base + (int)ARRAYSIZE(k_settings_pages)) {
        ShellExecuteW(g_menu, L"open", k_settings_pages[command_id - k_cmd_settings_page_base].uri, NULL, NULL, SW_SHOWNORMAL);
        return;
    }
    if (command_id >= k_cmd_win_base && command_id < k_cmd_win_base + AS_MAX_ITEM_WINDOWS) {
        int wi = command_id - k_cmd_win_base;
        if (wi >= 0 && wi < g_menu_ctx.window_count) {
            as_window_activate(g_menu_ctx.windows[wi]);
        }
        return;
    }

    switch (command_id) {
    case k_cmd_open_or_show: {
        int idx = find_dock_item_by_key(g_menu_ctx.key);
        if (idx >= 0) open_dock_item(g_dock, idx);
        break;
    }
    case k_cmd_unpin:
        unpin_by_id(g_menu_ctx.pin_id);
        break;
    case k_cmd_pin:
        pin_running_item_by_key(g_menu_ctx.key, -1);
        break;
    case k_cmd_pin_notes:
        pin_notes_in_dock();
        break;
    case k_cmd_reveal:
        if (g_menu_ctx.reveal_path[0]) {
            as_launcher_reveal_in_explorer(g_menu_ctx.reveal_path);
        }
        break;
    case k_cmd_login_item: {
        AsLoginState state = as_login_item_query(&g_menu_ctx.login);
        if (state == AS_LOGIN_EXTERNAL) {
            show_jump_notice(L"\u8BF7\u5728 Windows \u8BBE\u7F6E \u2192 \u5E94\u7528 \u2192 \u542F\u52A8\u4E2D\u5173\u95ED");
        } else if (!as_login_item_set(&g_menu_ctx.login, state == AS_LOGIN_OFF)) {
            show_jump_notice(L"\u65E0\u6CD5\u66F4\u6539\u767B\u5F55\u542F\u52A8\u9879");
        }
        break;
    }
    case k_cmd_jump_unavailable:
        show_jump_notice(L"\u9879\u76EE\u4E0D\u53EF\u7528");
        break;
    case k_cmd_copy_url:
        copy_text_to_clipboard(g_menu_ctx.url);
        break;
    case k_cmd_input_native:
    case k_cmd_input_alpha:
        as_input_set_native(g_input_target, command_id == k_cmd_input_native);
        break;
    case k_cmd_power_efficiency:
    case k_cmd_power_balanced:
    case k_cmd_power_performance: {
        AsPowerMode mode = command_id == k_cmd_power_efficiency ? AS_POWER_MODE_EFFICIENCY :
            command_id == k_cmd_power_performance ? AS_POWER_MODE_PERFORMANCE : AS_POWER_MODE_BALANCED;
        if (!as_ctrl_set_power_mode(mode)) show_jump_notice(L"\u65e0\u6cd5\u5207\u6362\u7535\u6e90\u6a21\u5f0f");
        break;
    }
    case k_cmd_quit_app:
        /* Polite WM_CLOSE only; NEVER TerminateProcess (PRD A7 / A-AC7) */
        for (int i = 0; i < g_menu_ctx.window_count; i++) {
            as_window_close_polite(g_menu_ctx.windows[i]);
        }
        break;
    case k_cmd_trash_open:
        as_recycle_bin_open();
        break;
    case k_cmd_trash_empty:
        as_confirm_dialog_show(
            g_instance, g_dock,
            L"\x6E05\x7A7A\x56DE\x6536\x7AD9\xFF1F",
            L"\x56DE\x6536\x7AD9\x4E2D\x7684\x9879\x76EE\x5C06\x88AB\x6C38\x4E45\x5220\x9664\xFF0C\x65E0\x6CD5\x64A4\x9500\x3002",
            L"\x6E05\x7A7A",
            TRUE,
            L"trash-full.png",
            g_dock_dpi, g_dark,
            on_confirm_empty_trash, NULL);
        break;
    case k_cmd_dock_settings:
        as_panel_open_settings(g_dock, "dock");
        break;
    case k_cmd_shell_settings:
        as_panel_open_settings(g_menu, "general");
        break;
    case k_cmd_quit_shell:
        PostMessageW(g_menu, WM_CLOSE, 0, 0);
        break;
    case k_cmd_sys_settings:
        ShellExecuteW(g_menu, L"open", L"ms-settings:", NULL, NULL, SW_SHOWNORMAL);
        break;
    case k_cmd_launchpad:
        open_native_launchpad();
        break;
    case k_cmd_about:
        as_panel_open_settings(g_menu, "about");
        break;
    case k_cmd_spotlight:
        open_native_spotlight();
        break;
    case k_cmd_notes:
        as_panel_close_spotlight(FALSE);
        as_panel_close_launchpad(FALSE);
        as_notes_panel_open(g_instance, g_dark, NULL);
        break;
    case k_cmd_quick_note:
        open_native_quick_note();
        break;
    case k_cmd_sleep:
        as_confirm_dialog_show(
            g_instance, g_menu,
            L"\x8BA9\x7535\x8111\x8FDB\x5165\x7761\x7720\xFF1F",
            L"\x672A\x4FDD\x5B58\x7684\x5DE5\x4F5C\x4F1A\x4FDD\x7559\x5728\x5185\x5B58\x4E2D\x3002",
            L"\x7761\x7720",
            FALSE, NULL, g_menu_dpi, g_dark, on_confirm_sleep, NULL);
        break;
    case k_cmd_restart:
        as_confirm_dialog_show(
            g_instance, g_menu,
            L"\x786E\x5B9A\x8981\x91CD\x65B0\x542F\x52A8\x5417\xFF1F",
            L"\x8BF7\x5148\x4FDD\x5B58\x6B63\x5728\x8FDB\x884C\x7684\x5DE5\x4F5C\x3002",
            L"\x91CD\x65B0\x542F\x52A8",
            TRUE, NULL, g_menu_dpi, g_dark, on_confirm_restart, NULL);
        break;
    case k_cmd_shutdown:
        as_confirm_dialog_show(
            g_instance, g_menu,
            L"\x786E\x5B9A\x8981\x5173\x673A\x5417\xFF1F",
            L"\x8BF7\x5148\x4FDD\x5B58\x6B63\x5728\x8FDB\x884C\x7684\x5DE5\x4F5C\x3002",
            L"\x5173\x673A",
            TRUE, NULL, g_menu_dpi, g_dark, on_confirm_shutdown, NULL);
        break;
    case k_cmd_lock:
        as_power_lock();
        break;
    case k_cmd_app_hide:
        for (int i = 0; i < g_front_menu_ctx.sibling_count; i++) {
            as_window_minimize(g_front_menu_ctx.sibling_windows[i]);
        }
        break;
    case k_cmd_app_minimize:
        if (g_front_menu_ctx.hwnd) as_window_minimize(g_front_menu_ctx.hwnd);
        break;
    case k_cmd_app_close_win:
        if (g_front_menu_ctx.hwnd) as_window_close_polite(g_front_menu_ctx.hwnd);
        break;
    case k_cmd_app_quit_all:
        for (int i = 0; i < g_front_menu_ctx.sibling_count; i++) {
            as_window_close_polite(g_front_menu_ctx.sibling_windows[i]);
        }
        break;
    case k_cmd_show_desktop:
        as_apps_minimize_all_tracked();
        break;
    case k_cmd_open_explorer:
        ShellExecuteW(g_menu, L"open", L"explorer.exe", NULL, NULL, SW_SHOWNORMAL);
        break;
    case k_cmd_tray_toggle_hide:
        if (g_tray_menu_key[0]) {
            AsConfig *edit = as_config_store_begin_edit();
            BOOL new_hidden = FALSE;
            if (edit && as_tray_layout_toggle_hidden_by_key(
                    edit->menu_bar.tray_layout, edit->menu_bar.tray_layout_count,
                    g_tray_menu_key, &new_hidden)) {
                as_config_store_commit_edit(FALSE);
                if (g_menu) SetTimer(g_menu, k_timer_config_debounce, k_config_debounce_ms, NULL);
                const AsConfig *cfg = as_config_store_get();
                as_tray_host_apply_layout(cfg->menu_bar.tray_layout, cfg->menu_bar.tray_layout_count,
                    cfg->menu_bar.tray_new_icon_placement);
                if (!g_menu_fullscreen) as_menubar_commit_updates();
                as_tray_overflow_refresh(as_menubar_tray_squeezed_count());
                write_runtime_status();
                as_log_info("tray: alt-menu toggled hidden=%d", new_hidden ? 1 : 0);
            }
            g_tray_menu_key[0] = 0;
        }
        break;
    case k_cmd_tray_settings:
        as_panel_open_settings(g_menu, "menubar");
        break;
    default:
        break;
    }
}

static void add_menu_item_ex(AsMenuEntry *arr, int *count, int max_n,
    const wchar_t *text, const wchar_t *hint, int cmd_id,
    BOOL enabled, BOOL checked, BOOL bold, BOOL danger)
{
    if (*count >= max_n) return;
    AsMenuEntry *e = &arr[(*count)++];
    memset(e, 0, sizeof(*e));
    if (text) lstrcpynW(e->text, text, ARRAYSIZE(e->text));
    if (hint) lstrcpynW(e->hint, hint, ARRAYSIZE(e->hint));
    e->command_id = cmd_id;
    e->enabled = enabled;
    e->checked = checked;
    e->bold = bold;
    e->danger = danger;
}

static void add_menu_item(AsMenuEntry *arr, int *count, int max_n,
    const wchar_t *text, int cmd_id, BOOL enabled, BOOL checked, BOOL danger)
{
    add_menu_item_ex(arr, count, max_n, text, NULL, cmd_id, enabled, checked, FALSE, danger);
}

static void add_menu_sep(AsMenuEntry *arr, int *count, int max_n)
{
    if (*count >= max_n) return;
    AsMenuEntry *e = &arr[(*count)++];
    memset(e, 0, sizeof(*e));
    e->separator = TRUE;
}

static int compose_dock_menu(AsMenuEntry *out, const AsJumpList *jump)
{
    int count = 0;
    unsigned previous = UINT_MAX;
    int limit = AS_MAX_POPUP_MENU_ITEMS - g_dock_menu_count - 1;
    for (int i = 0; i < as_jump_list_count(jump); i++) {
        const AsJumpEntry *entry = as_jump_list_entry(jump, i);
        if (count + (entry->group != previous ? 2 : 1) > limit) break;
        if (entry->separator) {
            if (entry->group == previous) add_menu_sep(out, &count, limit);
            continue;
        }
        if (entry->group != previous) {
            add_menu_item(out, &count, limit, as_jump_list_group(jump, entry->group), 0, FALSE, FALSE, FALSE);
            out[count - 1].header = TRUE;
            previous = entry->group;
        }
        add_menu_item(out, &count, limit, entry->label, k_cmd_jump_base + i, entry->available, FALSE, FALSE);
        out[count - 1].icon = entry->icon;
        lstrcpynW(out[count - 1].tooltip, entry->tooltip, ARRAYSIZE(out[count - 1].tooltip));
        if (!entry->available) out[count - 1].unavailable_command_id = k_cmd_jump_unavailable;
    }
    if (count) add_menu_sep(out, &count, AS_MAX_POPUP_MENU_ITEMS);
    memcpy(out + count, g_dock_menu_base, (size_t)g_dock_menu_count * sizeof(*out));
    return count + g_dock_menu_count;
}

static void add_dock_notes_pin_entry(AsMenuEntry *entries, int *count)
{
    if (has_notes_pin(as_config_store_get())) return;
    add_menu_item(entries, count, AS_MAX_POPUP_MENU_ITEMS,
        L"\u5C06\u4FBF\u7B7E\u56FA\u5B9A\u5230 Dock", k_cmd_pin_notes, TRUE, FALSE, FALSE);
}

static void show_dock_context_menu(int dock_index, POINT fallback_screen)
{
    as_popup_menu_close();
    as_jump_list_release(g_dock_jumps);
    g_dock_jumps = NULL;
    ++g_jump_token;
    AsMenuEntry entries[AS_MAX_POPUP_MENU_ITEMS];
    AsMenuEntry options[3];
    enum { k_submenu_options = 1 };
    int option_count = 0;
    int count = 0;
    memset(&g_menu_ctx, 0, sizeof(g_menu_ctx));
    g_menu_ctx.dock_index = dock_index;

    POINT anchor = fallback_screen;

    if (dock_index >= 0 && dock_index < g_item_count) {
        const AsDockItem *item = &g_items[dock_index];
        if (item->key) lstrcpynW(g_menu_ctx.key, item->key, ARRAYSIZE(g_menu_ctx.key));
        if (item->pin_id) lstrcpynW(g_menu_ctx.pin_id, item->pin_id, ARRAYSIZE(g_menu_ctx.pin_id));
        g_menu_ctx.window_count = item->window_count;
        for (int i = 0; i < item->window_count; i++) g_menu_ctx.windows[i] = item->windows[i];

        as_dock_view_item_menu_anchor(g_dock, dock_index, &anchor);

        if (item->is_trash) {
            add_menu_item(entries, &count, ARRAYSIZE(entries), L"\x6253\x5F00", k_cmd_trash_open, TRUE, FALSE, FALSE);
            add_menu_item(entries, &count, ARRAYSIZE(entries),
                L"\x6E05\x7A7A\x56DE\x6536\x7AD9\x2026", k_cmd_trash_empty, item->trash_full, FALSE, TRUE);
        } else if (item->is_file_zone) {
            const wchar_t *target = item->target ? item->target : L"";
            BOOL is_web = item->pin_kind && !_wcsicmp(item->pin_kind, L"url");
            add_menu_item(entries, &count, ARRAYSIZE(entries), L"\x6253\x5F00", k_cmd_open_or_show, TRUE, FALSE, FALSE);
            if (is_web) {
                if (wcsstr(target, L"://") || !_wcsnicmp(target, L"mailto:", 7)) {
                    lstrcpynW(g_menu_ctx.url, target, ARRAYSIZE(g_menu_ctx.url));
                } else if (target[0]) {
                    GetPrivateProfileStringW(L"InternetShortcut", L"URL", L"", g_menu_ctx.url,
                        ARRAYSIZE(g_menu_ctx.url), target);
                }
                add_menu_item(entries, &count, ARRAYSIZE(entries), L"\x590D\x5236\x7F51\x5740",
                    k_cmd_copy_url, g_menu_ctx.url[0] != 0, FALSE, FALSE);
            } else {
                if (target[0] && wcsncmp(target, L"::", 2) != 0) {
                    lstrcpynW(g_menu_ctx.reveal_path, target, ARRAYSIZE(g_menu_ctx.reveal_path));
                }
                add_menu_item(entries, &count, ARRAYSIZE(entries),
                    L"\x5728\x8D44\x6E90\x7BA1\x7406\x5668\x4E2D\x663E\x793A", k_cmd_reveal,
                    g_menu_ctx.reveal_path[0] != 0, FALSE, FALSE);
            }
            add_menu_sep(entries, &count, ARRAYSIZE(entries));
            add_menu_item(entries, &count, ARRAYSIZE(entries), L"\x4ECE Dock \x4E2D\x79FB\x9664", k_cmd_unpin,
                g_menu_ctx.pin_id[0] != 0, FALSE, FALSE);
        } else {
            if (item->window_count > 1) {
                add_menu_item(entries, &count, ARRAYSIZE(entries), L"\u7A97\u53E3", 0, FALSE, FALSE, FALSE);
                entries[count - 1].header = TRUE;
                for (int w = 0; w < item->window_count; w++) {
                    wchar_t wtitle[160] = {0};
                    as_apps_get_window_title(item->windows[w], wtitle, ARRAYSIZE(wtitle));
                    const wchar_t *desk_hint = item->window_other_desktop[w]
                        ? L"\x5176\x4ED6\x684C\x9762" /* 其他桌面 */
                        : NULL;
                    add_menu_item_ex(entries, &count, ARRAYSIZE(entries), wtitle, desk_hint,
                        k_cmd_win_base + w, TRUE, as_window_is_foreground(item->windows[w]), FALSE, FALSE);
                    lstrcpynW(entries[count - 1].tooltip, wtitle, ARRAYSIZE(entries[count - 1].tooltip));
                }
                add_menu_sep(entries, &count, ARRAYSIZE(entries));
            }

            const wchar_t *open_lbl = (item->window_count > 0) ? L"\x663E\x793A" : L"\x6253\x5F00";
            const wchar_t *open_hint = (item->window_count == 1 && item->on_other_desktop)
                ? L"\x5176\x4ED6\x684C\x9762" /* 其他桌面 */
                : NULL;
            add_menu_item(options, &option_count, ARRAYSIZE(options),
                L"\u5728 Dock \u4E2D\u4FDD\u7559", item->is_pinned ? k_cmd_unpin : k_cmd_pin,
                TRUE, item->is_pinned, FALSE);

            if (!item->is_internal) {
                AsLoginItem *login = &g_menu_ctx.login;
                lstrcpynW(login->target, item->target ? item->target : L"", ARRAYSIZE(login->target));
                lstrcpynW(login->exe, item->exe_path ? item->exe_path : L"", ARRAYSIZE(login->exe));
                lstrcpynW(login->args, item->args ? item->args : L"", ARRAYSIZE(login->args));
                lstrcpynW(login->working_dir, item->working_dir ? item->working_dir : L"", ARRAYSIZE(login->working_dir));
                lstrcpynW(login->aumid, item->aumid ? item->aumid : L"", ARRAYSIZE(login->aumid));
                g_menu_ctx.login_state = as_login_item_query(login);
                add_menu_item(options, &option_count, ARRAYSIZE(options),
                    L"\u767B\u5F55\u65F6\u6253\u5F00", k_cmd_login_item, g_menu_ctx.login_state != AS_LOGIN_UNAVAILABLE,
                    g_menu_ctx.login_state == AS_LOGIN_OWNED || g_menu_ctx.login_state == AS_LOGIN_EXTERNAL, FALSE);
                BOOL has_reveal = as_apps_find_reveal_path(item, g_menu_ctx.reveal_path, ARRAYSIZE(g_menu_ctx.reveal_path));
                add_menu_item(options, &option_count, ARRAYSIZE(options),
                    L"\x5728\x8D44\x6E90\x7BA1\x7406\x5668\x4E2D\x663E\x793A", k_cmd_reveal, has_reveal, FALSE, FALSE);
            }
            add_menu_item(entries, &count, ARRAYSIZE(entries), L"\u9009\u9879", 0, TRUE, FALSE, FALSE);
            entries[count - 1].submenu_id = k_submenu_options;
            add_menu_sep(entries, &count, ARRAYSIZE(entries));
            add_menu_item_ex(entries, &count, ARRAYSIZE(entries), open_lbl, open_hint,
                k_cmd_open_or_show, TRUE, FALSE, FALSE, FALSE);

            if (item->window_count > 0) {
                BOOL is_explorer = as_apps_item_is_explorer(item);
                const wchar_t *quit_lbl = is_explorer
                    ? L"\x5173\x95ED\x6240\x6709\x7A97\x53E3"
                    : L"\x9000\x51FA";
                add_menu_item(entries, &count, ARRAYSIZE(entries), quit_lbl, k_cmd_quit_app, TRUE, FALSE, FALSE);
            }
        }
        if (!item->is_file_zone) {
            add_menu_sep(entries, &count, ARRAYSIZE(entries));
            add_dock_notes_pin_entry(entries, &count);
            add_menu_item(entries, &count, ARRAYSIZE(entries), L"Dock \x8BBE\x7F6E\x2026", k_cmd_dock_settings, TRUE, FALSE, FALSE);
        }
    } else {
        add_dock_notes_pin_entry(entries, &count);
        add_menu_item(entries, &count, ARRAYSIZE(entries), L"Dock \x8BBE\x7F6E\x2026", k_cmd_dock_settings, TRUE, FALSE, FALSE);
        add_menu_sep(entries, &count, ARRAYSIZE(entries));
        add_menu_item(entries, &count, ARRAYSIZE(entries), L"\x9000\x51FA AquaShell", k_cmd_quit_shell, TRUE, FALSE, TRUE);
    }

    cancel_autohide_timer();
    g_menu_ctx.anchor = anchor;
    const AsDockConfig *dock_cfg = &as_config_store_get()->dock;
    if (dock_cfg->jump_lists && dock_index >= 0 && dock_index < g_item_count) {
        const AsDockItem *item = &g_items[dock_index];
        if (!item->is_internal && !item->is_trash && !item->is_file_zone &&
            (item->is_pinned || item->window_count > 0)) {
            AsAppIdentity identity = {0};
            if (!item->window || !as_apps_identity_for_window(item->window, &identity)) {
                as_apps_dock_item_identity(item, &identity);
            }
            const wchar_t *id = identity.aumid[0] ? identity.aumid : item->aumid;
            const wchar_t *exe = identity.exe_path[0] ? identity.exe_path : item->exe_path;
            g_dock_jumps = as_jump_list_request(g_menu, k_msg_jump_ready, g_jump_token,
                id, exe, item->shortcut_path, dock_cfg->jump_list_method,
                dock_cfg->jump_list_max_per_category, g_dock_dpi);
        }
    }
    g_dock_menu_count = count;
    memcpy(g_dock_menu_base, entries, (size_t)count * sizeof(*entries));
    if (g_dock_jumps) count = compose_dock_menu(entries, g_dock_jumps);
    g_popup_open = TRUE;
    as_dock_view_set_menu_open(TRUE);
    const AsMenuSubmenu submenu = { k_submenu_options, options, option_count };
    if (!as_popup_menu_show_with_submenus(g_instance, g_dock, entries, count, &submenu, 1, anchor,
            TRUE, (dock_index >= 0), g_dock_dpi, g_dark,
            on_popup_menu_select, on_dock_menu_dismiss, NULL)) {
        g_popup_open = FALSE;
        as_dock_view_set_menu_open(FALSE);
        arm_autohide_if_needed();
    }
}

static void show_logo_menu(POINT screen_anchor)
{
    const AsConfig *cfg = as_config_store_get();
    AsMenuEntry entries[20];
    int count = 0;
    memset(&g_menu_ctx, 0, sizeof(g_menu_ctx));
    g_menu_ctx.dock_index = -1;

    wchar_t spot_hint[64] = {0};
    const char *spot_combo = g_active_spotlight_hotkey[0] ? g_active_spotlight_hotkey : cfg->spotlight.hotkey;
    if (spot_combo && spot_combo[0]) {
        MultiByteToWideChar(CP_UTF8, 0, spot_combo, -1, spot_hint, ARRAYSIZE(spot_hint));
    }
    wchar_t lp_hint[64] = {0};
    const char *lp_combo = g_active_launchpad_hotkey[0] ? g_active_launchpad_hotkey : cfg->launchpad.hotkey;
    if (lp_combo && lp_combo[0]) {
        MultiByteToWideChar(CP_UTF8, 0, lp_combo, -1, lp_hint, ARRAYSIZE(lp_hint));
    }
    wchar_t note_hint[32] = {0};
    if (g_active_notes_hotkey[0])
        MultiByteToWideChar(CP_UTF8, 0, g_active_notes_hotkey, -1, note_hint, ARRAYSIZE(note_hint));

    add_menu_item_ex(entries, &count, ARRAYSIZE(entries), L"\x5173\x4E8E AquaShell", NULL, k_cmd_about, TRUE, FALSE, FALSE, FALSE);
    add_menu_sep(entries, &count, ARRAYSIZE(entries));
    add_menu_item_ex(entries, &count, ARRAYSIZE(entries), L"\x7CFB\x7EDF\x8BBE\x7F6E\x2026", NULL, k_cmd_sys_settings, TRUE, FALSE, FALSE, FALSE);
    add_menu_item_ex(entries, &count, ARRAYSIZE(entries), L"AquaShell \x8BBE\x7F6E\x2026", NULL, k_cmd_shell_settings, TRUE, FALSE, FALSE, FALSE);
    add_menu_item_ex(entries, &count, ARRAYSIZE(entries), L"\x542F\x52A8\x53F0", lp_hint[0] ? lp_hint : NULL, k_cmd_launchpad, TRUE, FALSE, FALSE, FALSE);
    add_menu_item_ex(entries, &count, ARRAYSIZE(entries), L"\x641C\x7D22", spot_hint[0] ? spot_hint : NULL, k_cmd_spotlight, TRUE, FALSE, FALSE, FALSE);
    add_menu_item_ex(entries, &count, ARRAYSIZE(entries), L"\x4FBF\x7B7E", NULL, k_cmd_notes, TRUE, FALSE, FALSE, FALSE);
    add_menu_item_ex(entries, &count, ARRAYSIZE(entries), L"新建快速便签",
        note_hint[0] ? note_hint : NULL, k_cmd_quick_note, TRUE, FALSE, FALSE, FALSE);
    add_menu_sep(entries, &count, ARRAYSIZE(entries));
    add_menu_item_ex(entries, &count, ARRAYSIZE(entries), L"\x7761\x7720\x2026", NULL, k_cmd_sleep, TRUE, FALSE, FALSE, FALSE);
    add_menu_item_ex(entries, &count, ARRAYSIZE(entries), L"\x91CD\x65B0\x542F\x52A8\x2026", NULL, k_cmd_restart, TRUE, FALSE, FALSE, FALSE);
    add_menu_item_ex(entries, &count, ARRAYSIZE(entries), L"\x5173\x673A\x2026", NULL, k_cmd_shutdown, TRUE, FALSE, FALSE, FALSE);
    add_menu_sep(entries, &count, ARRAYSIZE(entries));
    add_menu_item_ex(entries, &count, ARRAYSIZE(entries), L"\x9501\x5B9A\x5C4F\x5E55", NULL, k_cmd_lock, TRUE, FALSE, FALSE, FALSE);
    add_menu_item_ex(entries, &count, ARRAYSIZE(entries), L"\x9000\x51FA AquaShell", L"\x6062\x590D\x4EFB\x52A1\x680F", k_cmd_quit_shell, TRUE, FALSE, FALSE, TRUE);

    g_popup_open = TRUE;
    if (!as_popup_menu_show(g_instance, g_menu, entries, count, screen_anchor,
            FALSE, FALSE, g_menu_dpi, g_dark,
            on_popup_menu_select, on_bar_menu_dismiss, NULL)) {
        g_popup_open = FALSE;
    }
}

static void show_front_app_menu(POINT screen_anchor)
{
    AsMenuEntry entries[12];
    int count = 0;
    as_apps_get_front_app_info(&g_front_menu_ctx);

    if (g_front_menu_ctx.is_desktop) {
        add_menu_item_ex(entries, &count, ARRAYSIZE(entries), L"\x684C\x9762", NULL, 0, FALSE, FALSE, TRUE, FALSE);
        add_menu_sep(entries, &count, ARRAYSIZE(entries));
        add_menu_item_ex(entries, &count, ARRAYSIZE(entries), L"\x663E\x793A\x684C\x9762", NULL, k_cmd_show_desktop, TRUE, FALSE, FALSE, FALSE);
        add_menu_item_ex(entries, &count, ARRAYSIZE(entries), L"\x6587\x4EF6\x8D44\x6E90\x7BA1\x7406\x5668", NULL, k_cmd_open_explorer, TRUE, FALSE, FALSE, FALSE);
    } else {
        wchar_t hide_lbl[160];
        wchar_t quit_lbl[160];
        swprintf(hide_lbl, ARRAYSIZE(hide_lbl), L"\x9690\x85CF %ls", g_front_menu_ctx.name);
        if (g_front_menu_ctx.is_explorer) {
            lstrcpynW(quit_lbl, L"\x5173\x95ED\x6240\x6709\x7A97\x53E3", ARRAYSIZE(quit_lbl));
        } else {
            swprintf(quit_lbl, ARRAYSIZE(quit_lbl), L"\x9000\x51FA %ls", g_front_menu_ctx.name);
        }

        add_menu_item_ex(entries, &count, ARRAYSIZE(entries), g_front_menu_ctx.name, NULL, 0, FALSE, FALSE, TRUE, FALSE);
        add_menu_sep(entries, &count, ARRAYSIZE(entries));
        add_menu_item_ex(entries, &count, ARRAYSIZE(entries), hide_lbl, NULL, k_cmd_app_hide, TRUE, FALSE, FALSE, FALSE);
        add_menu_item_ex(entries, &count, ARRAYSIZE(entries), L"\x6700\x5C0F\x5316\x7A97\x53E3", NULL, k_cmd_app_minimize, TRUE, FALSE, FALSE, FALSE);
        add_menu_item_ex(entries, &count, ARRAYSIZE(entries), L"\x5173\x95ED\x7A97\x53E3", NULL, k_cmd_app_close_win, TRUE, FALSE, FALSE, FALSE);
        add_menu_sep(entries, &count, ARRAYSIZE(entries));
        add_menu_item_ex(entries, &count, ARRAYSIZE(entries), quit_lbl, NULL, k_cmd_app_quit_all, TRUE, FALSE, FALSE, FALSE);
    }

    g_popup_open = TRUE;
    if (!as_popup_menu_show(g_instance, g_menu, entries, count, screen_anchor,
            FALSE, FALSE, g_menu_dpi, g_dark,
            on_popup_menu_select, on_bar_menu_dismiss, NULL)) {
        g_popup_open = FALSE;
    }
}

static void add_menu_header(AsMenuEntry *arr, int *count, int max_n, const wchar_t *text)
{
    add_menu_item_ex(arr, count, max_n, text, NULL, 0, FALSE, FALSE, FALSE, FALSE);
    if (*count > 0) arr[*count - 1].header = TRUE;
}

static void show_bar_popup(AsMenuEntry *entries, int count, POINT anchor)
{
    g_popup_open = TRUE;
    if (!as_popup_menu_show(g_instance, g_menu, entries, count, anchor,
            FALSE, FALSE, g_menu_dpi, g_dark,
            on_popup_menu_select, on_bar_menu_dismiss, NULL)) {
        g_popup_open = FALSE;
    }
}

static void show_settings_menu(POINT anchor)
{
    AsMenuEntry entries[16];
    int count = 0;
    add_menu_item_ex(entries, &count, ARRAYSIZE(entries), L"AquaShell \u8bbe\u7f6e\u2026", NULL, k_cmd_shell_settings, TRUE, FALSE, FALSE, FALSE);
    add_menu_item_ex(entries, &count, ARRAYSIZE(entries), L"\u7cfb\u7edf\u8bbe\u7f6e\u2026", NULL, k_cmd_sys_settings, TRUE, FALSE, FALSE, FALSE);
    add_menu_sep(entries, &count, ARRAYSIZE(entries));
    add_menu_header(entries, &count, ARRAYSIZE(entries), L"Windows \u8bbe\u7f6e");
    for (int i = 0; i < (int)ARRAYSIZE(k_settings_pages); i++) {
        add_menu_item_ex(entries, &count, ARRAYSIZE(entries), k_settings_pages[i].title, NULL,
            k_cmd_settings_page_base + i, TRUE, FALSE, FALSE, FALSE);
    }
    show_bar_popup(entries, count, anchor);
}

static void show_battery_menu(POINT anchor)
{
    SYSTEM_POWER_STATUS ps;
    if (!GetSystemPowerStatus(&ps) || ps.BatteryFlag == 255 || (ps.BatteryFlag & 128)) return;
    AsMenuEntry entries[16];
    int count = 0;
    wchar_t line[96];
    int percent = ps.BatteryLifePercent <= 100 ? ps.BatteryLifePercent : 0;

    swprintf(line, ARRAYSIZE(line), L"\u7535\u6c60  %d%%", percent);
    add_menu_item_ex(entries, &count, ARRAYSIZE(entries), line, NULL, 0, FALSE, FALSE, TRUE, FALSE);
    add_menu_item_ex(entries, &count, ARRAYSIZE(entries),
        ps.ACLineStatus == 1 ? L"\u7535\u6e90\uff1a\u7535\u6e90\u9002\u914d\u5668" : L"\u7535\u6e90\uff1a\u7535\u6c60",
        NULL, 0, FALSE, FALSE, FALSE, FALSE);
    if (ps.ACLineStatus == 1) {
        const wchar_t *state = (ps.BatteryFlag & 8) ? L"\u6b63\u5728\u5145\u7535" :
            percent >= 100 ? L"\u5df2\u5145\u6ee1" : L"\u672a\u5728\u5145\u7535";
        add_menu_item_ex(entries, &count, ARRAYSIZE(entries), state, NULL, 0, FALSE, FALSE, FALSE, FALSE);
    } else if (ps.BatteryLifeTime != (DWORD)-1) {
        DWORD minutes = ps.BatteryLifeTime / 60;
        swprintf(line, ARRAYSIZE(line), L"\u5269\u4f59\u7ea6 %lu \u5c0f\u65f6 %lu \u5206\u949f",
            (unsigned long)(minutes / 60), (unsigned long)(minutes % 60));
        add_menu_item_ex(entries, &count, ARRAYSIZE(entries), line, NULL, 0, FALSE, FALSE, FALSE, FALSE);
    } else {
        add_menu_item_ex(entries, &count, ARRAYSIZE(entries), L"\u6b63\u5728\u4f30\u7b97\u5269\u4f59\u65f6\u95f4\u2026", NULL, 0, FALSE, FALSE, FALSE, FALSE);
    }
    if (ps.SystemStatusFlag == 1) {
        add_menu_item_ex(entries, &count, ARRAYSIZE(entries), L"\u8282\u7535\u6a21\u5f0f\u5df2\u5f00\u542f", NULL, 0, FALSE, FALSE, FALSE, FALSE);
    }

    AsPowerMode mode = as_ctrl_get_power_mode();
    if (mode != AS_POWER_MODE_UNKNOWN) {
        BOOL can_change = ps.SystemStatusFlag != 1;
        add_menu_sep(entries, &count, ARRAYSIZE(entries));
        add_menu_header(entries, &count, ARRAYSIZE(entries), L"\u7535\u6e90\u6a21\u5f0f");
        add_menu_item_ex(entries, &count, ARRAYSIZE(entries), L"\u6700\u4f73\u80fd\u6548", NULL, k_cmd_power_efficiency,
            can_change, mode == AS_POWER_MODE_EFFICIENCY, FALSE, FALSE);
        add_menu_item_ex(entries, &count, ARRAYSIZE(entries), L"\u5e73\u8861", NULL, k_cmd_power_balanced,
            can_change, mode == AS_POWER_MODE_BALANCED, FALSE, FALSE);
        add_menu_item_ex(entries, &count, ARRAYSIZE(entries), L"\u6700\u4f73\u6027\u80fd", NULL, k_cmd_power_performance,
            can_change, mode == AS_POWER_MODE_PERFORMANCE, FALSE, FALSE);
    }
    show_bar_popup(entries, count, anchor);
}

static void show_input_menu(POINT anchor)
{
    AsMenuEntry entries[AS_INPUT_MAX_LAYOUTS + 6];
    int count = 0;
    AsInputState state;
    g_input_target = GetForegroundWindow();
    BOOL have = as_input_query(g_input_target, &state);
    if (!have) g_input_target = NULL;
    g_input_layout_count = as_input_list_layouts(g_input_layouts, AS_INPUT_MAX_LAYOUTS);

    for (int i = 0; i < g_input_layout_count; i++) {
        add_menu_item_ex(entries, &count, ARRAYSIZE(entries), g_input_layouts[i].name, NULL,
            k_cmd_input_layout_base + i, have, have && g_input_layouts[i].hkl == state.hkl, FALSE, FALSE);
    }
    if (have && state.has_ime) {
        BOOL zh = PRIMARYLANGID(state.lang) == LANG_CHINESE;
        wchar_t native_hint[8];
        wchar_t alpha_hint[8];
        as_input_label(state.lang, TRUE, TRUE, native_hint, ARRAYSIZE(native_hint));
        as_input_label(state.lang, TRUE, FALSE, alpha_hint, ARRAYSIZE(alpha_hint));
        add_menu_sep(entries, &count, ARRAYSIZE(entries));
        add_menu_item_ex(entries, &count, ARRAYSIZE(entries), zh ? L"\u4e2d\u6587" : L"\u672c\u5730\u8f93\u5165",
            native_hint, k_cmd_input_native, TRUE, state.native, FALSE, FALSE);
        add_menu_item_ex(entries, &count, ARRAYSIZE(entries), L"\u82f1\u6587",
            alpha_hint, k_cmd_input_alpha, TRUE, !state.native, FALSE, FALSE);
    }
    if (count == 0) return;
    show_bar_popup(entries, count, anchor);
}

static BOOL is_any_tray_dragging(void)
{
    return (g_tray_drag.phase == AS_TRAY_DRAG_ACTIVE) || as_tray_overflow_is_dragging();
}

static void show_tray_alt_menu(const wchar_t *key, BOOL is_hidden, POINT screen_anchor)
{
    if (!key || !key[0] || !g_menu) return;
    as_popup_menu_close();
    lstrcpynW(g_tray_menu_key, key, ARRAYSIZE(g_tray_menu_key));

    AsMenuEntry entries[4];
    int count = 0;
    add_menu_item_ex(entries, &count, ARRAYSIZE(entries),
        is_hidden
            ? L"\x5728\x83DC\x5355\x680F\x663E\x793A"         /* 在菜单栏显示 */
            : L"\x9690\x85CF\x5230\x6298\x53E0\x533A",       /* 隐藏到折叠区 */
        NULL, k_cmd_tray_toggle_hide, TRUE, FALSE, FALSE, FALSE);
    add_menu_item_ex(entries, &count, ARRAYSIZE(entries),
        L"\x83DC\x5355\x680F\x56FE\x6807\x8BBE\x7F6E\x2026", /* 菜单栏图标设置… */
        NULL, k_cmd_tray_settings, TRUE, FALSE, FALSE, FALSE);

    g_popup_open = TRUE;
    if (!as_popup_menu_show(g_instance, g_menu, entries, count, screen_anchor,
            FALSE, FALSE, g_menu_dpi, g_dark,
            on_popup_menu_select, on_bar_menu_dismiss, NULL)) {
        g_popup_open = FALSE;
    }
}

static void build_bar_drag_geom_live(AsTrayDragGeom *out_geom)
{
    if (!out_geom) return;
    *out_geom = g_tray_drag_base_geom;
    out_geom->overflow_open = as_tray_overflow_get_geom(
        &out_geom->overflow_rect,
        out_geom->overflow_cell_rects, AS_TRAY_DRAG_MAX_OVERFLOW_CELLS,
        &out_geom->overflow_cell_count, &out_geom->overflow_cols);
}

static void update_tray_drag_visuals(const AsTrayDragState *st)
{
    if (!st || st->phase != AS_TRAY_DRAG_ACTIVE) {
        as_menubar_set_tray_drag(NULL);
        as_tray_overflow_drag_leave();
        as_tray_drag_pill_hide();
        return;
    }

    AsMenubarTrayDragVisual mv;
    memset(&mv, 0, sizeof(mv));
    mv.active = TRUE;
    mv.from_bar = (st->source == AS_TRAY_DRAG_SRC_BAR);
    lstrcpynW(mv.drag_key, st->drag_key, ARRAYSIZE(mv.drag_key));
    mv.drop_target = st->drop_target;
    mv.bar_insert_idx = st->bar_insert_idx;
    POINT cpt = st->cur_pt;
    if (g_menu) ScreenToClient(g_menu, &cpt);
    mv.pointer_client_x = cpt.x;
    mv.show_drag_visual = (st->drop_target == AS_TRAY_DROP_BAR || st->drop_target == AS_TRAY_DROP_CHEVRON);
    as_menubar_set_tray_drag(&mv);

    if (st->source == AS_TRAY_DRAG_SRC_BAR) {
        if (st->drop_target == AS_TRAY_DROP_OVERFLOW) {
            as_tray_overflow_drag_over(st->cur_pt, st->drag_key, st->overflow_insert_idx);
        } else {
            as_tray_overflow_drag_leave();
        }
    }

    if (st->drop_target == AS_TRAY_DROP_CHEVRON) {
        RECT chev = {0};
        as_menubar_get_chevron_screen_rect(&chev);
        POINT anchor = { (chev.left + chev.right) / 2, chev.bottom };
        as_tray_drag_pill_show(L"\x9690\x85CF\x5230\x6298\x53E0\x533A", anchor, FALSE); /* 隐藏到折叠区 */
    } else if (st->drop_target == AS_TRAY_DROP_HIDE_BELOW) {
        as_tray_drag_pill_show(L"\x9690\x85CF", st->cur_pt, TRUE); /* 隐藏 */
    } else {
        as_tray_drag_pill_hide();
    }
}

static void apply_tray_drag_result(const AsTrayDragResult *res)
{
    as_menubar_set_tray_drag(NULL);
    as_tray_drag_pill_hide();
    as_tray_overflow_end_drag_host(res && res->source == AS_TRAY_DRAG_SRC_BAR);

    if (!res || !res->committed || !res->drag_key[0]) {
        return;
    }

    BOOL target_hidden = FALSE;
    const wchar_t *insert_before = NULL;
    const wchar_t *insert_after = NULL;
    wchar_t rem_keys[AS_TRAY_MAX_ICONS][160];
    int rem_n = 0;

    if (res->target == AS_TRAY_DROP_CHEVRON || res->target == AS_TRAY_DROP_HIDE_BELOW) {
        target_hidden = TRUE;
    } else if (res->target == AS_TRAY_DROP_BAR) {
        target_hidden = FALSE;
        int bar_n = as_tray_host_bar_count();
        int squeezed = as_menubar_tray_squeezed_count();
        if (squeezed < 0) squeezed = 0;
        if (squeezed > bar_n) squeezed = bar_n;
        for (int i = squeezed; i < bar_n && rem_n < AS_TRAY_MAX_ICONS; i++) {
            const wchar_t *k = as_tray_host_key(AS_TRAY_ZONE_BAR, i);
            if (!k || !k[0]) continue;
            if (_wcsicmp(k, res->drag_key) == 0) continue;
            lstrcpynW(rem_keys[rem_n++], k, 160);
        }
        int ins = res->bar_insert_idx;
        if (ins < 0) ins = 0;
        if (ins > rem_n) ins = rem_n;
        if (ins < rem_n) {
            insert_before = rem_keys[ins];
        } else if (rem_n > 0) {
            insert_after = rem_keys[rem_n - 1];
        } else if (squeezed > 0) {
            insert_after = as_tray_host_key(AS_TRAY_ZONE_BAR, squeezed - 1);
        }
    } else if (res->target == AS_TRAY_DROP_OVERFLOW) {
        target_hidden = TRUE;
        int squeezed = as_menubar_tray_squeezed_count();
        int squeezed_rem = 0;
        for (int i = 0; i < squeezed; i++) {
            const wchar_t *k = as_tray_host_key(AS_TRAY_ZONE_BAR, i);
            if (k && _wcsicmp(k, res->drag_key) != 0) squeezed_rem++;
        }
        int hid_n = as_tray_host_hidden_count();
        for (int i = 0; i < hid_n && rem_n < AS_TRAY_MAX_ICONS; i++) {
            const wchar_t *k = as_tray_host_key(AS_TRAY_ZONE_HIDDEN, i);
            if (!k || !k[0]) continue;
            if (_wcsicmp(k, res->drag_key) == 0) continue;
            lstrcpynW(rem_keys[rem_n++], k, 160);
        }
        int hid_ins = res->overflow_insert_idx - squeezed_rem;
        if (hid_ins < 0) hid_ins = 0;
        if (hid_ins > rem_n) hid_ins = rem_n;
        if (hid_ins < rem_n) {
            insert_before = rem_keys[hid_ins];
        } else if (rem_n > 0) {
            insert_after = rem_keys[rem_n - 1];
        }
    } else {
        return;
    }

    AsConfig *edit = as_config_store_begin_edit();
    if (!edit) return;
    if (as_tray_layout_apply_drop(edit->menu_bar.tray_layout, &edit->menu_bar.tray_layout_count,
            AS_MAX_TRAY_LAYOUT, res->drag_key, target_hidden, insert_before, insert_after)) {
        as_config_store_commit_edit(FALSE);
        if (g_menu) SetTimer(g_menu, k_timer_config_debounce, k_config_debounce_ms, NULL);
        const AsConfig *cfg = as_config_store_get();
        as_tray_host_apply_layout(cfg->menu_bar.tray_layout, cfg->menu_bar.tray_layout_count,
            cfg->menu_bar.tray_new_icon_placement);
        if (!g_menu_fullscreen) as_menubar_commit_updates();
        as_tray_overflow_refresh(as_menubar_tray_squeezed_count());
        write_runtime_status();
        as_log_info("tray: drag committed target=%d hidden=%d bar_ins=%d ov_ins=%d",
            (int)res->target, target_hidden ? 1 : 0, res->bar_insert_idx, res->overflow_insert_idx);
    }
}

static void cancel_bar_tray_drag(void)
{
    if (g_tray_drag.phase == AS_TRAY_DRAG_IDLE) return;
    BOOL was_active = (g_tray_drag.phase == AS_TRAY_DRAG_ACTIVE);
    AsTrayDragResult res;
    as_tray_drag_cancel(&g_tray_drag, &res);
    if (g_menu) {
        KillTimer(g_menu, k_timer_tray_drag_poll);
        if (GetCapture() == g_menu) ReleaseCapture();
    }
    as_tray_host_cancel_pending_click();
    if (was_active) {
        apply_tray_drag_result(&res);
    }
}

static void cb_overflow_get_bar_geom(AsTrayDragGeom *out_geom, void *ctx)
{
    (void)ctx;
    as_menubar_get_tray_drag_geom(out_geom);
}

static void cb_overflow_drag_update(const AsTrayDragState *state, void *ctx)
{
    (void)ctx;
    update_tray_drag_visuals(state);
}

static void cb_overflow_drag_finish(const AsTrayDragResult *result, void *ctx)
{
    (void)ctx;
    apply_tray_drag_result(result);
}

static void cb_overflow_alt_rclick(AsTrayZone zone, int index, POINT screen_pt, void *ctx)
{
    (void)ctx;
    const wchar_t *key = as_tray_host_key(zone, index);
    if (!key || !key[0]) return;
    show_tray_alt_menu(key, zone == AS_TRAY_ZONE_HIDDEN, screen_pt);
}

/* Menu-bar tray icons / chevron. Returns TRUE when the event was consumed. */
static BOOL route_tray_mouse(HWND window, UINT message, LPARAM lparam)
{
    POINT pt = { GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam) };
    POINT spt = pt;
    ClientToScreen(window, &spt);

    if (message == WM_RBUTTONDOWN && g_tray_drag.phase == AS_TRAY_DRAG_ACTIVE) {
        cancel_bar_tray_drag();
        return TRUE;
    }

    if (message == WM_LBUTTONUP && g_tray_drag.phase != AS_TRAY_DRAG_IDLE) {
        if (g_tray_drag.phase == AS_TRAY_DRAG_ACTIVE) {
            AsTrayDragResult res;
            as_tray_drag_release(&g_tray_drag, &res);
            KillTimer(window, k_timer_tray_drag_poll);
            if (GetCapture() == window) ReleaseCapture();
            apply_tray_drag_result(&res);
            return TRUE;
        }
        /* Released before drag threshold: reset drag state BEFORE ReleaseCapture so
           WM_CAPTURECHANGED does not suppress our pending click synthesis. */
        BOOL alt_down = g_tray_drag.alt_down;
        wchar_t key[160];
        lstrcpynW(key, g_tray_drag.drag_key, ARRAYSIZE(key));
        as_tray_drag_reset(&g_tray_drag);
        if (GetCapture() == window) ReleaseCapture();

        AsTrayZone zone;
        int idx;
        if (as_tray_host_find_by_key(key, &zone, &idx) && zone == AS_TRAY_ZONE_BAR) {
            as_tray_host_zone_mouse_ex(AS_TRAY_ZONE_BAR, idx, WM_LBUTTONUP, spt, alt_down);
        }
        return TRUE;
    }

    if (message == WM_RBUTTONUP && g_tray_alt_rdown_key[0]) {
        wchar_t key[160];
        lstrcpynW(key, g_tray_alt_rdown_key, ARRAYSIZE(key));
        BOOL is_hidden = g_tray_alt_rdown_hidden;
        g_tray_alt_rdown_key[0] = 0;
        show_tray_alt_menu(key, is_hidden, spt);
        return TRUE;
    }

    RECT slot_rect = {0};
    int hit = as_menubar_hit(pt, &slot_rect);
    if (hit == AS_BAR_TRAY_CHEVRON) {
        if (message == WM_LBUTTONUP) {
            as_popup_menu_close();
            MapWindowPoints(window, NULL, (POINT *)&slot_rect, 2);
            as_tray_overflow_toggle(g_instance, slot_rect, as_menubar_tray_squeezed_count());
        }
        return TRUE;
    }
    if (hit < AS_BAR_TRAY_BASE) return FALSE;
    int bar_idx = as_menubar_tray_bar_index(hit);
    if (bar_idx < 0) return FALSE;
    const AsTrayIcon *icon = as_tray_host_zone_icon(AS_TRAY_ZONE_BAR, bar_idx);
    if (!icon) return FALSE;

    if (message == WM_LBUTTONDOWN) {
        as_popup_menu_close();
        as_tray_overflow_close();
        BOOL alt_down = (GetKeyState(VK_MENU) & 0x8000) != 0;
        as_menubar_get_tray_drag_geom(&g_tray_drag_base_geom);
        as_tray_drag_press(&g_tray_drag, AS_TRAY_DRAG_SRC_BAR, icon->serial, icon->key,
            as_menubar_tray_ltr_slot(hit), -1, alt_down, spt, GetTickCount64());
        as_tray_host_zone_mouse_ex(AS_TRAY_ZONE_BAR, bar_idx, WM_LBUTTONDOWN, spt, alt_down);
        SetCapture(window);
        return TRUE;
    }

    if (message == WM_RBUTTONDOWN) {
        if ((GetKeyState(VK_MENU) & 0x8000) != 0) {
            lstrcpynW(g_tray_alt_rdown_key, icon->key, ARRAYSIZE(g_tray_alt_rdown_key));
            g_tray_alt_rdown_hidden = FALSE;
            return TRUE;
        }
        g_tray_alt_rdown_key[0] = 0;
        as_popup_menu_close();
        as_tray_overflow_close();
        as_tray_host_zone_mouse_ex(AS_TRAY_ZONE_BAR, bar_idx, WM_RBUTTONDOWN, spt, FALSE);
        return TRUE;
    }

    if (message == WM_RBUTTONUP) {
        if ((GetKeyState(VK_MENU) & 0x8000) != 0) {
            show_tray_alt_menu(icon->key, FALSE, spt);
            return TRUE;
        }
        as_popup_menu_close();
        as_tray_overflow_close();
        as_tray_host_zone_mouse_ex(AS_TRAY_ZONE_BAR, bar_idx, WM_RBUTTONUP, spt, FALSE);
        return TRUE;
    }

    as_popup_menu_close();
    as_tray_overflow_close();
    as_tray_host_zone_mouse_ex(AS_TRAY_ZONE_BAR, bar_idx, message, spt, FALSE);
    return TRUE;
}

static void handle_menu_click(HWND window, LPARAM lparam)
{
    POINT pt = { GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam) };
    RECT slot_rect = {0};
    int slot = as_menubar_hit(pt, &slot_rect);
    if (slot < 0) return;

    switch (slot) {
    case AS_BAR_LOGO: {
        POINT anchor = { slot_rect.left, slot_rect.bottom + menu_px(2) };
        ClientToScreen(window, &anchor);
        show_logo_menu(anchor);
        break;
    }
    case AS_BAR_APP: {
        POINT anchor = { slot_rect.left, slot_rect.bottom + menu_px(2) };
        ClientToScreen(window, &anchor);
        show_front_app_menu(anchor);
        break;
    }
    case AS_BAR_FOCUS:
    case AS_BAR_BLUETOOTH: {
        POINT anchor = { (slot_rect.left + slot_rect.right) / 2, slot_rect.bottom + menu_px(4) };
        ClientToScreen(window, &anchor);
        g_menu_ctx.anchor = anchor;
        if (slot == AS_BAR_FOCUS) toggle_focus_now();
        else toggle_bluetooth_async();
        break;
    }
    case AS_BAR_BATTERY:
    case AS_BAR_INPUT:
    case AS_BAR_SETTINGS: {
        POINT anchor = { slot_rect.left, slot_rect.bottom + menu_px(2) };
        ClientToScreen(window, &anchor);
        if (slot == AS_BAR_BATTERY) show_battery_menu(anchor);
        else if (slot == AS_BAR_INPUT) show_input_menu(anchor);
        else show_settings_menu(anchor);
        break;
    }
    case AS_BAR_CLOCK: {
        POINT anchor = { (slot_rect.left + slot_rect.right) / 2, slot_rect.bottom };
        ClientToScreen(window, &anchor);
        as_panel_toggle_calendar(anchor);
        break;
    }
    default: {
        POINT anchor = { (slot_rect.left + slot_rect.right) / 2, slot_rect.bottom };
        ClientToScreen(window, &anchor);
        as_panel_toggle_control_center(anchor);
        break;
    }
    }
}

static BOOL resolve_effective_dark_theme(const AsConfig *cfg)
{
    if (cfg->general.theme == AS_THEME_DARK) return TRUE;
    if (cfg->general.theme == AS_THEME_LIGHT) return FALSE;

    DWORD light_theme = 1;
    DWORD bytes = sizeof(light_theme);
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
        L"AppsUseLightTheme", RRF_RT_REG_DWORD, NULL, &light_theme, &bytes);
    return !light_theme;
}

static uint64_t g_sample_start_commits;
static ULONGLONG g_sample_start_tick;
static AsAppearancePreview g_appearance_preview;

static BOOL has_preview(unsigned flag)
{
    return (g_appearance_preview.flags & flag) == flag;
}

static int effective_menu_height(const AsConfig *cfg)
{
    return has_preview(AS_PREVIEW_SIZE | AS_PREVIEW_MENU) ? g_appearance_preview.menu_height : cfg->menu_bar.height;
}

static int effective_dock_size(const AsConfig *cfg)
{
    return has_preview(AS_PREVIEW_SIZE | AS_PREVIEW_DOCK) ? g_appearance_preview.dock_size : cfg->dock.icon_size;
}

static double effective_dock_scale(const AsConfig *cfg)
{
    return has_preview(AS_PREVIEW_SIZE | AS_PREVIEW_DOCK) ? g_appearance_preview.dock_scale : cfg->dock.magnification_max_scale;
}

static AsDockPadding effective_dock_padding(const AsConfig *cfg)
{
    return has_preview(AS_PREVIEW_SIZE | AS_PREVIEW_DOCK) ? (AsDockPadding)g_appearance_preview.dock_padding : cfg->dock.padding;
}

static BOOL update_menubar_surface(const AsConfig *cfg, RECT menu_phys, BOOL force_luma)
{
    AsSurfaceEnv env;
    as_surface_env_query(&env, g_dark);
    if (!g_self_test_mode) {
        as_surface_env_request_luma(AS_SURFACE_SLOT_MENUBAR, menu_phys, g_menu, k_msg_surface_luma, force_luma);
        env.backdrop_luma = as_surface_env_luma(AS_SURFACE_SLOT_MENUBAR);
    }
    g_menu_surface_rect = menu_phys;
    return as_menubar_set_surface(has_preview(AS_PREVIEW_MENU) ?
        &g_appearance_preview.menu_bar : &cfg->appearance.menu_bar, &env);
}

static void refresh_menubar_surface(BOOL force_luma)
{
    const AsConfig *cfg = as_config_store_get();
    if (!g_menu || !cfg->menu_bar.enabled || IsRectEmpty(&g_menu_surface_rect)) return;
    if (update_menubar_surface(cfg, g_menu_surface_rect, force_luma) && !g_menu_fullscreen) {
        as_menubar_commit_updates();
    }
}

static int dock_reserve_dp(const AsConfig *cfg)
{
    AsDockMetrics m;
    as_dock_metrics(effective_dock_size(cfg), effective_dock_padding(cfg), effective_dock_scale(cfg), &m);
    return m.reserve;
}

static BOOL update_dock_surface(const AsConfig *cfg, RECT dock_band, BOOL force_luma)
{
    AsSurfaceEnv env;
    as_surface_env_query(&env, g_dark);
    if (!g_self_test_mode) {
        as_surface_env_request_luma(AS_SURFACE_SLOT_DOCK, dock_band, g_dock, k_msg_surface_luma, force_luma);
        env.backdrop_luma = as_surface_env_luma(AS_SURFACE_SLOT_DOCK);
    }
    g_dock_surface_rect = dock_band;
    return as_dock_view_set_surface(has_preview(AS_PREVIEW_DOCK) ?
        &g_appearance_preview.dock : &cfg->appearance.dock, &env);
}

static void refresh_dock_surface(BOOL force_luma)
{
    const AsConfig *cfg = as_config_store_get();
    if (!g_dock || IsRectEmpty(&g_dock_surface_rect)) return;
    if (update_dock_surface(cfg, g_dock_surface_rect, force_luma) && !g_dock_fullscreen) {
        as_dock_view_commit_surface();
    }
}

static void position_bars(void)
{
    if (!g_menu || !g_dock) return;
    if (is_all_bars_fullscreen()) return;

    const AsConfig *cfg = as_config_store_get();

    POINT cursor = {0, 0};
    GetCursorPos(&cursor);

    AsMonitorDesc menu_desc = {0};
    AsMonitorDesc dock_desc = {0};
    if (!as_monitor_resolve(cfg->menu_bar.monitor, cursor, g_menubar_monitor, &menu_desc)) return;
    if (!as_monitor_resolve(cfg->dock.monitor, cursor, g_dock_monitor, &dock_desc)) return;

    BOOL menu_mon_changed = (g_menubar_monitor != NULL && g_menubar_monitor != menu_desc.handle);
    BOOL dock_mon_changed = (g_dock_monitor != NULL && g_dock_monitor != dock_desc.handle);
    g_menubar_monitor = menu_desc.handle;
    g_dock_monitor = dock_desc.handle;

    /* Independent Per-Monitor DPI V2: primary 150% & secondary 100% never cross-contaminate (PRD F-AC1) */
    g_menu_dpi = menu_desc.dpi ? menu_desc.dpi : USER_DEFAULT_SCREEN_DPI;
    g_dock_dpi = dock_desc.dpi ? dock_desc.dpi : USER_DEFAULT_SCREEN_DPI;
    g_dark = resolve_effective_dark_theme(cfg);
    as_notes_panel_set_theme(g_dark);
    as_notes_quick_set_theme(g_dark);
    AsSurfaceEnv surface_env;
    as_surface_env_query(&surface_env, g_dark);
    AsColor accent = surface_env.system_accent;
    as_surface_parse_hex_color(cfg->appearance.accent_color, &accent);
    as_render_set_ui_accent(accent);

    as_menubar_configure_from_config(&cfg->menu_bar);
    as_dock_view_configure(
        effective_dock_size(cfg),
        cfg->dock.magnification_enabled,
        effective_dock_scale(cfg),
        cfg->dock.magnification_range,
        effective_dock_padding(cfg),
        cfg->dock.show_running_indicator,
        cfg->dock.auto_hide,
        cfg->dock.badges,
        cfg->dock.badge_style,
        cfg->dock.badge_bounce);

    int menu_h_px = menu_px(effective_menu_height(cfg));
    int menu_gap = cfg->menu_bar.floating ? menu_px(8) : 0;
    as_menubar_set_floating(cfg->menu_bar.floating);
    int dock_reserve_px = dock_px(dock_reserve_dp(cfg));

    RECT menu_rect = menu_desc.work;
    RECT dock_rect = as_taskbar_is_hidden() ? dock_desc.bounds : dock_desc.work;

    if (g_reserve_bars) {
        BOOL top_ok = TRUE, bottom_ok = TRUE;
        if (!g_menu_fullscreen) {
            if (cfg->menu_bar.enabled) {
                if (menu_mon_changed) as_appbar_remove_window(g_menu);
                menu_rect = as_appbar_reserve(g_menu, g_bar_notification, ABE_TOP, menu_desc.bounds, menu_h_px + menu_gap, &top_ok);
            } else {
                as_appbar_remove_window(g_menu);
            }
        }

        /* PRD 2.3 #2: When Dock auto-hide is enabled, do NOT reserve bottom work area */
        if (!g_dock_fullscreen) {
            if (!cfg->dock.auto_hide) {
                if (dock_mon_changed) as_appbar_remove_window(g_dock);
                dock_rect = as_appbar_reserve(g_dock, g_bar_notification, ABE_BOTTOM, dock_desc.bounds, dock_reserve_px, &bottom_ok);
            } else {
                as_appbar_remove_window(g_dock);
                dock_rect = as_taskbar_is_hidden() ? dock_desc.bounds : dock_desc.work;
            }
        }

        if (!g_menu_fullscreen && !g_dock_fullscreen &&
            cfg->menu_bar.enabled && !cfg->dock.auto_hide && !top_ok && !bottom_ok) {
            g_reserve_bars = FALSE;
        }
    }

    BOOL need_follow_timer = !g_self_test_mode &&
        ((cfg->menu_bar.enabled && cfg->menu_bar.monitor == AS_MONITOR_CURSOR) ||
         (cfg->dock.monitor == AS_MONITOR_CURSOR));
    if (need_follow_timer) {
        SetTimer(g_menu, k_timer_monitor_follow, k_monitor_follow_ms, NULL);
    } else if (g_menu) {
        KillTimer(g_menu, k_timer_monitor_follow);
    }

    if (!g_menu_fullscreen) {
        if (cfg->menu_bar.enabled) {
            RECT menu_phys = {menu_rect.left + menu_gap, menu_rect.top + menu_gap,
                menu_rect.right - menu_gap, menu_rect.top + menu_gap + menu_h_px};
            menu_phys = as_monitor_clamp_rect(menu_phys, menu_desc.bounds);
            as_menubar_refresh_clock_and_battery();
            as_tray_ui_set_theme(g_dark, g_menu_dpi);
            as_tray_host_set_bar_rect(menu_phys);
            update_menubar_surface(cfg, menu_phys, FALSE);
            as_menubar_layout(menu_phys, g_menu_dpi, g_dark, TRUE);
            if (!g_self_test_mode && !IsWindowVisible(g_menu)) {
                ShowWindow(g_menu, SW_SHOWNOACTIVATE);
                if (cfg->menu_bar.floating) as_menubar_commit_updates();
            }
        } else if (!g_self_test_mode) {
            as_menubar_hide_backdrop();
            ShowWindow(g_menu, SW_HIDE);
        }
    }

    if (!g_dock_fullscreen) {
        BOOL sys_anim = TRUE;
        SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &sys_anim, 0);
        BOOL animate = !cfg->general.disable_animations && sys_anim;
        as_menubar_set_animations_enabled(animate);
        dock_rect = as_monitor_clamp_rect(dock_rect, dock_desc.bounds);
        RECT dock_band = dock_rect;
        dock_band.top = dock_band.bottom - dock_reserve_px;
        update_dock_surface(cfg, dock_band, FALSE);
        as_dock_view_layout(g_dock, &dock_rect, g_dock_dpi, g_dark, animate);

        if (cfg->dock.auto_hide) {
            arm_autohide_if_needed();
        } else {
            cancel_autohide_timer();
        }
    }

    as_render_trim_memory();
}

/* Merge active tray icons with persisted trayLayout and update tray_host order tables */
static void sync_tray_layout(BOOL persist_merge)
{
    if (g_self_test_mode) return;
    const AsConfig *cfg = as_config_store_get();
    if (!as_tray_host_is_running()) {
        as_tray_host_apply_layout(cfg->menu_bar.tray_layout, cfg->menu_bar.tray_layout_count,
            cfg->menu_bar.tray_new_icon_placement);
        return;
    }

    AsTrayRunningInfo *running = (AsTrayRunningInfo *)calloc(AS_TRAY_MAX_ICONS, sizeof(AsTrayRunningInfo));
    int run_n = running ? as_tray_host_collect_running(running, AS_TRAY_MAX_ICONS) : 0;
    if (persist_merge && run_n > 0) {
        char today[12];
        as_tray_today_ymd(today, sizeof(today));
        AsTrayLayoutItem *tmp = (AsTrayLayoutItem *)calloc(AS_MAX_TRAY_LAYOUT, sizeof(AsTrayLayoutItem));
        if (tmp) {
            int tmp_n = cfg->menu_bar.tray_layout_count;
            if (tmp_n > 0) memcpy(tmp, cfg->menu_bar.tray_layout, (size_t)tmp_n * sizeof(AsTrayLayoutItem));
            if (as_tray_layout_merge(tmp, &tmp_n, AS_MAX_TRAY_LAYOUT,
                    cfg->menu_bar.tray_new_icon_placement, running, run_n, today)) {
                AsConfig *edit = as_config_store_begin_edit();
                if (edit) {
                    if (tmp_n > 0) memcpy(edit->menu_bar.tray_layout, tmp, (size_t)tmp_n * sizeof(AsTrayLayoutItem));
                    edit->menu_bar.tray_layout_count = tmp_n;
                    as_config_store_commit_edit(FALSE);
                    if (g_menu) SetTimer(g_menu, k_timer_config_debounce, k_config_debounce_ms, NULL);
                }
            }
            free(tmp);
        }
    }
    free(running);

    cfg = as_config_store_get();
    as_tray_host_apply_layout(cfg->menu_bar.tray_layout, cfg->menu_bar.tray_layout_count,
        cfg->menu_bar.tray_new_icon_placement);
}

/* Menu-bar tray host: on when the menu bar and menuBar.trayIcons are both on */
static void sync_tray_host(void)
{
    if (g_self_test_mode || !g_menu) return;
    const AsConfig *cfg = as_config_store_get();
    BOOL want = cfg->menu_bar.enabled && cfg->menu_bar.tray_icons;
    if (want && !as_tray_host_is_running()) {
        as_tray_host_apply_layout(cfg->menu_bar.tray_layout, cfg->menu_bar.tray_layout_count,
            cfg->menu_bar.tray_new_icon_placement);
        if (!as_tray_host_start(g_instance, g_menu, k_msg_tray_changed)) {
            as_log_warn("Menu-bar tray host failed to start");
        }
    } else if (!want && as_tray_host_is_running()) {
        as_tray_host_stop();
    } else if (want) {
        sync_tray_layout(TRUE);
    }
    write_runtime_status();
}

/* Work-area guard: maximized windows must sit between the menu bar and the
   Dock. If Explorer lost our reservation (restart, display change, another
   shell component), drop and re-register the AppBars. */
static ULONGLONG g_last_workarea_fix;

static void verify_work_area(void)
{
    if (g_self_test_mode || !g_menu || !g_reserve_bars || is_all_bars_fullscreen()) return;
    const AsConfig *cfg = as_config_store_get();
    BOOL bad = FALSE;
    MONITORINFO mi;

    if (cfg->menu_bar.enabled && !g_menu_fullscreen && g_menubar_monitor) {
        memset(&mi, 0, sizeof(mi));
        mi.cbSize = sizeof(mi);
        if (GetMonitorInfoW(g_menubar_monitor, &mi) &&
            mi.rcWork.top < mi.rcMonitor.top + menu_px(effective_menu_height(cfg)) + (cfg->menu_bar.floating ? menu_px(8) : 0) - 1) {
            bad = TRUE;
        }
    }
    if (!cfg->dock.auto_hide && !g_dock_fullscreen && g_dock_monitor) {
        memset(&mi, 0, sizeof(mi));
        mi.cbSize = sizeof(mi);
        if (GetMonitorInfoW(g_dock_monitor, &mi) &&
            mi.rcWork.bottom > mi.rcMonitor.bottom - dock_px(dock_reserve_dp(cfg)) + 1) {
            bad = TRUE;
        }
    }
    if (!bad) return;

    ULONGLONG now = GetTickCount64();
    if (now - g_last_workarea_fix < 10000) return;
    g_last_workarea_fix = now;
    as_log_warn("Work area lost the menu bar / Dock reservation; re-registering AppBars");
    as_appbar_remove_all();
    position_bars();
}

static void render_appearance_preview(unsigned flags)
{
    if (flags & AS_PREVIEW_SIZE) {
        position_bars();
    } else {
        if (flags & AS_PREVIEW_MENU) refresh_menubar_surface(FALSE);
        if (flags & AS_PREVIEW_DOCK) refresh_dock_surface(FALSE);
    }
}

static unsigned clear_appearance_preview(void)
{
    unsigned flags = g_appearance_preview.flags;
    g_appearance_preview.flags = 0;
    if (flags && g_menu) KillTimer(g_menu, k_timer_appearance_preview);
    return flags;
}

static BOOL valid_settings_sender(HWND sender)
{
    wchar_t cls[64];
    if (!sender || !GetClassNameW(sender, cls, ARRAYSIZE(cls)) || wcscmp(cls, AS_SETTINGS_PANEL_CLASS) != 0) return FALSE;
    DWORD pid = 0;
    GetWindowThreadProcessId(sender, &pid);
    wchar_t own[AS_PATH_CAP], remote[AS_PATH_CAP];
    DWORD remote_len = ARRAYSIZE(remote), own_len = GetModuleFileNameW(NULL, own, ARRAYSIZE(own));
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return 0;
    BOOL valid = QueryFullProcessImageNameW(process, 0, remote, &remote_len);
    CloseHandle(process);
    return valid && own_len && own_len < ARRAYSIZE(own) && _wcsicmp(own, remote) == 0;
}

static LRESULT handle_settings_tray_icon(HWND sender, const COPYDATASTRUCT *copy)
{
    AsSettingsTrayIconRequest req;
    if (copy->cbData != sizeof(req) || !copy->lpData || !valid_settings_sender(sender)) return 0;
    memcpy(&req, copy->lpData, sizeof(req));
    if (!req.key[0] || req.key[ARRAYSIZE(req.key) - 1]) return 0;
    const AsTrayIcon *entry = as_tray_host_icon_by_key(req.key);
    return entry ? (LRESULT)(ULONG_PTR)as_tray_host_display_icon(entry) : 0;
}

static LRESULT handle_appearance_preview(HWND sender, const COPYDATASTRUCT *copy)
{
    AsAppearancePreview preview;
    if (!as_settings_preview_decode(copy->lpData, copy->cbData, &preview) || !valid_settings_sender(sender)) return 0;
    unsigned flags = g_appearance_preview.flags | preview.flags;
    BOOL changed = memcmp(&g_appearance_preview, &preview, sizeof(preview)) != 0;
    g_appearance_preview = preview;
    SetTimer(g_menu, k_timer_appearance_preview, 2000, NULL);
    if (changed) render_appearance_preview(flags);
    return 1;
}

static BOOL snapshot_existing_shortcuts(void)
{
    if (g_self_test_mode) return FALSE;
    AsConfig *cfg = as_config_store_begin_edit();
    BOOL changed = FALSE;
    for (int i = 0; i < cfg->dock.pinned_count; i++) {
        BOOL copied;
        if (as_pin_prepare_shortcut(&cfg->dock.pinned[i], &copied) && copied) changed = TRUE;
    }
    if (changed) as_config_store_commit_edit(TRUE);
    return changed;
}

static void apply_reloaded_config(void)
{
    clear_appearance_preview();
    BOOL shortcuts_changed = snapshot_existing_shortcuts();
    const AsConfig *cfg = as_config_store_get();
    as_autostart_sync(cfg->general.start_on_boot, g_self_test_mode);
    as_apps_invalidate_pin_cache();

    if (cfg->launchpad.show_all_shortcuts != g_last_show_all_shortcuts) {
        g_last_show_all_shortcuts = cfg->launchpad.show_all_shortcuts;
        as_catalog_refresh(g_last_show_all_shortcuts);
        save_catalog_cache_current(g_last_show_all_shortcuts);
    }

    if (!g_self_test_mode) {
        if (_stricmp(cfg->spotlight.hotkey, g_last_spotlight_hotkey_cfg) != 0 ||
            _stricmp(cfg->launchpad.hotkey, g_last_launchpad_hotkey_cfg) != 0 ||
            _stricmp(cfg->notes.hotkey, g_last_notes_hotkey_cfg) != 0) {
            g_hotkey_warned = FALSE;
            register_shell_hotkeys(FALSE);
        }
        if (cfg->spotlight.search_files != g_last_file_search_enabled ||
            cfg->spotlight.search_depth != g_last_file_search_depth ||
            cfg->spotlight.max_index_entries != g_last_file_max_entries) {
            g_last_file_search_enabled = cfg->spotlight.search_files;
            g_last_file_search_depth = cfg->spotlight.search_depth;
            g_last_file_max_entries = cfg->spotlight.max_index_entries;
            schedule_file_index_refresh_async();
        }
    }

    if (!g_self_test_mode) {
        if (cfg->general.hide_system_taskbar) {
            g_reserve_bars = as_taskbar_acquire_autohide() && g_bar_notification != 0;
        } else {
            /* Live off: restore the Windows taskbar immediately, but keep
             * AquaShell menu/dock AppBar reservations so maximized windows
             * do not jump under the menu bar. */
            as_recovery_restore();
            g_reserve_bars = (g_bar_notification != 0);
        }
    }

    configure_attention();
    sync_tray_host();

    if (!is_all_bars_fullscreen()) {
        AsDockChange change = as_apps_refresh_dock_items(&g_items, &g_item_count);
        if (shortcuts_changed || change == AS_DOCK_LAYOUT_CHANGED) {
            as_dock_view_set_items(g_items, g_item_count);
        } else if (change == AS_DOCK_INDICATORS_CHANGED) {
            as_dock_view_refresh_indicators(g_items, g_item_count);
        }
        check_bounces_after_refresh();
        position_bars();
        as_tray_overflow_refresh(as_menubar_tray_squeezed_count());
    }
}

static void apply_menu_fullscreen(BOOL fullscreen)
{
    if (g_menu_fullscreen == fullscreen) return;
    g_menu_fullscreen = fullscreen;

    if (fullscreen) {
        if (g_menu) KillTimer(g_menu, k_timer_menu_fs_exit);
        g_menu_fs_exit_armed = FALSE;
        cancel_bar_tray_drag();
        as_tray_drag_pill_hide();
        as_tray_overflow_close();
        as_popup_menu_close();
        as_confirm_dialog_close();
        /* PRD 10.1 #1: Strip HWND_TOPMOST BEFORE hiding, then release AppBar */
        as_menubar_set_topmost(FALSE, TRUE);
        as_appbar_remove_window(g_menu);
    } else {
        position_bars();
        if (!g_self_test_mode && g_menu && as_config_store_get()->menu_bar.enabled) {
            ShowWindow(g_menu, SW_SHOWNOACTIVATE);
        }
    }
}

static void apply_dock_fullscreen(BOOL fullscreen)
{
    if (g_dock_fullscreen == fullscreen) return;
    g_dock_fullscreen = fullscreen;

    if (fullscreen) {
        if (g_menu) KillTimer(g_menu, k_timer_dock_fs_exit);
        g_dock_fs_exit_armed = FALSE;
        cancel_autohide_timer();
        as_popup_menu_close();
        as_confirm_dialog_close();
        as_dock_view_cancel_drag(g_dock);
        /* PRD 10.1 #1: Strip HWND_TOPMOST BEFORE hiding, then release AppBar */
        as_dock_view_set_topmost(FALSE, TRUE);
        as_appbar_remove_window(g_dock);
    } else {
        position_bars();
        if (!g_self_test_mode && g_dock) {
            ShowWindow(g_dock, SW_SHOWNOACTIVATE);
            as_dock_view_commit_surface();
        }
    }
}

static void apply_fullscreen_state(BOOL fullscreen)
{
    apply_menu_fullscreen(fullscreen);
    apply_dock_fullscreen(fullscreen);
}

static BOOL detect_monitor_fullscreen(HMONITOR mon, BOOL *abn_hint)
{
    HMONITOR target = (mon && as_monitor_is_valid(mon)) ? mon : primary_shell_monitor();
    if (as_fullscreen_detect_foreground(target)) return TRUE;
    if (abn_hint && *abn_hint) {
        HWND fg = GetForegroundWindow();
        if (fg && fg != GetShellWindow() && fg != GetDesktopWindow() && !IsIconic(fg)) {
            HMONITOR fg_mon = MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST);
            if (fg_mon == target && as_fullscreen_is_window_fullscreen(fg, target, FALSE)) {
                return TRUE;
            }
        }
        *abn_hint = FALSE;
    }
    return FALSE;
}

static void evaluate_fullscreen_immediate(void)
{
    if (g_self_test_mode) return;
    HMONITOR menu_mon = (g_menubar_monitor && as_monitor_is_valid(g_menubar_monitor))
        ? g_menubar_monitor : primary_shell_monitor();
    HMONITOR dock_mon = (g_dock_monitor && as_monitor_is_valid(g_dock_monitor))
        ? g_dock_monitor : primary_shell_monitor();

    BOOL menu_fs = detect_monitor_fullscreen(menu_mon, &g_abn_menu_fs_hint);
    BOOL dock_fs = (dock_mon == menu_mon)
        ? menu_fs
        : detect_monitor_fullscreen(dock_mon, &g_abn_dock_fs_hint);

    if (menu_fs) {
        if (g_menu && g_menu_fs_exit_armed) {
            KillTimer(g_menu, k_timer_menu_fs_exit);
            g_menu_fs_exit_armed = FALSE;
        }
        apply_menu_fullscreen(TRUE);
    } else if (g_menu_fullscreen && g_menu && !g_menu_fs_exit_armed) {
        g_menu_fs_exit_armed = TRUE;
        SetTimer(g_menu, k_timer_menu_fs_exit, k_fullscreen_exit_delay_ms, NULL);
    }

    if (dock_fs) {
        if (g_menu && g_dock_fs_exit_armed) {
            KillTimer(g_menu, k_timer_dock_fs_exit);
            g_dock_fs_exit_armed = FALSE;
        }
        apply_dock_fullscreen(TRUE);
    } else if (g_dock_fullscreen && g_menu && !g_dock_fs_exit_armed) {
        g_dock_fs_exit_armed = TRUE;
        SetTimer(g_menu, k_timer_dock_fs_exit, k_fullscreen_exit_delay_ms, NULL);
    }
}

static void queue_fullscreen_check(void)
{
    if (!g_menu || g_fullscreen_check_queued) return;
    g_fullscreen_check_queued = TRUE;
    PostMessageW(g_menu, k_msg_fullscreen_check, 0, 0);
}

static void refresh_foreground_app(void)
{
    wchar_t current[128];
    lstrcpynW(current, as_menubar_active_app(), ARRAYSIZE(current));
    if (as_apps_refresh_active_name(current, ARRAYSIZE(current))) {
        as_menubar_set_active_app(current);
    }
}

static void sync_dock_windows_now(void)
{
    if (as_dock_view_is_dragging()) return;
    AsDockChange change = as_apps_refresh_dock_items(&g_items, &g_item_count);
    if (change == AS_DOCK_LAYOUT_CHANGED) {
        as_dock_view_set_items(g_items, g_item_count);
        if (!g_dock_fullscreen) position_bars();
    } else if (change == AS_DOCK_INDICATORS_CHANGED) {
        as_dock_view_refresh_indicators(g_items, g_item_count);
    }
    check_bounces_after_refresh();
}

/* ---- New-message attention (shared by the tray and the Dock) ---- */

static void configure_attention(void)
{
    const AsConfig *cfg = as_config_store_get();
    as_tray_host_set_attention_style(cfg->menu_bar.tray_attention_style);
    UINT mask = 0;
    if (cfg->dock.badge_source_tray) mask |= AS_ATT_SRC_TRAY;
    if (cfg->dock.badge_source_flash) mask |= AS_ATT_SRC_FLASH;
    if (cfg->dock.badge_source_overlay) mask |= AS_ATT_SRC_OVERLAY;
    if (cfg->dock.badge_source_title) mask |= AS_ATT_SRC_TITLE;
    as_attention_configure(mask, cfg->dock.badge_alias_from, cfg->dock.badge_alias_to, cfg->dock.badge_alias_count,
        cfg->menu_bar.tray_attention_ignore, cfg->menu_bar.tray_attention_ignore_count);
}

static void post_attention_changed(void)
{
    if (!g_menu || g_attention_posted) return;
    g_attention_posted = PostMessageW(g_menu, k_msg_attention_changed, 0, 0);
}

static void ensure_attention_timer(void)
{
    if (!g_menu) return;
    BOOL need = as_attention_needs_tick(GetTickCount64());
    if (need && !g_attention_timer_on) {
        g_attention_timer_on = SetTimer(g_menu, k_timer_attention, k_attention_tick_ms, NULL) != 0;
    } else if (!need && g_attention_timer_on) {
        KillTimer(g_menu, k_timer_attention);
        g_attention_timer_on = FALSE;
    }
}

static void exe_basename_utf8(const wchar_t *path, char *out, int cap)
{
    const wchar_t *base = path ? path : L"";
    for (const wchar_t *p = base; *p; p++) {
        if (*p == L'\\' || *p == L'/') base = p + 1;
    }
    out[0] = 0;
    WideCharToMultiByte(CP_UTF8, 0, base, -1, out, cap, NULL, NULL);
    out[cap - 1] = 0;
}

/* Log once per app when a signal has no Dock icon to show on (helps badgeAliases) */
static void log_unmatched_attention(void)
{
    static wchar_t s_logged[16][64];
    static int s_logged_count;
    AsAttentionEntryInfo entries[32];
    int n = as_attention_snapshot(entries, ARRAYSIZE(entries));
    if (n > (int)ARRAYSIZE(entries)) n = (int)ARRAYSIZE(entries);
    for (int i = 0; i < n; i++) {
        BOOL matched = FALSE;
        for (int k = 0; k < g_item_count && !matched; k++) {
            if (g_items[k].is_internal || g_items[k].is_trash) continue;
            AsAppIdentity item_id;
            as_apps_dock_item_identity(&g_items[k], &item_id);
            matched = (entries[i].source == AS_ATT_SRC_TRAY)
                ? as_attention_match(&entries[i].id, &item_id)
                : as_attention_match_strict(&entries[i].id, &item_id);
        }
        if (matched) continue;
        const wchar_t *base = wcsrchr(entries[i].id.exe_path, L'\\');
        base = base ? base + 1 : entries[i].id.exe_path;
        BOOL already = FALSE;
        for (int k = 0; k < s_logged_count; k++) if (_wcsicmp(s_logged[k], base) == 0) { already = TRUE; break; }
        if (already) continue;
        if (s_logged_count < (int)ARRAYSIZE(s_logged)) lstrcpynW(s_logged[s_logged_count++], base, 64);
        char exe8[96];
        exe_basename_utf8(entries[i].id.exe_path, exe8, sizeof(exe8));
        as_log_info("attention: no dock match for %s", exe8[0] ? exe8 : "-");
    }
}

static void on_attention_changed(BOOL tray_update_pending)
{
    g_attention_posted = FALSE;
    ensure_attention_timer();
    UINT gen = as_attention_generation();
    if (gen == g_attention_seen_gen) return;
    g_attention_seen_gen = gen;
    if (!tray_update_pending) {
        as_tray_host_refresh_attention();
        if (!g_menu_fullscreen) as_menubar_commit_updates();
        as_tray_overflow_refresh(as_menubar_tray_squeezed_count());
    }
    AsDockChange change = as_apps_refresh_badges(&g_items, &g_item_count);
    if (change == AS_DOCK_INDICATORS_CHANGED) {
        as_dock_view_refresh_badges(g_items, g_item_count);
        for (int i = 0; i < g_item_count; i++) {
            if (g_items[i].badge_count <= 0 && !g_items[i].badge_dot) continue;
            char exe8[96];
            exe_basename_utf8(g_items[i].exe_path, exe8, sizeof(exe8));
            as_log_info("attention: dock badge [%d] exe=%s count=%d dot=%d", i, exe8[0] ? exe8 : "-",
                g_items[i].badge_count, g_items[i].badge_dot ? 1 : 0);
        }
    }
    log_unmatched_attention();
}

static void attention_check_foreground(void)
{
    HWND fg = GetForegroundWindow();
    if (!fg) return;
    HWND root = GetAncestor(fg, GA_ROOTOWNER);
    if (!root) root = fg;
    /* A tray click that only pops a menu activates a hidden owner window: not "opened" */
    if (!as_apps_is_user_window(root)) return;
    AsAppIdentity id;
    if (!as_apps_identity_for_window(root, &id)) return;
    as_dock_view_acknowledge_badge(&id);
    if (as_attention_on_foreground(&id, GetTickCount64())) post_attention_changed();
}

static BOOL title_badges_enabled_for(const AsAppIdentity *id)
{
    const AsConfig *cfg = as_config_store_get();
    if (!cfg->dock.badge_source_title || !id->exe_path[0]) return FALSE;
    const wchar_t *base = wcsrchr(id->exe_path, L'\\');
    base = base ? base + 1 : id->exe_path;
    for (int i = 0; i < cfg->dock.badge_title_app_count; i++) {
        if (_wcsicmp(base, cfg->dock.badge_title_apps[i]) == 0) return TRUE;
    }
    return FALSE;
}

static void attention_check_title(HWND hwnd)
{
    if (!hwnd || !IsWindow(hwnd) || GetAncestor(hwnd, GA_ROOT) != hwnd) return;
    AsAppIdentity id;
    if (!as_apps_identity_for_window(hwnd, &id) || !title_badges_enabled_for(&id)) return;
    wchar_t title[256];
    title[0] = 0;
    GetWindowTextW(hwnd, title, ARRAYSIZE(title));
    if (as_attention_on_title(hwnd, &id, title, GetTickCount64())) post_attention_changed();
}

#ifndef HSHELL_RUDEAPPACTIVATED
#define HSHELL_RUDEAPPACTIVATED 0x8004
#endif
#ifndef HSHELL_FLASH
#define HSHELL_FLASH 0x8006
#endif

static void on_shell_hook(WPARAM code, HWND hwnd)
{
    switch (code) {
    case HSHELL_FLASH: {
        if (!hwnd || !IsWindow(hwnd)) break;
        HWND root = GetAncestor(hwnd, GA_ROOTOWNER);
        if (!root) root = hwnd;
        HWND fg = GetForegroundWindow();
        HWND fg_root = fg ? GetAncestor(fg, GA_ROOTOWNER) : NULL;
        if (fg == hwnd || fg == root || fg_root == root) break;
        AsAppIdentity id;
        if (!as_apps_identity_for_window(root, &id)) break;
        if (as_attention_on_flash(root, &id, GetTickCount64())) post_attention_changed();
        break;
    }
    case HSHELL_WINDOWACTIVATED:
    case HSHELL_RUDEAPPACTIVATED:
        attention_check_foreground();
        break;
    case HSHELL_WINDOWDESTROYED:
        if (as_attention_on_window_destroyed(hwnd)) post_attention_changed();
        break;
    case HSHELL_WINDOWCREATED:
    case HSHELL_REDRAW:
        attention_check_title(hwnd);
        break;
    default:
        break;
    }
}

static void on_taskband_overlay(HWND app, BOOL icon_present)
{
    AsAppIdentity id;
    if (!as_apps_identity_for_window(app, &id)) return;
    if (as_attention_on_overlay(app, &id, icon_present, GetTickCount64())) post_attention_changed();
}

static void on_taskband_overlay_desc(HWND app, const wchar_t *desc)
{
    AsAppIdentity id;
    if (!as_apps_identity_for_window(app, &id)) return;
    if (as_attention_on_overlay_desc(app, &id, desc, GetTickCount64())) post_attention_changed();
}

static void CALLBACK on_location_event(HWINEVENTHOOK hook, DWORD event, HWND window,
    LONG object, LONG child, DWORD thread, DWORD time)
{
    (void)hook; (void)event; (void)child; (void)thread; (void)time;
    if (object != OBJID_WINDOW || !window) return;
    if (window == g_menu || window == g_dock) return;
    if (window == GetForegroundWindow()) {
        queue_fullscreen_check();
    }
}

static DWORD WINAPI shell_repair_thread(LPVOID param)
{
    BOOL restart = (BOOL)(INT_PTR)param;
    as_recovery_run_cli(restart);
    if (g_menu) PostMessageW(g_menu, k_msg_repair_done, (WPARAM)restart, 0);
    return 0;
}

static void restore_surface_positions_after_explorer(void)
{
    as_appbar_remove_all();
    if (!is_all_bars_fullscreen()) position_bars();
}

static LRESULT CALLBACK shell_wnd_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
    if (g_shellhook_msg && message == g_shellhook_msg && window == g_menu) {
        on_shell_hook(wparam, (HWND)lparam);
        return 0;
    }
    if (g_taskbar_created && message == g_taskbar_created && window == g_menu) {
        as_taskbar_on_taskbar_created();
        /* A real TaskbarCreated (Explorer restart) wipes every AppBar; re-register
           the menu bar / Dock. Ignore the ones AquaShell's tray host broadcasts. */
        if (!as_tray_host_own_broadcast_active() && !g_self_test_mode) {
            as_log_info("TaskbarCreated: re-registering menu bar / Dock AppBars");
            restore_surface_positions_after_explorer();
        }
        return 0;
    }
    if (g_bar_notification && message == g_bar_notification) {
        if (wparam == ABN_POSCHANGED && g_menu && !is_all_bars_fullscreen()) {
            PostMessageW(g_menu, k_msg_bars_changed, 0, 0);
        } else if (wparam == ABN_FULLSCREENAPP) {
            if (window == g_dock) g_abn_dock_fs_hint = (lparam != 0);
            else g_abn_menu_fs_hint = (lparam != 0);
            evaluate_fullscreen_immediate();
        }
        return 0;
    }

    switch (message) {
    case WM_COPYDATA:
        if (window == g_menu && lparam) {
            const COPYDATASTRUCT *copy = (const COPYDATASTRUCT *)lparam;
            if (copy->dwData == AS_APPEARANCE_COPYDATA) return handle_appearance_preview((HWND)wparam, copy);
            if (copy->dwData == AS_TRAY_ICON_COPYDATA) return handle_settings_tray_icon((HWND)wparam, copy);
            if (copy->dwData == AS_NOTES_OPEN_COPYDATA) {
                HWND sender = (HWND)wparam;
                if (!sender || sender != FindWindowW(AS_SPOTLIGHT_PANEL_CLASS, NULL) ||
                    !copy->lpData || copy->cbData < 2 || copy->cbData > sizeof(g_note_to_open)) return FALSE;
                const char *id = (const char *)copy->lpData;
                if (memchr(id, 0, copy->cbData) != id + copy->cbData - 1) return FALSE;
                memcpy(g_note_to_open, id, copy->cbData);
                return PostMessageW(g_menu, k_msg_open_note, 0, 0);
            }
            return handle_launchpad_dock_request((HWND)wparam, copy);
        }
        return 0;
    case k_msg_open_note:
        if (window == g_menu && g_note_to_open[0]) {
            char id[sizeof(g_note_to_open)];
            memcpy(id, g_note_to_open, sizeof(id));
            g_note_to_open[0] = 0;
            as_notes_panel_open(g_instance, g_dark, id);
        }
        return 0;
    case WM_NCHITTEST:
        if (window == g_dock) {
            POINT pt = { GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam) };
            ScreenToClient(window, &pt);
            return as_dock_view_nchit(pt.x, pt.y) ? HTCLIENT : HTTRANSPARENT;
        }
        return HTCLIENT;
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_ACTIVATE:
        as_appbar_notify_activate(window);
        return 0;
    case WM_WINDOWPOSCHANGED:
        as_appbar_notify_pos_changed(window);
        break;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(window, &ps);
        EndPaint(window, &ps);
        return 0;
    }
    case WM_DISPLAYCHANGE:
        if (window == g_menu) {
            BOOL topology_changed = FALSE;
            if (g_menubar_monitor && !as_monitor_is_valid(g_menubar_monitor)) {
                g_menubar_monitor = NULL;
                topology_changed = TRUE;
            }
            if (g_dock_monitor && !as_monitor_is_valid(g_dock_monitor)) {
                g_dock_monitor = NULL;
                topology_changed = TRUE;
            }
            if (topology_changed) {
                as_log_info("Display unplugged/changed; returning shell bars to valid monitor");
                as_appbar_remove_all();
            }
            evaluate_fullscreen_immediate();
            if (!is_all_bars_fullscreen()) position_bars();
            as_taskbar_on_taskbar_created();
        }
        return 0;
    case WM_DPICHANGED:
        if (window == g_menu || window == g_dock) {
            if (!is_all_bars_fullscreen()) position_bars();
        }
        return 0;
    case WM_SETTINGCHANGE:
    case k_msg_bars_changed:
        if (window == g_menu) {
            evaluate_fullscreen_immediate();
            if (!is_all_bars_fullscreen()) position_bars();
            if (message == WM_SETTINGCHANGE && wparam == SPI_SETDESKWALLPAPER) {
                refresh_menubar_surface(TRUE);
                refresh_dock_surface(TRUE);
            }
        }
        return 0;
    case WM_DWMCOLORIZATIONCOLORCHANGED:
        if (window == g_menu) {
            refresh_menubar_surface(FALSE);
            refresh_dock_surface(FALSE);
        }
        return 0;
    case k_msg_surface_luma:
        if (window == g_menu) refresh_menubar_surface(FALSE);
        else if (window == g_dock) refresh_dock_surface(FALSE);
        return 0;
    case WM_TIMECHANGE:
    case WM_POWERBROADCAST:
        if (window == g_menu && as_menubar_refresh_clock_and_battery() && !g_menu_fullscreen) {
            as_menubar_commit_updates();
        }
        if (window == g_menu && message == WM_POWERBROADCAST) {
            refresh_menubar_surface(FALSE);
            refresh_dock_surface(FALSE);
        }
        return 0;
    case WM_TIMER:
        if (window == g_menu && wparam == k_timer_menu_fs_exit) {
            KillTimer(g_menu, k_timer_menu_fs_exit);
            g_menu_fs_exit_armed = FALSE;
            if (!detect_monitor_fullscreen(g_menubar_monitor, &g_abn_menu_fs_hint)) {
                apply_menu_fullscreen(FALSE);
            }
            return 0;
        }
        if (window == g_menu && wparam == k_timer_dock_fs_exit) {
            KillTimer(g_menu, k_timer_dock_fs_exit);
            g_dock_fs_exit_armed = FALSE;
            if (!detect_monitor_fullscreen(g_dock_monitor, &g_abn_dock_fs_hint)) {
                apply_dock_fullscreen(FALSE);
            }
            return 0;
        }
        if (window == g_menu && wparam == k_timer_performance_begin) {
            KillTimer(g_menu, k_timer_performance_begin);
            g_sample_start_commits = as_render_get_stats().window_commits;
            g_sample_start_tick = GetTickCount64();
            as_log_info("A6 performance sample started");
            SetTimer(g_menu, k_timer_performance_end, 60000, NULL);
            return 0;
        }
        if (window == g_menu && wparam == k_timer_performance_end) {
            KillTimer(g_menu, k_timer_performance_end);
            AsRenderStats stats = as_render_get_stats();
            as_log_info("A6 performance sample: durationMs=%llu windowCommits=%llu liveWindows=%d liveVisuals=%d liveBitmaps=%d",
                (unsigned long long)(GetTickCount64() - g_sample_start_tick),
                (unsigned long long)(stats.window_commits - g_sample_start_commits),
                stats.live_windows, stats.live_visuals, stats.live_bitmaps);
            return 0;
        }
        if (window == g_menu && wparam == k_timer_appearance_preview) {
            render_appearance_preview(clear_appearance_preview());
            return 0;
        }
        if (window == g_menu && wparam == k_timer_config_debounce) {
            KillTimer(g_menu, k_timer_config_debounce);
            as_config_store_flush();
            return 0;
        }
        if (window == g_menu && wparam == k_timer_config_reload) {
            KillTimer(g_menu, k_timer_config_reload);
            if (as_config_store_reload_if_changed()) {
                apply_reloaded_config();
            }
            return 0;
        }
        if (window == g_menu && wparam == k_timer_window_debounce) {
            KillTimer(g_menu, k_timer_window_debounce);
            g_window_debounce_armed = FALSE;
            if (!g_dock_fullscreen) {
                sync_dock_windows_now();
            }
            return 0;
        }
        if (window == g_menu && wparam == k_timer_dock_autohide) {
            KillTimer(g_menu, k_timer_dock_autohide);
            if (!g_dock_fullscreen && as_dock_view_can_autohide()) {
                as_dock_view_set_hidden(TRUE);
            }
            return 0;
        }
        if (window == g_menu && wparam == k_timer_monitor_follow) {
            const AsConfig *cfg = as_config_store_get();
            if (!g_popup_open && !as_dock_view_is_dragging() && !is_any_tray_dragging()) {
                POINT pt = {0, 0};
                if (GetCursorPos(&pt)) {
                    BOOL need_relayout = FALSE;
                    if (!g_menu_fullscreen && cfg->menu_bar.enabled && cfg->menu_bar.monitor == AS_MONITOR_CURSOR) {
                        AsMonitorDesc md = {0};
                        if (as_monitor_resolve(AS_MONITOR_CURSOR, pt, g_menubar_monitor, &md) &&
                            md.handle && md.handle != g_menubar_monitor) {
                            need_relayout = TRUE;
                        }
                    }
                    if (!g_dock_fullscreen && cfg->dock.monitor == AS_MONITOR_CURSOR) {
                        AsMonitorDesc dd = {0};
                        if (as_monitor_resolve(AS_MONITOR_CURSOR, pt, g_dock_monitor, &dd) &&
                            dd.handle && dd.handle != g_dock_monitor) {
                            need_relayout = TRUE;
                        }
                    }
                    if (need_relayout) {
                        position_bars();
                        evaluate_fullscreen_immediate();
                    }
                }
            }
            return 0;
        }
        if (window == g_menu && wparam == k_timer_catalog_debounce) {
            KillTimer(g_menu, k_timer_catalog_debounce);
            schedule_catalog_refresh_async();
            return 0;
        }
        if (window == g_menu && wparam == k_timer_catalog_boot) {
            KillTimer(g_menu, k_timer_catalog_boot);
            schedule_catalog_refresh_async();
            return 0;
        }
        if (window == g_menu && wparam == k_timer_tray_drag_poll) {
            if (g_tray_drag.phase == AS_TRAY_DRAG_ACTIVE) {
                if ((GetAsyncKeyState(VK_ESCAPE) & 0x8000) != 0) {
                    cancel_bar_tray_drag();
                    return 0;
                }
                AsTrayDragGeom geom;
                build_bar_drag_geom_live(&geom);
                if (as_tray_drag_poll_spring_load(&g_tray_drag, GetTickCount64(), &geom)) {
                    RECT chev = {0};
                    as_menubar_get_chevron_screen_rect(&chev);
                    as_tray_overflow_open_for_drag(g_instance, chev, as_menubar_tray_squeezed_count());
                }
            } else {
                KillTimer(g_menu, k_timer_tray_drag_poll);
            }
            return 0;
        }
        if (window == g_menu && wparam == k_timer_notes_restore) {
            KillTimer(g_menu, k_timer_notes_restore);
            as_notes_panel_restore(g_instance, g_dark);
            return 0;
        }
        if (window == g_menu && wparam == k_timer_net_boot) {
            KillTimer(g_menu, k_timer_net_boot);
            if (!g_menu_fullscreen && as_menubar_refresh_status(TRUE)) {
                as_menubar_commit_updates();
            }
            return 0;
        }
        if (window == g_menu && wparam == k_timer_file_index_boot) {
            KillTimer(g_menu, k_timer_file_index_boot);
            schedule_file_index_refresh_async();
            return 0;
        }
        if (window == g_menu && wparam == k_timer_boot_trim) {
            KillTimer(g_menu, k_timer_boot_trim);
            if (!as_dock_view_is_animating()) {
                as_render_trim_memory();
            }
            return 0;
        }
        if (window == g_menu && wparam == k_timer_repair_reapply) {
            KillTimer(g_menu, k_timer_repair_reapply);
            if (!g_self_test_mode && as_config_store_get()->general.hide_system_taskbar) {
                g_reserve_bars = as_taskbar_acquire_autohide() && g_bar_notification != 0;
            }
            if (!is_all_bars_fullscreen()) position_bars();
            write_runtime_status();
            return 0;
        }
        if (window == g_menu && wparam == k_timer_hotkey_warn) {
            KillTimer(g_menu, k_timer_hotkey_warn);
            show_hotkey_conflict_notice();
            return 0;
        }
        if (window == g_menu && wparam == k_timer_attention) {
            as_attention_tick(GetTickCount64());
            on_attention_changed(FALSE);
            return 0;
        }
        if (window == g_dock && wparam == k_timer_pin_notice) {
            KillTimer(g_dock, k_timer_pin_notice);
            as_dock_view_set_pin_limit_notice(FALSE);
            arm_autohide_if_needed();
            return 0;
        }
        if (window == g_dock && wparam == k_timer_drop_open_with) {
            KillTimer(g_dock, k_timer_drop_open_with);
            if (g_drop_open_with >= 0 && as_dock_view_is_external_drag()) {
                g_drop_open_with_armed = TRUE;
                as_dock_view_set_open_with_hint(g_drop_open_with);
            }
            return 0;
        }
        if (window == g_dock && wparam == k_timer_jump_notice) {
            KillTimer(g_dock, k_timer_jump_notice);
            as_tray_drag_pill_hide();
            return 0;
        }
        if (window == g_dock && wparam == k_timer_pin_preview) {
            KillTimer(g_dock, k_timer_pin_preview);
            as_dock_view_set_pin_drop_hint(-1);
            arm_autohide_if_needed();
            return 0;
        }
        if (window == g_menu && wparam == k_timer_input_poll) {
            poll_input_label();
            return 0;
        }
        if (window == g_menu && wparam == k_timer_taskbar_suppress) {
            as_taskbar_suppress_tick();
            as_tray_host_keep_first();
            return 0;
        }
        if (window == g_menu && wparam == k_timer_ui_tick) {
            as_tray_host_tick();
            if (g_scan_ticks % 3 == 0) verify_work_area();
            if (g_scan_ticks % 2 == 0) {
                as_watchdog_heartbeat();
            }
            /* C-AC6: Background app catalog refresh every 5 minutes */
            if (g_scan_ticks > 0 && g_scan_ticks % 300 == 0) {
                schedule_catalog_refresh_async();
                if (!as_dock_view_is_animating()) {
                    as_render_trim_memory();
                }
            }
            /* D4: Background file index refresh every 10 minutes */
            if (g_scan_ticks > 0 && g_scan_ticks % 600 == 0) {
                schedule_file_index_refresh_async();
            }
            evaluate_fullscreen_immediate();
            if (is_all_bars_fullscreen()) {
                g_scan_ticks++;
                return 0;
            }
            if (!g_dock_fullscreen && g_bounce_count > 0) {
                check_bounces_after_refresh();
            }

            BOOL menu_dirty = !g_menu_fullscreen && as_menubar_refresh_clock_and_battery();
            g_scan_ticks++;
            /* B-AC5: Battery 1s, volume 2s, network 3s */
            BOOL check_vol = !g_menu_fullscreen && (g_scan_ticks % 2 == 0);
            BOOL check_net = !g_menu_fullscreen && (g_scan_ticks % 3 == 0);
            if (check_vol || check_net) {
                if (as_menubar_refresh_status(check_net)) {
                    menu_dirty = TRUE;
                }
            }
            if (check_vol && (as_menubar_shows(AS_BAR_FOCUS) || as_menubar_shows(AS_BAR_BLUETOOTH))) {
                start_quick_state(-1);
            }
            /* Recycle bin & safety reconciliation every 15s; live windows are event-driven */
            if (!g_dock_fullscreen && g_scan_ticks % 15 == 0) {
                sync_dock_windows_now();
                menu_dirty = FALSE;
            }
            if (menu_dirty && !g_menu_fullscreen) {
                as_menubar_commit_updates();
            }
        }
        return 0;
    case k_msg_quick_state:
        if (window == g_menu) on_quick_state(wparam, lparam);
        return 0;
    case AS_MSG_SHELL_SETTINGS_MENU:
        if (window == g_menu) {
            POINT anchor = { (int)(INT_PTR)wparam, (int)(INT_PTR)lparam };
            RECT gear;
            if (as_menubar_slot_rect(AS_BAR_SETTINGS, &gear)) {
                anchor.x = gear.left;
                anchor.y = gear.bottom + menu_px(2);
                ClientToScreen(g_menu, &anchor);
            }
            show_settings_menu(anchor);
        }
        return 0;
    case k_msg_attention_changed:
        if (window == g_menu) on_attention_changed(FALSE);
        return 0;
    case k_msg_foreground_changed:
        refresh_foreground_app();
        attention_check_foreground();
        /* PRD 5.6: Immediate fullscreen suppression on foreground switch (no extra queue hop) */
        evaluate_fullscreen_immediate();
        return 0;
    case k_msg_windows_dirty:
        if (g_menu && !g_window_debounce_armed) {
            g_window_debounce_armed = TRUE;
            SetTimer(g_menu, k_timer_window_debounce, k_window_debounce_ms, NULL);
        }
        if (is_any_bar_fullscreen()) {
            queue_fullscreen_check();
        }
        return 0;
    case k_msg_fullscreen_check:
        g_fullscreen_check_queued = FALSE;
        evaluate_fullscreen_immediate();
        return 0;
    case k_msg_launch_result: {
        BOOL ok = (wparam != 0);
        wchar_t *key = (wchar_t *)lparam;
        if (!ok && key) {
            fail_launch_bounce(key);
        }
        free(key);
        return 0;
    }
    case k_msg_jump_ready:
        if (window == g_menu && g_popup_open && as_popup_menu_is_open() && (UINT_PTR)wparam == g_jump_token) {
            AsJumpList *next = as_jump_list_lookup((UINT_PTR)wparam);
            if (next && (as_jump_list_count(next) || as_jump_list_count(g_dock_jumps))) {
                AsMenuEntry rows[AS_MAX_POPUP_MENU_ITEMS];
                int n = compose_dock_menu(rows, next);
                if (as_popup_menu_replace_entries(rows, n)) {
                    as_jump_list_release(g_dock_jumps);
                    g_dock_jumps = next;
                    next = NULL;
                }
            }
            as_jump_list_release(next);
        }
        return 0;
    case k_msg_jump_result:
        if (window == g_menu && !wparam) show_jump_notice(L"\u9879\u76EE\u4E0D\u53EF\u7528");
        return 0;
    case k_msg_trash_emptied:
        if (!g_dock_fullscreen) {
            sync_dock_windows_now();
        }
        return 0;
    case k_msg_catalog_ready: {
        int count = (int)wparam;
        AsAppEntry *entries = (AsAppEntry *)lparam;
        if (entries && count > 0) {
            as_catalog_replace_snapshot(entries, count);
            save_catalog_cache_current(g_last_show_all_shortcuts);
            as_apps_invalidate_pin_cache();
            HWND lp = FindWindowW(AS_LAUNCHPAD_PANEL_CLASS, NULL);
            if (lp) PostMessageW(lp, AS_MSG_LP_RELOAD_CATALOG, 0, 0);
        } else {
            free(entries);
        }
        write_runtime_status();
        if (!as_dock_view_is_animating()) {
            as_render_trim_memory();
        }
        return 0;
    }
    case WM_HOTKEY:
        if (window == g_menu) {
            if (wparam == AS_HOTKEY_ID_SPOTLIGHT) {
                const AsConfig *cfg = as_config_store_get();
                BOOL fs_now = is_any_bar_fullscreen() || as_fullscreen_detect_foreground(NULL);
                if (!(cfg->spotlight.disable_in_fullscreen && fs_now)) {
                    open_native_spotlight();
                }
            } else if (wparam == AS_HOTKEY_ID_LAUNCHPAD) {
                open_native_launchpad();
            } else if (wparam == AS_HOTKEY_ID_NOTES) {
                open_native_quick_note();
            }
        }
        return 0;
    case AS_MSG_SHELL_EXEC_CMD:
        if (window == g_menu) {
            on_popup_menu_select((int)wparam, NULL);
        }
        return 0;
    case AS_MSG_SHELL_AUDIO_SYNC:
        if (window == g_menu && !g_menu_fullscreen) {
            if (as_menubar_refresh_status(FALSE)) {
                as_menubar_commit_updates();
            }
        }
        return 0;
    case AS_MSG_SHELL_RELOAD_CONFIG:
        if (window == g_menu) {
            KillTimer(g_menu, k_timer_config_reload);
            if (as_config_store_reload_if_changed()) {
                apply_reloaded_config();
            }
            write_runtime_status();
        }
        return 0;
    case AS_MSG_SHELL_RESCAN_CATALOG:
        if (window == g_menu) schedule_catalog_refresh_async();
        return 0;
    case AS_MSG_SHELL_REBUILD_INDEX:
        if (window == g_menu) {
            g_file_index_count = -1;
            write_runtime_status();
            schedule_file_index_refresh_async();
        }
        return 0;
    case AS_MSG_SHELL_SUSPEND_HOTKEYS:
        if (window == g_menu && !g_self_test_mode) {
            if (wparam) {
                g_hotkeys_suspended = TRUE;
                as_hotkeys_unregister_all(g_menu);
            } else if (g_hotkeys_suspended) {
                g_hotkeys_suspended = FALSE;
                g_hotkey_warned = TRUE; /* Settings shows conflicts inline; no extra popup */
                register_shell_hotkeys(FALSE);
            }
        }
        return 0;
    case AS_MSG_SHELL_REPAIR_TASKBAR:
        if (window == g_menu && !g_self_test_mode) {
            if (wparam == 2) {
                as_log_info("Settings requested: restore Windows desktop and exit");
                as_appbar_remove_all();
                as_recovery_restore();
                PostMessageW(g_menu, WM_CLOSE, 0, 0);
            } else {
                BOOL restart = (wparam == 1);
                as_log_info("Settings requested: repair taskbar (restartExplorer=%d)", restart ? 1 : 0);
                as_appbar_remove_all();
                HANDLE th = CreateThread(NULL, 0, shell_repair_thread, (LPVOID)(INT_PTR)restart, 0, NULL);
                if (th) CloseHandle(th);
                else PostMessageW(g_menu, k_msg_repair_done, (WPARAM)restart, 0);
            }
        }
        return 0;
    case k_msg_tray_changed:
        if (window == g_menu) {
            as_tray_host_ack_changed();
            if (as_attention_generation() != g_attention_seen_gen) on_attention_changed(TRUE);
            else ensure_attention_timer();
            sync_tray_layout(TRUE);
            if (g_tray_drag.phase != AS_TRAY_DRAG_IDLE &&
                !as_tray_host_icon_by_key(g_tray_drag.drag_key)) {
                cancel_bar_tray_drag();
            }
            if (as_tray_overflow_is_dragging()) {
                const wchar_t *ov_key = as_tray_overflow_drag_key();
                if (!ov_key || !as_tray_host_icon_by_key(ov_key)) {
                    as_tray_overflow_cancel_drag();
                }
            }
            {
                static wchar_t s_last_tray_keys[4096];
                wchar_t cur_keys[4096];
                as_tray_host_format_running_keys(cur_keys, ARRAYSIZE(cur_keys));
                if (wcscmp(cur_keys, s_last_tray_keys) != 0) {
                    lstrcpynW(s_last_tray_keys, cur_keys, ARRAYSIZE(s_last_tray_keys));
                    write_runtime_status();
                }
            }
            if (!g_menu_fullscreen) as_menubar_commit_updates();
            if (g_tray_drag.phase == AS_TRAY_DRAG_ACTIVE) {
                as_menubar_get_tray_drag_geom(&g_tray_drag_base_geom);
                int squeezed = as_menubar_tray_squeezed_count();
                int shown = as_menubar_tray_shown_count();
                g_tray_drag.source_bar_slot = -1;
                for (int i = 0; i < shown; i++) {
                    const wchar_t *k = as_tray_host_key(AS_TRAY_ZONE_BAR, squeezed + i);
                    if (k && _wcsicmp(k, g_tray_drag.drag_key) == 0) {
                        g_tray_drag.source_bar_slot = i;
                        break;
                    }
                }
            }
            as_tray_overflow_refresh(as_menubar_tray_squeezed_count());
        }
        return 0;
    case k_msg_repair_done:
        if (window == g_menu) {
            SetTimer(g_menu, k_timer_repair_reapply, wparam ? 2500 : 300, NULL);
        }
        return 0;
    case k_msg_file_index_done:
        if (window == g_menu) {
            write_runtime_status();
            if (g_file_index_rerun) {
                g_file_index_rerun = FALSE;
                schedule_file_index_refresh_async();
            }
        }
        return 0;
    case WM_LBUTTONDOWN:
        if (window == g_dock && !g_dock_fullscreen) {
            as_popup_menu_close();
            as_dock_view_lbutton_down(window, GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam));
        } else if (window == g_menu && !g_menu_fullscreen) {
            route_tray_mouse(window, message, lparam);
        }
        return 0;
    case WM_RBUTTONDOWN:
    case WM_MBUTTONDOWN:
    case WM_MBUTTONUP:
        if (window == g_menu && !g_menu_fullscreen) {
            route_tray_mouse(window, message, lparam);
        }
        return 0;
    case WM_KEYDOWN:
        if (window == g_menu && wparam == VK_ESCAPE && g_tray_drag.phase != AS_TRAY_DRAG_IDLE) {
            cancel_bar_tray_drag();
        }
        return 0;
    case WM_MOUSEMOVE:
        if (window == g_dock && !g_dock_fullscreen) {
            cancel_autohide_timer();
            TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, window, 0 };
            TrackMouseEvent(&tme);
            as_dock_view_move(window, GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam));
        } else if (window == g_menu && !g_menu_fullscreen) {
            if (g_tray_drag.phase != AS_TRAY_DRAG_IDLE) {
                if ((GetAsyncKeyState(VK_ESCAPE) & 0x8000) != 0) {
                    cancel_bar_tray_drag();
                    return 0;
                }
                POINT spt = { GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam) };
                ClientToScreen(window, &spt);
                AsTrayDragGeom geom;
                build_bar_drag_geom_live(&geom);
                AsTrayDragStep step;
                as_tray_drag_move(&g_tray_drag, spt, GetTickCount64(), &geom, &step);
                if (step.started_drag) {
                    as_tray_host_cancel_hover();
                    as_tray_host_cancel_pending_click();
                    as_menubar_set_hovered(-1);
                    SetTimer(window, k_timer_tray_drag_poll, 50, NULL);
                }
                if (g_tray_drag.phase == AS_TRAY_DRAG_ACTIVE) {
                    if (step.should_spring_load) {
                        RECT chev = {0};
                        as_menubar_get_chevron_screen_rect(&chev);
                        as_tray_overflow_open_for_drag(g_instance, chev, as_menubar_tray_squeezed_count());
                    }
                    update_tray_drag_visuals(&g_tray_drag);
                    return 0;
                }
            }
            TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, window, 0 };
            TrackMouseEvent(&tme);
            POINT pt = { GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam) };
            int hit = as_menubar_hit(pt, NULL);
            as_menubar_set_hovered(hit);
            POINT spt = pt;
            ClientToScreen(window, &spt);
            as_tray_host_zone_hover(AS_TRAY_ZONE_BAR, as_menubar_tray_bar_index(hit), spt);
        }
        return 0;
    case WM_MOUSELEAVE:
        if (window == g_dock && !g_dock_fullscreen) {
            as_dock_view_leave(window);
            arm_autohide_if_needed();
        } else if (window == g_menu) {
            if (g_tray_drag.phase == AS_TRAY_DRAG_IDLE) {
                as_menubar_set_hovered(-1);
                POINT none = { 0, 0 };
                as_tray_host_zone_hover(AS_TRAY_ZONE_BAR, -1, none);
            }
        }
        return 0;
    case WM_MOUSEWHEEL:
        if (window == g_menu && !g_menu_fullscreen) {
            POINT pt = { GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam) };
            ScreenToClient(window, &pt);
            if (as_menubar_hit(pt, NULL) == AS_BAR_VOLUME) {
                short delta = GET_WHEEL_DELTA_WPARAM(wparam);
                if (delta != 0) {
                    as_status_audio_step(delta > 0 ? 0.02f : -0.02f);
                    as_menubar_refresh_status(FALSE);
                    as_menubar_commit_updates();
                    HWND cc = FindWindowW(AS_CONTROL_CENTER_CLASS, NULL);
                    if (cc) PostMessageW(cc, AS_MSG_CC_SYNC_AUDIO, 0, 0);
                }
                return 0;
            }
        }
        return 0;
    case WM_CAPTURECHANGED:
        if (window == g_dock && (HWND)lparam != window) {
            as_dock_view_cancel_drag(window);
            arm_autohide_if_needed();
        } else if (window == g_menu && (HWND)lparam != window && g_tray_drag.phase != AS_TRAY_DRAG_IDLE) {
            cancel_bar_tray_drag();
        }
        return 0;
    case WM_LBUTTONUP:
        if (window == g_dock) {
            if (g_dock_fullscreen) return 0;
            AsDockMouseResult res = {0};
            as_dock_view_lbutton_up(window, GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam), &res);
            if (res.kind == AS_DOCK_ACTION_CLICK) {
                open_dock_item(window, res.clicked_index);
            } else if (res.kind == AS_DOCK_ACTION_REORDER) {
                reorder_pins_from_drag(&res);
            } else if (res.kind == AS_DOCK_ACTION_UNPIN) {
                unpin_by_id(res.unpin_id);
            } else if (res.kind == AS_DOCK_ACTION_PIN && res.clicked_index >= 0 && res.clicked_index < g_item_count) {
                pin_running_item_by_key(g_items[res.clicked_index].key, res.pin_index);
            }
            arm_autohide_if_needed();
        } else if (window == g_menu) {
            if (g_menu_fullscreen) return 0;
            if (route_tray_mouse(window, message, lparam)) return 0;
            handle_menu_click(window, lparam);
        }
        return 0;
    case WM_RBUTTONUP: {
        POINT anchor = { GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam) };
        ClientToScreen(window, &anchor);
        if (window == g_dock) {
            if (g_dock_fullscreen) return 0;
            int hit = as_dock_view_hit(GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam));
            show_dock_context_menu(hit, anchor);
        } else if (window == g_menu) {
            if (g_menu_fullscreen) return 0;
            if (route_tray_mouse(window, message, lparam)) return 0;
            show_logo_menu(anchor);
        }
        return 0;
    }
    case WM_CLOSE:
        if (window == g_menu) {
            if (!as_notes_quick_flush() || !as_notes_panel_flush()) {
                MessageBoxW(g_menu, L"便签保存失败，请检查便签窗口并重试。", L"AquaShell", MB_OK | MB_ICONWARNING);
                return 0;
            }
            shutdown_clean_guard();
            DestroyWindow(window);
        } else if (g_menu) {
            PostMessageW(g_menu, WM_CLOSE, 0, 0);
        }
        return 0;
    case WM_DESTROY:
        as_appbar_remove_window(window);
        if (window == g_menu) PostQuitMessage(0);
        return 0;
    case WM_NCDESTROY:
        as_appbar_remove_window(window);
        break;
    case WM_QUERYENDSESSION:
        if (window == g_menu) {
            if (!as_notes_quick_flush() || !as_notes_panel_flush()) return FALSE;
            as_watchdog_signal_clean_exit();
            as_config_store_flush();
        }
        return TRUE;
    case WM_ENDSESSION:
        if (wparam && window == g_menu) {
            as_log_info("WM_ENDSESSION received; restoring taskbar and AppBar reservations");
            shutdown_clean_guard();
        }
        return 0;
    }
    return DefWindowProcW(window, message, wparam, lparam);
}

static HWND create_shell_bar(HINSTANCE instance, const wchar_t *class_name, const wchar_t *title)
{
    WNDCLASSW wc = {0};
    wc.hInstance = instance;
    wc.lpszClassName = class_name;
    wc.lpfnWndProc = shell_wnd_proc;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return NULL;
    }

    DWORD ex_style = WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST | WS_EX_NOREDIRECTIONBITMAP;
    return CreateWindowExW(ex_style, class_name, title, WS_POPUP,
        0, 0, 1, 1, NULL, NULL, instance, NULL);
}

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

static int run_m3_apps_and_cache_selftest(void)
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
        synthetic[i].window = (i >= 5 && i < 23) ? g_dock : NULL;
    }
    HMONITOR primary = primary_shell_monitor();
    MONITORINFO mi = {0};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(primary, &mi);

    as_dock_view_set_items(synthetic, 24);
    as_dock_view_layout(g_dock, &mi.rcWork, g_dock_dpi, g_dark, FALSE);

    as_dock_view_set_items(g_items, g_item_count);
    as_dock_view_layout(g_dock, &mi.rcWork, g_dock_dpi, g_dark, FALSE);
    return 0;
}

/* Milestone 4 SelfTest: Custom Acrylic PopupMenu, ConfirmDialog, multi-window cycle, pin drag/drop/unpin */
static int run_m4_dock_selftest(HINSTANCE instance)
{
    if (!as_popup_menu_selftest(instance, g_dock, g_dock_dpi, g_dark)) return 70;
    if (!as_confirm_dialog_selftest(instance, g_dock, g_dock_dpi, g_dark)) return 71;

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
static int run_a1_dock_drop_selftest(void)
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
    if (!as_dock_drop_register(g_dock, on_dock_files_dropped, on_dock_drag_over, NULL)) rc = 132;
    IDropTarget *target = (IDropTarget *)as_dock_drop_registered_target();
    if (!rc && !target) rc = 133;

    /* The first drag starts at the auto-hide hot strip and must reveal the Dock */
    RECT client = {0};
    GetClientRect(g_dock, &client);
    POINT hot = { (client.right - client.left) / 2, client.bottom - 1 };
    ClientToScreen(g_dock, &hot);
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
        for (int i = 0; i < g_item_count; i++) {
            if (g_items[i].is_file_zone && g_items[i].target && !_wcsicmp(g_items[i].target, txt)) {
                found = g_items[i].separator_before || (i > 0 && g_items[i - 1].is_file_zone);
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

    for (int pass = 0; pass < 2; pass++) {
        int idx = find_pin_by_target(pass == 0 ? txt : url);
        if (idx >= 0) {
            wchar_t id[260];
            lstrcpynW(id, as_config_store_get()->dock.pinned[idx].id, ARRAYSIZE(id));
            unpin_by_id(id);
        }
    }
    as_dock_drop_revoke(g_dock);
    as_dock_view_set_hidden(FALSE);
    as_dock_view_step(1.0);
    DeleteFileW(txt);
    RemoveDirectoryW(dir);
    if (rc) as_log_warn("SelfTest A1 dock drop failed rc=%d", rc);
    else as_log_info("SelfTest A1 dock drop: document, duplicate and URL pinned via IDropTarget; source kept");
    return rc;
}

/* A2 SelfTest: menu bar cycles all six materials, fallbacks resolve, and a shadowed noisy plate renders */
static int run_a2_surface_selftest(HINSTANCE instance)
{
    static const AsMaterial k_mats[AS_MAT_COUNT] = {
        AS_MAT_SOLID, AS_MAT_TRANSLUCENT, AS_MAT_BLUR, AS_MAT_ACRYLIC, AS_MAT_LIQUID_GLASS, AS_MAT_CLEAR
    };
    static const int k_states[AS_MAT_COUNT] = { 0, 0, 3, 4, 3, 0 };
    int rc = 0;
    AsSurfaceEnv env;
    as_surface_env_defaults(&env, g_dark);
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

    refresh_menubar_surface(FALSE);
    if (IsRectEmpty(&g_menu_surface_rect)) {
        as_menubar_set_surface(&as_config_store_get()->appearance.menu_bar, NULL);
        as_menubar_commit_updates();
    }
    if (rc) as_log_warn("SelfTest A2 surface failed rc=%d", rc);
    else as_log_info("SelfTest A2 surface: 6 materials applied to menu bar, transparency-off fallback, plate with shadow/noise");
    return rc;
}

static int run_a3_dock_surface_selftest(void)
{
    MONITORINFO mi = {0};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(primary_shell_monitor(), &mi)) return 180;
    int rc = as_dock_view_surface_selftest(g_dock, &mi.rcWork);
    refresh_dock_surface(FALSE);
    if (!rc) as_log_info("SelfTest A3 dock surface: 6 materials, backdrop tracks plate, fallback, 32/96 icons, 2.5x, highlight");
    return rc;
}

static int run_a6_appearance_regression(HINSTANCE instance)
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
    if (!SendMessageW(g_menu, WM_COPYDATA, (WPARAM)sender, (LPARAM)&data)) rc = 191;
    as_dock_view_get_surface(&res, NULL);
    if (!rc && (res.effective != AS_MAT_SOLID || effective_dock_size(cfg) != 52 ||
            effective_menu_height(cfg) != 39 || cfg->dock.icon_size == 52)) rc = 192;
    SendMessageW(g_menu, WM_TIMER, k_timer_appearance_preview, 0);
    if (!rc && (has_preview(AS_PREVIEW_DOCK) || effective_dock_size(cfg) != cfg->dock.icon_size ||
            effective_menu_height(cfg) != cfg->menu_bar.height)) rc = 193;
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
    position_bars();
    ShowWindow(g_menu, SW_SHOWNOACTIVATE);
    as_menubar_commit_updates();
    RECT actual, backdrop;
    int state = 0;
    as_menubar_get_surface(&res, &state);
    if (res.shadow_alpha > 0.001f && as_render_get_stats().live_windows != normal_windows + 1) rc = 201;
    if (!GetWindowRect(g_menu, &actual) || actual.left != g_menu_surface_rect.left ||
        actual.top != g_menu_surface_rect.top || actual.bottom - actual.top != menu_px(cfg->menu_bar.height)) rc = 194;
    if (!rc && res.accent_state && (!state || !as_menubar_backdrop_rect(&backdrop) ||
            !EqualRect(&actual, &backdrop))) rc = 195;
    apply_menu_fullscreen(TRUE);
    if (!rc && (as_menubar_backdrop_rect(NULL) || IsWindowVisible(g_menu))) rc = 196;
    apply_menu_fullscreen(FALSE);
    ShowWindow(g_menu, SW_SHOWNOACTIVATE);
    as_menubar_commit_updates();
    if (!rc && res.accent_state && (!as_menubar_backdrop_rect(&backdrop) || !EqualRect(&actual, &backdrop))) rc = 197;

    if (!rc && res.accent_state) {
        as_menubar_hide_backdrop();
        restore_surface_positions_after_explorer();
        if (!as_menubar_backdrop_rect(&backdrop) || !EqualRect(&actual, &backdrop)) rc = 199;
    }
    if (!rc && res.accent_state) {
        const UINT dpi[] = {96, 144};
        for (size_t i = 0; i < ARRAYSIZE(dpi); i++) {
            RECT changed = actual;
            changed.left += as_dpi_scale(8, dpi[i]);
            changed.bottom = actual.top + as_dpi_scale(28, dpi[i]);
            as_menubar_layout(changed, dpi[i], g_dark, TRUE);
            if (!as_menubar_backdrop_rect(&backdrop) || !EqualRect(&changed, &backdrop)) { rc = 200; break; }
        }
    }

    cfg->menu_bar.floating = original_floating;
    cfg->appearance.menu_bar = saved;
    position_bars();
    if (!original_floating && !rc && as_menubar_backdrop_rect(NULL)) rc = 198;
    if (!rc) as_log_info("SelfTest A6: preview apply/timeout, floating backdrop bounds, fullscreen hide/restore, mixed DPI and Explorer recovery");
    return rc;
}

/* Milestone 9 SelfTest: Per-bar fullscreen, mixed DPI, unplug fallback, virtual desktop safety & compositor clock pacing */
static int run_m9_multiscreen_fs_vdesk_selftest(void)
{
    HMONITOR primary = primary_shell_monitor();
    AsMonitorDesc pdesc = {0};
    if (!as_monitor_get_desc(primary, &pdesc) || !pdesc.valid || pdesc.dpi < 72) return 110;

    /* 1. Independent mixed DPI: MenuBar @ 100% (96 DPI -> 28px) while Dock @ 150% (144 DPI) */
    RECT m96 = { pdesc.bounds.left, pdesc.bounds.top, pdesc.bounds.right, pdesc.bounds.top + as_dpi_scale(28, 96) };
    as_menubar_layout(m96, 96, g_dark, TRUE);
    as_dock_view_layout(g_dock, &pdesc.work, 144, g_dark, FALSE);
    RECT got_m96 = {0};
    if (!GetWindowRect(g_menu, &got_m96) || (got_m96.bottom - got_m96.top) != 28) return 111;

    /* Swap: MenuBar @ 150% (144 DPI -> 42px) while Dock @ 100% (96 DPI) */
    RECT m144 = { pdesc.bounds.left, pdesc.bounds.top, pdesc.bounds.right, pdesc.bounds.top + as_dpi_scale(28, 144) };
    as_menubar_layout(m144, 144, g_dark, TRUE);
    as_dock_view_layout(g_dock, &pdesc.work, 96, g_dark, FALSE);
    RECT got_m144 = {0};
    if (!GetWindowRect(g_menu, &got_m144) || (got_m144.bottom - got_m144.top) != 42) return 112;

    /* Restore real monitor layout */
    position_bars();

    /* 2. Per-bar independent fullscreen suppression (F-AC2 & multi-monitor) */
    apply_menu_fullscreen(TRUE);
    if ((GetWindowLongPtrW(g_menu, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0 || IsWindowVisible(g_menu)) return 113;
    if ((GetWindowLongPtrW(g_dock, GWL_EXSTYLE) & WS_EX_TOPMOST) == 0) return 114;

    apply_dock_fullscreen(TRUE);
    if ((GetWindowLongPtrW(g_dock, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0 || IsWindowVisible(g_dock)) return 115;

    apply_menu_fullscreen(FALSE);
    apply_dock_fullscreen(FALSE);
    if ((GetWindowLongPtrW(g_menu, GWL_EXSTYLE) & WS_EX_TOPMOST) == 0 ||
        (GetWindowLongPtrW(g_dock, GWL_EXSTYLE) & WS_EX_TOPMOST) == 0) {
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

static int run_selftest_assertions(HINSTANCE instance)
{
    if (!IsWindow(g_menu) || !IsWindow(g_dock)) return 10;

    LONG_PTR menu_ex = GetWindowLongPtrW(g_menu, GWL_EXSTYLE);
    LONG_PTR dock_ex = GetWindowLongPtrW(g_dock, GWL_EXSTYLE);
    LONG_PTR required = WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST | WS_EX_NOREDIRECTIONBITMAP;
    if ((menu_ex & required) != required || (dock_ex & required) != required) {
        return 11;
    }

    HMONITOR primary = primary_shell_monitor();
    MONITORINFO mi = {0};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(primary, &mi)) return 12;

    RECT menu_rc = {0}, dock_rc = {0};
    if (!GetWindowRect(g_menu, &menu_rc) || !GetWindowRect(g_dock, &dock_rc)) return 13;

    if (menu_rc.top < mi.rcMonitor.top || menu_rc.bottom <= menu_rc.top) return 14;
    if (dock_rc.bottom > mi.rcMonitor.bottom || dock_rc.bottom <= dock_rc.top) return 15;

    if (!as_menubar_verify_contrast()) return 16;
    if (!as_dock_view_selftest(g_dock, &mi.rcWork)) return 17;

    apply_fullscreen_state(TRUE);
    if ((GetWindowLongPtrW(g_menu, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0 ||
        (GetWindowLongPtrW(g_dock, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0 ||
        IsWindowVisible(g_menu) || IsWindowVisible(g_dock)) {
        return 18;
    }

    apply_fullscreen_state(FALSE);
    if ((GetWindowLongPtrW(g_menu, GWL_EXSTYLE) & WS_EX_TOPMOST) == 0 ||
        (GetWindowLongPtrW(g_dock, GWL_EXSTYLE) & WS_EX_TOPMOST) == 0) {
        return 19;
    }

    int m2_rc = run_m2_config_and_recovery_selftest();
    if (m2_rc != 0) return m2_rc;

    int m3_rc = run_m3_apps_and_cache_selftest();
    if (m3_rc != 0) return m3_rc;

    int m4_rc = run_m4_dock_selftest(instance);
    if (m4_rc == 0) m4_rc = run_a1_dock_drop_selftest();
    if (m4_rc == 0) m4_rc = run_a2_surface_selftest(instance);
    if (m4_rc == 0) m4_rc = run_a3_dock_surface_selftest();
    wchar_t startup_test_dir[AS_PATH_CAP];
    if (as_paths_has_data_override() && (!as_paths_local_dir(startup_test_dir, ARRAYSIZE(startup_test_dir), TRUE) ||
            !as_login_item_selftest(startup_test_dir) || !as_jump_list_selftest(startup_test_dir))) return 117;
    if (m4_rc != 0) return m4_rc;

    /* Milestone 5: Native Control Center, Calendar, Ethernet/Audio status & MenuBar order */
    if (!as_panel_control_center_selftest(instance, g_menu_dpi, g_dark)) return 80;
    if (!as_panel_calendar_selftest(instance, g_menu_dpi, g_dark)) return 81;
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
        if (!as_panel_launchpad_selftest(instance, g_dock_dpi, g_dark)) return 87;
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
        if (!as_panel_spotlight_selftest(instance, g_menu_dpi, g_dark)) return 95;
    }

    /* Milestone 8: native Settings (6 pages, about notice, page routing, runtime status codec) */
    {
        if (as_settings_parse_page("about") != AS_SETTINGS_PAGE_ABOUT ||
            as_settings_parse_page("spotlight") != AS_SETTINGS_PAGE_SEARCH ||
            as_settings_parse_page(NULL) != AS_SETTINGS_PAGE_GENERAL) {
            return 100;
        }
        if (!wcsstr(as_settings_about_notice_text(), L"Apple Inc.")) return 101;
        if (!as_panel_settings_selftest(instance, g_menu_dpi, g_dark)) return 102;
        if (!as_panel_settings_selftest(instance, 144, !g_dark)) return 103;
    }

    /* Milestone 9: Fullscreen, mixed DPI, hot-unplug fallback, virtual desktop & compositor clock */
    if (!as_notes_panel_selftest(instance, g_dark)) return 104;
    int m9_rc = run_m9_multiscreen_fs_vdesk_selftest();
    if (m9_rc != 0) return m9_rc;

    int appearance_rc = run_a6_appearance_regression(instance);
    if (appearance_rc) return appearance_rc;

    int stress_rc = run_dcomp_leak_stress_1000(instance);
    if (stress_rc != 0) return stress_rc;

    return 0;
}

int as_shell_run(HINSTANCE instance, const AsCliOptions *cli, const AsInstanceHandles *ipc)
{
    double boot_t0 = as_render_qpc_seconds();
    g_instance = instance;
    g_self_test_mode = cli && cli->self_test;
    g_menu_fullscreen = FALSE;
    g_dock_fullscreen = FALSE;
    g_abn_menu_fs_hint = FALSE;
    g_abn_dock_fs_hint = FALSE;
    g_menu_fs_exit_armed = FALSE;
    g_dock_fs_exit_armed = FALSE;
    g_fullscreen_check_queued = FALSE;
    g_menubar_monitor = NULL;
    g_dock_monitor = NULL;
    g_popup_open = FALSE;
    g_bounce_count = 0;
    memset(&g_click_state, 0, sizeof(g_click_state));

    if (!as_render_init()) {
        as_log_error("Failed to initialize D2D/DComp render backend");
        return 1;
    }

    g_last_show_all_shortcuts = as_config_store_get()->launchpad.show_all_shortcuts;
    g_last_file_search_enabled = as_config_store_get()->spotlight.search_files;
    g_last_file_search_depth = as_config_store_get()->spotlight.search_depth;
    g_last_file_max_entries = as_config_store_get()->spotlight.max_index_entries;

    /* PRD Section 11 (< 1 s warm startup): load binary catalog cache immediately and refresh async */
    BOOL catalog_from_cache = FALSE;
    if (!g_self_test_mode && as_config_store_get()->general.first_run_completed) {
        wchar_t cache_path[AS_PATH_CAP];
        AsAppEntry *cached = NULL;
        int cached_count = 0;
        if (as_paths_app_catalog_cache(cache_path, ARRAYSIZE(cache_path), FALSE) &&
            as_catalog_load_cache(cache_path, g_last_show_all_shortcuts, &cached, &cached_count) &&
            cached && cached_count > 0) {
            as_catalog_replace_snapshot(cached, cached_count);
            catalog_from_cache = TRUE;
            as_log_info("App catalog loaded from cache (%d apps, fast warm start)", cached_count);
        } else {
            free(cached);
        }
    }
    if (!catalog_from_cache) {
        as_catalog_refresh(g_last_show_all_shortcuts);
        if (!g_self_test_mode) {
            save_catalog_cache_current(g_last_show_all_shortcuts);
        }
        as_log_info("App catalog initialized (%d deduplicated apps)", as_catalog_count());
    }

    if (!g_self_test_mode) {
        AsConfig *mut_cfg = as_config_store_begin_edit();
        if (mut_cfg) {
            BOOL upgraded = as_config_upgrade_dock_notes(mut_cfg);
            BOOL resolved = as_catalog_resolve_default_pins(mut_cfg);
            if (upgraded || resolved) {
                as_config_store_commit_edit(TRUE);
                as_log_info("Applied Dock default pins (pinned count=%d)", mut_cfg->dock.pinned_count);
            }
        }
    }

    snapshot_existing_shortcuts();
    g_menu = create_shell_bar(instance, k_menu_class, L"AquaShell Menu Bar");
    g_dock = create_shell_bar(instance, k_dock_class, L"AquaShell Dock");
    as_apps_refresh_dock_items(&g_items, &g_item_count);

    if (!g_menu || !g_dock || !as_menubar_init(g_menu) || !as_dock_view_init(g_dock, g_items, g_item_count)) {
        as_log_error("Failed to create shell windows or DComp visual layers");
        as_menubar_shutdown();
        as_dock_view_shutdown();
        if (g_dock) DestroyWindow(g_dock);
        if (g_menu) DestroyWindow(g_menu);
        as_render_shutdown();
        return 1;
    }

    if (!g_self_test_mode) {
        if (!as_dock_drop_register(g_dock, on_dock_files_dropped, on_dock_drag_over, NULL)) {
            as_log_warn("OLE RegisterDragDrop failed on Dock window");
        }
        AsTrayOverflowCallbacks ov_cbs = {
            cb_overflow_get_bar_geom,
            cb_overflow_drag_update,
            cb_overflow_drag_finish,
            cb_overflow_alt_rclick,
            NULL
        };
        as_tray_overflow_set_callbacks(&ov_cbs);
    }

    g_bar_notification = RegisterWindowMessageW(k_appbar_msg);
    g_taskbar_created = RegisterWindowMessageW(L"TaskbarCreated");
    if (!g_self_test_mode) {
        g_reserve_bars = as_taskbar_acquire_autohide() && g_bar_notification != 0;
        g_power_saving_notify = RegisterPowerSettingNotification(g_menu, &k_guid_power_saving_status,
            DEVICE_NOTIFY_WINDOW_HANDLE);
    }

    as_menubar_configure_from_config(&as_config_store_get()->menu_bar);
    as_menubar_refresh_clock_and_battery();
    if (!g_self_test_mode) as_menubar_refresh_status(FALSE);
    refresh_foreground_app();

    /* Resolve initial monitors before fullscreen evaluation */
    POINT init_cursor = {0, 0};
    GetCursorPos(&init_cursor);
    AsMonitorDesc init_md = {0}, init_dd = {0};
    if (as_monitor_resolve(as_config_store_get()->menu_bar.monitor, init_cursor, NULL, &init_md)) {
        g_menubar_monitor = init_md.handle;
    }
    if (as_monitor_resolve(as_config_store_get()->dock.monitor, init_cursor, NULL, &init_dd)) {
        g_dock_monitor = init_dd.handle;
    }

    if (!g_self_test_mode) {
        BOOL menu_fs = detect_monitor_fullscreen(g_menubar_monitor, &g_abn_menu_fs_hint);
        BOOL dock_fs = (g_dock_monitor == g_menubar_monitor)
            ? menu_fs
            : detect_monitor_fullscreen(g_dock_monitor, &g_abn_dock_fs_hint);
        if (menu_fs) apply_menu_fullscreen(TRUE);
        if (dock_fs) apply_dock_fullscreen(TRUE);
    }
    if (!is_all_bars_fullscreen()) {
        position_bars();
    }
    configure_attention();
    as_taskband_relay_set_handlers(on_taskband_overlay, on_taskband_overlay_desc);
    sync_tray_host();

    as_apps_tracker_init(g_menu, k_msg_windows_dirty, k_msg_foreground_changed);
    if (!g_self_test_mode) {
        g_shellhook_msg = RegisterWindowMessageW(L"SHELLHOOK");
        g_shellhook_registered = g_shellhook_msg && RegisterShellHookWindow(g_menu);
        as_log_info("attention: shell hook registered=%d", g_shellhook_registered ? 1 : 0);
    }
    /* Fullscreen detection uses ABN_FULLSCREENAPP + EVENT_SYSTEM_FOREGROUND + EVENT_SYSTEM_MOVESIZEEND
       (plus 1s safety tick), avoiding the global EVENT_OBJECT_LOCATIONCHANGE IPC wakeup storm. */
    g_location_hook = SetWinEventHook(EVENT_SYSTEM_MOVESIZEEND, EVENT_SYSTEM_MOVESIZEEND,
        NULL, on_location_event, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    SetTimer(g_menu, k_timer_ui_tick, 1000, NULL);
    if (!g_self_test_mode) {
        SetTimer(g_menu, k_timer_taskbar_suppress, 250, NULL);
        SetTimer(g_menu, k_timer_input_poll, k_input_poll_ms, NULL);
        poll_input_label();
        start_quick_state(-1);
    }

    if (!g_self_test_mode) {
        g_hotkey_warned = FALSE;
        register_shell_hotkeys(TRUE);
        SetTimer(g_menu, k_timer_net_boot, 150, NULL);
        SetTimer(g_menu, k_timer_notes_restore, 300, NULL);
        if (catalog_from_cache) {
            SetTimer(g_menu, k_timer_catalog_boot, 2500, NULL);
        }
        if (as_config_store_get()->spotlight.search_files) {
            SetTimer(g_menu, k_timer_file_index_boot, 3000, NULL);
        }
        SetTimer(g_menu, k_timer_boot_trim, 6500, NULL);
    }

    /* Watch %APPDATA%\AquaShell + Start Menu folders with 0% idle CPU */
    g_config_watch_handle = INVALID_HANDLE_VALUE;
    HANDLE start_watch_common = INVALID_HANDLE_VALUE;
    HANDLE start_watch_user = INVALID_HANDLE_VALUE;
    if (!g_self_test_mode) {
        wchar_t roam_dir[AS_PATH_CAP];
        if (as_paths_roaming_dir(roam_dir, ARRAYSIZE(roam_dir), TRUE)) {
            g_config_watch_handle = FindFirstChangeNotificationW(
                roam_dir, FALSE, FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_FILE_NAME);
        }
        PWSTR common_prog = NULL, user_prog = NULL;
        if (SUCCEEDED(SHGetKnownFolderPath(&k_shell_folder_common_programs, KF_FLAG_DEFAULT, NULL, &common_prog)) && common_prog) {
            start_watch_common = FindFirstChangeNotificationW(common_prog, TRUE,
                FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME | FILE_NOTIFY_CHANGE_LAST_WRITE);
            CoTaskMemFree(common_prog);
        }
        if (SUCCEEDED(SHGetKnownFolderPath(&k_shell_folder_programs, KF_FLAG_DEFAULT, NULL, &user_prog)) && user_prog) {
            start_watch_user = FindFirstChangeNotificationW(user_prog, TRUE,
                FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME | FILE_NOTIFY_CHANGE_LAST_WRITE);
            CoTaskMemFree(user_prog);
        }
    }

    int exit_code = 0;
    if (g_self_test_mode) {
        exit_code = run_selftest_assertions(instance);
    } else {
        if (!g_menu_fullscreen && as_config_store_get()->menu_bar.enabled) {
            ShowWindow(g_menu, SW_SHOWNOACTIVATE);
        }
        if (!g_dock_fullscreen) {
            ShowWindow(g_dock, SW_SHOWNOACTIVATE);
            as_dock_view_commit_surface();
        }
        if (GetEnvironmentVariableW(L"AQUASHELL_PERFORMANCE_PROBE", NULL, 0))
            SetTimer(g_menu, k_timer_performance_begin, 8000, NULL);
        double startup_ms = (as_render_qpc_seconds() - boot_t0) * 1000.0;
        as_log_info("AquaShell native core ready in %.0f ms (menuBar=%d, dockIconSize=%d, autoHide=%d, menuDpi=%u, dockDpi=%u)",
            startup_ms,
            as_config_store_get()->menu_bar.enabled ? 1 : 0,
            as_config_store_get()->dock.icon_size,
            as_config_store_get()->dock.auto_hide ? 1 : 0,
            (unsigned)g_menu_dpi,
            (unsigned)g_dock_dpi);
    }

    BOOL running = !g_self_test_mode;
    HANDLE wait_handles[5] = { NULL, NULL, NULL, NULL, NULL };
    DWORD handle_count = 0;
    wait_handles[handle_count++] = ipc->quit_event;
    DWORD activate_idx = 0xFFFFFFFFu;
    DWORD watch_idx = 0xFFFFFFFFu;
    DWORD start_common_idx = 0xFFFFFFFFu;
    DWORD start_user_idx = 0xFFFFFFFFu;

    if (ipc->activate_event) {
        activate_idx = handle_count;
        wait_handles[handle_count++] = ipc->activate_event;
    }
    if (g_config_watch_handle != INVALID_HANDLE_VALUE && g_config_watch_handle != NULL) {
        watch_idx = handle_count;
        wait_handles[handle_count++] = g_config_watch_handle;
    }
    if (start_watch_common != INVALID_HANDLE_VALUE && start_watch_common != NULL) {
        start_common_idx = handle_count;
        wait_handles[handle_count++] = start_watch_common;
    }
    if (start_watch_user != INVALID_HANDLE_VALUE && start_watch_user != NULL) {
        start_user_idx = handle_count;
        wait_handles[handle_count++] = start_watch_user;
    }

    double last_frame_sec = as_render_qpc_seconds();

    while (running) {
        BOOL dock_anim = !g_dock_fullscreen && as_dock_view_is_animating();
        BOOL menu_anim = !g_menu_fullscreen && as_menubar_is_animating();
        BOOL animating = dock_anim || menu_anim;

        if (!animating) {
            /* R-AC1: Idle -> block indefinitely in kernel until input, IPC, or config/StartMenu change (0% CPU) */
            DWORD result = MsgWaitForMultipleObjects(handle_count, wait_handles, FALSE, INFINITE, QS_ALLINPUT);
            if (result == WAIT_OBJECT_0) {
                break;
            }
            if (activate_idx != 0xFFFFFFFFu && result == WAIT_OBJECT_0 + activate_idx) {
                as_panel_open_settings(g_menu, NULL);
                continue;
            }
            if (watch_idx != 0xFFFFFFFFu && result == WAIT_OBJECT_0 + watch_idx) {
                FindNextChangeNotification(g_config_watch_handle);
                if (g_menu) SetTimer(g_menu, k_timer_config_reload, k_config_reload_settle_ms, NULL);
                continue;
            }
            if (start_common_idx != 0xFFFFFFFFu && result == WAIT_OBJECT_0 + start_common_idx) {
                FindNextChangeNotification(start_watch_common);
                if (g_menu) SetTimer(g_menu, k_timer_catalog_debounce, k_catalog_debounce_ms, NULL);
                continue;
            }
            if (start_user_idx != 0xFFFFFFFFu && result == WAIT_OBJECT_0 + start_user_idx) {
                FindNextChangeNotification(start_watch_user);
                if (g_menu) SetTimer(g_menu, k_timer_catalog_debounce, k_catalog_debounce_ms, NULL);
                continue;
            }
            if (result != WAIT_OBJECT_0 + handle_count) {
                exit_code = 1;
                break;
            }
            last_frame_sec = as_render_qpc_seconds();
        } else {
            /* R-AC2: Active animation -> pace strictly on DComposition compositor clock */
            DWORD ipc_check = WaitForMultipleObjects(handle_count, wait_handles, FALSE, 0);
            if (ipc_check == WAIT_OBJECT_0) {
                break;
            }
            if (activate_idx != 0xFFFFFFFFu && ipc_check == WAIT_OBJECT_0 + activate_idx) {
                as_panel_open_settings(g_menu, NULL);
            } else if (watch_idx != 0xFFFFFFFFu && ipc_check == WAIT_OBJECT_0 + watch_idx) {
                FindNextChangeNotification(g_config_watch_handle);
                if (g_menu) SetTimer(g_menu, k_timer_config_reload, k_config_reload_settle_ms, NULL);
            } else if (start_common_idx != 0xFFFFFFFFu && ipc_check == WAIT_OBJECT_0 + start_common_idx) {
                FindNextChangeNotification(start_watch_common);
                if (g_menu) SetTimer(g_menu, k_timer_catalog_debounce, k_catalog_debounce_ms, NULL);
            } else if (start_user_idx != 0xFFFFFFFFu && ipc_check == WAIT_OBJECT_0 + start_user_idx) {
                FindNextChangeNotification(start_watch_user);
                if (g_menu) SetTimer(g_menu, k_timer_catalog_debounce, k_catalog_debounce_ms, NULL);
            }
            as_render_wait_frame(32);
        }

        MSG msg;
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                running = FALSE;
                break;
            }
            if (as_notes_panel_route_tab(&msg)) continue;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }

        if (running) {
            BOOL do_dock = !g_dock_fullscreen && as_dock_view_is_animating();
            BOOL do_menu = !g_menu_fullscreen && as_menubar_is_animating();
            if (do_dock || do_menu) {
                double now_sec = as_render_qpc_seconds();
                double dt_sec = now_sec - last_frame_sec;
                last_frame_sec = now_sec;
                if (do_dock) as_dock_view_step(dt_sec);
                if (do_menu) as_menubar_step(dt_sec);
            }
        }
    }

    if (g_config_watch_handle != INVALID_HANDLE_VALUE && g_config_watch_handle != NULL) {
        FindCloseChangeNotification(g_config_watch_handle);
        g_config_watch_handle = INVALID_HANDLE_VALUE;
    }
    if (start_watch_common != INVALID_HANDLE_VALUE && start_watch_common != NULL) {
        FindCloseChangeNotification(start_watch_common);
    }
    if (start_watch_user != INVALID_HANDLE_VALUE && start_watch_user != NULL) {
        FindCloseChangeNotification(start_watch_user);
    }

    if (g_shellhook_registered && g_menu) {
        DeregisterShellHookWindow(g_menu);
        g_shellhook_registered = FALSE;
    }
    if (g_attention_timer_on && g_menu) {
        KillTimer(g_menu, k_timer_attention);
        g_attention_timer_on = FALSE;
    }
    shutdown_clean_guard();
    if (g_power_saving_notify) {
        UnregisterPowerSettingNotification(g_power_saving_notify);
        g_power_saving_notify = NULL;
    }
    as_surface_env_shutdown();
    as_dock_drop_revoke(g_dock);
    if (g_location_hook) { UnhookWinEvent(g_location_hook); g_location_hook = NULL; }
    as_apps_tracker_shutdown();
    as_vdesk_shutdown();

    /* Destroy DirectComposition targets/visuals BEFORE destroying HWNDs */
    as_menubar_shutdown();
    as_dock_view_shutdown();
    as_catalog_shutdown();

    if (IsWindow(g_dock)) DestroyWindow(g_dock);
    if (IsWindow(g_menu)) DestroyWindow(g_menu);
    g_dock = NULL;
    g_menu = NULL;

    as_jump_list_release(g_dock_jumps);
    g_dock_jumps = NULL;
    as_jump_list_clear();
    as_render_shutdown();
    return exit_code;
}
