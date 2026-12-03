#include "sp_widgets.h"
#include "../core/paths.h"
#include "../core/autostart.h"
#include "../core/recovery.h"
#include <stdio.h>
#include <string.h>
#include <wchar.h>

static DWORD WINAPI sp_local_recovery_thread(LPVOID param)
{
    as_recovery_run_cli((BOOL)(INT_PTR)param);
    return 0;
}

static void sp_repair(SpState *st, int mode)
{
    if (st->selftest) return;
    if (sp_post_core(NULL, AS_MSG_SHELL_REPAIR_TASKBAR, (WPARAM)mode)) {
        sp_notice(st, mode == 2 ? L"\x6B63\x5728\x6062\x590D Windows \x9ED8\x8BA4\x684C\x9762\x5E76\x9000\x51FA AquaShell"
                                : L"\x5DF2\x5F00\x59CB\x4FEE\x590D\x4EFB\x52A1\x680F");
        return;
    }
    /* Core is not running: restore locally so the button still helps */
    HANDLE th = CreateThread(NULL, 0, sp_local_recovery_thread, (LPVOID)(INT_PTR)(mode == 1), 0, NULL);
    if (th) CloseHandle(th);
    sp_notice(st, L"AquaShell \x672A\x8FD0\x884C\xFF0C\x5DF2\x5728\x672C\x5730\x8FD8\x539F\x4EFB\x52A1\x680F");
}

static void on_confirm_restart_explorer(void *ctx) { sp_repair((SpState *)ctx, 1); }
static void on_confirm_restore_exit(void *ctx) { sp_repair((SpState *)ctx, 2); }

static void paint_theme_card(SpState *st, int index, float x, float y, float w, float h, void *ctx)
{
    (void)ctx;
    BOOL dark = index == AS_THEME_DARK || (index == AS_THEME_SYSTEM && st->dark);
    as_canvas_round_rect(st->canvas, x, y, w, h, S(st, 10), rgb(dark ? 0x202023 : 0xF0F1F4), SP_NONE, 0);
    as_canvas_round_rect(st->canvas, x + w * 0.12f, y + h * 0.19f, w * 0.76f, h * 0.62f,
        S(st, 6), rgb(dark ? 0x303039 : 0xFFFFFF), st->pal.border, 1);
    for (int i = 0; i < 3; i++) {
        AsColor color = i == 0 ? st->pal.accent : rgb(dark ? 0x575766 : 0xD5D7DE);
        as_canvas_round_rect(st->canvas, x + w * 0.20f, y + h * (0.31f + i * 0.14f),
            w * (i == 1 ? 0.48f : 0.32f), h * 0.065f, S(st, 2), color, SP_NONE, 0);
    }
}

static void accent_swatches(SpState *st)
{
    AsAppearanceConfig *cfg = &st->cfg.appearance;
    AsColor custom = SP_NONE;
    int selected = SP_SWATCH_AUTO;
    if (as_surface_parse_hex_color(cfg->accent_color, &custom)) {
        for (int i = 0; i < 8; i++) {
            AsColor c = sp_swatch_color(i, st->dark);
            if (c.r == custom.r && c.g == custom.g && c.b == custom.b) selected = i;
        }
    }
    BOOL final = FALSE;
    int next = ui_swatches(st, L"\u5f3a\u8c03\u8272", NULL, 21, selected, &custom, SP_SW_AUTO, &final);
    if (!final) return;
    if (next == SP_SWATCH_AUTO) memcpy(cfg->accent_color, "system", sizeof("system"));
    else {
        AsColor color = sp_swatch_color(next, st->dark);
        snprintf(cfg->accent_color, sizeof(cfg->accent_color), "#%02X%02X%02X", color.r, color.g, color.b);
    }
    sp_apply_theme(st);
    sp_commit(st);
}

void page_general(SpState *st)
{
    AsConfig *c = &st->cfg;
    ui_title(st, L"\x901A\x7528");
    ui_caption(st, L"\x5916\x89C2");
    ui_group_begin(st);
    static const wchar_t *const k_theme[3] = { L"\x8DDF\x968F\x7CFB\x7EDF", L"\x6D45\x8272", L"\x6DF1\x8272" };
    int theme = ui_material_cards(st, k_theme, ARRAYSIZE(k_theme), c->general.theme, paint_theme_card, NULL);
    if (theme >= 0) {
        c->general.theme = (AsThemeMode)theme;
        sp_commit(st);
        sp_apply_theme(st);
    }
    accent_swatches(st);
    ui_value(st, L"\x8BED\x8A00", L"\x82F1\x6587\x754C\x9762\x5DF2\x9884\x7559\xFF0C\x540E\x7EED\x7248\x672C\x63D0\x4F9B", L"\x7B80\x4F53\x4E2D\x6587");
    if (ui_toggle(st, L"\x51CF\x5C11\x52A8\x753B", L"\x5F00\x542F\x540E\x8DF3\x8FC7\x52A8\x753B\xFF0C\x4E5F\x4F1A\x9075\x5FAA Windows \x7684\x201C\x52A8\x753B\x6548\x679C\x201D\x8BBE\x7F6E", &c->general.disable_animations)) {
        sp_commit(st);
        sp_apply_theme(st);
    }
    ui_group_end(st);

    ui_caption(st, L"\x5FEB\x6377\x952E");
    ui_group_begin(st);
    ui_hotkey(st, L"\x65B0\x5EFA\x5FEB\x901F\x4FBF\x7B7E", SP_HOTKEY_NOTES);
    if (ui_toggle(st, L"空格预览", L"在资源管理器或桌面选中文件后，按空格打开预览", &c->general.quick_look)) sp_commit(st);
    ui_group_end(st);

    ui_caption(st, L"\x542F\x52A8\x4E0E\x4EFB\x52A1\x680F");
    ui_group_begin(st);
    if (ui_toggle(st, L"\x767B\x5F55 Windows \x65F6\x542F\x52A8 AquaShell", L"\x5199\x5165\x5F53\x524D\x7528\x6237\x7684\x201C\x542F\x52A8\x201D\x9879\xFF0C\x4E0D\x9700\x8981\x7BA1\x7406\x5458\x6743\x9650", &c->general.start_on_boot)) {
        sp_commit(st);
        if (!st->selftest) as_autostart_sync(c->general.start_on_boot, FALSE);
    }
    if (ui_toggle(st, L"\x9690\x85CF Windows \x4EFB\x52A1\x680F", L"\x8FD0\x884C\x671F\x95F4\x5F7B\x5E95\x9690\x85CF\x7CFB\x7EDF\x4EFB\x52A1\x680F\xFF0C\x9F20\x6807\x79FB\x5230\x5C4F\x5E55\x5E95\x90E8\x4E5F\x4E0D\x4F1A\x5F39\x51FA\x3002\x5173\x95ED\x540E\x7ACB\x5373\x6062\x590D\x539F\x6765\x7684\x663E\x793A\x65B9\x5F0F\xFF0C\x65E0\x9700\x91CD\x542F\x3002Win \x952E\x548C\x5F00\x59CB\x83DC\x5355\x4ECD\x53EF\x4F7F\x7528", &c->general.hide_system_taskbar)) sp_commit(st);
    if (ui_toggle(st, L"\x9000\x51FA\x65F6\x6062\x590D\x4EFB\x52A1\x680F", L"\x4EC5\x5728\x9000\x51FA AquaShell \x65F6\x751F\x6548", &c->general.restore_taskbar_on_exit)) sp_commit(st);
    if (st->third_party[0]) {
        wchar_t msg[200];
        swprintf(msg, ARRAYSIZE(msg), L"\x4EFB\x52A1\x680F\xFF1A\x68C0\x6D4B\x5230 %ls\xFF0C" L"AquaShell \x4E0D\x4F1A\x4FEE\x6539 Windows \x4EFB\x52A1\x680F\x3002", st->third_party);
        ui_info(st, msg, st->pal.warn);
    }
    ui_group_end(st);

    ui_caption(st, L"\x6062\x590D");
    ui_group_begin(st);
    ui_info(st, L"\x5982\x679C\x4EFB\x52A1\x680F\x6CA1\x6709\x56DE\x6765\xFF0C\x6216\x6700\x5927\x5316\x7A97\x53E3\x9876\x90E8\x88AB\x906E\x6321\xFF0C\x53EF\x4EE5\x7528\x4E0B\x9762\x7684\x6309\x94AE\x4FEE\x590D\x3002\x201C\x91CD\x542F\x8D44\x6E90\x7BA1\x7406\x5668\x201D\x4F1A\x8BA9\x684C\x9762\x95EA\x4E00\x4E0B\x3002", st->pal.sub);
    static const wchar_t *const k_repair[3] = {
        L"\x4FEE\x590D\x4EFB\x52A1\x680F",
        L"\x4FEE\x590D\x5E76\x91CD\x542F\x8D44\x6E90\x7BA1\x7406\x5668",
        L"\x6062\x590D Windows \x9ED8\x8BA4\x684C\x9762\x5E76\x9000\x51FA"
    };
    int b = ui_buttons(st, k_repair, 3, 1u << 2, 0);
    if (b == 0) sp_repair(st, 0);
    else if (b == 1) sp_confirm(st, L"\x91CD\x542F\x8D44\x6E90\x7BA1\x7406\x5668\xFF1F", L"\x684C\x9762\x548C\x4EFB\x52A1\x680F\x4F1A\x77ED\x6682\x6D88\x5931\x518D\x51FA\x73B0\x3002", L"\x91CD\x542F", FALSE, on_confirm_restart_explorer);
    else if (b == 2) sp_confirm(st, L"\x6062\x590D Windows \x9ED8\x8BA4\x684C\x9762\xFF1F", L"\x5C06\x8FD8\x539F\x4EFB\x52A1\x680F\x548C\x5DE5\x4F5C\x533A\xFF0C\x5E76\x9000\x51FA AquaShell\x3002\x53EF\x4EE5\x968F\x65F6\x518D\x6B21\x542F\x52A8\x3002", L"\x6062\x590D\x5E76\x9000\x51FA", TRUE, on_confirm_restore_exit);
    ui_group_end(st);

    ui_caption(st, L"\x6587\x4EF6");
    ui_group_begin(st);
    static const wchar_t *const k_files[2] = { L"\x6253\x5F00\x914D\x7F6E\x6587\x4EF6\x5939", L"\x6253\x5F00\x65E5\x5FD7\x6587\x4EF6\x5939" };
    b = ui_buttons(st, k_files, 2, 0, 0);
    if (b >= 0 && !st->selftest) {
        wchar_t dir[AS_PATH_CAP];
        if ((b == 0 && as_paths_roaming_dir(dir, ARRAYSIZE(dir), TRUE)) || (b == 1 && as_paths_log_dir(dir, ARRAYSIZE(dir), TRUE))) sp_open_folder(dir);
    }
    if (st->rt_ok && st->rt.corrupt_backup[0]) {
        wchar_t msg[AS_PATH_CAP + 64];
        swprintf(msg, ARRAYSIZE(msg), L"\x4E0A\x6B21\x7684\x914D\x7F6E\x6587\x4EF6\x5DF2\x635F\x574F\xFF0C\x5DF2\x5907\x4EFD\x4E3A %ls \x5E76\x4F7F\x7528\x9ED8\x8BA4\x914D\x7F6E\x3002", st->rt.corrupt_backup);
        ui_info(st, msg, st->pal.warn);
    }
    ui_group_end(st);
}
