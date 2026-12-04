#define COBJMACROS
#include "sp_widgets.h"
#include "sp_color_picker.h"
#include "../core/paths.h"
#include "../core/updater.h"
#include "../core/recovery.h"
#include "../core/log.h"
#include "../shell/hotkeys.h"
#include "../apps/window_scan.h"
#include "../ui/surface_env.h"
#include <windowsx.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <commdlg.h>
#include <dwmapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

/* Settings window frame: Mica window with a self-drawn title area, sidebar, scrolling content,
   overlays (dropdown, colour picker), keyboard focus and input routing. Pages live in sp_pages_*.c,
   controls in sp_widgets.c. */

static const wchar_t k_core_class[] = L"AquaShell.MenuBar";
static const wchar_t k_settings_title[] = L"AquaShell \x8BBE\x7F6E";
enum { k_akey_page = -1 };

static SpState *g_sp;

static double sp_now(void)
{
    LARGE_INTEGER f, c;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart / (double)f.QuadPart;
}

void sp_invalidate(SpState *st)
{
    if (st->hwnd) InvalidateRect(st->hwnd, NULL, FALSE);
}

void sp_notice(SpState *st, const wchar_t *text)
{
    lstrcpynW(st->notice, text ? text : L"", ARRAYSIZE(st->notice));
    if (st->hwnd) SetTimer(st->hwnd, k_sp_timer_notice, 2600, NULL);
    sp_invalidate(st);
}

HWND sp_core_hwnd(void) { return FindWindowW(k_core_class, NULL); }

static BOOL file_mtime(const wchar_t *path, FILETIME *out)
{
    WIN32_FILE_ATTRIBUTE_DATA fad;
    if (!path || !GetFileAttributesExW(path, GetFileExInfoStandard, &fad)) {
        memset(out, 0, sizeof(*out));
        return FALSE;
    }
    *out = fad.ftLastWriteTime;
    return TRUE;
}

/* ---------- theme ---------- */

static AsColor sp_accent(const SpState *st)
{
    AsColor c;
    if (_stricmp(st->cfg.appearance.accent_color, "system") != 0 && as_surface_parse_hex_color(st->cfg.appearance.accent_color, &c)) {
        c.a = 255;
        return c;
    }
    if (!st->selftest) {
        DWORD v = 0, sz = sizeof(v);
        if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\DWM", L"AccentColor", RRF_RT_REG_DWORD, NULL, &v, &sz) == ERROR_SUCCESS) {
            return as_rgba((uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), 255);
        }
    }
    return st->dark ? rgb(0x0A84FF) : rgb(0x007AFF);
}

static BOOL sp_system_animations(void)
{
    BOOL on = TRUE;
    if (!SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &on, 0)) on = TRUE;
    return on;
}

static void sp_build_palette(SpState *st)
{
    SpPalette *p = &st->pal;
    if (st->dark) {
        p->bg = rgb(0x1C1C1E); p->sidebar = as_rgba(255, 255, 255, 10);
        p->card = as_rgba(0x2C, 0x2C, 0x2E, 204); p->border = as_rgba(255, 255, 255, 20); p->separator = as_rgba(255, 255, 255, 22);
        p->text = rgb(0xF5F5F7); p->sub = rgb(0x98989D);
        p->hover = as_rgba(255, 255, 255, 15); p->press = as_rgba(255, 255, 255, 26);
        p->track = rgb(0x48484A); p->btn = as_rgba(255, 255, 255, 24); p->btn_hover = as_rgba(255, 255, 255, 38);
        p->field = rgb(0x1C1C1E); p->popover = rgb(0x2C2C2E);
        p->danger = rgb(0xFF453A); p->warn = rgb(0xFFB340); p->ok = rgb(0x32D74B);
        p->shadow = as_rgba(0, 0, 0, 120);
    } else {
        p->bg = rgb(0xF2F2F5); p->sidebar = as_rgba(255, 255, 255, 20);
        p->card = as_rgba(255, 255, 255, 219); p->border = as_rgba(0, 0, 0, 15); p->separator = as_rgba(0, 0, 0, 18);
        p->text = rgb(0x1D1D1F); p->sub = rgb(0x6E6E73);
        p->hover = as_rgba(0, 0, 0, 15); p->press = as_rgba(0, 0, 0, 26);
        p->track = rgb(0xD9D9DE); p->btn = as_rgba(0, 0, 0, 12); p->btn_hover = as_rgba(0, 0, 0, 22);
        p->field = rgb(0xFFFFFF); p->popover = rgb(0xFFFFFF);
        p->danger = rgb(0xFF3B30); p->warn = rgb(0xB25000); p->ok = rgb(0x1E8E3E);
        p->shadow = as_rgba(0, 0, 0, 60);
    }
    p->accent = sp_accent(st);
    p->accent_text = rgb(0xFFFFFF);
    p->accent_soft = sp_alpha(p->accent, st->dark ? 0.30f : 0.16f);
    p->knob = rgb(0xFFFFFF);
}

/* ---------- config & runtime status ---------- */

static void sp_refresh_pin_validity(SpState *st)
{
    for (int i = 0; i < st->cfg.dock.pinned_count && i < AS_MAX_PINNED_APPS; i++) {
        const AsPinnedApp *pin = &st->cfg.dock.pinned[i];
        st->pin_ok[i] = (_wcsicmp(pin->kind, L"internal") == 0) ? TRUE : as_apps_target_exists(pin);
    }
}

/* Theme, palette and the animation switch (Settings toggle and the Windows animation setting) */
void sp_apply_theme(SpState *st)
{
    if (!st->selftest) {
        st->dark = as_theme_is_dark(st->cfg.general.theme);
        st->animations = !st->cfg.general.disable_animations && sp_system_animations();
    }
    sp_build_palette(st);
    as_surface_env_query(&st->preview_env, st->dark);
    if (!st->selftest) as_render_set_ui_accent(st->pal.accent);
    if (st->hwnd) as_canvas_set_dark_frame(st->hwnd, st->dark);
}

static void sp_load_config(SpState *st)
{
    if (st->selftest) return;
    as_config_load(NULL, &st->cfg);
    wchar_t path[AS_PATH_CAP];
    if (as_paths_config_file(path, ARRAYSIZE(path))) file_mtime(path, &st->cfg_mtime);
    sp_icons_request(st);
    sp_apply_theme(st);
}

static BOOL sp_reload_runtime(SpState *st)
{
    if (st->selftest) return FALSE;
    wchar_t path[AS_PATH_CAP];
    FILETIME ft;
    if (!as_paths_runtime_status_file(path, ARRAYSIZE(path), FALSE)) return FALSE;
    file_mtime(path, &ft);
    if (st->rt_ok && CompareFileTime(&ft, &st->rt_mtime) == 0) return FALSE;
    st->rt_mtime = ft;
    st->rt_ok = as_settings_read_runtime_status(path, &st->rt);
    return TRUE;
}

static void clear_settings_preview(SpState *st)
{
    st->preview_flags = 0;
    if (st->hwnd) {
        KillTimer(st->hwnd, k_sp_timer_preview_send);
        KillTimer(st->hwnd, k_sp_timer_preview_commit);
    }
}

/* A Dock or tray operation can save while a slider is being held. Merge the
   fields owned by the gesture into the newest profile before committing it. */
static void merge_preview_edits(SpState *st, unsigned flags)
{
    wchar_t path[AS_PATH_CAP];
    FILETIME write_time;
    if (!as_paths_config_file(path, ARRAYSIZE(path)) || !file_mtime(path, &write_time) ||
        CompareFileTime(&write_time, &st->cfg_mtime) == 0) return;
    AsConfig *latest = (AsConfig *)malloc(sizeof(*latest));
    if (!latest) return;
    if (as_config_load(path, latest)) {
        const AsConfig *edited = &st->cfg;
        if (flags & AS_PREVIEW_MENU) latest->appearance.menu_bar = edited->appearance.menu_bar;
        if (flags & AS_PREVIEW_DOCK) latest->appearance.dock = edited->appearance.dock;
        if (flags & AS_PREVIEW_SIZE) {
            if (flags & AS_PREVIEW_MENU) latest->menu_bar.height = edited->menu_bar.height;
            if (flags & AS_PREVIEW_DOCK) {
                latest->dock.icon_size = edited->dock.icon_size;
                latest->dock.padding = edited->dock.padding;
                latest->dock.magnification_max_scale = edited->dock.magnification_max_scale;
            }
        } else {
            latest->appearance.linked = edited->appearance.linked;
            latest->appearance.recent_color_count = edited->appearance.recent_color_count;
            memcpy(latest->appearance.recent_colors, edited->appearance.recent_colors,
                sizeof(latest->appearance.recent_colors));
        }
        memcpy(latest->appearance.preset, edited->appearance.preset, sizeof(latest->appearance.preset));
        st->cfg = *latest;
    }
    free(latest);
}

BOOL sp_commit(SpState *st)
{
    unsigned flags = st->preview_flags;
    clear_settings_preview(st);
    if (flags && !st->selftest) merge_preview_edits(st, flags);
    as_config_normalize(&st->cfg);
    if (st->selftest) return TRUE;
    sp_icons_request(st);
    if (!as_config_save(NULL, &st->cfg)) {
        sp_notice(st, L"\x4FDD\x5B58\x5931\x8D25\xFF0C\x914D\x7F6E\x6587\x4EF6\x53EF\x80FD\x88AB\x5360\x7528");
        return FALSE;
    }
    wchar_t path[AS_PATH_CAP];
    if (as_paths_config_file(path, ARRAYSIZE(path))) file_mtime(path, &st->cfg_mtime);
    HWND core = sp_core_hwnd();
    if (core) PostMessageW(core, AS_MSG_SHELL_RELOAD_CONFIG, 0, 0);
    return TRUE;
}

static void send_appearance_preview(SpState *st)
{
    if (!st->preview_flags || st->selftest) return;
    HWND core = sp_core_hwnd();
    if (!core) return;
    AsAppearancePreview preview;
    as_settings_preview_capture(&st->cfg, st->preview_flags, &preview);
    COPYDATASTRUCT copy = {AS_APPEARANCE_COPYDATA, sizeof(preview), &preview};
    st->preview_sent = GetTickCount64();
    SendMessageTimeoutW(core, WM_COPYDATA, (WPARAM)st->hwnd, (LPARAM)&copy, SMTO_ABORTIFHUNG, 25, NULL);
}

void sp_preview_change(SpState *st, unsigned flags, BOOL final)
{
    st->preview_flags |= flags;
    if (final) {
        memcpy(st->cfg.appearance.preset, "custom", sizeof("custom"));
        sp_commit(st);
        return;
    }
    if (st->selftest) return;
    ULONGLONG since = GetTickCount64() - st->preview_sent;
    if (since >= 16) {
        KillTimer(st->hwnd, k_sp_timer_preview_send);
        send_appearance_preview(st);
    } else {
        SetTimer(st->hwnd, k_sp_timer_preview_send, (UINT)(16 - since), NULL);
    }
    SetTimer(st->hwnd, k_sp_timer_preview_commit, 600, NULL);
}

void sp_preview_cancel(SpState *st)
{
    send_appearance_preview(st);
    clear_settings_preview(st);
}

BOOL sp_post_core(SpState *st, UINT msg, WPARAM wp)
{
    HWND core = sp_core_hwnd();
    if (!core) {
        if (st) sp_notice(st, L"AquaShell \x672A\x5728\x8FD0\x884C");
        return FALSE;
    }
    PostMessageW(core, msg, wp, 0);
    return TRUE;
}

/* ---------- hotkey capture ---------- */

static char *sp_hotkey_preferred(SpState *st, SpHotkey which)
{
    if (which == SP_HOTKEY_SPOTLIGHT) return st->cfg.spotlight.hotkey;
    if (which == SP_HOTKEY_LAUNCHPAD) return st->cfg.launchpad.hotkey;
    return st->cfg.notes.hotkey;
}

static const char *sp_hotkey_active(const SpState *st, SpHotkey which)
{
    if (which == SP_HOTKEY_SPOTLIGHT) return st->rt.active_spotlight_hotkey;
    if (which == SP_HOTKEY_LAUNCHPAD) return st->rt.active_launchpad_hotkey;
    return st->rt.active_notes_hotkey;
}

static void sp_hotkey_status(SpState *st, SpHotkey which, wchar_t *out, size_t cap, AsColor *out_color)
{
    const char *want = sp_hotkey_preferred(st, which);
    const char *active = sp_hotkey_active(st, which);
    *out_color = st->pal.sub;
    if (st->capture == which) {
        lstrcpynW(out, st->capture_hint[0] ? st->capture_hint : L"\x6309\x4E0B\x65B0\x7684\x7EC4\x5408\x952E\xFF0C" L"Esc \x53D6\x6D88", (int)cap);
        *out_color = st->pal.accent;
        return;
    }
    if (!sp_core_hwnd() || !st->rt_ok) {
        lstrcpynW(out, L"\x70B9\x51FB\x53F3\x4FA7\x6309\x94AE\x540E\x6309\x4E0B\x65B0\x7684\x7EC4\x5408\x952E", (int)cap);
        return;
    }
    wchar_t want_w[40] = {0}, act_w[40] = {0};
    MultiByteToWideChar(CP_UTF8, 0, want, -1, want_w, ARRAYSIZE(want_w));
    MultiByteToWideChar(CP_UTF8, 0, active, -1, act_w, ARRAYSIZE(act_w));
    if (!act_w[0]) {
        lstrcpynW(out, L"\x5F53\x524D\x5FEB\x6377\x952E\x6CE8\x518C\x5931\x8D25\xFF0C\x8BF7\x6362\x4E00\x4E2A", (int)cap);
        *out_color = st->pal.danger;
    } else if (_stricmp(want, active) != 0) {
        swprintf(out, cap, L"%ls \x88AB\x5360\x7528\xFF0C\x5DF2\x6539\x7528 %ls", want_w, act_w);
        *out_color = st->pal.warn;
    } else {
        lstrcpynW(out, L"\x5DF2\x751F\x6548", (int)cap);
        *out_color = st->pal.ok;
    }
}

static void sp_capture_begin(SpState *st, SpHotkey which)
{
    st->capture = which;
    st->capture_hint[0] = 0;
    if (!st->selftest) {
        sp_post_core(NULL, AS_MSG_SHELL_SUSPEND_HOTKEYS, 1);
        SetFocus(st->hwnd);
    }
    sp_invalidate(st);
}

static void sp_capture_end(SpState *st)
{
    if (!st->capture) return;
    st->capture = SP_HOTKEY_NONE;
    st->capture_hint[0] = 0;
    if (!st->selftest) sp_post_core(NULL, AS_MSG_SHELL_SUSPEND_HOTKEYS, 0);
    sp_invalidate(st);
}

static BOOL is_modifier_vk(UINT vk)
{
    return vk == VK_SHIFT || vk == VK_CONTROL || vk == VK_MENU || vk == VK_LWIN || vk == VK_RWIN ||
           vk == VK_LSHIFT || vk == VK_RSHIFT || vk == VK_LCONTROL || vk == VK_RCONTROL ||
           vk == VK_LMENU || vk == VK_RMENU;
}

static UINT current_mods(void)
{
    UINT m = 0;
    if (GetKeyState(VK_CONTROL) < 0) m |= MOD_CONTROL;
    if (GetKeyState(VK_MENU) < 0) m |= MOD_ALT;
    if (GetKeyState(VK_SHIFT) < 0) m |= MOD_SHIFT;
    if (GetKeyState(VK_LWIN) < 0 || GetKeyState(VK_RWIN) < 0) m |= MOD_WIN;
    return m;
}

static BOOL sp_hotkey_match(const char *combo, UINT mods, UINT vk)
{
    UINT other_mods, other_vk;
    return as_hotkey_parse(combo, &other_mods, &other_vk) && other_mods == mods && other_vk == vk;
}

static const wchar_t *sp_hotkey_conflict(SpState *st, UINT mods, UINT vk)
{
    static const wchar_t *const names[] = {
        NULL, L"\x641C\x7D22", L"\x542F\x52A8\x53F0", L"\x4FBF\x7B7E"
    };
    BOOL have_active = st->rt_ok && (st->selftest || sp_core_hwnd());
    for (SpHotkey which = SP_HOTKEY_SPOTLIGHT; which <= SP_HOTKEY_NOTES; which++) {
        if (which == st->capture) continue;
        if (sp_hotkey_match(sp_hotkey_preferred(st, which), mods, vk) ||
            (have_active && sp_hotkey_match(sp_hotkey_active(st, which), mods, vk))) return names[which];
    }
    return NULL;
}

static void sp_capture_key(SpState *st, UINT vk, UINT mods)
{
    if (vk == VK_ESCAPE && mods == 0) {
        sp_capture_end(st);
        return;
    }
    if (is_modifier_vk(vk)) return;
    if (mods == 0) {
        lstrcpynW(st->capture_hint, L"\x9700\x8981\x81F3\x5C11\x4E00\x4E2A\x4FEE\x9970\x952E\xFF08" L"Ctrl / Alt / Shift / Win\xFF09", ARRAYSIZE(st->capture_hint));
        sp_invalidate(st);
        return;
    }
    char combo[32];
    if (!as_hotkey_format_vk(mods, vk, combo, sizeof(combo))) {
        lstrcpynW(st->capture_hint, L"\x4E0D\x652F\x6301\x8FD9\x4E2A\x6309\x952E\xFF0C\x8BF7\x6362\x4E00\x4E2A", ARRAYSIZE(st->capture_hint));
        sp_invalidate(st);
        return;
    }
    wchar_t combo_w[40] = {0};
    MultiByteToWideChar(CP_UTF8, 0, combo, -1, combo_w, ARRAYSIZE(combo_w));
    const wchar_t *other = sp_hotkey_conflict(st, mods, vk);
    if (other) {
        swprintf(st->capture_hint, ARRAYSIZE(st->capture_hint), L"%ls \x5DF2\x7528\x4E8E%ls\xFF0C\x8BF7\x6362\x4E00\x4E2A", combo_w, other);
        sp_invalidate(st);
        return;
    }
    /* Probe availability: Core has released its own combos while capturing, so a failure means another app owns it */
    if (!st->selftest) {
        if (!RegisterHotKey(st->hwnd, k_sp_test_hotkey_id, mods | MOD_NOREPEAT, vk)) {
            swprintf(st->capture_hint, ARRAYSIZE(st->capture_hint), L"%ls \x88AB\x5360\x7528\xFF0C\x8BF7\x6362\x4E00\x4E2A", combo_w);
            sp_invalidate(st);
            return;
        }
        UnregisterHotKey(st->hwnd, k_sp_test_hotkey_id);
    }
    /* Commit any pending appearance preview before editing a different setting. */
    if (st->preview_flags && !sp_commit(st)) return;
    char *dst = sp_hotkey_preferred(st, st->capture);
    char previous[32];
    memcpy(previous, dst, sizeof(previous));
    strncpy(dst, combo, 31);
    dst[31] = 0;
    if (!sp_commit(st)) {
        memcpy(dst, previous, sizeof(previous));
        return;
    }
    sp_capture_end(st);
    wchar_t msg[96];
    swprintf(msg, ARRAYSIZE(msg), L"\x5FEB\x6377\x952E\x5DF2\x6539\x4E3A %ls", combo_w);
    sp_notice(st, msg);
}

void ui_hotkey(SpState *st, const wchar_t *label, SpHotkey which)
{
    wchar_t status[160];
    AsColor scol;
    sp_hotkey_status(st, which, status, ARRAYSIZE(status), &scol);
    float h = S(st, 58);
    float top = ui_row(st, h);
    const char *combo = sp_hotkey_preferred(st, which);
    wchar_t combo_w[40] = {0};
    MultiByteToWideChar(CP_UTF8, 0, combo, -1, combo_w, ARRAYSIZE(combo_w));
    const wchar_t *pill = st->capture == which ? L"\x8BF7\x6309\x952E\x2026" : combo_w;
    AsTextStyle ps = sp_style(st, 13, 600, st->pal.text, AS_TEXT_ALIGN_CENTER);
    float pw = text_width(st, pill, ps) + S(st, 30);
    if (pw < S(st, 110)) pw = S(st, 110);
    float ph = S(st, 28);
    float px = st->x0 + st->w - S(st, 14) - pw, py = top + (h - ph) / 2;
    BOOL hover = FALSE;
    if (ui_item(st, px, py, pw, ph, &hover)) {
        if (st->capture == which) sp_capture_end(st);
        else sp_capture_begin(st, which);
    }
    sp_mark(st, label, st->last_id, px, py, pw, ph);
    ui_focus_shape(st, px - S(st, 2), py - S(st, 2), pw + S(st, 4), ph + S(st, 4), S(st, 9));
    if (painting(st)) {
        ui_label(st, top, h, label, status, scol, pw + S(st, 16));
        BOOL active = st->capture == which;
        as_canvas_round_rect(st->canvas, px, py, pw, ph, S(st, 7), hover ? st->pal.btn_hover : st->pal.btn,
            active ? st->pal.accent : st->pal.border, S(st, active ? 2.0f : 1.0f));
        if (active) ps.color = st->pal.accent;
        draw_text(st, px, py, pw, ph, pill, ps);
    }
}

/* ---------- pickers & confirm ---------- */

int sp_pick_app_files(HWND owner, wchar_t *buf, size_t cap)
{
    OPENFILENAMEW ofn;
    memset(&ofn, 0, sizeof(ofn));
    buf[0] = 0;
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = owner;
    ofn.lpstrFilter = L"\x6240\x6709\x6587\x4EF6 (*.*)\0*.*\0\x5E94\x7528\x7A0B\x5E8F\x6216\x5FEB\x6377\x65B9\x5F0F (*.exe;*.lnk)\0*.exe;*.lnk\0\0";
    ofn.lpstrFile = buf;
    ofn.nMaxFile = (DWORD)cap;
    ofn.lpstrTitle = L"\x6DFB\x52A0\x5230 Dock";
    ofn.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_ALLOWMULTISELECT | OFN_NODEREFERENCELINKS | OFN_HIDEREADONLY;
    return GetOpenFileNameW(&ofn) ? 1 : 0;
}

BOOL sp_pick_folder(HWND owner, const wchar_t *title, wchar_t *out, size_t cap)
{
    IFileOpenDialog *dlg = NULL;
    BOOL ok = FALSE;
    if (FAILED(CoCreateInstance(&CLSID_FileOpenDialog, NULL, CLSCTX_INPROC_SERVER, &IID_IFileOpenDialog, (void **)&dlg)) || !dlg) return FALSE;
    DWORD opts = 0;
    IFileOpenDialog_GetOptions(dlg, &opts);
    IFileOpenDialog_SetOptions(dlg, opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
    IFileOpenDialog_SetTitle(dlg, title);
    if (SUCCEEDED(IFileOpenDialog_Show(dlg, owner))) {
        IShellItem *item = NULL;
        if (SUCCEEDED(IFileOpenDialog_GetResult(dlg, &item)) && item) {
            PWSTR path = NULL;
            if (SUCCEEDED(IShellItem_GetDisplayName(item, SIGDN_FILESYSPATH, &path)) && path) {
                lstrcpynW(out, path, (int)cap);
                CoTaskMemFree(path);
                ok = TRUE;
            }
            IShellItem_Release(item);
        }
    }
    IFileOpenDialog_Release(dlg);
    return ok;
}

void sp_open_folder(const wchar_t *path)
{
    if (path && path[0]) ShellExecuteW(NULL, L"open", path, NULL, NULL, SW_SHOWNORMAL);
}

void sp_confirm(SpState *st, const wchar_t *title, const wchar_t *msg, const wchar_t *ok, BOOL danger, AsConfirmCallback cb)
{
    if (st->selftest) return;
    as_confirm_dialog_show(st->instance, st->hwnd, title, msg, ok, danger, L"settings.png", st->dpi, st->dark, cb, st);
}

/* ---------- frame ---------- */

static const wchar_t *const k_page_names[AS_SETTINGS_PAGE_COUNT] = {
    L"\x901A\x7528", L"Dock", L"\x83DC\x5355\x680F", L"\x542F\x52A8\x53F0", L"\x805A\x7126\x641C\x7D22", L"\x5173\x4E8E AquaShell", L"外观"
};
static const wchar_t k_page_glyphs[AS_SETTINGS_PAGE_COUNT] = { 0xE713, 0xE80F, 0xE700, 0xE8A9, 0xE721, 0xE946, 0xE790 };
static const uint32_t k_page_tiles[AS_SETTINGS_PAGE_COUNT] = { 0x8E8E93, 0x0A84FF, 0x30B0C7, 0xFF9F0A, 0x64748B, 0x8E8E93, 0xAF52DE };

static BOOL page_valid(int idx)
{
    return (idx >= 0 && idx < AS_SETTINGS_PAGE_COUNT) || idx == AS_SETTINGS_PAGE_WIDGETS;
}

void sp_set_page(SpState *st, AsSettingsPage page)
{
    if (st->page == page) return;
    st->page = page;
    st->scroll = 0;
    SetRectEmpty(&st->pin_drop_rect);
    st->focus_id = 0;
    if (page == AS_SETTINGS_PAGE_APPEARANCE) sp_preview_wallpaper_load(st);
    sp_icons_request(st);
    if (st->capture) sp_capture_end(st);
    memset(&st->drag, 0, sizeof(st->drag));
    st->dropdown.open = FALSE;
    if (st->picker.open) sp_picker_close(st, FALSE);
    for (int i = 0; i < k_sp_max_lists; i++) { st->list_sel[i] = -1; st->hscroll[i] = 0; st->hscroll_max[i] = 0; }
    sp_anim_reset(&st->anim);
    sp_anim_track(&st->anim, k_akey_page, 0.0f, 0.0f, SP_EASE_OUT);
    sp_invalidate(st);
}

static void paint_focus_ring(SpState *st)
{
    if (!painting(st) || !st->focus_visible || !st->focus_rc_valid) return;
    const float *r = st->focus_rc;
    float g = S(st, 1);
    as_canvas_round_rect(st->canvas, r[0] - g, r[1] - g, r[2] + g * 2, r[3] + g * 2, r[4] + g, SP_NONE, st->pal.accent, S(st, 2));
}

static void ui_sidebar(SpState *st)
{
    float sw = S(st, k_sp_sidebar_w);
    if (painting(st)) {
        as_canvas_fill_rect(st->canvas, 0, 0, sw, (float)st->client_h, st->pal.sidebar);
        as_canvas_line(st->canvas, sw - S(st, 0.5f), 0, sw - S(st, 0.5f), (float)st->client_h, st->pal.separator, S(st, 1));
    }
    if (sp_settings_search_sidebar(st)) return;
    float y = S(st, k_sp_header_h + 42);
    float ih = S(st, 32);
    static const AsSettingsPage order[] = {AS_SETTINGS_PAGE_GENERAL, AS_SETTINGS_PAGE_APPEARANCE,
        AS_SETTINGS_PAGE_DOCK, AS_SETTINGS_PAGE_MENUBAR, AS_SETTINGS_PAGE_LAUNCHPAD,
        AS_SETTINGS_PAGE_SEARCH, AS_SETTINGS_PAGE_ABOUT};
    for (int slot = 0; slot < (int)ARRAYSIZE(order); slot++) {
        int i = order[slot];
        if (i == AS_SETTINGS_PAGE_ABOUT) y += S(st, 14);
        float x = S(st, 10), w = sw - S(st, 20);
        BOOL hover = FALSE;
        if (ui_item(st, x, y, w, ih, &hover)) sp_set_page(st, (AsSettingsPage)i);
        ui_focus_shape(st, x, y, w, ih, S(st, 8));
        sp_mark(st, k_page_names[i], st->last_id, x, y, w, ih);
        if (painting(st)) {
            BOOL sel = st->page == (AsSettingsPage)i;
            if (sel) as_canvas_round_rect(st->canvas, x, y, w, ih, S(st, 8), st->pal.accent, SP_NONE, 0);
            else if (hover) as_canvas_round_rect(st->canvas, x, y, w, ih, S(st, 8), st->pal.hover, SP_NONE, 0);
            float isz = S(st, 22);
            float ix = x + S(st, 8), iy = y + (ih - isz) / 2;
            as_canvas_round_rect(st->canvas, ix, iy, isz, isz, S(st, 6), rgb(k_page_tiles[i]), sel ? as_rgba(255, 255, 255, 90) : SP_NONE, S(st, 1));
            draw_glyph(st, ix, iy, isz, isz, k_page_glyphs[i], 12, rgb(0xFFFFFF));
            draw_text(st, x + S(st, 40), y, w - S(st, 46), ih, k_page_names[i],
                sp_style(st, 13.5f, sel ? 600 : 400, sel ? st->pal.accent_text : st->pal.text, AS_TEXT_ALIGN_LEFT));
        }
        y += ih + S(st, 2);
    }
    if (!st->focus_in_content) paint_focus_ring(st);
}

static void ui_pass(SpState *st, UiMode mode)
{
    st->mode = mode;
    st->widget_seq = 0;
    st->group_idx = 0;
    st->new_hover_id = 0;
    st->focus_rc_valid = FALSE;
    st->focus_in_content = FALSE;
    st->anim.now = sp_now();
    if (mode == UI_MEASURE) st->mark_count = 0;
    if (mode == UI_CLICK) st->click_consumed = FALSE;
    st->view_top = S(st, k_sp_header_h);
    float sw = S(st, k_sp_sidebar_w);

    st->in_content = FALSE;
    ui_sidebar(st);

    float margin = S(st, k_sp_margin);
    float avail = (float)st->client_w - sw - margin * 2;
    float maxw = S(st, k_sp_content_max_w);
    st->w = avail > maxw ? maxw : avail;
    if (st->w < S(st, 300)) st->w = S(st, 300);
    st->x0 = sw + margin + (avail > st->w ? (avail - st->w) / 2 : 0);
    float t = sp_anim_track(&st->anim, k_akey_page, 1.0f, 0.14f, SP_EASE_OUT);
    float rise = S(st, 6) * (1.0f - t);
    st->y = st->view_top + S(st, 6) - st->scroll + rise;
    st->in_content = TRUE;
    st->clip_top = st->view_top;
    st->clip_bottom = (float)st->client_h;
    BOOL faded = painting(st) && t < 0.999f;
    if (painting(st)) {
        as_canvas_push_clip(st->canvas, sw, st->view_top, (float)st->client_w - sw, (float)st->client_h - st->view_top);
        if (faded) as_canvas_push_opacity(st->canvas, t);
    }
    switch (st->page) {
    case AS_SETTINGS_PAGE_DOCK:      page_dock(st); break;
    case AS_SETTINGS_PAGE_MENUBAR:   page_menubar(st); break;
    case AS_SETTINGS_PAGE_LAUNCHPAD: page_launchpad(st); break;
    case AS_SETTINGS_PAGE_SEARCH:    page_search(st); break;
    case AS_SETTINGS_PAGE_ABOUT:     page_about(st); break;
    case AS_SETTINGS_PAGE_WIDGETS:   page_widgets(st); break;
    case AS_SETTINGS_PAGE_APPEARANCE: page_appearance(st); break;
    default:                         page_general(st); break;
    }
    st->content_h = st->y + st->scroll - rise + S(st, 12);
    if (painting(st)) {
        if (faded) as_canvas_pop_opacity(st->canvas);
        sp_settings_search_paint_flash(st);
        if (st->focus_in_content) paint_focus_ring(st);
        as_canvas_pop_clip(st->canvas);
    }
    st->in_content = FALSE;
    if (mode == UI_MEASURE) st->hover_id = st->new_hover_id;
}

static void sp_clamp_scroll(SpState *st)
{
    float max_scroll = st->content_h - (float)st->client_h;
    if (max_scroll < 0) max_scroll = 0;
    if (st->scroll > max_scroll) st->scroll = max_scroll;
    if (st->scroll < 0) st->scroll = 0;
}

/* ---------- title area & caption buttons ---------- */

static void caption_rect(const SpState *st, int which, float *x, float *y, float *w, float *h)
{
    /* which: 0 minimize, 1 maximize/restore, 2 close */
    float bw = S(st, 46), bh = S(st, 32);
    *x = (float)st->client_w - bw * (float)(3 - which);
    *y = 0;
    *w = bw;
    *h = bh;
}

static int caption_hit(const SpState *st, POINT pt)
{
    static const int k_codes[3] = { HTMINBUTTON, HTMAXBUTTON, HTCLOSE };
    for (int i = 0; i < 3; i++) {
        float x, y, w, h;
        caption_rect(st, i, &x, &y, &w, &h);
        if (pt_in(pt, x, y, w, h)) return k_codes[i];
    }
    return 0;
}

static void paint_header(SpState *st)
{
    st->mode = UI_PAINT;
    float sw = S(st, k_sp_sidebar_w);
    float hh = S(st, k_sp_header_h);
    /* 左侧边栏顶部品牌图标与名称（保留 HTCAPTION 拖拽区） */
    {
        float isz = S(st, 24);
        float ix = S(st, 16), iy = (hh - isz) * 0.5f;
        if (st->logo) {
            as_canvas_draw_bitmap(st->canvas, st->logo, ix, iy, isz, isz);
        } else {
            as_canvas_round_rect(st->canvas, ix, iy, isz, isz, S(st, 6), st->pal.accent, SP_NONE, 0);
        }
        AsTextStyle brand = sp_style(st, 15, 600, st->pal.text, AS_TEXT_ALIGN_LEFT);
        brand.font_family = SP_DISPLAY_FONT;
        float tx = ix + isz + S(st, 10);
        float bw = text_width(st, L"AquaShell", brand);
        draw_text(st, tx, 0, sw - tx - S(st, 12), hh, L"AquaShell", brand);
        float vx = tx + bw + S(st, 6);
        if (vx + S(st, 36) < sw - S(st, 10)) {
            AsTextStyle ver = sp_style(st, 11, 400, st->pal.sub, AS_TEXT_ALIGN_LEFT);
            draw_text(st, vx, S(st, 1.5f), sw - vx - S(st, 10), hh, L"v" SP_VERSION, ver);
        }
    }
    if (st->scroll > 0.5f) as_canvas_line(st->canvas, sw, hh - S(st, 0.5f), (float)st->client_w, hh - S(st, 0.5f), st->pal.separator, S(st, 1));
    float cx;
    float cy, cw, ch;
    caption_rect(st, 0, &cx, &cy, &cw, &ch);
    if (st->page_title) {
        AsTextStyle ts = sp_style(st, 20, 600, st->pal.text, AS_TEXT_ALIGN_LEFT);
        ts.font_family = SP_DISPLAY_FONT;
        float tw = cx - st->x0 - S(st, 8);
        if (tw > S(st, 40)) draw_text(st, st->x0 + S(st, 2), 0, tw, hh, st->page_title, ts);
    }
    static const int k_codes[3] = { HTMINBUTTON, HTMAXBUTTON, HTCLOSE };
    BOOL zoomed = st->hwnd && IsZoomed(st->hwnd);
    wchar_t glyphs[3] = { 0xE921, (wchar_t)(zoomed ? 0xE923 : 0xE922), 0xE8BB };
    for (int i = 0; i < 3; i++) {
        float x, y, w, h;
        caption_rect(st, i, &x, &y, &w, &h);
        BOOL hover = st->caption_hover == k_codes[i];
        BOOL press = st->caption_press == k_codes[i] && hover;
        AsColor fg = st->pal.text;
        if (i == 2 && (hover || press)) {
            as_canvas_fill_rect(st->canvas, x, y, w, h, press ? as_rgba(0xC4, 0x2B, 0x1C, 230) : rgb(0xC42B1C));
            fg = rgb(0xFFFFFF);
        } else if (press) {
            as_canvas_fill_rect(st->canvas, x, y, w, h, st->pal.press);
        } else if (hover) {
            as_canvas_fill_rect(st->canvas, x, y, w, h, st->pal.hover);
        }
        draw_glyph(st, x, y, w, h, glyphs[i], 10, fg);
    }
}

static void sp_schedule_anim(SpState *st)
{
    if (!st->hwnd || st->selftest) return;
    if (st->anim.active) {
        SetTimer(st->hwnd, k_sp_timer_anim, 8, NULL);
        KillTimer(st->hwnd, k_sp_timer_trim);
    } else {
        KillTimer(st->hwnd, k_sp_timer_anim);
        /* S-AC10: an idle settings window keeps its working set at or under 25 MB */
        SetTimer(st->hwnd, k_sp_timer_trim, 2000, NULL);
    }
}

static void sp_paint(SpState *st)
{
    if (!st->canvas) return;
    sp_anim_frame(&st->anim, sp_now(), st->animations);
    ui_pass(st, UI_MEASURE);
    sp_settings_search_apply_jump(st);
    sp_clamp_scroll(st);
    ui_pass(st, UI_MEASURE);
    AsColor clear = st->mica ? SP_NONE : st->pal.bg;
    st->anim.active = FALSE;
    if (!as_canvas_begin(st->canvas, clear)) return;
    ui_pass(st, UI_PAINT);
    paint_header(st);
    if (st->content_h > (float)st->client_h + 1) {
        float top = st->view_top + S(st, 4);
        float track_h = (float)st->client_h - top - S(st, 8);
        float view_h = (float)st->client_h - st->view_top;
        float bar_h = track_h * view_h / (st->content_h - st->view_top);
        if (bar_h < S(st, 28)) bar_h = S(st, 28);
        float max_scroll = st->content_h - (float)st->client_h;
        float bar_y = top + (track_h - bar_h) * (max_scroll > 0 ? st->scroll / max_scroll : 0);
        as_canvas_round_rect(st->canvas, (float)st->client_w - S(st, 8), bar_y, S(st, 4), bar_h, S(st, 2),
            st->dark ? as_rgba(255, 255, 255, 60) : as_rgba(0, 0, 0, 50), SP_NONE, 0);
    }
    sp_dropdown_paint(st);
    sp_picker_paint(st);
    if (st->notice[0]) {
        st->mode = UI_PAINT;
        AsTextStyle ns = sp_style(st, 13, 400, st->dark ? rgb(0x1D1D1F) : rgb(0xFFFFFF), AS_TEXT_ALIGN_CENTER);
        float nw = text_width(st, st->notice, ns) + S(st, 36);
        float nh = S(st, 34);
        float sw = S(st, k_sp_sidebar_w);
        float nx = sw + ((float)st->client_w - sw - nw) / 2;
        float ny = (float)st->client_h - nh - S(st, 18);
        as_canvas_round_rect(st->canvas, nx, ny, nw, nh, nh / 2, st->dark ? as_rgba(242, 242, 245, 240) : as_rgba(29, 29, 31, 235), SP_NONE, 0);
        as_canvas_draw_text(st->canvas, nx, ny, nw, nh, st->notice, ns, FALSE);
    }
    st->paint_ok = as_canvas_end(st->canvas);
    if (!st->selftest && st->paint_ok && !st->first_paint) {
        st->first_paint = TRUE;
        as_log_info("Settings first frame: %llu ms, Mica=%d, DPI=%u",
            (unsigned long long)(GetTickCount64() - st->start_tick), (int)st->mica, st->dpi);
    }
    sp_schedule_anim(st);
}

/* ---------- input ---------- */

static void sp_update_hover(SpState *st)
{
    int before = st->hover_id;
    ui_pass(st, UI_MEASURE);
    if (st->hover_id != before || st->anim.active) sp_invalidate(st);
}

static void sp_mouse_down(SpState *st, POINT pt)
{
    st->mouse = pt;
    st->focus_visible = FALSE;
    if (st->picker.open) {
        sp_picker_mouse_down(st, pt);
        ui_pass(st, UI_MEASURE);
        sp_invalidate(st);
        return;
    }
    if (st->dropdown.open) {
        sp_dropdown_mouse_down(st, pt);
        ui_pass(st, UI_MEASURE);
        sp_invalidate(st);
        return;
    }
    SpHotkey capture_before = st->capture;
    ui_pass(st, UI_MEASURE);
    st->click_pt = pt;
    ui_pass(st, UI_CLICK);
    /* Clicking anywhere else cancels a pending hotkey capture */
    if (capture_before && st->capture == capture_before) sp_capture_end(st);
    if (st->drag.id && !st->selftest) SetCapture(st->hwnd);
    sp_invalidate(st);
}

static void sp_mouse_move(SpState *st, POINT pt)
{
    st->mouse = pt;
    st->mouse_inside = TRUE;
    if (st->picker.open) {
        sp_picker_mouse_move(st, pt);
        return;
    }
    if (st->dropdown.open) {
        sp_dropdown_mouse_move(st, pt);
        return;
    }
    if (st->drag.id) {
        ui_pass(st, UI_DRAG);
        sp_invalidate(st);
        return;
    }
    sp_update_hover(st);
}

static void sp_mouse_up(SpState *st, POINT pt)
{
    st->mouse = pt;
    if (st->picker.drag) sp_picker_mouse_up(st);
    if (st->drag.id) {
        ui_pass(st, UI_RELEASE);
        memset(&st->drag, 0, sizeof(st->drag));
        if (st->hwnd && GetCapture() == st->hwnd) ReleaseCapture();
        ui_pass(st, UI_MEASURE);
        sp_invalidate(st);
    }
}

static void sp_focus_move(SpState *st, int dir)
{
    ui_pass(st, UI_MEASURE);
    int n = st->focus_count;
    if (n <= 0) return;
    int next = st->focus_id <= 0 ? (dir > 0 ? 1 : n) : st->focus_id + dir;
    if (next > n) next = 1;
    if (next < 1) next = n;
    st->focus_id = next;
    st->focus_visible = TRUE;
    ui_pass(st, UI_MEASURE);
    if (st->focus_rc_valid && st->focus_in_content) {
        float top = st->focus_rc[1], bottom = top + st->focus_rc[3];
        float lo = st->view_top + S(st, 8), hi = (float)st->client_h - S(st, 8);
        if (top < lo) st->scroll -= lo - top;
        else if (bottom > hi) st->scroll += bottom - hi;
        sp_clamp_scroll(st);
    }
    sp_invalidate(st);
}

static BOOL sp_handle_key(SpState *st, UINT vk, BOOL shift, BOOL ctrl, BOOL alt)
{
    if (alt && vk == VK_F4) return FALSE;
    if (st->picker.open) {
        sp_picker_key(st, vk);
        ui_pass(st, UI_MEASURE);
        sp_invalidate(st);
        return TRUE;
    }
    if (st->dropdown.open) {
        sp_dropdown_key(st, vk);
        ui_pass(st, UI_MEASURE);
        sp_invalidate(st);
        return TRUE;
    }
    if (sp_settings_search_key(st, vk, ctrl)) return TRUE;
    if (vk == VK_TAB && !ctrl) {
        sp_focus_move(st, shift ? -1 : 1);
        return TRUE;
    }
    if (st->focus_id > 0 && !ctrl) {
        ui_pass(st, UI_MEASURE);
        st->key_vk = vk;
        st->key_shift = shift;
        st->key_alt = alt;
        st->key_ctrl = ctrl;
        st->key_consumed = FALSE;
        ui_pass(st, UI_KEY);
        st->key_vk = 0;
        if (st->key_consumed) {
            st->focus_visible = TRUE;
            ui_pass(st, UI_MEASURE);
            sp_invalidate(st);
            return TRUE;
        }
    }
    return FALSE;
}

/* ---------- window ---------- */

static void sp_poll(SpState *st)
{
    BOOL dirty = sp_reload_runtime(st);
    if (!st->capture && !st->drag.id && !st->picker.open && !st->preview_flags) {
        wchar_t path[AS_PATH_CAP];
        FILETIME ft;
        if (as_paths_config_file(path, ARRAYSIZE(path)) && file_mtime(path, &ft) && CompareFileTime(&ft, &st->cfg_mtime) != 0) {
            sp_load_config(st);
            dirty = TRUE;
        }
    }
    if (dirty) sp_invalidate(st);
}

static void sp_show_page(SpState *st, int page_idx)
{
    if (page_valid(page_idx)) sp_set_page(st, (AsSettingsPage)page_idx);
    if (IsIconic(st->hwnd)) ShowWindow(st->hwnd, SW_RESTORE);
    else ShowWindow(st->hwnd, SW_SHOW);
    SetForegroundWindow(st->hwnd);
    sp_poll(st);
    sp_invalidate(st);
}

static int frame_thickness(const SpState *st)
{
    return GetSystemMetricsForDpi(SM_CYFRAME, st->dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, st->dpi);
}

static LRESULT CALLBACK sp_wnd_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    SpState *st = g_sp;
    if (!st) return DefWindowProcW(hwnd, msg, wparam, lparam);

    switch (msg) {
    case WM_NCCALCSIZE:
        if (wparam) {
            /* Keep the side and bottom resize borders, drop the caption: the title area is drawn by us */
            NCCALCSIZE_PARAMS *p = (NCCALCSIZE_PARAMS *)lparam;
            LONG top = p->rgrc[0].top;
            LRESULT r = DefWindowProcW(hwnd, msg, wparam, lparam);
            p->rgrc[0].top = top;
            if (IsZoomed(hwnd)) p->rgrc[0].top += frame_thickness(st);
            return r;
        }
        break;
    case WM_NCHITTEST: {
        LRESULT hit = DefWindowProcW(hwnd, msg, wparam, lparam);
        if (hit != HTCLIENT) return hit;
        POINT pt = { GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam) };
        ScreenToClient(hwnd, &pt);
        if (!IsZoomed(hwnd) && pt.y < frame_thickness(st)) {
            int f = frame_thickness(st);
            if (pt.x < f * 2) return HTTOPLEFT;
            if (pt.x >= st->client_w - f * 2) return HTTOPRIGHT;
            return HTTOP;
        }
        int cap = caption_hit(st, pt);
        if (cap) return cap;
        if (!st->picker.open && !st->dropdown.open && (float)pt.y < S(st, k_sp_header_h)) return HTCAPTION;
        return HTCLIENT;
    }
    case WM_NCMOUSEMOVE: {
        int hov = (wparam == HTMINBUTTON || wparam == HTMAXBUTTON || wparam == HTCLOSE) ? (int)wparam : 0;
        if (hov != st->caption_hover) {
            st->caption_hover = hov;
            sp_invalidate(st);
        }
        TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE | TME_NONCLIENT, hwnd, 0 };
        TrackMouseEvent(&tme);
        if (st->mouse_inside) {
            st->mouse_inside = FALSE;
            sp_update_hover(st);
        }
        break;
    }
    case WM_NCMOUSELEAVE:
        if (st->caption_hover || st->caption_press) {
            st->caption_hover = 0;
            st->caption_press = 0;
            sp_invalidate(st);
        }
        break;
    case WM_NCLBUTTONDOWN:
    case WM_NCLBUTTONDBLCLK:
        if (wparam == HTMINBUTTON || wparam == HTMAXBUTTON || wparam == HTCLOSE) {
            st->caption_press = (int)wparam;
            st->caption_hover = (int)wparam;
            sp_invalidate(st);
            return 0;
        }
        break;
    case WM_NCLBUTTONUP:
        if (st->caption_press && (int)wparam == st->caption_press) {
            int code = st->caption_press;
            st->caption_press = 0;
            sp_invalidate(st);
            if (code == HTCLOSE) PostMessageW(hwnd, WM_SYSCOMMAND, SC_CLOSE, 0);
            else if (code == HTMINBUTTON) PostMessageW(hwnd, WM_SYSCOMMAND, SC_MINIMIZE, 0);
            else PostMessageW(hwnd, WM_SYSCOMMAND, IsZoomed(hwnd) ? SC_RESTORE : SC_MAXIMIZE, 0);
            return 0;
        }
        st->caption_press = 0;
        break;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(hwnd, &ps);
        sp_paint(st);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_SIZE:
        st->client_w = LOWORD(lparam);
        st->client_h = HIWORD(lparam);
        if (st->canvas) as_canvas_resize(st->canvas, st->client_w, st->client_h);
        st->dropdown.open = FALSE;
        sp_invalidate(st);
        return 0;
    case WM_GETMINMAXINFO: {
        MINMAXINFO *mm = (MINMAXINFO *)lparam;
        int f = frame_thickness(st);
        mm->ptMinTrackSize.x = as_dpi_scale(k_sp_min_w, st->dpi) + f * 2;
        mm->ptMinTrackSize.y = as_dpi_scale(k_sp_min_h, st->dpi) + f;
        return 0;
    }
    case WM_DPICHANGED: {
        st->dpi = HIWORD(wparam);
        const RECT *r = (const RECT *)lparam;
        SetWindowPos(hwnd, NULL, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        sp_icons_request(st);
        sp_invalidate(st);
        return 0;
    }
    case WM_SETTINGCHANGE:
    case WM_POWERBROADCAST:
    case WM_DWMCOLORIZATIONCOLORCHANGED:
        sp_apply_theme(st);
        sp_invalidate(st);
        return 0;
    case WM_MOUSEMOVE: {
        POINT pt = { GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam) };
        if (st->caption_hover) {
            st->caption_hover = 0;
            sp_invalidate(st);
        }
        if (!st->tracking) {
            TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, hwnd, 0 };
            TrackMouseEvent(&tme);
            st->tracking = TRUE;
        }
        sp_mouse_move(st, pt);
        return 0;
    }
    case WM_MOUSELEAVE:
        st->tracking = FALSE;
        if (!st->drag.id) {
            st->mouse_inside = FALSE;
            sp_update_hover(st);
        }
        return 0;
    case WM_MOUSEWHEEL:
    case WM_MOUSEHWHEEL: {
        if (st->picker.open || st->dropdown.open) return 0;
        int delta = GET_WHEEL_DELTA_WPARAM(wparam);
        POINT pt = { GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam) };
        ScreenToClient(hwnd, &pt);
        BOOL horizontal = msg == WM_MOUSEHWHEEL || (GET_KEYSTATE_WPARAM(wparam) & MK_SHIFT);
        float step = (float)delta * S(st, 56) / (float)WHEEL_DELTA;
        if (horizontal) {
            if (sp_hscroll_wheel(st, pt, msg == WM_MOUSEHWHEEL ? step : -step)) sp_invalidate(st);
            return 0;
        }
        st->scroll -= step;
        sp_clamp_scroll(st);
        sp_update_hover(st);
        sp_invalidate(st);
        return 0;
    }
    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK: {
        POINT pt = { GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam) };
        sp_mouse_down(st, pt);
        return 0;
    }
    case WM_LBUTTONUP: {
        POINT pt = { GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam) };
        sp_mouse_up(st, pt);
        return 0;
    }
    case WM_CAPTURECHANGED:
        if (st->drag.id && (HWND)lparam != hwnd) {
            ui_pass(st, UI_RELEASE);
            memset(&st->drag, 0, sizeof(st->drag));
            sp_invalidate(st);
        }
        return 0;
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
        if (st->capture) {
            sp_capture_key(st, (UINT)wparam, current_mods());
            return 0;
        }
        {
            BOOL shift = GetKeyState(VK_SHIFT) < 0;
            BOOL ctrl = GetKeyState(VK_CONTROL) < 0;
            BOOL alt = msg == WM_SYSKEYDOWN || GetKeyState(VK_MENU) < 0;
            if (sp_handle_key(st, (UINT)wparam, shift, ctrl, alt)) return 0;
        }
        if (msg == WM_KEYDOWN) {
            if (wparam == VK_ESCAPE) {
                if (st->focus_visible) {
                    st->focus_visible = FALSE;
                    sp_invalidate(st);
                } else {
                    PostMessageW(hwnd, WM_CLOSE, 0, 0);
                }
                return 0;
            }
            if (wparam == VK_PRIOR || wparam == VK_NEXT || wparam == VK_HOME || wparam == VK_END) {
                float page = (float)st->client_h * 0.8f;
                if (wparam == VK_PRIOR) st->scroll -= page;
                else if (wparam == VK_NEXT) st->scroll += page;
                else if (wparam == VK_HOME) st->scroll = 0;
                else st->scroll = st->content_h;
                sp_clamp_scroll(st);
                sp_invalidate(st);
                return 0;
            }
            if (wparam == VK_TAB && GetKeyState(VK_CONTROL) < 0) {
                int cur = st->page < AS_SETTINGS_PAGE_COUNT ? (int)st->page : 0;
                int step = GetKeyState(VK_SHIFT) < 0 ? AS_SETTINGS_PAGE_COUNT - 1 : 1;
                sp_set_page(st, (AsSettingsPage)((cur + step) % AS_SETTINGS_PAGE_COUNT));
                return 0;
            }
        }
        break;
    case WM_CHAR:
        if (!st->picker.open && sp_settings_search_char(st, (wchar_t)wparam)) return 0;
        if (st->picker.open) {
            sp_picker_char(st, (wchar_t)wparam);
            return 0;
        }
        break;
    case WM_SYSKEYUP:
    case WM_SYSCHAR:
        if (st->capture) return 0;
        break;
    case WM_SYSCOMMAND:
        if (st->capture && (wparam & 0xFFF0) == SC_KEYMENU) return 0;
        break;
    case WM_SETFOCUS:
        if (st->search_focused) as_tsf_on_focus(st->settings_search_tsf, TRUE);
        return 0;
    case WM_KILLFOCUS:
        if (st->search_focused) as_tsf_on_focus(st->settings_search_tsf, FALSE);
        if (st->capture) sp_capture_end(st);
        return 0;
    case WM_ACTIVATE:
        if (LOWORD(wparam) != WA_INACTIVE) sp_poll(st);
        else if (st->dropdown.open) st->dropdown.open = FALSE;
        sp_invalidate(st);
        break;
    case WM_TIMER:
        if (wparam == k_sp_timer_preview_send) {
            KillTimer(hwnd, k_sp_timer_preview_send);
            send_appearance_preview(st);
        } else if (wparam == k_sp_timer_preview_commit && st->preview_flags) {
            if (st->drag.id || st->picker.open) send_appearance_preview(st);
            else sp_preview_change(st, st->preview_flags, TRUE);
        } else if (wparam == k_sp_timer_search_flash) {
            if (GetTickCount64() >= st->search_flash_until) KillTimer(hwnd, k_sp_timer_search_flash);
            sp_invalidate(st);
        } else if (wparam == k_sp_timer_poll) sp_poll(st);
        else if (wparam == k_sp_timer_anim) sp_invalidate(st);
        else if (wparam == k_sp_timer_trim) {
            KillTimer(hwnd, k_sp_timer_trim);
            if (!st->capture && !st->drag.id) as_render_trim_memory();
        } else if (wparam == k_sp_timer_notice) {
            KillTimer(hwnd, k_sp_timer_notice);
            st->notice[0] = 0;
            sp_invalidate(st);
        }
        return 0;
    case k_sp_msg_icons_ready:
        sp_invalidate(st);
        return 0;
    case k_sp_msg_update_state:
        sp_invalidate(st);
        return 0;
    case AS_MSG_SETTINGS_SHOW_PAGE:
        sp_show_page(st, (int)(INT_PTR)wparam);
        return 0;
    case WM_CLOSE:
        if (st->preview_flags) {
            if (st->picker.open) {
                sp_picker_close(st, TRUE);
                ui_pass(st, UI_MEASURE);
            }
            if (st->preview_flags) sp_preview_change(st, st->preview_flags, TRUE);
        }
        if (st->capture) sp_capture_end(st);
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        as_updater_detach_window(hwnd);
        sp_revoke_pin_drop(st);
        KillTimer(hwnd, k_sp_timer_poll);
        KillTimer(hwnd, k_sp_timer_notice);
        KillTimer(hwnd, k_sp_timer_anim);
        KillTimer(hwnd, k_sp_timer_trim);
        if (!st->selftest) PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

static BOOL sp_create_window(SpState *st, BOOL visible)
{
    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
    wc.lpfnWndProc = sp_wnd_proc;
    wc.hInstance = st->instance;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hIcon = LoadIconW(st->instance, MAKEINTRESOURCEW(1));
    wc.hIconSm = wc.hIcon;
    wc.lpszClassName = AS_SETTINGS_PANEL_CLASS;
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return FALSE;

    POINT cur = {0, 0};
    GetCursorPos(&cur);
    HMONITOR mon = MonitorFromPoint(cur, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi;
    memset(&mi, 0, sizeof(mi));
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(mon, &mi);
    st->hwnd = CreateWindowExW(0, AS_SETTINGS_PANEL_CLASS, k_settings_title,
        WS_OVERLAPPEDWINDOW, mi.rcWork.left + 40, mi.rcWork.top + 40, 400, 300,
        NULL, NULL, st->instance, NULL);
    if (!st->hwnd) return FALSE;

    if (!st->selftest) {
        st->dpi = GetDpiForWindow(st->hwnd);
        if (!st->dpi) st->dpi = USER_DEFAULT_SCREEN_DPI;
    }
    int f = frame_thickness(st);
    int ww = as_dpi_scale(k_sp_w, st->dpi) + f * 2, wh = as_dpi_scale(k_sp_h, st->dpi) + f;
    int work_w = mi.rcWork.right - mi.rcWork.left, work_h = mi.rcWork.bottom - mi.rcWork.top;
    if (ww > work_w) ww = work_w;
    if (wh > work_h) wh = work_h;
    SetWindowPos(st->hwnd, NULL, mi.rcWork.left + (work_w - ww) / 2, mi.rcWork.top + (work_h - wh) / 2, ww, wh,
        SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);

    as_canvas_set_dark_frame(st->hwnd, st->dark);
    st->mica = as_canvas_set_mica(st->hwnd, TRUE);
    RECT cr;
    GetClientRect(st->hwnd, &cr);
    st->client_w = cr.right - cr.left;
    st->client_h = cr.bottom - cr.top;
    st->canvas = as_canvas_create_ex(st->hwnd, st->mica);
    if (!st->canvas) {
        DestroyWindow(st->hwnd);
        st->hwnd = NULL;
        return FALSE;
    }
    if (visible) {
        ShowWindow(st->hwnd, SW_SHOWNORMAL);
        UpdateWindow(st->hwnd);
        SetForegroundWindow(st->hwnd);
    }
    return TRUE;
}

static void sp_destroy(SpState *st)
{
    as_tsf_destroy(st->settings_search_tsf);
    sp_preview_wallpaper_close(st);
    sp_icons_close(st);
    if (st->canvas) { as_canvas_destroy(st->canvas); st->canvas = NULL; }
    if (st->hwnd && IsWindow(st->hwnd)) DestroyWindow(st->hwnd);
    st->hwnd = NULL;
    if (st->logo) { as_bitmap_destroy(st->logo); st->logo = NULL; }
}

static void sp_load_logo(SpState *st)
{
    wchar_t path[AS_PATH_CAP];
    if (as_paths_asset_file(L"AquaShell.png", path, ARRAYSIZE(path))) st->logo = as_bitmap_load_file(path);
}

static SpState *sp_state_new(HINSTANCE instance)
{
    SpState *st = (SpState *)calloc(1, sizeof(SpState));
    if (!st) return NULL;
    st->instance = instance;
    st->start_tick = GetTickCount64();
    st->dpi = USER_DEFAULT_SCREEN_DPI;
    for (int i = 0; i < k_sp_max_lists; i++) st->list_sel[i] = -1;
    return st;
}

/* ---------- entry points ---------- */

int as_panel_settings_run(HINSTANCE instance, const char *initial_page)
{
    /* Single instance: hand the request to the open Settings window */
    HWND existing = FindWindowW(AS_SETTINGS_PANEL_CLASS, NULL);
    if (existing) {
        int idx = (initial_page && initial_page[0]) ? (int)as_settings_parse_page(initial_page) : -1;
        PostMessageW(existing, AS_MSG_SETTINGS_SHOW_PAGE, (WPARAM)(INT_PTR)idx, 0);
        return 0;
    }
    ULONGLONG opening = GetTickCount64();
    if (!as_render_init()) return 1;

    SpState *st = sp_state_new(instance);
    if (!st) { as_render_shutdown(); return 1; }
    st->start_tick = opening;
    st->page = as_settings_parse_page(initial_page);
    as_config_init_defaults(&st->cfg);
    sp_load_config(st);
    sp_reload_runtime(st);
    as_taskbar_third_party_detected(st->third_party, ARRAYSIZE(st->third_party));
    sp_load_logo(st);
    if (st->page == AS_SETTINGS_PAGE_APPEARANCE) sp_preview_wallpaper_load(st);
    g_sp = st;

    if (!sp_create_window(st, TRUE)) {
        g_sp = NULL;
        sp_destroy(st);
        free(st);
        as_render_shutdown();
        return 1;
    }
    SetTimer(st->hwnd, k_sp_timer_poll, 1000, NULL);
    sp_register_pin_drop(st);
    sp_icons_request(st);

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    as_confirm_dialog_close();
    if (st->capture) sp_capture_end(st);
    sp_destroy(st);
    g_sp = NULL;
    free(st);
    as_render_shutdown();
    return 0;
}

/* ---------- self-test ---------- */

/* Measures the current page, scrolls the labelled widget into view and returns its mark. */
static const SpMark *test_find(SpState *st, const wchar_t *label)
{
    ui_pass(st, UI_MEASURE);
    const SpMark *m = sp_find_mark(st, label);
    if (!m) return NULL;
    float lo = st->view_top + S(st, 20), hi = (float)st->client_h - S(st, 60);
    if (m->y < lo || m->y + m->h > hi) {
        st->scroll += m->y - (st->view_top + S(st, 60));
        sp_clamp_scroll(st);
        ui_pass(st, UI_MEASURE);
        m = sp_find_mark(st, label);
    }
    return m;
}

static void test_click(SpState *st, float x, float y)
{
    POINT pt = { (LONG)x, (LONG)y };
    sp_mouse_down(st, pt);
    sp_mouse_up(st, pt);
}

static BOOL test_key(SpState *st, UINT vk, BOOL shift)
{
    return sp_handle_key(st, vk, shift, FALSE, FALSE);
}

static BOOL test_notes_hotkey(SpState *st)
{
    sp_set_page(st, AS_SETTINGS_PAGE_GENERAL);
    if (strcmp(st->cfg.notes.hotkey, "Alt+N") != 0) return FALSE;
    const SpMark *mark = test_find(st, L"\x65B0\x5EFA\x5FEB\x901F\x4FBF\x7B7E");
    if (!mark) return FALSE;
    test_click(st, mark->x + mark->w / 2, mark->y + mark->h / 2);
    if (st->capture != SP_HOTKEY_NOTES) return FALSE;

    sp_capture_key(st, VK_SPACE, MOD_ALT);
    if (st->capture != SP_HOTKEY_NOTES || !st->capture_hint[0]) return FALSE;
    sp_capture_key(st, VK_SPACE, MOD_CONTROL);
    if (st->capture != SP_HOTKEY_NOTES || !st->capture_hint[0]) return FALSE;
    sp_capture_key(st, 'J', MOD_CONTROL | MOD_SHIFT);
    if (st->capture != SP_HOTKEY_NONE || strcmp(st->cfg.notes.hotkey, "Ctrl+Shift+J") != 0) return FALSE;

    sp_capture_begin(st, SP_HOTKEY_LAUNCHPAD);
    sp_capture_key(st, 'J', MOD_CONTROL | MOD_SHIFT);
    if (st->capture != SP_HOTKEY_LAUNCHPAD || !st->capture_hint[0]) return FALSE;
    sp_capture_key(st, VK_ESCAPE, 0);
    if (st->capture != SP_HOTKEY_NONE) return FALSE;

    memcpy(st->cfg.notes.hotkey, "Alt+N", sizeof("Alt+N"));
    return TRUE;
}

static BOOL test_widgets_page(SpState *st)
{
    sp_set_page(st, AS_SETTINGS_PAGE_WIDGETS);
    ui_pass(st, UI_MEASURE);

    /* slider: click jumps, drag follows, release commits, keyboard steps */
    const SpMark *m = test_find(st, L"\x56FE\x6807\x5927\x5C0F");
    if (!m) return FALSE;
    POINT p = { (LONG)(m->x + m->w * 0.75f), (LONG)m->y };
    sp_mouse_down(st, p);
    if (st->demo.size != 80.0 || st->drag.id == 0) return FALSE;
    p.x = (LONG)(m->x + m->w * 0.25f);
    sp_mouse_move(st, p);
    sp_mouse_up(st, p);
    if (st->demo.size != 48.0 || st->drag.id != 0) return FALSE;
    st->focus_id = m->id;
    test_key(st, VK_RIGHT, FALSE);
    if (st->demo.size != 50.0) return FALSE;
    test_key(st, VK_RIGHT, TRUE);
    if (st->demo.size != 70.0) return FALSE;
    test_key(st, VK_HOME, FALSE);
    if (st->demo.size != 32.0) return FALSE;
    test_key(st, VK_END, FALSE);
    if (st->demo.size != 96.0) return FALSE;

    /* colour picker: invalid hex rejected, Esc restores, outside click confirms into history */
    m = test_find(st, L"\x83DC\x5355\x680F\x989C\x8272");
    if (!m) return FALSE;
    AsColor original = st->demo.custom;
    int sel_before = st->demo.swatch;
    float cx = m->x + m->w - m->h / 2, cy = m->y + m->h / 2;
    test_click(st, cx, cy);
    if (!st->picker.open) return FALSE;
    if (sp_picker_submit_hex(st, L"#12G") || !st->picker.hex_invalid) return FALSE;
    if (!sp_picker_submit_hex(st, L"#12ab34")) return FALSE;
    ui_pass(st, UI_MEASURE);
    if (st->demo.swatch != SP_SWATCH_CUSTOM || st->demo.custom.r != 0x12 || st->demo.custom.g != 0xAB) return FALSE;
    test_key(st, VK_ESCAPE, FALSE);
    if (st->picker.open || st->demo.swatch != sel_before || st->demo.custom.r != original.r || st->demo.custom.b != original.b) return FALSE;
    test_click(st, cx, cy);
    if (!st->picker.open) return FALSE;
    sp_picker_submit_hex(st, L"#12AB34");
    test_click(st, S(st, 20), (float)st->client_h - S(st, 20));
    if (st->picker.open || st->demo.swatch != SP_SWATCH_CUSTOM || st->demo.custom.b != 0x34) return FALSE;
    if (st->cfg.appearance.recent_color_count < 1 || _stricmp(st->cfg.appearance.recent_colors[0], "#12AB34") != 0) return FALSE;
    test_click(st, cx, cy);
    if (!st->picker.open) return FALSE;
    POINT sv = { (LONG)(st->picker.x + st->picker.w / 2), (LONG)(st->picker.y + S(st, 12) + S(st, 75)) };
    sp_mouse_down(st, sv);
    sp_mouse_up(st, sv);
    if (st->picker.color.r == 0x12 && st->picker.color.g == 0xAB && st->picker.color.b == 0x34) return FALSE;
    test_key(st, VK_ESCAPE, FALSE);
    if (st->picker.open) return FALSE;

    /* material card & popup menu */
    m = test_find(st, L"\x7EAF\x8272");
    if (!m) return FALSE;
    test_click(st, m->x + m->w / 2, m->y + m->h / 2);
    if (st->demo.material != 0) return FALSE;
    m = test_find(st, L"\x5185\x8FB9\x8DDD");
    if (!m) return FALSE;
    test_click(st, m->x + m->w / 2, m->y + m->h / 2);
    if (!st->dropdown.open) return FALSE;
    test_click(st, st->dropdown.x + st->dropdown.w / 2, st->dropdown.y + S(st, 5) + st->dropdown.item_h * 2.5f);
    if (st->dropdown.open || st->demo.popup != 2) return FALSE;

    /* reveal collapses instantly with animations off, tweens with them on */
    m = test_find(st, L"\x663E\x793A\x66F4\x591A\x9009\x9879");
    if (!m) return FALSE;
    test_click(st, m->x + S(st, 40), m->y + m->h / 2);
    ui_pass(st, UI_MEASURE);
    if (st->demo.reveal || sp_find_mark(st, L"\x9644\x52A0\x5F00\x5173")) return FALSE;
    st->animations = TRUE;
    st->anim.enabled = TRUE;
    m = test_find(st, L"\x663E\x793A\x66F4\x591A\x9009\x9879");
    if (!m) return FALSE;
    test_click(st, m->x + S(st, 40), m->y + m->h / 2);
    sp_paint(st);
    if (!st->demo.reveal || !st->anim.active) return FALSE;
    st->animations = FALSE;
    st->anim.enabled = FALSE;
    sp_paint(st);

    /* icon list: reorder inside a zone, zone boundary holds, hover remove */
    m = test_find(st, L"\x8D44\x6E90\x7BA1\x7406\x5668");
    if (!m) return FALSE;
    float x0 = m->x + S(st, 140), y0 = m->y, rh = m->h;
    POINT a = { (LONG)x0, (LONG)(y0 + rh * 1.5f) };
    sp_mouse_down(st, a);
    a.y = (LONG)(y0 + rh * 2.5f);
    sp_mouse_move(st, a);
    a.y = (LONG)(y0 + rh * 3.5f);
    sp_mouse_move(st, a);
    sp_mouse_up(st, a);
    if (st->demo.order[1] != 2 || st->demo.order[3] != 1) return FALSE;
    float sec = S(st, 30);
    POINT b = { (LONG)x0, (LONG)(y0 + rh * 4.5f + sec) };
    sp_mouse_down(st, b);
    b.y = (LONG)(y0 + rh * 0.5f);
    sp_mouse_move(st, b);
    sp_mouse_up(st, b);
    if (st->demo.order[4] != 4) return FALSE;
    test_click(st, m->x + m->w - S(st, 24), y0 + rh * 2.5f);
    if (st->demo.order_count != 5) return FALSE;
    return TRUE;
}

static BOOL test_appearance_materials(SpState *st)
{
    const wchar_t *labels[] = {L"\u7eaf\u8272", L"\u534a\u900f\u660e", L"\u6bdb\u73bb\u7483", L"\u4e9a\u514b\u529b", L"\u6db2\u6001\u73bb\u7483", L"\u5168\u900f\u660e"};
    const int opacity[] = {100, 70, 60, 75, 18, 0};
    sp_set_page(st, AS_SETTINGS_PAGE_APPEARANCE);
    st->cfg.appearance.linked = TRUE;
    st->appearance_target = 0;
    st->cfg.appearance.menu_bar.tint_mode = AS_TINT_CUSTOM;
    st->cfg.appearance.menu_bar.tint_custom = rgb(0x123456);
    for (int i = 0; i < AS_MAT_COUNT; i++) {
        const SpMark *mark = test_find(st, labels[i]);
        if (!mark) return FALSE;
        test_click(st, mark->x + mark->w / 2, mark->y + mark->h / 2);
        const AsSurfaceStyle *menu = &st->cfg.appearance.menu_bar;
        const AsSurfaceStyle *dock = &st->cfg.appearance.dock;
        if ((int)menu->material != i || menu->opacity != opacity[i] || menu->tint_mode != AS_TINT_CUSTOM ||
            menu->tint_custom.r != 0x12 || !as_surface_style_equal(menu, dock)) return FALSE;
    }
    st->cfg.appearance.linked = FALSE;
    st->appearance_target = 1;
    const SpMark *mark = test_find(st, labels[AS_MAT_LIQUID_GLASS]);
    if (!mark) return FALSE;
    test_click(st, mark->x + mark->w / 2, mark->y + mark->h / 2);
    return st->cfg.appearance.menu_bar.material == AS_MAT_CLEAR &&
        st->cfg.appearance.dock.material == AS_MAT_LIQUID_GLASS && st->cfg.appearance.dock.opacity == 18;
}

static BOOL test_preset_carousel(SpState *st)
{
    enum { row = 1 };
    sp_set_page(st, AS_SETTINGS_PAGE_DOCK);
    sp_set_page(st, AS_SETTINGS_PAGE_APPEARANCE);
    st->scroll = S(st, 300);
    ui_pass(st, UI_MEASURE);
    const float *bounds = st->hscroll_rc[row];
    float x_right = bounds[0] + bounds[2] - S(st, 9);
    float x_left = bounds[0] + S(st, 9);
    float y = bounds[1] + S(st, 54);
    if (st->hscroll_max[row] <= 0) return FALSE;
    char preset[sizeof(st->cfg.appearance.preset)];
    memcpy(preset, st->cfg.appearance.preset, sizeof(preset));

    test_click(st, x_left, y);
    if (st->hscroll[row] != 0 || strcmp(preset, st->cfg.appearance.preset) != 0) return FALSE;
    test_click(st, x_right, y);
    if (st->hscroll[row] <= 0 || strcmp(preset, st->cfg.appearance.preset) != 0) return FALSE;
    for (int i = 0; i < AS_BUILTIN_PRESET_COUNT; i++) {
        if (st->hscroll[row] == st->hscroll_max[row]) break;
        test_click(st, x_right, y);
    }
    if (st->hscroll[row] != st->hscroll_max[row] || strcmp(preset, st->cfg.appearance.preset) != 0) return FALSE;
    ui_pass(st, UI_MEASURE);
    const SpMark *add = sp_find_mark(st, L"\u5b58\u4e3a\u9884\u8bbe");
    if (!add || add->x < bounds[0] - 0.5f || add->x + add->w > bounds[0] + bounds[2] + 0.5f) return FALSE;

    test_click(st, x_left, y);
    return st->hscroll[row] < st->hscroll_max[row] && strcmp(preset, st->cfg.appearance.preset) == 0;
}

static BOOL test_capture_settings(SpState *st)
{
    wchar_t folder[AS_PATH_CAP];
    DWORD len = GetEnvironmentVariableW(L"AQUASHELL_SETTINGS_SNAPSHOT_DIR", folder, ARRAYSIZE(folder));
    if (!len) return TRUE;
    if (len >= ARRAYSIZE(folder)) return FALSE;

    int w = as_dpi_scale(k_sp_w, st->dpi), h = as_dpi_scale(k_sp_h, st->dpi);
    AsCanvas *offscreen = as_canvas_create_offscreen(w, h);
    if (!offscreen) return FALSE;
    AsCanvas *saved = st->canvas;
    st->canvas = offscreen;
    st->mica = FALSE;
    st->notice[0] = 0;
    st->search_mark = NULL;
    as_config_init_defaults(&st->cfg);
    sp_refresh_pin_validity(st);
    sp_load_logo(st);
    st->client_w = w;
    st->client_h = h;
    const AsSettingsPage pages[] = {AS_SETTINGS_PAGE_APPEARANCE, AS_SETTINGS_PAGE_DOCK, AS_SETTINGS_PAGE_GENERAL, AS_SETTINGS_PAGE_ABOUT};
    const wchar_t *const names[] = {L"appearance", L"dock", L"general", L"about"};
    BOOL ok = TRUE;
    for (int dark = 0; dark <= 1 && ok; dark++) {
        st->dark = dark;
        sp_build_palette(st);
        for (size_t i = 0; i < ARRAYSIZE(pages) && ok; i++) {
            sp_set_page(st, pages[i]);
            st->scroll = 0;
            sp_paint(st);
            wchar_t path[AS_PATH_CAP];
            int n = swprintf(path, ARRAYSIZE(path), L"%ls\\%ls-%ls-%u.png", folder,
                dark ? L"dark" : L"light", names[i], st->dpi);
            ok = n > 0 && st->paint_ok && as_canvas_save_png(offscreen, path);
        }
    }
    as_canvas_destroy(offscreen);
    st->canvas = saved;
    return ok;
}

/* Renders every page in light & dark, drives every control through mouse and keyboard, checks the
   minimum window size, and checks no D2D windows or bitmaps leak. */
BOOL as_panel_settings_selftest(HINSTANCE instance, UINT dpi, BOOL dark)
{
    AsRenderStats before = as_render_get_stats();
    SpState *st = sp_state_new(instance);
    if (!st) return FALSE;
    st->selftest = TRUE;
    st->dpi = dpi ? dpi : USER_DEFAULT_SCREEN_DPI;
    as_config_init_defaults(&st->cfg);
    st->cfg.general.theme = dark ? AS_THEME_DARK : AS_THEME_LIGHT;
    st->dark = dark;
    as_surface_env_defaults(&st->preview_env, dark);
    st->animations = FALSE;
    sp_build_palette(st);
    sp_refresh_pin_validity(st);
    st->rt_ok = TRUE;
    strncpy(st->rt.active_spotlight_hotkey, "Ctrl+Space", sizeof(st->rt.active_spotlight_hotkey) - 1);
    strncpy(st->rt.active_launchpad_hotkey, "Ctrl+Alt+L", sizeof(st->rt.active_launchpad_hotkey) - 1);
    strncpy(st->rt.active_notes_hotkey, "Alt+N", sizeof(st->rt.active_notes_hotkey) - 1);
    st->rt.catalog_count = 42;
    st->rt.file_index_count = 1234;
    g_sp = st;

    static const AsSettingsPage k_all[] = {
        AS_SETTINGS_PAGE_GENERAL, AS_SETTINGS_PAGE_DOCK, AS_SETTINGS_PAGE_MENUBAR, AS_SETTINGS_PAGE_LAUNCHPAD,
        AS_SETTINGS_PAGE_SEARCH, AS_SETTINGS_PAGE_ABOUT, AS_SETTINGS_PAGE_APPEARANCE, AS_SETTINGS_PAGE_WIDGETS
    };
    int fail = 0;
    BOOL ok = sp_create_window(st, FALSE);
    if (!ok) fail = 1;
    if (ok) {
        for (int pass = 0; pass < 2 && ok; pass++) {
            st->dark = pass == 0 ? dark : !dark;
            sp_build_palette(st);
            for (size_t p = 0; p < ARRAYSIZE(k_all); p++) {
                sp_set_page(st, k_all[p]);
                sp_paint(st);
                if (!st->paint_ok || st->content_h <= S(st, 100)) { ok = FALSE; fail = 2; break; }
                st->scroll = st->content_h;
                sp_paint(st);
            }
        }
        st->dark = dark;
        sp_build_palette(st);
    }
    if (ok) {
        /* sidebar switches page */
        sp_set_page(st, AS_SETTINGS_PAGE_GENERAL);
        const SpMark *m = test_find(st, L"\x805A\x7126\x641C\x7D22");
        if (m) test_click(st, m->x + m->w / 2, m->y + m->h / 2);
        if (!m || st->page != AS_SETTINGS_PAGE_SEARCH) { ok = FALSE; fail = 3; }
    }
    if (ok) {
        /* toggle flips by click and back by keyboard Space */
        sp_set_page(st, AS_SETTINGS_PAGE_GENERAL);
        BOOL before_anim = st->cfg.general.disable_animations;
        const SpMark *m = test_find(st, L"\x51CF\x5C11\x52A8\x753B");
        if (m) test_click(st, m->x + S(st, 60), m->y + m->h / 2);
        if (!m || st->cfg.general.disable_animations == before_anim) { ok = FALSE; fail = 4; }
        if (ok) {
            st->focus_id = m->id;
            test_key(st, VK_SPACE, FALSE);
            if (st->cfg.general.disable_animations != before_anim || !st->focus_visible) { ok = FALSE; fail = 5; }
        }
    }
    if (ok) {
        /* Tab walks forward from nothing and Shift+Tab wraps */
        st->focus_id = 0;
        test_key(st, VK_TAB, FALSE);
        if (st->focus_id != 1) { ok = FALSE; fail = 6; }
        test_key(st, VK_TAB, TRUE);
        if (ok && st->focus_id != st->focus_count) { ok = FALSE; fail = 7; }
        st->focus_id = 0;
        st->focus_visible = FALSE;
    }
    if (ok && !test_notes_hotkey(st)) { ok = FALSE; fail = 16; }
    if (ok && !test_widgets_page(st)) { ok = FALSE; fail = 8; }
    if (ok) {
        static const wchar_t query[] = L"透明";
        sp_settings_search_focus(st, TRUE);
        for (size_t i = 0; query[i]; i++) sp_settings_search_char(st, query[i]);
        test_key(st, VK_RETURN, FALSE);
        sp_paint(st);
        if (st->page != AS_SETTINGS_PAGE_APPEARANCE || !st->paint_ok ||
            st->settings_query[0] || !st->search_mark || st->scroll <= 0) { ok = FALSE; fail = 11; }
    }
    if (ok) {
        /* minimum window size keeps the content column usable on every page */
        int f = frame_thickness(st);
        SetWindowPos(st->hwnd, NULL, 0, 0, as_dpi_scale(k_sp_min_w, st->dpi) + f * 2, as_dpi_scale(k_sp_min_h, st->dpi) + f,
            SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOMOVE);
        RECT cr;
        GetClientRect(st->hwnd, &cr);
        st->client_w = cr.right;
        st->client_h = cr.bottom;
        as_canvas_resize(st->canvas, st->client_w, st->client_h);
        for (size_t p = 0; p < ARRAYSIZE(k_all) && ok; p++) {
            sp_set_page(st, k_all[p]);
            sp_paint(st);
            if (!st->paint_ok || st->w < S(st, 400) || st->x0 < S(st, k_sp_sidebar_w)) { ok = FALSE; fail = 9; }
        }
    }
    if (ok) {
        int count = st->cfg.dock.pinned_count;
        as_settings_move_pin(&st->cfg, 0, 1);
        if (st->cfg.dock.pinned_count != count) { ok = FALSE; fail = 10; }
    }
    if (ok && !test_appearance_materials(st)) { ok = FALSE; fail = 13; }
    if (ok && !test_preset_carousel(st)) { ok = FALSE; fail = 14; }
    if (ok && !sp_preview_wallpaper_load(st)) { ok = FALSE; fail = 15; }
    if (ok && !test_capture_settings(st)) { ok = FALSE; fail = 12; }
    if (!ok) as_log_error("settings selftest failed at step %d (dpi %u, dark %d)", fail, st->dpi, (int)dark);
    sp_destroy(st);
    g_sp = NULL;
    free(st);
    UnregisterClassW(AS_SETTINGS_PANEL_CLASS, instance);
    AsRenderStats after = as_render_get_stats();
    if (after.live_windows != before.live_windows || after.live_bitmaps != before.live_bitmaps) ok = FALSE;
    return ok;
}
