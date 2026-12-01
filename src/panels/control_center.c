#include "control_center.h"
#include "../core/config.h"
#include "../render/render.h"
#include "../status/menu_status.h"
#include "../status/system_controls.h"
#include <windowsx.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

enum {
    WM_CC_PROBE_DONE = WM_APP + 10,
    WM_CC_WIFI_DONE  = WM_APP + 11,
    k_cc_timer_sync  = 1,
    CC_HIT_WIFI      = 1,
    CC_HIT_BT        = 2,
    CC_HIT_FOCUS     = 3,
    CC_HIT_DARK      = 4,
    CC_HIT_BRIGHT    = 5,
    CC_HIT_MUTE      = 6,
    CC_HIT_VOLUME    = 7,
    CC_HIT_LINK_DISP = 8,
    CC_HIT_LINK_SND  = 9,
    CC_HIT_LINK_PWR  = 10
};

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
    AsVisual *v_link_disp;
    AsVisual *v_link_snd;
    AsVisual *v_link_pwr;

    RECT rc_bright_slider;
    RECT rc_vol_slider;

    AsRadioState wifi_state;
    AsRadioState bt_state;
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
    if (hwnd && IsWindow(hwnd)) {
        PostMessageW(hwnd, WM_CC_PROBE_DONE, (WPARAM)bright, MAKELPARAM((WORD)wifi, (WORD)bt));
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

static void cc_render_all(CcState *st)
{
    if (!st || !st->win) return;

    BOOL show_bright = (st->brightness >= 0);
    int pad = cc_px(st, 14);
    int gap = cc_px(st, 10);
    int win_w = cc_px(st, 320);
    int inner_w = win_w - 2 * pad;
    int tile_w = (inner_w - gap) / 2;
    int tile_h = cc_px(st, 58);
    int label_h = cc_px(st, 20);
    int slider_h = cc_px(st, 24);
    int link_h = cc_px(st, 30);

    int y = pad;
    int y_row1 = y; y += tile_h + gap;
    int y_row2 = y; y += tile_h + cc_px(st, 14);

    int y_bright_lbl = y;
    int y_bright_sl = y + label_h + cc_px(st, 4);
    if (show_bright) {
        y = y_bright_sl + slider_h + cc_px(st, 12);
    }

    int y_vol_lbl = y;
    int y_vol_sl = y + label_h + cc_px(st, 4);
    y = y_vol_sl + slider_h + cc_px(st, 14);

    int y_sep = y;
    y += cc_px(st, 12);
    int y_links = y;
    y += link_h + pad;

    int win_h = y;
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

    /* 2x2 Toggle Tiles */
    RECT r_wifi  = { pad, y_row1, pad + tile_w, y_row1 + tile_h };
    RECT r_bt    = { pad + tile_w + gap, y_row1, pad + inner_w, y_row1 + tile_h };
    RECT r_focus = { pad, y_row2, pad + tile_w, y_row2 + tile_h };
    RECT r_dark  = { pad + tile_w + gap, y_row2, pad + inner_w, y_row2 + tile_h };

    as_visual_render_toggle_tile(st->v_tile_wifi, tile_w, tile_h, 0xE701, L"Wi-Fi", st->wifi_sub,
        st->wifi_state == AS_RADIO_ON, st->hovered_hit == CC_HIT_WIFI, st->dark, st->dpi);
    as_visual_set_transform(st->v_tile_wifi, (float)r_wifi.left, (float)r_wifi.top, 1.0f, 1.0f);
    as_visual_set_hit_box(st->v_tile_wifi, CC_HIT_WIFI, r_wifi);

    as_visual_render_toggle_tile(st->v_tile_bt, r_bt.right - r_bt.left, tile_h, 0xE702,
        L"\x84DD\x7259", st->bt_sub, /* 蓝牙 */
        st->bt_state == AS_RADIO_ON, st->hovered_hit == CC_HIT_BT, st->dark, st->dpi);
    as_visual_set_transform(st->v_tile_bt, (float)r_bt.left, (float)r_bt.top, 1.0f, 1.0f);
    as_visual_set_hit_box(st->v_tile_bt, CC_HIT_BT, r_bt);

    as_visual_render_toggle_tile(st->v_tile_focus, tile_w, tile_h, 0xE708,
        L"\x4E13\x6CE8", L"\x6253\x5F00\x8BBE\x7F6E", /* 专注 / 打开设置 */
        FALSE, st->hovered_hit == CC_HIT_FOCUS, st->dark, st->dpi);
    as_visual_set_transform(st->v_tile_focus, (float)r_focus.left, (float)r_focus.top, 1.0f, 1.0f);
    as_visual_set_hit_box(st->v_tile_focus, CC_HIT_FOCUS, r_focus);

    as_visual_render_toggle_tile(st->v_tile_dark, r_dark.right - r_dark.left, tile_h, 0xE793,
        L"\x6DF1\x8272\x6A21\x5F0F", st->dark ? L"\x5DF2\x5F00\x542F" : L"\x5DF2\x5173\x95ED",
        st->dark, st->hovered_hit == CC_HIT_DARK, st->dark, st->dpi);
    as_visual_set_transform(st->v_tile_dark, (float)r_dark.left, (float)r_dark.top, 1.0f, 1.0f);
    as_visual_set_hit_box(st->v_tile_dark, CC_HIT_DARK, r_dark);

    AsColor lbl_col = st->dark ? as_rgba(255, 255, 255, 232) : as_rgba(22, 22, 26, 232);
    AsColor sub_col = st->dark ? as_rgba(255, 255, 255, 155) : as_rgba(22, 22, 26, 150);
    AsTextStyle hdr_style = { L"Microsoft YaHei UI", (float)cc_px(st, 12), 600, lbl_col, AS_TEXT_ALIGN_LEFT, FALSE };
    AsTextStyle val_style = { L"Segoe UI Variable Text", (float)cc_px(st, 12), 400, sub_col, AS_TEXT_ALIGN_RIGHT, FALSE };

    /* Brightness section (hidden when no WMI display is available) */
    as_visual_set_visible(st->v_bright_hdr, show_bright);
    as_visual_set_visible(st->v_bright_val, show_bright);
    as_visual_set_visible(st->v_bright_slider, show_bright);
    if (show_bright) {
        as_visual_render_text(st->v_bright_hdr, inner_w / 2, label_h, L"\x663E\x793A\x5668\x4EAE\x5EA6", hdr_style);
        as_visual_set_transform(st->v_bright_hdr, (float)pad, (float)y_bright_lbl, 1.0f, 1.0f);

        wchar_t btxt[16];
        swprintf(btxt, ARRAYSIZE(btxt), L"%d%%", st->brightness);
        as_visual_render_text(st->v_bright_val, inner_w / 2, label_h, btxt, val_style);
        as_visual_set_transform(st->v_bright_val, (float)(pad + inner_w / 2), (float)y_bright_lbl, 1.0f, 1.0f);

        st->rc_bright_slider = (RECT){ pad, y_bright_sl, pad + inner_w, y_bright_sl + slider_h };
        as_visual_render_slider(st->v_bright_slider, inner_w, slider_h,
            (float)st->brightness / 100.0f, TRUE, st->dark, st->dpi);
        as_visual_set_transform(st->v_bright_slider, (float)pad, (float)y_bright_sl, 1.0f, 1.0f);
        as_visual_set_hit_box(st->v_bright_slider, CC_HIT_BRIGHT, st->rc_bright_slider);
    } else {
        st->rc_bright_slider = (RECT){0};
        as_visual_set_hit_box(st->v_bright_slider, -1, (RECT){0});
    }

    /* Volume section */
    as_visual_render_text(st->v_vol_hdr, inner_w / 2, label_h, L"\x58F0\x97F3", hdr_style);
    as_visual_set_transform(st->v_vol_hdr, (float)pad, (float)y_vol_lbl, 1.0f, 1.0f);

    wchar_t vtxt[24];
    if (st->muted) lstrcpynW(vtxt, L"\x9759\x97F3", ARRAYSIZE(vtxt));
    else swprintf(vtxt, ARRAYSIZE(vtxt), L"%d%%", (int)(st->volume * 100.0f + 0.5f));
    as_visual_render_text(st->v_vol_val, inner_w / 2, label_h, vtxt, val_style);
    as_visual_set_transform(st->v_vol_val, (float)(pad + inner_w / 2), (float)y_vol_lbl, 1.0f, 1.0f);

    int mute_w = cc_px(st, 28);
    int mute_gap = cc_px(st, 8);
    RECT r_mute = { pad, y_vol_sl, pad + mute_w, y_vol_sl + slider_h };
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
    st->rc_vol_slider = (RECT){ pad + mute_w + mute_gap, y_vol_sl, pad + inner_w, y_vol_sl + slider_h };
    as_visual_render_slider(st->v_vol_slider, vsl_w, slider_h,
        st->muted ? 0.0f : st->volume, !st->muted, st->dark, st->dpi);
    as_visual_set_transform(st->v_vol_slider, (float)st->rc_vol_slider.left, (float)st->rc_vol_slider.top, 1.0f, 1.0f);
    as_visual_set_hit_box(st->v_vol_slider, CC_HIT_VOLUME, st->rc_vol_slider);

    /* Separator */
    AsColor sep_col = st->dark ? as_rgba(255, 255, 255, 28) : as_rgba(0, 0, 0, 22);
    as_visual_render_solid_bar(st->v_sep, inner_w, 1, sep_col, as_rgba(0, 0, 0, 0));
    as_visual_set_transform(st->v_sep, (float)pad, (float)y_sep, 1.0f, 1.0f);

    /* Bottom quick links */
    int link_gap = cc_px(st, 8);
    int link_w = (inner_w - 2 * link_gap) / 3;
    AsTextStyle lstyle = { L"Microsoft YaHei UI", (float)cc_px(st, 12), 400, lbl_col, AS_TEXT_ALIGN_CENTER, FALSE };
    const wchar_t *link_labels[3] = { L"\x663E\x793A\x5668", L"\x58F0\x97F3", L"\x7535\x6E90" };
    AsVisual *link_vis[3] = { st->v_link_disp, st->v_link_snd, st->v_link_pwr };
    int link_ids[3] = { CC_HIT_LINK_DISP, CC_HIT_LINK_SND, CC_HIT_LINK_PWR };

    for (int i = 0; i < 3; i++) {
        int lx = pad + i * (link_w + link_gap);
        int lw = (i == 2) ? (pad + inner_w - lx) : link_w;
        RECT lr = { lx, y_links, lx + lw, y_links + link_h };
        BOOL hov = (st->hovered_hit == link_ids[i]);
        AsColor lbg = hov
            ? (st->dark ? as_rgba(255, 255, 255, 42) : as_rgba(0, 0, 0, 26))
            : (st->dark ? as_rgba(255, 255, 255, 18) : as_rgba(0, 0, 0, 12));
        as_visual_render_round_button(link_vis[i], lw, link_h, link_labels[i], lstyle,
            (float)cc_px(st, 8), lbg, as_rgba(0, 0, 0, 0));
        as_visual_set_transform(link_vis[i], (float)lx, (float)y_links, 1.0f, 1.0f);
        as_visual_set_hit_box(link_vis[i], link_ids[i], lr);
    }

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

static void cc_handle_click(CcState *st, int hit)
{
    switch (hit) {
    case CC_HIT_WIFI: {
        BOOL next_on = (st->wifi_state != AS_RADIO_ON);
        lstrcpynW(st->wifi_sub, L"\x5207\x6362\x4E2D\x2026", ARRAYSIZE(st->wifi_sub));
        cc_render_all(st);
        WifiToggleJob *job = (WifiToggleJob *)calloc(1, sizeof(WifiToggleJob));
        if (job) {
            job->hwnd = st->hwnd;
            job->target_on = next_on;
            HANDLE th = CreateThread(NULL, 0, cc_wifi_toggle_thread, job, 0, NULL);
            if (th) CloseHandle(th);
            else free(job);
        }
        break;
    }
    case CC_HIT_BT:
        if (!as_ctrl_set_bluetooth_state(st->bt_state != AS_RADIO_ON)) {
            lstrcpynW(st->bt_sub, L"\x65E0\x6CD5\x76F4\x63A5\x5207\x6362\xFF0C\x5DF2\x6253\x5F00\x8BBE\x7F6E",
                ARRAYSIZE(st->bt_sub));
            cc_render_all(st);
            as_ctrl_open_settings_uri(L"ms-settings:bluetooth");
        }
        break;
    case CC_HIT_FOCUS:
        as_ctrl_open_settings_uri(L"ms-settings:notifications");
        DestroyWindow(st->hwnd);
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
    case CC_HIT_LINK_DISP:
        as_ctrl_open_settings_uri(L"ms-settings:display");
        DestroyWindow(st->hwnd);
        break;
    case CC_HIT_LINK_SND:
        as_ctrl_open_settings_uri(L"ms-settings:sound");
        DestroyWindow(st->hwnd);
        break;
    case CC_HIT_LINK_PWR:
        as_ctrl_open_settings_uri(L"ms-settings:powersleep");
        DestroyWindow(st->hwnd);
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
            st->brightness = (int)wparam;
            st->wifi_state = (AsRadioState)LOWORD(lparam);
            st->bt_state = (AsRadioState)HIWORD(lparam);
            lstrcpynW(st->wifi_sub,
                st->wifi_state == AS_RADIO_ON ? L"\x5DF2\x5F00\x542F" :
                st->wifi_state == AS_RADIO_OFF ? L"\x5DF2\x5173\x95ED" : L"\x6253\x5F00\x8BBE\x7F6E",
                ARRAYSIZE(st->wifi_sub));
            lstrcpynW(st->bt_sub,
                st->bt_state == AS_RADIO_ON ? L"\x5DF2\x5F00\x542F" :
                st->bt_state == AS_RADIO_OFF ? L"\x5DF2\x5173\x95ED" : L"\x6253\x5F00\x8BBE\x7F6E",
                ARRAYSIZE(st->bt_sub));
            cc_render_all(st);
        }
        return 0;
    case WM_CC_WIFI_DONE:
        if (st) {
            BOOL ok = (wparam != 0);
            st->wifi_state = (AsRadioState)lparam;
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
        }
        return 0;
    case WM_MOUSEWHEEL:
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
    st->v_link_disp = as_visual_create(st->win);
    st->v_link_snd = as_visual_create(st->win);
    st->v_link_pwr = as_visual_create(st->win);

    if (!st->v_bg || !st->v_link_pwr) {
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
    }
    cc_destroy_state(&st);
    g_cc = NULL;

    AsRenderStats after = as_render_get_stats();
    return ok && after.live_windows == before.live_windows && after.live_visuals == before.live_visuals;
}
