#include "control_center.h"
#include "../core/config.h"
#include "../render/render.h"
#include "../status/menu_status.h"
#include "../status/system_controls.h"
#include "../status/wifi_networks.h"
#include <windowsx.h>
#include <imm.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

enum {
    WM_CC_PROBE_DONE = WM_APP + 10,
    WM_CC_WIFI_DONE  = WM_APP + 11,
    WM_CC_SCAN_DONE  = WM_APP + 20,
    WM_CC_JOIN_DONE  = WM_APP + 21,
    WM_CC_LEAVE_DONE = WM_APP + 22,
    WM_CC_BT_DONE    = WM_APP + 23,
    k_cc_timer_sync  = 1,
    k_cc_timer_caret = 2,
    CC_HIT_WIFI      = 1,
    CC_HIT_BT        = 2,
    CC_HIT_FOCUS     = 3,
    CC_HIT_DARK      = 4,
    CC_HIT_BRIGHT    = 5,
    CC_HIT_MUTE      = 6,
    CC_HIT_VOLUME    = 7,
    CC_HIT_SETTINGS  = 8,
    CC_HIT_WIFI_MORE = 11,
    CC_HIT_W_BACK    = 12,
    CC_HIT_W_SWITCH  = 13,
    CC_HIT_W_SETTINGS = 14,
    CC_HIT_W_CHECK   = 15,
    CC_HIT_W_FIELD   = 16,
    CC_HIT_W_EYE     = 17,
    CC_HIT_W_PRIMARY = 18,
    CC_HIT_W_SECONDARY = 19,
    CC_HIT_W_ROW     = 100,
    CC_ROW_SLOTS     = 8,
    CC_PASSWORD_CAP  = 64
};

typedef enum { CC_PAGE_MAIN = 0, CC_PAGE_WIFI } CcPage;
/* Tiles come first in this enum; everything after CC_MOD_DARK is a full-width slider block. */
typedef enum { CC_MOD_WIFI = 0, CC_MOD_BT, CC_MOD_FOCUS, CC_MOD_DARK, CC_MOD_BRIGHT, CC_MOD_VOLUME, CC_MOD_COUNT } CcModule;
typedef enum { CC_EXP_ACTIONS = 0, CC_EXP_PASSWORD, CC_EXP_BUSY } CcExpandMode;

typedef struct {
    HWND hwnd;
    AsWindow *win;
    UINT dpi;
    BOOL dark;
    AsConfig cfg;
    POINT anchor_phys;
    int win_w;
    int win_h;

    AsVisual *v_bg;
    AsVisual *v_tile_wifi;
    AsVisual *v_tile_bt;
    AsVisual *v_tile_focus;
    AsVisual *v_tile_dark;
    AsVisual *v_bright_hdr;
    AsVisual *v_bright_val;
    AsVisual *v_bright_slider;
    AsVisual *v_vol_hdr;
    AsVisual *v_vol_val;
    AsVisual *v_vol_mute;
    AsVisual *v_vol_slider;
    AsVisual *v_sep;
    AsVisual *v_settings;
    AsVisual *v_tile_wifi_more;

    AsVisual *v_w_back;
    AsVisual *v_w_title;
    AsVisual *v_w_scan;
    AsVisual *v_w_switch;
    AsVisual *v_w_empty;
    AsVisual *v_w_rows[CC_ROW_SLOTS];
    AsVisual *v_w_msg;
    AsVisual *v_w_check;
    AsVisual *v_w_field;
    AsVisual *v_w_eye;
    AsVisual *v_w_primary;
    AsVisual *v_w_secondary;
    AsVisual *v_w_sep;
    AsVisual *v_w_settings;

    RECT rc_bright_slider;
    RECT rc_vol_slider;

    CcPage page;
    AsWifiNetwork nets[AS_WIFI_MAX_NETWORKS];
    int net_count;        /* -1 = no wireless adapter */
    BOOL scanning;
    LONG scan_gen;
    int scroll;
    int slot_net[CC_ROW_SLOTS];
    wchar_t sel_ssid[33]; /* expanded row, empty when none */
    CcExpandMode exp_mode;
    wchar_t exp_msg[64];
    wchar_t password[CC_PASSWORD_CAP + 1];
    BOOL show_password;
    BOOL auto_connect;
    BOOL caret_on;

    AsRadioState wifi_state;
    AsRadioState bt_state;
    AsRadioState focus_state;
    BOOL bt_busy;
    BOOL focus_failed;
    wchar_t wifi_sub[48];
    wchar_t bt_sub[48];
    int brightness; /* -1 = hidden / unsupported */
    float volume;
    BOOL muted;
    int hovered_hit;
    int dragging_hit; /* CC_HIT_BRIGHT or CC_HIT_VOLUME */
    BOOL selftest_mode;

    volatile LONG pending_brightness;
    volatile LONG bright_worker_active;
} CcState;

static CcState *g_cc;

static int cc_px(const CcState *st, int logical)
{
    return as_dpi_scale(logical, st->dpi);
}

static DWORD WINAPI cc_probe_thread(LPVOID param)
{
    HWND hwnd = (HWND)param;
    int bright = as_ctrl_get_brightness();
    AsRadioState wifi = as_ctrl_get_wifi_state();
    AsRadioState bt = as_ctrl_get_bluetooth_state();
    AsRadioState focus = as_ctrl_get_focus_state();
    if (hwnd && IsWindow(hwnd)) {
        PostMessageW(hwnd, WM_CC_PROBE_DONE, MAKEWPARAM((WORD)(bright + 1), (WORD)focus),
            MAKELPARAM((WORD)wifi, (WORD)bt));
    }
    return 0;
}

static DWORD WINAPI cc_bright_apply_thread(LPVOID param)
{
    CcState *st = (CcState *)param;
    for (;;) {
        LONG target = InterlockedExchange(&st->pending_brightness, -1);
        if (target < 0) break;
        as_ctrl_set_brightness((int)target);
    }
    InterlockedExchange(&st->bright_worker_active, 0);
    /* Check if another write arrived just before clearing active flag */
    if (InterlockedCompareExchange(&st->pending_brightness, -1, -1) >= 0) {
        if (InterlockedCompareExchange(&st->bright_worker_active, 1, 0) == 0) {
            HANDLE th = CreateThread(NULL, 0, cc_bright_apply_thread, st, 0, NULL);
            if (th) CloseHandle(th);
        }
    }
    return 0;
}

static void cc_schedule_brightness(CcState *st, int percent)
{
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    st->brightness = percent;
    if (st->selftest_mode) return;
    InterlockedExchange(&st->pending_brightness, (LONG)percent);
    if (InterlockedCompareExchange(&st->bright_worker_active, 1, 0) == 0) {
        HANDLE th = CreateThread(NULL, 0, cc_bright_apply_thread, st, 0, NULL);
        if (th) CloseHandle(th);
        else InterlockedExchange(&st->bright_worker_active, 0);
    }
}

typedef struct {
    HWND hwnd;
    BOOL target_on;
} WifiToggleJob;

static DWORD WINAPI cc_wifi_toggle_thread(LPVOID param)
{
    WifiToggleJob *job = (WifiToggleJob *)param;
    BOOL ok = as_ctrl_set_wifi_state(job->target_on);
    AsRadioState st = ok ? (job->target_on ? AS_RADIO_ON : AS_RADIO_OFF) : as_ctrl_get_wifi_state();
    if (job->hwnd && IsWindow(job->hwnd)) {
        PostMessageW(job->hwnd, WM_CC_WIFI_DONE, (WPARAM)(ok ? 1 : 0), (LPARAM)st);
    }
    free(job);
    return 0;
}

static DWORD WINAPI cc_bt_toggle_thread(LPVOID param)
{
    WifiToggleJob *job = (WifiToggleJob *)param;
    BOOL ok = as_ctrl_set_bluetooth_state(job->target_on);
    AsRadioState state = as_ctrl_get_bluetooth_state();
    if (job->hwnd && IsWindow(job->hwnd)) {
        PostMessageW(job->hwnd, WM_CC_BT_DONE, (WPARAM)(ok ? 1 : 0), (LPARAM)state);
    }
    free(job);
    return 0;
}

typedef struct {
    HWND hwnd;
    LONG gen;
    BOOL full;
} WifiScanJob;

typedef struct {
    LONG gen;
    BOOL final;
    int count;
    AsWifiNetwork nets[AS_WIFI_MAX_NETWORKS];
} WifiScanResult;

static void cc_post_scan(HWND hwnd, LONG gen, BOOL final, DWORD wait_ms)
{
    WifiScanResult *res = (WifiScanResult *)calloc(1, sizeof(WifiScanResult));
    if (!res) return;
    res->gen = gen;
    res->final = final;
    res->count = as_wifi_list_networks(res->nets, AS_WIFI_MAX_NETWORKS, wait_ms);
    if (!IsWindow(hwnd) || !PostMessageW(hwnd, WM_CC_SCAN_DONE, 0, (LPARAM)res)) free(res);
}

static DWORD WINAPI cc_wifi_scan_thread(LPVOID param)
{
    WifiScanJob *job = (WifiScanJob *)param;
    cc_post_scan(job->hwnd, job->gen, !job->full, 0);
    if (job->full) cc_post_scan(job->hwnd, job->gen, TRUE, 4000);
    free(job);
    return 0;
}

typedef struct {
    HWND hwnd;
    AsWifiNetwork net;
    wchar_t password[CC_PASSWORD_CAP + 1];
    BOOL auto_connect;
} WifiJoinJob;

static DWORD WINAPI cc_wifi_join_thread(LPVOID param)
{
    WifiJoinJob *job = (WifiJoinJob *)param;
    BOOL had_key = job->password[0] != L'\0';
    AsWifiConnectResult r = as_wifi_connect(&job->net, had_key ? job->password : NULL, job->auto_connect);
    SecureZeroMemory(job->password, sizeof(job->password));
    if (IsWindow(job->hwnd)) PostMessageW(job->hwnd, WM_CC_JOIN_DONE, (WPARAM)r, (LPARAM)had_key);
    free(job);
    return 0;
}

static DWORD WINAPI cc_wifi_leave_thread(LPVOID param)
{
    HWND hwnd = (HWND)param;
    BOOL ok = as_wifi_disconnect();
    if (ok) Sleep(600);
    if (IsWindow(hwnd)) PostMessageW(hwnd, WM_CC_LEAVE_DONE, (WPARAM)ok, 0);
    return 0;
}

static void cc_start_thread(LPTHREAD_START_ROUTINE fn, void *job)
{
    HANDLE th = CreateThread(NULL, 0, fn, job, 0, NULL);
    if (th) CloseHandle(th);
    else free(job);
}

static void cc_start_scan(CcState *st, BOOL full)
{
    if (st->selftest_mode) return;
    WifiScanJob *job = (WifiScanJob *)calloc(1, sizeof(WifiScanJob));
    if (!job) return;
    job->hwnd = st->hwnd;
    job->gen = ++st->scan_gen;
    job->full = full;
    if (full) st->scanning = TRUE;
    cc_start_thread(cc_wifi_scan_thread, job);
}

static void cc_compute_position(CcState *st, int w, int h, int *out_x, int *out_y)
{
    HMONITOR mon = MonitorFromPoint(st->anchor_phys, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi = {0};
    mi.cbSize = sizeof(mi);
    RECT b = { 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
    if (mon && GetMonitorInfoW(mon, &mi)) {
        b = mi.rcMonitor;
    }
    int margin = cc_px(st, 8);
    int left = st->anchor_phys.x - w / 2;
    int top = st->anchor_phys.y + cc_px(st, 6);
    if (left + w > b.right - margin) left = b.right - margin - w;
    if (left < b.left + margin) left = b.left + margin;
    if (top + h > b.bottom - margin) top = b.bottom - margin - h;
    if (top < b.top + margin) top = b.top + margin;
    *out_x = left;
    *out_y = top;
}

static void cc_apply_frame(CcState *st, int win_w, int win_h)
{
    if (win_w != st->win_w || win_h != st->win_h) {
        st->win_w = win_w;
        st->win_h = win_h;
        int wx = 0, wy = 0;
        cc_compute_position(st, win_w, win_h, &wx, &wy);
        SetWindowPos(st->hwnd, HWND_TOPMOST, wx, wy, win_w, win_h, SWP_NOACTIVATE);
    }

    AsColor acrylic_tint = st->dark ? as_rgba(30, 30, 34, 208) : as_rgba(246, 246, 248, 214);
    as_window_set_acrylic(st->win, acrylic_tint, st->dark, AS_CORNER_ROUND);

    AsColor bg_fill = as_window_has_acrylic(st->win)
        ? as_rgba(0, 0, 0, 0)
        : (st->dark ? as_rgba(32, 32, 36, 248) : as_rgba(248, 248, 250, 248));
    AsColor bg_bd = st->dark ? as_rgba(255, 255, 255, 44) : as_rgba(0, 0, 0, 28);
    as_visual_render_round_rect_in_canvas(
        st->v_bg, win_w, win_h, 0.0f, 0.0f, (float)win_w, (float)win_h,
        (float)cc_px(st, 12), bg_fill, bg_bd, 1.0f);
    as_visual_set_transform(st->v_bg, 0.0f, 0.0f, 1.0f, 1.0f);
}

static void cc_show(AsVisual *v, BOOL on)
{
    as_visual_set_visible(v, on);
    if (!on) as_visual_set_hit_box(v, -1, (RECT){0});
}

static void cc_show_main(CcState *st, BOOL on)
{
    AsVisual *vs[] = {
        st->v_tile_wifi, st->v_tile_wifi_more, st->v_tile_bt, st->v_tile_focus, st->v_tile_dark,
        st->v_bright_hdr, st->v_bright_val, st->v_bright_slider, st->v_vol_hdr, st->v_vol_val,
        st->v_vol_mute, st->v_vol_slider, st->v_sep, st->v_settings
    };
    for (size_t i = 0; i < ARRAYSIZE(vs); i++) cc_show(vs[i], on);
}

static void cc_show_wifi(CcState *st, BOOL on)
{
    AsVisual *vs[] = {
        st->v_w_back, st->v_w_title, st->v_w_scan, st->v_w_switch, st->v_w_empty, st->v_w_msg,
        st->v_w_check, st->v_w_field, st->v_w_eye, st->v_w_primary, st->v_w_secondary,
        st->v_w_sep, st->v_w_settings
    };
    for (size_t i = 0; i < ARRAYSIZE(vs); i++) cc_show(vs[i], on);
    for (int i = 0; i < CC_ROW_SLOTS; i++) cc_show(st->v_w_rows[i], on);
}

static const AsWifiNetwork *cc_connected_network(const CcState *st)
{
    if (st->wifi_state != AS_RADIO_ON) return NULL;
    for (int i = 0; i < st->net_count; i++) {
        if (st->nets[i].connected) return &st->nets[i];
    }
    return NULL;
}

static int cc_selected_index(const CcState *st)
{
    if (!st->sel_ssid[0]) return -1;
    for (int i = 0; i < st->net_count; i++) {
        if (wcscmp(st->nets[i].ssid, st->sel_ssid) == 0) return i;
    }
    return -1;
}

static int cc_parse_module(const char *id)
{
    static const char *const k_ids[CC_MOD_COUNT] = { "wifi", "bluetooth", "focus", "dark", "brightness", "volume" };
    for (int i = 0; i < CC_MOD_COUNT; i++) {
        if (_stricmp(id, k_ids[i]) == 0) return i;
    }
    return -1;
}

static const wchar_t *cc_focus_sub(const CcState *st)
{
    if (st->focus_failed) return L"\u5207\u6362\u5931\u8d25";
    switch (st->focus_state) {
    case AS_RADIO_ON: return L"\u5df2\u5f00\u542f";
    case AS_RADIO_OFF: return L"\u5df2\u5173\u95ed";
    case AS_RADIO_UNAVAILABLE: return L"\u4e0d\u53ef\u7528";
    default: return L"\u68c0\u6d4b\u4e2d\u2026";
    }
}

static void cc_render_tile(CcState *st, int module, RECT r)
{
    int w = r.right - r.left;
    int h = r.bottom - r.top;
    AsVisual *v = NULL;
    switch (module) {
    case CC_MOD_WIFI: {
        int more_w = cc_px(st, 34);
        const AsWifiNetwork *joined = cc_connected_network(st);
        v = st->v_tile_wifi;
        as_visual_render_toggle_tile_split(v, w, h, 0xE701, L"Wi-Fi",
            joined ? joined->ssid : st->wifi_sub,
            st->wifi_state == AS_RADIO_ON, st->hovered_hit == CC_HIT_WIFI,
            more_w, st->hovered_hit == CC_HIT_WIFI_MORE, st->dark, st->dpi);
        as_visual_set_hit_box(v, CC_HIT_WIFI, (RECT){ r.left, r.top, r.right - more_w, r.bottom });
        as_visual_set_visible(st->v_tile_wifi_more, TRUE);
        as_visual_set_hit_box(st->v_tile_wifi_more, CC_HIT_WIFI_MORE, (RECT){ r.right - more_w, r.top, r.right, r.bottom });
        break;
    }
    case CC_MOD_BT:
        v = st->v_tile_bt;
        as_visual_render_toggle_tile(v, w, h, 0xE702, L"\u84dd\u7259", st->bt_sub,
            st->bt_state == AS_RADIO_ON, st->hovered_hit == CC_HIT_BT, st->dark, st->dpi);
        as_visual_set_hit_box(v, CC_HIT_BT, r);
        break;
    case CC_MOD_FOCUS:
        v = st->v_tile_focus;
        as_visual_render_toggle_tile(v, w, h, 0xE708, L"\u52ff\u6270\u6a21\u5f0f", cc_focus_sub(st),
            st->focus_state == AS_RADIO_ON, st->hovered_hit == CC_HIT_FOCUS, st->dark, st->dpi);
        as_visual_set_hit_box(v, CC_HIT_FOCUS, r);
        break;
    case CC_MOD_DARK:
        v = st->v_tile_dark;
        as_visual_render_toggle_tile(v, w, h, 0xE793,
            L"\u6df1\u8272\u6a21\u5f0f", st->dark ? L"\u5df2\u5f00\u542f" : L"\u5df2\u5173\u95ed",
            st->dark, st->hovered_hit == CC_HIT_DARK, st->dark, st->dpi);
        as_visual_set_hit_box(v, CC_HIT_DARK, r);
        break;
    default:
        return;
    }
    as_visual_set_transform(v, (float)r.left, (float)r.top, 1.0f, 1.0f);
    as_visual_set_visible(v, TRUE);
}

static void cc_render_main(CcState *st)
{
    int pad = cc_px(st, 14);
    int gap = cc_px(st, 10);
    int win_w = cc_px(st, 320);
    int inner_w = win_w - 2 * pad;
    int tile_w = (inner_w - gap) / 2;
    int tile_h = cc_px(st, 58);
    int label_h = cc_px(st, 20);
    int slider_h = cc_px(st, 24);
    int link_h = cc_px(st, 30);

    cc_show_wifi(st, FALSE);
    cc_show_main(st, FALSE);
    st->rc_bright_slider = (RECT){0};
    st->rc_vol_slider = (RECT){0};

    AsColor lbl_col = st->dark ? as_rgba(255, 255, 255, 232) : as_rgba(22, 22, 26, 232);
    AsColor sub_col = st->dark ? as_rgba(255, 255, 255, 155) : as_rgba(22, 22, 26, 150);
    AsTextStyle hdr_style = { L"Microsoft YaHei UI", (float)cc_px(st, 12), 600, lbl_col, AS_TEXT_ALIGN_LEFT, FALSE };
    AsTextStyle val_style = { L"Segoe UI Variable Text", (float)cc_px(st, 12), 400, sub_col, AS_TEXT_ALIGN_RIGHT, FALSE };

    /* Modules follow menuBar.controlCenter; tiles flow through a two-column grid, sliders take full rows. */
    int y = pad;
    int col = 0;
    BOOL placed[CC_MOD_COUNT] = { FALSE };
    for (int i = 0; i < st->cfg.menu_bar.cc_module_count; i++) {
        int m = cc_parse_module(st->cfg.menu_bar.cc_modules[i]);
        if (m < 0 || placed[m]) continue;
        placed[m] = TRUE;
        if (m <= CC_MOD_DARK) {
            int x = pad + col * (tile_w + gap);
            RECT r = { x, y, col ? pad + inner_w : x + tile_w, y + tile_h };
            cc_render_tile(st, m, r);
            if (++col == 2) {
                col = 0;
                y += tile_h + gap;
            }
            continue;
        }
        if (col) {
            col = 0;
            y += tile_h + gap;
        }
        if (m == CC_MOD_BRIGHT && st->brightness < 0) continue;
        int y_lbl = y + cc_px(st, 4);
        int y_sl = y_lbl + label_h + cc_px(st, 4);
        if (m == CC_MOD_BRIGHT) {
            as_visual_render_text(st->v_bright_hdr, inner_w / 2, label_h, L"\u663e\u793a\u5668\u4eae\u5ea6", hdr_style);
            as_visual_set_transform(st->v_bright_hdr, (float)pad, (float)y_lbl, 1.0f, 1.0f);
            wchar_t btxt[16];
            swprintf(btxt, ARRAYSIZE(btxt), L"%d%%", st->brightness);
            as_visual_render_text(st->v_bright_val, inner_w / 2, label_h, btxt, val_style);
            as_visual_set_transform(st->v_bright_val, (float)(pad + inner_w / 2), (float)y_lbl, 1.0f, 1.0f);
            st->rc_bright_slider = (RECT){ pad, y_sl, pad + inner_w, y_sl + slider_h };
            as_visual_render_slider(st->v_bright_slider, inner_w, slider_h,
                (float)st->brightness / 100.0f, TRUE, st->dark, st->dpi);
            as_visual_set_transform(st->v_bright_slider, (float)pad, (float)y_sl, 1.0f, 1.0f);
            as_visual_set_hit_box(st->v_bright_slider, CC_HIT_BRIGHT, st->rc_bright_slider);
            as_visual_set_visible(st->v_bright_hdr, TRUE);
            as_visual_set_visible(st->v_bright_val, TRUE);
            as_visual_set_visible(st->v_bright_slider, TRUE);
        } else {
            as_visual_render_text(st->v_vol_hdr, inner_w / 2, label_h, L"\u58f0\u97f3", hdr_style);
            as_visual_set_transform(st->v_vol_hdr, (float)pad, (float)y_lbl, 1.0f, 1.0f);
            wchar_t vtxt[24];
            if (st->muted) lstrcpynW(vtxt, L"\u9759\u97f3", ARRAYSIZE(vtxt));
            else swprintf(vtxt, ARRAYSIZE(vtxt), L"%d%%", (int)(st->volume * 100.0f + 0.5f));
            as_visual_render_text(st->v_vol_val, inner_w / 2, label_h, vtxt, val_style);
            as_visual_set_transform(st->v_vol_val, (float)(pad + inner_w / 2), (float)y_lbl, 1.0f, 1.0f);

            int mute_w = cc_px(st, 28);
            int mute_gap = cc_px(st, 8);
            RECT r_mute = { pad, y_sl, pad + mute_w, y_sl + slider_h };
            wchar_t mglyph[2] = { as_status_volume_glyph_for(st->volume, st->muted), 0 };
            AsTextStyle mstyle = { L"Segoe Fluent Icons", (float)cc_px(st, 13), 400, lbl_col, AS_TEXT_ALIGN_CENTER, FALSE };
            AsColor mbg = (st->hovered_hit == CC_HIT_MUTE)
                ? (st->dark ? as_rgba(255, 255, 255, 38) : as_rgba(0, 0, 0, 24))
                : (st->dark ? as_rgba(255, 255, 255, 20) : as_rgba(0, 0, 0, 12));
            as_visual_render_round_button(st->v_vol_mute, mute_w, slider_h, mglyph, mstyle,
                (float)cc_px(st, 8), mbg, as_rgba(0, 0, 0, 0));
            as_visual_set_transform(st->v_vol_mute, (float)r_mute.left, (float)r_mute.top, 1.0f, 1.0f);
            as_visual_set_hit_box(st->v_vol_mute, CC_HIT_MUTE, r_mute);

            int vsl_w = inner_w - mute_w - mute_gap;
            st->rc_vol_slider = (RECT){ pad + mute_w + mute_gap, y_sl, pad + inner_w, y_sl + slider_h };
            as_visual_render_slider(st->v_vol_slider, vsl_w, slider_h,
                st->muted ? 0.0f : st->volume, !st->muted, st->dark, st->dpi);
            as_visual_set_transform(st->v_vol_slider, (float)st->rc_vol_slider.left, (float)st->rc_vol_slider.top, 1.0f, 1.0f);
            as_visual_set_hit_box(st->v_vol_slider, CC_HIT_VOLUME, st->rc_vol_slider);
            as_visual_set_visible(st->v_vol_hdr, TRUE);
            as_visual_set_visible(st->v_vol_val, TRUE);
            as_visual_set_visible(st->v_vol_mute, TRUE);
            as_visual_set_visible(st->v_vol_slider, TRUE);
        }
        y = y_sl + slider_h + cc_px(st, 12);
    }
    if (col) y += tile_h + gap;
    y += cc_px(st, 2);

    AsColor sep_col = st->dark ? as_rgba(255, 255, 255, 28) : as_rgba(0, 0, 0, 22);
    as_visual_render_solid_bar(st->v_sep, inner_w, 1, sep_col, as_rgba(0, 0, 0, 0));
    as_visual_set_transform(st->v_sep, (float)pad, (float)y, 1.0f, 1.0f);
    as_visual_set_visible(st->v_sep, TRUE);
    y += cc_px(st, 12);

    /* The one way out to settings: the menu bar's settings menu */
    AsTextStyle lstyle = { L"Microsoft YaHei UI", (float)cc_px(st, 12), 400, lbl_col, AS_TEXT_ALIGN_CENTER, FALSE };
    AsColor lbg = st->hovered_hit == CC_HIT_SETTINGS
        ? (st->dark ? as_rgba(255, 255, 255, 42) : as_rgba(0, 0, 0, 26))
        : (st->dark ? as_rgba(255, 255, 255, 18) : as_rgba(0, 0, 0, 12));
    as_visual_render_round_button(st->v_settings, inner_w, link_h, L"\u8bbe\u7f6e\u2026", lstyle,
        (float)cc_px(st, 8), lbg, as_rgba(0, 0, 0, 0));
    as_visual_set_transform(st->v_settings, (float)pad, (float)y, 1.0f, 1.0f);
    as_visual_set_hit_box(st->v_settings, CC_HIT_SETTINGS, (RECT){ pad, y, pad + inner_w, y + link_h });
    as_visual_set_visible(st->v_settings, TRUE);
    y += link_h + pad;

    cc_apply_frame(st, win_w, y);
}

static void cc_render_button(CcState *st, AsVisual *v, RECT r, const wchar_t *label, BOOL accent, int hit)
{
    BOOL hov = (st->hovered_hit == hit);
    AsColor fg = accent ? as_rgba(255, 255, 255, 255)
        : (st->dark ? as_rgba(255, 255, 255, 235) : as_rgba(22, 22, 26, 235));
    AsColor bg = accent
        ? (hov ? as_rgba(40, 148, 255, 255) : as_rgba(10, 132, 255, 255))
        : (st->dark ? as_rgba(255, 255, 255, hov ? 42 : 24) : as_rgba(255, 255, 255, hov ? 255 : 210));
    AsColor bd = accent ? as_rgba(0, 0, 0, 0) : (st->dark ? as_rgba(255, 255, 255, 30) : as_rgba(0, 0, 0, 30));
    AsTextStyle ts = { L"Microsoft YaHei UI", (float)cc_px(st, 12), 400, fg, AS_TEXT_ALIGN_CENTER, TRUE };
    as_visual_render_round_button(v, r.right - r.left, r.bottom - r.top, label, ts, (float)cc_px(st, 5), bg, bd);
    as_visual_set_transform(v, (float)r.left, (float)r.top, 1.0f, 1.0f);
    as_visual_set_hit_box(v, hit, r);
    as_visual_set_visible(v, TRUE);
}

static void cc_render_label(CcState *st, AsVisual *v, RECT r, const wchar_t *text, BOOL secondary, AsTextAlign align)
{
    AsColor col = secondary
        ? (st->dark ? as_rgba(255, 255, 255, 160) : as_rgba(22, 22, 26, 150))
        : (st->dark ? as_rgba(255, 255, 255, 240) : as_rgba(22, 22, 26, 240));
    AsTextStyle ts = { L"Microsoft YaHei UI", (float)cc_px(st, secondary ? 11 : 14), secondary ? 400 : 600,
        col, align, TRUE };
    as_visual_render_text(v, r.right - r.left, r.bottom - r.top, text, ts);
    as_visual_set_transform(v, (float)r.left, (float)r.top, 1.0f, 1.0f);
    as_visual_set_visible(v, TRUE);
}

static int cc_expanded_extra(const CcState *st, const AsWifiNetwork *n)
{
    (void)n;
    if (st->exp_mode == CC_EXP_BUSY) return cc_px(st, 30);
    int e = 0;
    if (st->exp_msg[0] || st->exp_mode == CC_EXP_PASSWORD) e += cc_px(st, 22);
    if (st->exp_mode == CC_EXP_PASSWORD) e += cc_px(st, 40);
    return e + cc_px(st, 42);
}

static void cc_render_wifi(CcState *st)
{
    int pad = cc_px(st, 14);
    int win_w = cc_px(st, 320);
    int inner_w = win_w - 2 * pad;
    int header_h = cc_px(st, 32);
    int row_h = cc_px(st, 48);
    int row_gap = cc_px(st, 2);
    int list_max = cc_px(st, 48 * 6 + 2 * 5);
    BOOL radio_on = (st->wifi_state == AS_RADIO_ON);
    int count = (radio_on && st->net_count > 0) ? st->net_count : 0;
    int sel = cc_selected_index(st);

    struct { int net, y, h; } rows[CC_ROW_SLOTS];
    int n_rows = 0, used = 0;
    if (st->scroll > count - 1) st->scroll = count > 0 ? count - 1 : 0;
    if (sel >= 0 && sel < st->scroll) st->scroll = sel;
    for (;;) {
        n_rows = 0;
        used = 0;
        for (int i = st->scroll; i < count && n_rows < CC_ROW_SLOTS; i++) {
            int h = row_h + (i == sel ? cc_expanded_extra(st, &st->nets[i]) : 0);
            if (n_rows > 0 && used + h > list_max) break;
            rows[n_rows].net = i;
            rows[n_rows].y = used;
            rows[n_rows].h = h;
            n_rows++;
            used += h + row_gap;
        }
        if (sel > st->scroll && n_rows > 0 && rows[n_rows - 1].net < sel) {
            st->scroll++;
            continue;
        }
        break;
    }
    int list_h = n_rows > 0 ? used - row_gap : cc_px(st, 64);

    int y_header = pad;
    int y_list = y_header + header_h + cc_px(st, 10);
    int y_sep = y_list + list_h + cc_px(st, 10);
    int y_footer = y_sep + cc_px(st, 9);
    int footer_h = cc_px(st, 30);
    cc_apply_frame(st, win_w, y_footer + footer_h + pad);
    cc_show_main(st, FALSE);
    cc_show_wifi(st, FALSE);

    /* Header: back, title, scan state, radio switch */
    int back_w = cc_px(st, 32);
    RECT r_back = { pad, y_header, pad + back_w, y_header + header_h };
    AsColor ink = st->dark ? as_rgba(255, 255, 255, 235) : as_rgba(22, 22, 26, 235);
    AsTextStyle gs = { L"Segoe Fluent Icons", (float)cc_px(st, 12), 400, ink, AS_TEXT_ALIGN_CENTER, FALSE };
    AsColor back_bg = st->hovered_hit == CC_HIT_W_BACK
        ? (st->dark ? as_rgba(255, 255, 255, 30) : as_rgba(0, 0, 0, 16))
        : as_rgba(0, 0, 0, 0);
    as_visual_render_round_button(st->v_w_back, back_w, header_h, L"\xE72B", gs, (float)cc_px(st, 6),
        back_bg, as_rgba(0, 0, 0, 0));
    as_visual_set_transform(st->v_w_back, (float)r_back.left, (float)r_back.top, 1.0f, 1.0f);
    as_visual_set_hit_box(st->v_w_back, CC_HIT_W_BACK, r_back);
    as_visual_set_visible(st->v_w_back, TRUE);

    int switch_w = cc_px(st, 48);
    RECT r_switch = { pad + inner_w - switch_w, y_header, pad + inner_w, y_header + header_h };
    RECT r_title = { r_back.right + cc_px(st, 6), y_header, r_back.right + cc_px(st, 76), y_header + header_h };
    cc_render_label(st, st->v_w_title, r_title, L"Wi-Fi", FALSE, AS_TEXT_ALIGN_LEFT);
    if (st->scanning && radio_on) {
        RECT r_scan = { r_title.right, y_header, r_switch.left - cc_px(st, 6), y_header + header_h };
        cc_render_label(st, st->v_w_scan, r_scan, L"\u6B63\u5728\u641C\u7D22\u2026", TRUE, AS_TEXT_ALIGN_RIGHT);
    }
    if (st->wifi_state != AS_RADIO_UNKNOWN) {
        as_visual_render_switch(st->v_w_switch, switch_w, header_h, radio_on,
            st->hovered_hit == CC_HIT_W_SWITCH, st->dark, st->dpi);
        as_visual_set_transform(st->v_w_switch, (float)r_switch.left, (float)r_switch.top, 1.0f, 1.0f);
        as_visual_set_hit_box(st->v_w_switch, CC_HIT_W_SWITCH, r_switch);
        as_visual_set_visible(st->v_w_switch, TRUE);
    }

    /* Network rows */
    for (int i = 0; i < CC_ROW_SLOTS; i++) st->slot_net[i] = -1;
    if (n_rows == 0) {
        const wchar_t *empty =
            st->net_count < 0 ? L"\u672A\u627E\u5230\u65E0\u7EBF\u7F51\u5361" :
            !radio_on ? L"Wi-Fi \u5DF2\u5173\u95ED" :
            st->scanning ? L"\u6B63\u5728\u641C\u7D22\u7F51\u7EDC\u2026" :
            L"\u672A\u627E\u5230\u7F51\u7EDC";
        RECT r_empty = { pad, y_list, pad + inner_w, y_list + list_h };
        cc_render_label(st, st->v_w_empty, r_empty, empty, TRUE, AS_TEXT_ALIGN_CENTER);
    }
    for (int i = 0; i < n_rows; i++) {
        const AsWifiNetwork *n = &st->nets[rows[i].net];
        BOOL expanded = (rows[i].net == sel);
        RECT r = { pad, y_list + rows[i].y, pad + inner_w, y_list + rows[i].y + rows[i].h };
        const wchar_t *status = NULL;
        if (n->connected) status = n->secured ? L"\u5DF2\u8FDE\u63A5\uFF0C\u5B89\u5168" : L"\u5DF2\u8FDE\u63A5\uFF0C\u5F00\u653E";
        else if (expanded) status = n->secured ? L"\u5B89\u5168" : L"\u5F00\u653E";
        st->slot_net[i] = rows[i].net;
        as_visual_render_wifi_row(st->v_w_rows[i], inner_w, rows[i].h, row_h,
            as_wifi_signal_bars(n->signal), n->secured, n->ssid, status, n->connected,
            st->hovered_hit == CC_HIT_W_ROW + i, expanded, st->dark, st->dpi);
        as_visual_set_transform(st->v_w_rows[i], (float)r.left, (float)r.top, 1.0f, 1.0f);
        RECT hit = { r.left, r.top, r.right, r.top + row_h };
        as_visual_set_hit_box(st->v_w_rows[i], CC_HIT_W_ROW + i, hit);
        as_visual_set_visible(st->v_w_rows[i], TRUE);

        if (!expanded) continue;
        int cl = pad + cc_px(st, 46);
        int cr = pad + inner_w - cc_px(st, 12);
        int cy = r.top + row_h;
        if (st->exp_mode == CC_EXP_BUSY) {
            RECT rm = { cl, cy, cr, cy + cc_px(st, 22) };
            cc_render_label(st, st->v_w_msg, rm, st->exp_msg, TRUE, AS_TEXT_ALIGN_LEFT);
            continue;
        }
        if (st->exp_msg[0] || st->exp_mode == CC_EXP_PASSWORD) {
            RECT rm = { cl, cy, cr, cy + cc_px(st, 22) };
            cc_render_label(st, st->v_w_msg, rm,
                st->exp_msg[0] ? st->exp_msg : L"\u8F93\u5165\u7F51\u7EDC\u5B89\u5168\u5BC6\u94A5", TRUE, AS_TEXT_ALIGN_LEFT);
            cy += cc_px(st, 22);
        }
        int btn_h = cc_px(st, 32);
        int btn_gap = cc_px(st, 8);
        if (st->exp_mode == CC_EXP_PASSWORD) {
            wchar_t shown[CC_PASSWORD_CAP + 1];
            size_t len = wcslen(st->password);
            for (size_t k = 0; k < len; k++) shown[k] = st->show_password ? st->password[k] : L'\x2022';
            shown[len] = L'\0';
            RECT rf = { cl, cy, cr, cy + btn_h };
            as_visual_render_text_field(st->v_w_field, rf.right - rf.left, btn_h, shown,
                L"\u8F93\u5165\u7F51\u7EDC\u5B89\u5168\u5BC6\u94A5", TRUE, st->caret_on,
                st->show_password ? 0xED1A : 0xE7B3, st->hovered_hit == CC_HIT_W_EYE, st->dark, st->dpi);
            SecureZeroMemory(shown, sizeof(shown));
            as_visual_set_transform(st->v_w_field, (float)rf.left, (float)rf.top, 1.0f, 1.0f);
            as_visual_set_hit_box(st->v_w_field, CC_HIT_W_FIELD, rf);
            as_visual_set_visible(st->v_w_field, TRUE);
            RECT re = { rf.right - cc_px(st, 33), rf.top, rf.right, rf.bottom };
            as_visual_set_hit_box(st->v_w_eye, CC_HIT_W_EYE, re);
            as_visual_set_visible(st->v_w_eye, TRUE);
            cy += btn_h + btn_gap;

            int half = (cr - cl - btn_gap) / 2;
            RECT rp = { cl, cy, cl + half, cy + btn_h };
            RECT rs = { cr - half, cy, cr, cy + btn_h };
            cc_render_button(st, st->v_w_primary, rp, L"\u4E0B\u4E00\u6B65", TRUE, CC_HIT_W_PRIMARY);
            cc_render_button(st, st->v_w_secondary, rs, L"\u53D6\u6D88", FALSE, CC_HIT_W_SECONDARY);
            continue;
        }
        int bw = cc_px(st, 104);
        RECT rp = { cr - bw, cy, cr, cy + btn_h };
        if (n->connected) {
            cc_render_button(st, st->v_w_primary, rp, L"\u65AD\u5F00\u8FDE\u63A5", FALSE, CC_HIT_W_PRIMARY);
        } else {
            cc_render_button(st, st->v_w_primary, rp, L"\u8FDE\u63A5", TRUE, CC_HIT_W_PRIMARY);
            if (!n->has_profile) {
                RECT rc = { cl, cy, rp.left - btn_gap, cy + btn_h };
                as_visual_render_checkbox(st->v_w_check, rc.right - rc.left, btn_h, st->auto_connect,
                    L"\u81EA\u52A8\u8FDE\u63A5", st->hovered_hit == CC_HIT_W_CHECK, st->dark, st->dpi);
                as_visual_set_transform(st->v_w_check, (float)rc.left, (float)rc.top, 1.0f, 1.0f);
                as_visual_set_hit_box(st->v_w_check, CC_HIT_W_CHECK, rc);
                as_visual_set_visible(st->v_w_check, TRUE);
            }
        }
    }

    AsColor sep_col = st->dark ? as_rgba(255, 255, 255, 28) : as_rgba(0, 0, 0, 22);
    as_visual_render_solid_bar(st->v_w_sep, inner_w, 1, sep_col, as_rgba(0, 0, 0, 0));
    as_visual_set_transform(st->v_w_sep, (float)pad, (float)y_sep, 1.0f, 1.0f);
    as_visual_set_visible(st->v_w_sep, TRUE);

    RECT r_more = { pad, y_footer, pad + cc_px(st, 132), y_footer + footer_h };
    BOOL hov = st->hovered_hit == CC_HIT_W_SETTINGS;
    AsTextStyle ls = { L"Microsoft YaHei UI", (float)cc_px(st, 12), 400, ink, AS_TEXT_ALIGN_CENTER, FALSE };
    as_visual_render_round_button(st->v_w_settings, r_more.right - r_more.left, footer_h,
        L"\u66F4\u591A Wi-Fi \u8BBE\u7F6E", ls, (float)cc_px(st, 6),
        hov ? (st->dark ? as_rgba(255, 255, 255, 30) : as_rgba(0, 0, 0, 16)) : as_rgba(0, 0, 0, 0),
        as_rgba(0, 0, 0, 0));
    as_visual_set_transform(st->v_w_settings, (float)r_more.left, (float)r_more.top, 1.0f, 1.0f);
    as_visual_set_hit_box(st->v_w_settings, CC_HIT_W_SETTINGS, r_more);
    as_visual_set_visible(st->v_w_settings, TRUE);
}

static void cc_render_all(CcState *st)
{
    if (!st || !st->win) return;
    if (st->page == CC_PAGE_WIFI) cc_render_wifi(st);
    else cc_render_main(st);
    as_window_commit(st->win);
}

static float slider_ratio_from_x(RECT rc, int x)
{
    int w = rc.right - rc.left;
    if (w <= 1) return 0.0f;
    float r = (float)(x - rc.left) / (float)w;
    if (r < 0.0f) r = 0.0f;
    if (r > 1.0f) r = 1.0f;
    return r;
}

static void cc_notify_menubar_audio(void)
{
    HWND menu = FindWindowW(L"AquaShell.MenuBar", NULL);
    if (menu) {
        PostMessageW(menu, AS_MSG_SHELL_AUDIO_SYNC, 0, 0);
    }
}

static void cc_sync_audio_from_system(CcState *st)
{
    if (!st || st->selftest_mode || st->dragging_hit == CC_HIT_VOLUME) return;
    float vol = 0.0f;
    BOOL muted = FALSE;
    if (!as_status_audio_read(&vol, &muted)) return;
    float diff = vol - st->volume;
    if (diff < 0.0f) diff = -diff;
    if (diff > 0.004f || muted != st->muted) {
        st->volume = vol;
        st->muted = muted;
        cc_render_all(st);
    }
}

static void cc_apply_slider_drag(CcState *st, int x)
{
    if (st->dragging_hit == CC_HIT_BRIGHT && st->brightness >= 0) {
        int pct = (int)(slider_ratio_from_x(st->rc_bright_slider, x) * 100.0f + 0.5f);
        if (pct != st->brightness) {
            cc_schedule_brightness(st, pct);
            cc_render_all(st);
        }
    } else if (st->dragging_hit == CC_HIT_VOLUME) {
        float vol = slider_ratio_from_x(st->rc_vol_slider, x);
        st->volume = vol;
        st->muted = (vol <= 0.001f);
        if (!st->selftest_mode) {
            as_status_audio_set_volume(vol);
            cc_notify_menubar_audio();
        }
        cc_render_all(st);
    }
}

static BOOL cc_busy(const CcState *st)
{
    return st->sel_ssid[0] && st->exp_mode == CC_EXP_BUSY;
}

static void cc_clear_password(CcState *st)
{
    SecureZeroMemory(st->password, sizeof(st->password));
    st->show_password = FALSE;
    KillTimer(st->hwnd, k_cc_timer_caret);
}

static void cc_collapse(CcState *st)
{
    st->sel_ssid[0] = L'\0';
    st->exp_mode = CC_EXP_ACTIONS;
    st->exp_msg[0] = L'\0';
    cc_clear_password(st);
}

static void cc_set_msg(CcState *st, const wchar_t *msg)
{
    lstrcpynW(st->exp_msg, msg ? msg : L"", ARRAYSIZE(st->exp_msg));
}

static void cc_enter_password(CcState *st, const wchar_t *msg)
{
    cc_clear_password(st);
    st->exp_mode = CC_EXP_PASSWORD;
    cc_set_msg(st, msg);
    st->caret_on = TRUE;
    if (!st->selftest_mode) SetTimer(st->hwnd, k_cc_timer_caret, 530, NULL);
}

static void cc_join(CcState *st, const AsWifiNetwork *n, const wchar_t *password)
{
    st->exp_mode = CC_EXP_BUSY;
    cc_set_msg(st, L"\u6B63\u5728\u8FDE\u63A5\u2026");
    KillTimer(st->hwnd, k_cc_timer_caret);
    if (st->selftest_mode) return;
    WifiJoinJob *job = (WifiJoinJob *)calloc(1, sizeof(WifiJoinJob));
    if (!job) {
        st->exp_mode = CC_EXP_ACTIONS;
        cc_set_msg(st, L"\u65E0\u6CD5\u8FDE\u63A5\u5230\u6B64\u7F51\u7EDC");
        return;
    }
    job->hwnd = st->hwnd;
    job->net = *n;
    job->auto_connect = st->auto_connect;
    if (password) lstrcpynW(job->password, password, ARRAYSIZE(job->password));
    HANDLE th = CreateThread(NULL, 0, cc_wifi_join_thread, job, 0, NULL);
    if (th) {
        CloseHandle(th);
    } else {
        SecureZeroMemory(job, sizeof(*job));
        free(job);
        st->exp_mode = CC_EXP_ACTIONS;
        cc_set_msg(st, L"\u65E0\u6CD5\u8FDE\u63A5\u5230\u6B64\u7F51\u7EDC");
    }
}

static void cc_submit_password(CcState *st)
{
    int idx = cc_selected_index(st);
    if (idx < 0) return;
    size_t len = wcslen(st->password);
    if (len < 8) {
        cc_set_msg(st, L"\u5BC6\u7801\u81F3\u5C11\u9700\u8981 8 \u4E2A\u5B57\u7B26");
        return;
    }
    cc_join(st, &st->nets[idx], st->password);
    cc_clear_password(st);
}

static void cc_leave(CcState *st)
{
    st->exp_mode = CC_EXP_BUSY;
    cc_set_msg(st, L"\u6B63\u5728\u65AD\u5F00\u8FDE\u63A5\u2026");
    if (st->selftest_mode) return;
    HANDLE th = CreateThread(NULL, 0, cc_wifi_leave_thread, st->hwnd, 0, NULL);
    if (th) {
        CloseHandle(th);
    } else {
        st->exp_mode = CC_EXP_ACTIONS;
        cc_set_msg(st, L"\u65E0\u6CD5\u65AD\u5F00\u8FDE\u63A5");
    }
}

static void cc_toggle_wifi_radio(CcState *st)
{
    BOOL next_on = (st->wifi_state != AS_RADIO_ON);
    lstrcpynW(st->wifi_sub, L"\x5207\x6362\x4E2D\x2026", ARRAYSIZE(st->wifi_sub));
    if (!next_on && !cc_busy(st)) cc_collapse(st);
    cc_render_all(st);
    if (st->selftest_mode) return;
    WifiToggleJob *job = (WifiToggleJob *)calloc(1, sizeof(WifiToggleJob));
    if (!job) return;
    job->hwnd = st->hwnd;
    job->target_on = next_on;
    cc_start_thread(cc_wifi_toggle_thread, job);
}

static void cc_handle_wifi_click(CcState *st, int hit)
{
    if (hit >= CC_HIT_W_ROW && hit < CC_HIT_W_ROW + CC_ROW_SLOTS) {
        int idx = st->slot_net[hit - CC_HIT_W_ROW];
        if (idx < 0 || idx >= st->net_count || cc_busy(st)) return;
        BOOL same = wcscmp(st->sel_ssid, st->nets[idx].ssid) == 0;
        cc_collapse(st);
        if (!same) {
            lstrcpynW(st->sel_ssid, st->nets[idx].ssid, ARRAYSIZE(st->sel_ssid));
            st->auto_connect = TRUE;
        }
        cc_render_all(st);
        return;
    }

    int idx = cc_selected_index(st);
    switch (hit) {
    case CC_HIT_W_BACK:
        if (!cc_busy(st)) cc_collapse(st);
        st->page = CC_PAGE_MAIN;
        st->hovered_hit = -1;
        break;
    case CC_HIT_W_SWITCH:
        cc_toggle_wifi_radio(st);
        return;
    case CC_HIT_W_SETTINGS:
        as_ctrl_open_settings_uri(L"ms-settings:network-wifi");
        DestroyWindow(st->hwnd);
        return;
    case CC_HIT_W_CHECK:
        st->auto_connect = !st->auto_connect;
        break;
    case CC_HIT_W_EYE:
        st->show_password = !st->show_password;
        break;
    case CC_HIT_W_SECONDARY:
        cc_clear_password(st);
        st->exp_mode = CC_EXP_ACTIONS;
        cc_set_msg(st, NULL);
        break;
    case CC_HIT_W_PRIMARY: {
        if (idx < 0 || cc_busy(st)) return;
        const AsWifiNetwork *n = &st->nets[idx];
        if (st->exp_mode == CC_EXP_PASSWORD) cc_submit_password(st);
        else if (n->connected) cc_leave(st);
        else if (n->secured && !n->has_profile) cc_enter_password(st, NULL);
        else cc_join(st, n, NULL);
        break;
    }
    default:
        return;
    }
    cc_render_all(st);
}

static void cc_password_input(CcState *st, wchar_t ch)
{
    size_t len = wcslen(st->password);
    if (ch == L'\b') {
        if (len > 0) st->password[len - 1] = L'\0';
    } else if (ch == L'\r') {
        cc_submit_password(st);
    } else if (ch == 0x16) {
        if (OpenClipboard(st->hwnd)) {
            HANDLE data = GetClipboardData(CF_UNICODETEXT);
            const wchar_t *clip = data ? (const wchar_t *)GlobalLock(data) : NULL;
            for (; clip && *clip && len < CC_PASSWORD_CAP; clip++) {
                if (*clip >= 0x20) st->password[len++] = *clip;
            }
            st->password[len] = L'\0';
            if (data) GlobalUnlock(data);
            CloseClipboard();
        }
    } else if (ch >= 0x20 && len < CC_PASSWORD_CAP) {
        st->password[len] = ch;
        st->password[len + 1] = L'\0';
    } else {
        return;
    }
    if (st->exp_mode == CC_EXP_PASSWORD) {
        st->caret_on = TRUE;
        SetTimer(st->hwnd, k_cc_timer_caret, 530, NULL);
    }
    cc_render_all(st);
}

static void cc_set_radio_sub(wchar_t *out, size_t cap, AsRadioState state)
{
    lstrcpynW(out,
        state == AS_RADIO_ON ? L"\u5df2\u5f00\u542f" :
        state == AS_RADIO_OFF ? L"\u5df2\u5173\u95ed" :
        state == AS_RADIO_UNAVAILABLE ? L"\u4e0d\u53ef\u7528" : L"\u68c0\u6d4b\u4e2d\u2026",
        (int)cap);
}

static void cc_toggle_bluetooth(CcState *st)
{
    if (st->bt_busy) return;
    if (st->bt_state == AS_RADIO_UNAVAILABLE) {
        lstrcpynW(st->bt_sub, L"\u672a\u627e\u5230\u84dd\u7259\u9002\u914d\u5668", ARRAYSIZE(st->bt_sub));
        cc_render_all(st);
        return;
    }
    BOOL turn_on = st->bt_state != AS_RADIO_ON;
    if (st->selftest_mode) {
        st->bt_state = turn_on ? AS_RADIO_ON : AS_RADIO_OFF;
        cc_set_radio_sub(st->bt_sub, ARRAYSIZE(st->bt_sub), st->bt_state);
        cc_render_all(st);
        return;
    }
    WifiToggleJob *job = (WifiToggleJob *)calloc(1, sizeof(*job));
    if (!job) return;
    job->hwnd = st->hwnd;
    job->target_on = turn_on;
    st->bt_busy = TRUE;
    lstrcpynW(st->bt_sub, turn_on ? L"\u6b63\u5728\u6253\u5f00\u2026" : L"\u6b63\u5728\u5173\u95ed\u2026", ARRAYSIZE(st->bt_sub));
    cc_start_thread(cc_bt_toggle_thread, job);
    cc_render_all(st);
}

static void cc_open_settings_menu(CcState *st)
{
    HWND menu = FindWindowW(L"AquaShell.MenuBar", NULL);
    if (!st->selftest_mode && menu) {
        DWORD pid = 0;
        GetWindowThreadProcessId(menu, &pid);
        AllowSetForegroundWindow(pid);
        RECT wr = {0};
        GetWindowRect(st->hwnd, &wr);
        PostMessageW(menu, AS_MSG_SHELL_SETTINGS_MENU, (WPARAM)(INT_PTR)wr.left, (LPARAM)(INT_PTR)wr.top);
    }
    if (!st->selftest_mode) DestroyWindow(st->hwnd);
}

static void cc_handle_click(CcState *st, int hit)
{
    if (st->page == CC_PAGE_WIFI) {
        cc_handle_wifi_click(st, hit);
        return;
    }
    switch (hit) {
    case CC_HIT_WIFI_MORE:
        st->page = CC_PAGE_WIFI;
        st->hovered_hit = -1;
        st->scroll = 0;
        if (st->wifi_state == AS_RADIO_ON) cc_start_scan(st, TRUE);
        cc_render_all(st);
        break;
    case CC_HIT_WIFI:
        cc_toggle_wifi_radio(st);
        break;
    case CC_HIT_BT:
        cc_toggle_bluetooth(st);
        break;
    case CC_HIT_FOCUS: {
        BOOL turn_on = st->focus_state != AS_RADIO_ON;
        st->focus_failed = !st->selftest_mode && !as_ctrl_set_focus_state(turn_on);
        if (st->focus_failed) st->focus_state = as_ctrl_get_focus_state();
        else st->focus_state = turn_on ? AS_RADIO_ON : AS_RADIO_OFF;
        cc_render_all(st);
        break;
    }
    case CC_HIT_SETTINGS:
        cc_open_settings_menu(st);
        break;
    case CC_HIT_DARK:
        st->dark = !st->dark;
        st->cfg.general.theme = st->dark ? AS_THEME_DARK : AS_THEME_LIGHT;
        as_config_save(NULL, &st->cfg);
        cc_render_all(st);
        break;
    case CC_HIT_MUTE:
        st->muted = !st->muted;
        if (!st->selftest_mode) {
            as_status_audio_set_mute(st->muted);
            cc_notify_menubar_audio();
        }
        cc_render_all(st);
        break;
    default:
        break;
    }
}

static LRESULT CALLBACK cc_wnd_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    CcState *st = g_cc;
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(hwnd, &ps);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_CC_PROBE_DONE:
        if (st) {
            st->brightness = (int)LOWORD(wparam) - 1;
            st->focus_state = (AsRadioState)HIWORD(wparam);
            st->wifi_state = (AsRadioState)LOWORD(lparam);
            st->bt_state = (AsRadioState)HIWORD(lparam);
            lstrcpynW(st->wifi_sub,
                st->wifi_state == AS_RADIO_ON ? L"\x5DF2\x5F00\x542F" :
                st->wifi_state == AS_RADIO_OFF ? L"\x5DF2\x5173\x95ED" : L"\x6253\x5F00\x8BBE\x7F6E",
                ARRAYSIZE(st->wifi_sub));
            if (!st->bt_busy) cc_set_radio_sub(st->bt_sub, ARRAYSIZE(st->bt_sub), st->bt_state);
            if (st->wifi_state == AS_RADIO_ON) cc_start_scan(st, FALSE);
            cc_render_all(st);
        }
        return 0;
    case WM_CC_BT_DONE:
        if (st) {
            st->bt_busy = FALSE;
            st->bt_state = (AsRadioState)lparam;
            if (wparam) cc_set_radio_sub(st->bt_sub, ARRAYSIZE(st->bt_sub), st->bt_state);
            else lstrcpynW(st->bt_sub, L"\u5207\u6362\u5931\u8d25", ARRAYSIZE(st->bt_sub));
            cc_render_all(st);
        }
        return 0;
    case WM_CC_SCAN_DONE: {
        WifiScanResult *res = (WifiScanResult *)lparam;
        if (st && res && res->gen == st->scan_gen) {
            st->net_count = res->count;
            if (res->count > 0) memcpy(st->nets, res->nets, sizeof(AsWifiNetwork) * (size_t)res->count);
            if (res->final) st->scanning = FALSE;
            if (cc_selected_index(st) < 0 && !cc_busy(st)) cc_collapse(st);
            cc_render_all(st);
        }
        free(res);
        return 0;
    }
    case WM_CC_JOIN_DONE:
        if (st) {
            AsWifiConnectResult r = (AsWifiConnectResult)wparam;
            if (r == AS_WIFI_CONNECT_OK) {
                cc_collapse(st);
            } else if (r == AS_WIFI_CONNECT_NEED_KEY) {
                cc_enter_password(st, lparam ? L"\u5BC6\u7801\u4E0D\u6B63\u786E\uFF0C\u8BF7\u91CD\u8BD5" : NULL);
            } else if (r == AS_WIFI_CONNECT_UNSUPPORTED) {
                st->exp_mode = CC_EXP_ACTIONS;
                cc_set_msg(st, L"\u6B64\u7F51\u7EDC\u9700\u5728\u7CFB\u7EDF\u8BBE\u7F6E\u4E2D\u8FDE\u63A5");
                as_ctrl_open_settings_uri(L"ms-settings:network-wifi");
            } else {
                st->exp_mode = CC_EXP_ACTIONS;
                cc_set_msg(st, L"\u65E0\u6CD5\u8FDE\u63A5\u5230\u6B64\u7F51\u7EDC");
            }
            cc_start_scan(st, FALSE);
            cc_render_all(st);
        }
        return 0;
    case WM_CC_LEAVE_DONE:
        if (st) {
            if (wparam) {
                cc_collapse(st);
            } else {
                st->exp_mode = CC_EXP_ACTIONS;
                cc_set_msg(st, L"\u65E0\u6CD5\u65AD\u5F00\u8FDE\u63A5");
            }
            cc_start_scan(st, FALSE);
            cc_render_all(st);
        }
        return 0;
    case WM_CHAR:
        if (st && st->page == CC_PAGE_WIFI && st->exp_mode == CC_EXP_PASSWORD && wparam != 0x1B) {
            cc_password_input(st, (wchar_t)wparam);
        }
        return 0;
    case WM_CC_WIFI_DONE:
        if (st) {
            BOOL ok = (wparam != 0);
            st->wifi_state = (AsRadioState)lparam;
            if (st->wifi_state == AS_RADIO_ON) cc_start_scan(st, st->page == CC_PAGE_WIFI);
            if (ok) {
                lstrcpynW(st->wifi_sub,
                    st->wifi_state == AS_RADIO_ON ? L"\x5DF2\x5F00\x542F" : L"\x5DF2\x5173\x95ED",
                    ARRAYSIZE(st->wifi_sub));
            } else {
                lstrcpynW(st->wifi_sub, L"\x65E0\x6CD5\x76F4\x63A5\x5207\x6362\xFF0C\x5DF2\x6253\x5F00\x8BBE\x7F6E",
                    ARRAYSIZE(st->wifi_sub));
                as_ctrl_open_settings_uri(L"ms-settings:network-wifi");
            }
            cc_render_all(st);
        }
        return 0;
    case WM_MOUSEMOVE:
        if (st) {
            TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, hwnd, 0 };
            TrackMouseEvent(&tme);
            POINT pt = { GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam) };
            if (st->dragging_hit != 0) {
                cc_apply_slider_drag(st, pt.x);
            } else {
                int hit = st->win ? as_window_hit_test(st->win, pt, NULL) : -1;
                if (hit != st->hovered_hit) {
                    st->hovered_hit = hit;
                    cc_render_all(st);
                }
            }
        }
        return 0;
    case WM_MOUSELEAVE:
        if (st && st->hovered_hit != -1 && st->dragging_hit == 0) {
            st->hovered_hit = -1;
            cc_render_all(st);
        }
        return 0;
    case WM_LBUTTONDOWN:
        if (st && st->win) {
            POINT pt = { GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam) };
            int hit = as_window_hit_test(st->win, pt, NULL);
            if (hit == CC_HIT_BRIGHT || hit == CC_HIT_VOLUME) {
                st->dragging_hit = hit;
                SetCapture(hwnd);
                cc_apply_slider_drag(st, pt.x);
                return 0;
            }
        }
        return 0;
    case WM_LBUTTONUP:
        if (st && st->win) {
            POINT pt = { GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam) };
            if (st->dragging_hit != 0) {
                cc_apply_slider_drag(st, pt.x);
                st->dragging_hit = 0;
                if (GetCapture() == hwnd) ReleaseCapture();
                return 0;
            }
            int hit = as_window_hit_test(st->win, pt, NULL);
            if (hit > 0) cc_handle_click(st, hit);
        }
        return 0;
    case AS_MSG_CC_SYNC_AUDIO:
        cc_sync_audio_from_system(st);
        return 0;
    case WM_TIMER:
        if (wparam == k_cc_timer_sync) {
            cc_sync_audio_from_system(st);
        } else if (wparam == k_cc_timer_caret && st) {
            st->caret_on = !st->caret_on;
            if (st->page == CC_PAGE_WIFI && st->exp_mode == CC_EXP_PASSWORD) cc_render_all(st);
        }
        return 0;
    case WM_MOUSEWHEEL:
        if (st && st->page == CC_PAGE_WIFI) {
            short delta = GET_WHEEL_DELTA_WPARAM(wparam);
            int max_scroll = st->net_count - 6;
            int next = st->scroll + (delta > 0 ? -1 : 1);
            if (next > max_scroll) next = max_scroll;
            if (next < 0) next = 0;
            if (next != st->scroll) {
                st->scroll = next;
                int sel = cc_selected_index(st);
                if (sel >= 0 && sel < next && !cc_busy(st)) cc_collapse(st);
                cc_render_all(st);
            }
            return 0;
        }
        if (st && !st->selftest_mode) {
            short delta = GET_WHEEL_DELTA_WPARAM(wparam);
            if (delta != 0) {
                POINT screen_pt = { GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam) };
                POINT client_pt = screen_pt;
                ScreenToClient(hwnd, &client_pt);
                int hit = st->win ? as_window_hit_test(st->win, client_pt, NULL) : -1;
                HWND over = WindowFromPoint(screen_pt);
                HWND menu = FindWindowW(L"AquaShell.MenuBar", NULL);
                if (hit == CC_HIT_VOLUME || hit == CC_HIT_MUTE || (menu && over == menu)) {
                    as_status_audio_step(delta > 0 ? 0.02f : -0.02f);
                    cc_sync_audio_from_system(st);
                    cc_notify_menubar_audio();
                    return 0;
                }
                if (hit == CC_HIT_BRIGHT && st->brightness >= 0) {
                    int next = st->brightness + (delta > 0 ? 5 : -5);
                    if (next < 0) next = 0;
                    if (next > 100) next = 100;
                    cc_schedule_brightness(st, next);
                    cc_render_all(st);
                    return 0;
                }
            }
        }
        return 0;
    case WM_CAPTURECHANGED:
        if (st && (HWND)lparam != hwnd) {
            st->dragging_hit = 0;
        }
        return 0;
    case WM_KEYDOWN:
        if (wparam == VK_ESCAPE) {
            if (st && st->page == CC_PAGE_WIFI) {
                if (st->exp_mode == CC_EXP_PASSWORD) {
                    cc_clear_password(st);
                    st->exp_mode = CC_EXP_ACTIONS;
                    cc_set_msg(st, NULL);
                } else {
                    if (!cc_busy(st)) cc_collapse(st);
                    st->page = CC_PAGE_MAIN;
                }
                cc_render_all(st);
                return 0;
            }
            DestroyWindow(hwnd);
            return 0;
        }
        return 0;
    case WM_ACTIVATE:
        if (LOWORD(wparam) == WA_INACTIVE && st && !st->selftest_mode) {
            DestroyWindow(hwnd);
        }
        return 0;
    case WM_DESTROY:
        if (st && !st->selftest_mode) {
            PostQuitMessage(0);
        }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

static BOOL cc_create_window(CcState *st, HINSTANCE instance)
{
    WNDCLASSW wc = {0};
    wc.hInstance = instance;
    wc.lpszClassName = AS_CONTROL_CENTER_CLASS;
    wc.lpfnWndProc = cc_wnd_proc;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return FALSE;
    }

    int init_w = cc_px(st, 320);
    int init_h = cc_px(st, 280);
    int wx = 0, wy = 0;
    cc_compute_position(st, init_w, init_h, &wx, &wy);

    st->hwnd = CreateWindowExW(
        WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOREDIRECTIONBITMAP,
        AS_CONTROL_CENTER_CLASS,
        L"AquaShell \x63A7\x5236\x4E2D\x5FC3",
        WS_POPUP,
        wx, wy, init_w, init_h,
        NULL, NULL, instance, NULL);
    if (!st->hwnd) return FALSE;
    ImmAssociateContext(st->hwnd, NULL);

    st->win = as_window_attach(st->hwnd);
    if (!st->win) {
        DestroyWindow(st->hwnd);
        st->hwnd = NULL;
        return FALSE;
    }

    st->v_bg = as_visual_create(st->win);
    st->v_tile_wifi = as_visual_create(st->win);
    st->v_tile_bt = as_visual_create(st->win);
    st->v_tile_focus = as_visual_create(st->win);
    st->v_tile_dark = as_visual_create(st->win);
    st->v_bright_hdr = as_visual_create(st->win);
    st->v_bright_val = as_visual_create(st->win);
    st->v_bright_slider = as_visual_create(st->win);
    st->v_vol_hdr = as_visual_create(st->win);
    st->v_vol_val = as_visual_create(st->win);
    st->v_vol_mute = as_visual_create(st->win);
    st->v_vol_slider = as_visual_create(st->win);
    st->v_sep = as_visual_create(st->win);
    st->v_settings = as_visual_create(st->win);
    st->v_tile_wifi_more = as_visual_create(st->win);

    st->v_w_back = as_visual_create(st->win);
    st->v_w_title = as_visual_create(st->win);
    st->v_w_scan = as_visual_create(st->win);
    st->v_w_switch = as_visual_create(st->win);
    st->v_w_empty = as_visual_create(st->win);
    for (int i = 0; i < CC_ROW_SLOTS; i++) st->v_w_rows[i] = as_visual_create(st->win);
    st->v_w_msg = as_visual_create(st->win);
    st->v_w_check = as_visual_create(st->win);
    st->v_w_field = as_visual_create(st->win);
    st->v_w_eye = as_visual_create(st->win);
    st->v_w_primary = as_visual_create(st->win);
    st->v_w_secondary = as_visual_create(st->win);
    st->v_w_sep = as_visual_create(st->win);
    st->v_w_settings = as_visual_create(st->win);

    if (!st->v_bg || !st->v_settings || !st->v_w_settings) {
        as_window_destroy(st->win);
        st->win = NULL;
        DestroyWindow(st->hwnd);
        st->hwnd = NULL;
        return FALSE;
    }

    st->win_w = init_w;
    st->win_h = init_h;
    cc_render_all(st);
    return TRUE;
}

static void cc_destroy_state(CcState *st)
{
    if (!st) return;
    if (st->win) {
        as_window_destroy(st->win);
        st->win = NULL;
    }
    if (st->hwnd && IsWindow(st->hwnd)) {
        DestroyWindow(st->hwnd);
    }
    st->hwnd = NULL;
}

int as_panel_control_center_run(HINSTANCE instance, POINT anchor_phys)
{
    /* Toggle: if already open in another instance, close it and exit */
    HWND existing = FindWindowW(AS_CONTROL_CENTER_CLASS, NULL);
    if (existing) {
        PostMessageW(existing, WM_CLOSE, 0, 0);
        return 0;
    }

    if (!as_render_init()) return 1;

    CcState st;
    memset(&st, 0, sizeof(st));
    as_config_load(NULL, &st.cfg);
    st.dark = as_theme_is_dark(st.cfg.general.theme);
    st.anchor_phys = anchor_phys;
    st.dpi = GetDpiForSystem();
    if (!st.dpi) st.dpi = USER_DEFAULT_SCREEN_DPI;
    st.brightness = -1;
    st.hovered_hit = -1;
    st.pending_brightness = -1;
    st.auto_connect = TRUE;
    lstrcpynW(st.wifi_sub, L"\x68C0\x6D4B\x4E2D\x2026", ARRAYSIZE(st.wifi_sub));
    lstrcpynW(st.bt_sub, L"\x68C0\x6D4B\x4E2D\x2026", ARRAYSIZE(st.bt_sub));
    as_status_audio_read(&st.volume, &st.muted);

    g_cc = &st;
    if (!cc_create_window(&st, instance)) {
        g_cc = NULL;
        as_status_shutdown();
        as_render_shutdown();
        return 1;
    }

    ShowWindow(st.hwnd, SW_SHOW);
    SetForegroundWindow(st.hwnd);
    SetTimer(st.hwnd, k_cc_timer_sync, 150, NULL);

    HANDLE probe = CreateThread(NULL, 0, cc_probe_thread, st.hwnd, 0, NULL);
    if (probe) CloseHandle(probe);

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    cc_destroy_state(&st);
    g_cc = NULL;
    as_status_shutdown();
    as_render_shutdown();
    return 0;
}

BOOL as_panel_control_center_selftest(HINSTANCE instance, UINT dpi, BOOL dark)
{
    AsRenderStats before = as_render_get_stats();
    CcState st;
    memset(&st, 0, sizeof(st));
    as_config_init_defaults(&st.cfg);
    st.dpi = dpi ? dpi : USER_DEFAULT_SCREEN_DPI;
    st.dark = dark;
    st.anchor_phys = (POINT){ 600, 40 };
    st.brightness = 72;
    st.volume = 0.65f;
    st.muted = FALSE;
    st.wifi_state = AS_RADIO_ON;
    st.bt_state = AS_RADIO_OFF;
    lstrcpynW(st.wifi_sub, L"\x5DF2\x5F00\x542F", ARRAYSIZE(st.wifi_sub));
    lstrcpynW(st.bt_sub, L"\x5DF2\x5173\x95ED", ARRAYSIZE(st.bt_sub));
    st.hovered_hit = -1;
    st.pending_brightness = -1;
    st.selftest_mode = TRUE;

    g_cc = &st;
    BOOL ok = cc_create_window(&st, instance);
    if (ok) {
        /* Also test hiding brightness when unsupported */
        st.brightness = -1;
        cc_render_all(&st);

        static const struct { const wchar_t *ssid; int signal; BOOL secured, connected, has_profile; } k_fake[] = {
            { L"Home-5G", 92, TRUE, TRUE, TRUE },
            { L"Office", 64, TRUE, FALSE, FALSE },
            { L"Cafe Free", 30, FALSE, FALSE, FALSE },
        };
        st.net_count = (int)ARRAYSIZE(k_fake);
        for (int i = 0; i < st.net_count; i++) {
            AsWifiNetwork *n = &st.nets[i];
            lstrcpynW(n->ssid, k_fake[i].ssid, ARRAYSIZE(n->ssid));
            n->ssid_len = (int)wcslen(n->ssid);
            for (int k = 0; k < n->ssid_len; k++) n->ssid_bytes[k] = (BYTE)n->ssid[k];
            n->signal = k_fake[i].signal;
            n->secured = k_fake[i].secured;
            n->connected = k_fake[i].connected;
            n->has_profile = k_fake[i].has_profile;
            n->auth = 7;
            n->cipher = 4;
        }
        cc_render_all(&st);
        cc_handle_click(&st, CC_HIT_WIFI_MORE);
        ok = ok && st.page == CC_PAGE_WIFI;
        cc_handle_click(&st, CC_HIT_W_ROW + 1);
        cc_handle_click(&st, CC_HIT_W_PRIMARY);
        ok = ok && st.exp_mode == CC_EXP_PASSWORD;
        cc_password_input(&st, L'a');
        cc_handle_click(&st, CC_HIT_W_PRIMARY);
        ok = ok && st.exp_mode == CC_EXP_PASSWORD && st.exp_msg[0];
        cc_handle_click(&st, CC_HIT_W_SECONDARY);
        cc_handle_click(&st, CC_HIT_W_ROW + 0);
        cc_handle_click(&st, CC_HIT_W_BACK);
        ok = ok && st.page == CC_PAGE_MAIN;

        /* Quick toggles act in place */
        st.focus_state = AS_RADIO_OFF;
        cc_handle_click(&st, CC_HIT_FOCUS);
        ok = ok && st.focus_state == AS_RADIO_ON && IsWindow(st.hwnd);
        cc_handle_click(&st, CC_HIT_BT);
        ok = ok && st.bt_state == AS_RADIO_ON;

        /* User order: volume on top, Wi-Fi below it, brightness and the rest hidden */
        int full_h = st.win_h;
        st.brightness = 72;
        st.cfg.menu_bar.cc_module_count = 2;
        lstrcpynA(st.cfg.menu_bar.cc_modules[0], "volume", sizeof(st.cfg.menu_bar.cc_modules[0]));
        lstrcpynA(st.cfg.menu_bar.cc_modules[1], "wifi", sizeof(st.cfg.menu_bar.cc_modules[1]));
        cc_render_all(&st);
        ok = ok && st.rc_vol_slider.top > 0 && st.rc_vol_slider.top < cc_px(&st, 60);
        ok = ok && st.rc_bright_slider.bottom == 0 && st.win_h < full_h;
    }
    cc_destroy_state(&st);
    g_cc = NULL;

    AsRenderStats after = as_render_get_stats();
    return ok && after.live_windows == before.live_windows && after.live_visuals == before.live_visuals;
}
