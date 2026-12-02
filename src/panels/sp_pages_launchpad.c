#include "sp_widgets.h"
#include "panel_launcher.h"
#include "launchpad_store.h"
#include <shlobj.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

static void change_storage(SpState *st, const wchar_t *chosen)
{
    AsConfig *c = &st->cfg;
    wchar_t store[AS_PATH_CAP], desktop[AS_PATH_CAP], root[AS_PATH_CAP], current[AS_PATH_CAP];
    if (!as_launchpad_store_default_path(store, ARRAYSIZE(store)) ||
        FAILED(SHGetFolderPathW(NULL, CSIDL_DESKTOPDIRECTORY, NULL, SHGFP_TYPE_CURRENT, desktop)) ||
        !as_launchpad_storage_root(store, chosen, root) ||
        !as_launchpad_storage_root(store, c->launchpad.storage_dir, current)) {
        sp_notice(st, L"\u6CA1\u80FD\u786E\u5B9A\u5B58\u653E\u4F4D\u7F6E");
        return;
    }
    if (!as_launchpad_storage_root_allowed(desktop, root)) {
        sp_notice(st, L"\u4E0D\u80FD\u653E\u5728\u684C\u9762\u6216\u684C\u9762\u91CC\u7684\u6587\u4EF6\u5939\u4E2D");
        return;
    }
    if (!_wcsicmp(root, current)) return;

    as_panel_close_launchpad(FALSE);
    HCURSOR prev = SetCursor(LoadCursorW(NULL, IDC_WAIT));
    int moved = 0, failed = 0;
    BOOL ok = as_launchpad_store_relocate(store, root, FALSE, &moved, &failed);
    SetCursor(prev);
    if (!ok) {
        sp_notice(st, L"\u6CA1\u80FD\u4F7F\u7528\u8FD9\u4E2A\u4F4D\u7F6E\uFF0C\u8BF7\u6362\u4E00\u4E2A\u6587\u4EF6\u5939");
        return;
    }
    lstrcpynW(c->launchpad.storage_dir, chosen ? chosen : L"", ARRAYSIZE(c->launchpad.storage_dir));
    sp_commit(st);

    wchar_t msg[160];
    if (failed > 0) {
        swprintf(msg, ARRAYSIZE(msg), L"\u5DF2\u642C\u8FC7\u53BB %d \u4E2A\uFF0C%d \u4E2A\u6CA1\u642C\u6210\uFF08\u53EF\u80FD\u6B63\u5728\u4F7F\u7528\uFF09\uFF0C\u5B83\u4EEC\u7559\u5728\u539F\u4F4D\u7F6E\u4ECD\u53EF\u6253\u5F00", moved, failed);
    } else {
        swprintf(msg, ARRAYSIZE(msg), L"\u5B58\u653E\u4F4D\u7F6E\u5DF2\u66F4\u6539\uFF0C\u642C\u8FC7\u53BB %d \u4E2A\u9879\u76EE", moved);
    }
    sp_notice(st, msg);
}

void page_launchpad(SpState *st)
{
    AsConfig *c = &st->cfg;
    ui_title(st, L"\x542F\x52A8\x53F0");
    ui_group_begin(st);
    ui_hotkey(st, L"\x5FEB\x6377\x952E", SP_HOTKEY_LAUNCHPAD);
    static const wchar_t *const k_click[2] = { L"\x5355\x51FB", L"\x53CC\x51FB" };
    int click = _stricmp(c->launchpad.click_to_open, "double") == 0 ? 1 : 0;
    if (ui_segmented(st, L"\x6253\x5F00\x5E94\x7528", NULL, k_click, 2, &click)) {
        strncpy(c->launchpad.click_to_open, click ? "double" : "single", sizeof(c->launchpad.click_to_open) - 1);
        sp_commit(st);
    }
    ui_group_end(st);

    ui_caption(st, L"\x542F\x52A8\x53F0\x5E94\x7528");
    ui_group_begin(st);
    ui_info(st, L"\x542F\x52A8\x53F0\x53EA\x663E\x793A\x4F60\x81EA\x5DF1\x6DFB\x52A0\x7684\x5E94\x7528\x3002\x6253\x5F00\x542F\x52A8\x53F0\x540E\x70B9\x201C+ \x6DFB\x52A0\x5E94\x7528\x201D\xFF0C\x6216\x628A\x684C\x9762\x4E0A\x7684\x5FEB\x6377\x65B9\x5F0F\x6216\x6587\x4EF6\x5939\x62D6\x8FDB\x9762\x677F\x3002", st->pal.sub);
    static const wchar_t *const k_open[1] = { L"\x6253\x5F00\x542F\x52A8\x53F0" };
    if (ui_buttons(st, k_open, 1, 0, 0) == 0 && !st->selftest) {
        POINT cur = {0, 0};
        GetCursorPos(&cur);
        as_panel_toggle_launchpad(cur, NULL);
    }
    ui_group_end(st);

    ui_caption(st, L"\u684C\u9762\u9879\u76EE\u5B58\u653E\u4F4D\u7F6E");
    ui_group_begin(st);
    wchar_t store[AS_PATH_CAP], root[AS_PATH_CAP];
    BOOL custom = c->launchpad.storage_dir[0] != 0;
    if (!as_launchpad_store_default_path(store, ARRAYSIZE(store)) ||
        !as_launchpad_storage_root(store, c->launchpad.storage_dir, root)) root[0] = 0;
    BOOL exists = root[0] && GetFileAttributesW(root) != INVALID_FILE_ATTRIBUTES;
    static const wchar_t *const k_show[1] = { L"\u6253\u5F00" };
    if (ui_list_row(st, 0xE8B7, custom ? L"\u81EA\u5B9A\u4E49\u4F4D\u7F6E" : L"\u9ED8\u8BA4\u4F4D\u7F6E", root,
            exists || !custom ? st->pal.sub : st->pal.danger, k_show, 1, exists ? 0u : 1u) == 0 && !st->selftest) {
        sp_open_folder(root);
    }
    ui_info(st, L"\u62D6\u8FDB\u542F\u52A8\u53F0\u7684\u5FEB\u6377\u65B9\u5F0F\u548C\u6587\u4EF6\u5939\u4F1A\u642C\u5230\u8FD9\u91CC\u3002\u66F4\u6539\u4F4D\u7F6E\u65F6\uFF0C\u5DF2\u5728\u542F\u52A8\u53F0\u91CC\u7684\u9879\u76EE\u4F1A\u4E00\u8D77\u642C\u8FC7\u53BB\u3002", st->pal.sub);
    static const wchar_t *const k_storage[2] = { L"\u66F4\u6539\u4F4D\u7F6E\u2026", L"\u6062\u590D\u9ED8\u8BA4" };
    int sb = ui_buttons(st, k_storage, 2, 0, custom ? 0u : 2u);
    if (sb == 0 && !st->selftest) {
        wchar_t folder[AS_PATH_CAP];
        if (sp_pick_folder(st->hwnd, L"\u9009\u62E9\u542F\u52A8\u53F0\u9879\u76EE\u7684\u5B58\u653E\u4F4D\u7F6E", folder, ARRAYSIZE(folder))) {
            change_storage(st, folder);
        }
    } else if (sb == 1 && !st->selftest) {
        change_storage(st, NULL);
    }
    ui_group_end(st);

    ui_caption(st, L"\x5E94\x7528\x76EE\x5F55\xFF08\x4F9B\x641C\x7D22\x4F7F\x7528\xFF09");
    ui_group_begin(st);
    if (ui_toggle(st, L"\x663E\x793A\x5168\x90E8\x5FEB\x6377\x65B9\x5F0F", L"\x5305\x62EC\x5378\x8F7D\x7A0B\x5E8F\x3001\x5E2E\x52A9\x6587\x6863\x7B49", &c->launchpad.show_all_shortcuts)) sp_commit(st);
    wchar_t msg[160];
    if (st->rt_ok && sp_core_hwnd()) {
        swprintf(msg, ARRAYSIZE(msg), L"\x5F53\x524D\x5171 %d \x4E2A\x5E94\x7528\x3002\x5E94\x7528\x5217\x8868\x6BCF 5 \x5206\x949F\x6216\x5F00\x59CB\x83DC\x5355\x53D8\x5316\x65F6\x81EA\x52A8\x5237\x65B0\x3002", st->rt.catalog_count);
    } else {
        lstrcpynW(msg, L"\x5E94\x7528\x5217\x8868\x6BCF 5 \x5206\x949F\x6216\x5F00\x59CB\x83DC\x5355\x53D8\x5316\x65F6\x81EA\x52A8\x5237\x65B0\x3002", ARRAYSIZE(msg));
    }
    ui_info(st, msg, st->pal.sub);
    static const wchar_t *const k_rescan[1] = { L"\x7ACB\x5373\x91CD\x65B0\x626B\x63CF\x5E94\x7528" };
    if (ui_buttons(st, k_rescan, 1, 0, 0) == 0 && !st->selftest) {
        if (sp_post_core(st, AS_MSG_SHELL_RESCAN_CATALOG, 0)) sp_notice(st, L"\x6B63\x5728\x540E\x53F0\x91CD\x65B0\x626B\x63CF\x5E94\x7528\x2026");
    }
    ui_group_end(st);
}
