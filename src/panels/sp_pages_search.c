#include "sp_widgets.h"
#include "../search/file_index.h"
#include <stdio.h>
#include <wchar.h>

static const wchar_t *root_display_name(const wchar_t *name)
{
    if (_wcsicmp(name, L"Desktop") == 0) return L"\x684C\x9762";
    if (_wcsicmp(name, L"Documents") == 0) return L"\x6587\x6863";
    if (_wcsicmp(name, L"Downloads") == 0) return L"\x4E0B\x8F7D";
    if (_wcsicmp(name, L"Pictures") == 0) return L"\x56FE\x7247";
    if (_wcsicmp(name, L"Music") == 0) return L"\x97F3\x4E50";
    if (_wcsicmp(name, L"Videos") == 0) return L"\x89C6\x9891";
    const wchar_t *slash = wcsrchr(name, L'\\');
    return (slash && slash[1]) ? slash + 1 : name;
}

void page_search(SpState *st)
{
    AsConfig *c = &st->cfg;
    wchar_t v[48];
    ui_title(st, L"\x805A\x7126\x641C\x7D22");
    ui_group_begin(st);
    ui_hotkey(st, L"\x5FEB\x6377\x952E", SP_HOTKEY_SPOTLIGHT);
    if (ui_toggle(st, L"\x8BA1\x7B97\x5668", L"\x8F93\x5165\x7B97\x5F0F\x76F4\x63A5\x663E\x793A\x7ED3\x679C\xFF0C\x56DE\x8F66\x590D\x5236", &c->spotlight.enable_calculator)) sp_commit(st);
    if (ui_toggle(st, L"\x5168\x5C4F\x5E94\x7528\x4E2D\x7981\x7528\x5FEB\x6377\x952E", NULL, &c->spotlight.disable_in_fullscreen)) sp_commit(st);
    ui_group_end(st);

    ui_caption(st, L"\x6587\x4EF6\x641C\x7D22");
    ui_group_begin(st);
    if (ui_toggle(st, L"\x641C\x7D22\x6587\x4EF6", NULL, &c->spotlight.search_files)) sp_commit(st);
    swprintf(v, ARRAYSIZE(v), L"%d \x5C42", c->spotlight.search_depth);
    int d = ui_stepper(st, L"\x6587\x4EF6\x5939\x6DF1\x5EA6", L"\x76EE\x5F55\x5F88\x5927\x65F6\x9650\x5236\x6DF1\x5EA6\x53EF\x4EE5\x52A0\x5FEB\x7D22\x5F15", v,
        c->spotlight.search_depth > 1, c->spotlight.search_depth < 8);
    if (d) { c->spotlight.search_depth += d; sp_commit(st); }
    ui_group_end(st);

    ui_caption(st, L"\x641C\x7D22\x8303\x56F4");
    ui_group_begin(st);
    static const wchar_t *const k_rm[1] = { L"\x79FB\x9664" };
    for (int i = 0; i < c->spotlight.path_count; i++) {
        wchar_t resolved[AS_PATH_CAP];
        if (!as_file_index_resolve_root(c->spotlight.paths[i], resolved, ARRAYSIZE(resolved))) lstrcpynW(resolved, c->spotlight.paths[i], ARRAYSIZE(resolved));
        BOOL exists = GetFileAttributesW(resolved) != INVALID_FILE_ATTRIBUTES;
        if (ui_list_row(st, 0xE8B7, root_display_name(c->spotlight.paths[i]), resolved, exists ? st->pal.sub : st->pal.danger, k_rm, 1, 0) == 0) {
            as_settings_remove_spotlight_path(&c->spotlight, i);
            sp_commit(st);
            break;
        }
    }
    if (c->spotlight.path_count == 0) ui_info(st, L"\x8FD8\x6CA1\x6709\x641C\x7D22\x6587\x4EF6\x5939\xFF0C\x53EA\x4F1A\x641C\x7D22\x5E94\x7528\x548C\x547D\x4EE4\x3002", st->pal.sub);
    static const wchar_t *const k_acts[2] = { L"\x6DFB\x52A0\x6587\x4EF6\x5939\x2026", L"\x91CD\x5EFA\x7D22\x5F15" };
    int b = ui_buttons(st, k_acts, 2, 0, c->spotlight.path_count >= AS_MAX_SPOTLIGHT_PATHS ? 1u : 0u);
    if (b == 0 && !st->selftest) {
        wchar_t folder[AS_PATH_CAP];
        if (sp_pick_folder(st->hwnd, L"\x9009\x62E9\x8981\x641C\x7D22\x7684\x6587\x4EF6\x5939", folder, ARRAYSIZE(folder))) {
            if (as_settings_add_spotlight_path(&c->spotlight, folder)) {
                sp_commit(st);
                sp_post_core(NULL, AS_MSG_SHELL_REBUILD_INDEX, 0);
            } else {
                sp_notice(st, L"\x8FD9\x4E2A\x6587\x4EF6\x5939\x5DF2\x5728\x641C\x7D22\x8303\x56F4\x91CC");
            }
        }
    } else if (b == 1 && !st->selftest) {
        if (sp_post_core(st, AS_MSG_SHELL_REBUILD_INDEX, 0)) sp_notice(st, L"\x6B63\x5728\x540E\x53F0\x91CD\x5EFA\x7D22\x5F15\x2026");
    }
    wchar_t msg[200];
    const wchar_t *tail = L"\x4E0D\x505A\x5168\x76D8\x641C\x7D22\x548C\x6587\x4EF6\x5185\x5BB9\x641C\x7D22\xFF1B\x4F1A\x8DF3\x8FC7 node_modules\x3001.git \x7B49\x76EE\x5F55\x3002";
    if (!c->spotlight.search_files) {
        swprintf(msg, ARRAYSIZE(msg), L"\x6587\x4EF6\x641C\x7D22\x5DF2\x5173\x95ED\x3002%ls", tail);
    } else if (st->rt_ok && sp_core_hwnd() && st->rt.file_index_count >= 0) {
        swprintf(msg, ARRAYSIZE(msg), L"\x5DF2\x7D22\x5F15 %d \x4E2A\x6587\x4EF6\x548C\x6587\x4EF6\x5939%ls\x3002%ls", st->rt.file_index_count,
            st->rt.file_index_truncated ? L"\xFF08\x5DF2\x8FBE\x4E0A\x9650\xFF09" : L"", tail);
    } else {
        swprintf(msg, ARRAYSIZE(msg), L"\x7D22\x5F15\x6B63\x5728\x540E\x53F0\x5EFA\x7ACB\x3002%ls", tail);
    }
    ui_info(st, msg, st->pal.sub);
    ui_group_end(st);
}
