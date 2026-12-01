#include "sp_widgets.h"
#include "panel_launcher.h"
#include <stdio.h>
#include <string.h>
#include <wchar.h>

void page_launchpad(SpState *st)
{
    AsConfig *c = &st->cfg;
    ui_title(st, L"\x542F\x52A8\x53F0");
    ui_group_begin(st);
    ui_hotkey(st, L"\x5FEB\x6377\x952E", 2);
    static const wchar_t *const k_click[2] = { L"\x5355\x51FB", L"\x53CC\x51FB" };
    int click = _stricmp(c->launchpad.click_to_open, "double") == 0 ? 1 : 0;
    if (ui_segmented(st, L"\x6253\x5F00\x5E94\x7528", NULL, k_click, 2, &click)) {
        strncpy(c->launchpad.click_to_open, click ? "double" : "single", sizeof(c->launchpad.click_to_open) - 1);
        sp_commit(st);
    }
    ui_group_end(st);

    ui_caption(st, L"\x542F\x52A8\x53F0\x5E94\x7528");
    ui_group_begin(st);
    ui_info(st, L"\x542F\x52A8\x53F0\x53EA\x663E\x793A\x4F60\x81EA\x5DF1\x6DFB\x52A0\x7684\x5E94\x7528\x3002\x6253\x5F00\x542F\x52A8\x53F0\x540E\x70B9\x201C+ \x6DFB\x52A0\x5E94\x7528\x201D\xFF0C\x6216\x628A\x684C\x9762\x4E0A\x7684 .exe / .lnk \x62D6\x8FDB\x9762\x677F\x3002", st->pal.sub);
    static const wchar_t *const k_open[1] = { L"\x6253\x5F00\x542F\x52A8\x53F0" };
    if (ui_buttons(st, k_open, 1, 0, 0) == 0 && !st->selftest) {
        POINT cur = {0, 0};
        GetCursorPos(&cur);
        as_panel_toggle_launchpad(cur, NULL);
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
