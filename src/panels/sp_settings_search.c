#include "sp_widgets.h"
#include <math.h>
#include <shlwapi.h>
#include <wchar.h>

typedef struct {
    const wchar_t *name, *words, *section, *mark;
    AsSettingsPage page;
} SearchSetting;

static const SearchSetting settings[] = {
    {L"\u4e0d\u900f\u660e\u5ea6", L"\u900f\u660e \u6e05\u6670 opacity", L"\u5916\u89c2", L"\u4e0d\u900f\u660e\u5ea6", AS_SETTINGS_PAGE_APPEARANCE},
    {L"\u6750\u8d28", L"\u900f\u660e \u6bdb\u73bb\u7483 \u4e9a\u514b\u529b \u6db2\u6001\u73bb\u7483 acrylic", L"\u5916\u89c2", L"\u7eaf\u8272", AS_SETTINGS_PAGE_APPEARANCE},
    {L"\u989c\u8272\u4e0e\u8272\u8c03", L"\u8272\u8c03 \u81ea\u5b9a\u4e49 \u989c\u8272 RGB", L"\u5916\u89c2", L"\u8272\u8c03", AS_SETTINGS_PAGE_APPEARANCE},
    {L"\u5916\u89c2\u9884\u8bbe", L"\u4e3b\u9898 \u5bfc\u5165 \u5bfc\u51fa \u4fdd\u5b58", L"\u5916\u89c2", NULL, AS_SETTINGS_PAGE_APPEARANCE},
    {L"\u56fe\u6807\u5927\u5c0f", L"\u5c3a\u5bf8 \u653e\u5927 size icon", L"Dock", L"\u56fe\u6807\u5927\u5c0f", AS_SETTINGS_PAGE_DOCK},
    {L"\u5c4f\u5e55\u4e0a\u7684\u4f4d\u7f6e", L"\u4f4d\u7f6e \u5e95\u90e8 \u5de6\u4fa7 \u53f3\u4fa7 position left right bottom dock", L"Dock", L"\u5c4f\u5e55\u4e0a\u7684\u4f4d\u7f6e", AS_SETTINGS_PAGE_DOCK},
    {L"\u5de6\u4fa7\u81ea\u52a8\u907f\u8ba9\u684c\u9762\u56fe\u6807", L"\u907f\u8ba9 \u684c\u9762\u56fe\u6807 \u6b64\u7535\u8111 \u9760\u53f3\u6392\u5217 desktop icons macos", L"Dock", L"\u5de6\u4fa7\u81ea\u52a8\u907f\u8ba9\u684c\u9762\u56fe\u6807", AS_SETTINGS_PAGE_DOCK},
    {L"\u65b0\u684c\u9762\u6587\u4ef6\u81ea\u52a8\u9760\u53f3\u6392\u5217", L"\u65b0\u6587\u4ef6 \u4e0b\u8f7d \u622a\u56fe \u684c\u9762\u56fe\u6807 \u9760\u53f3 download screenshot right macos", L"Dock", L"\u65b0\u684c\u9762\u6587\u4ef6\u81ea\u52a8\u9760\u53f3\u6392\u5217", AS_SETTINGS_PAGE_DOCK},
    {L"\u81ea\u52a8\u9690\u85cf Dock", L"\u9690\u85cf \u5e95\u90e8 \u5de6\u4fa7 \u53f3\u4fa7", L"Dock", L"\u81ea\u52a8\u9690\u85cf Dock", AS_SETTINGS_PAGE_DOCK},
    {L"\u7a97\u53e3\u52a8\u753b", L"\u7f29\u653e \u6f0f\u6597 \u6de1\u5165\u6de1\u51fa \u6700\u5c0f\u5316 animation", L"Dock", L"\u7a97\u53e3\u52a8\u753b", AS_SETTINGS_PAGE_DOCK},
    {L"\u65b0\u6d88\u606f\u89d2\u6807", L"\u89d2\u6807 \u7ea2\u70b9 \u8df3\u52a8 badge", L"Dock", L"\u663e\u793a\u65b0\u6d88\u606f\u89d2\u6807", AS_SETTINGS_PAGE_DOCK},
    {L"\u56fa\u5b9a\u9879\u76ee", L"\u9501\u5b9a \u5e94\u7528 \u6587\u4ef6 \u7f51\u5740 pin", L"Dock", L"\u6062\u590d\u9ed8\u8ba4\u2026", AS_SETTINGS_PAGE_DOCK},
    {L"\u83dc\u5355\u680f\u9ad8\u5ea6", L"\u9ad8 \u5c3a\u5bf8 menubar", L"\u83dc\u5355\u680f", L"\u9ad8\u5ea6", AS_SETTINGS_PAGE_MENUBAR},
    {L"\u83dc\u5355\u680f\u56fe\u6807", L"\u6258\u76d8 \u6392\u5e8f \u72b6\u6001 \u680f", L"\u83dc\u5355\u680f", L"\u663e\u793a\u540e\u53f0\u5e94\u7528\u56fe\u6807\uff08\u7cfb\u7edf\u6258\u76d8\uff09", AS_SETTINGS_PAGE_MENUBAR},
    {L"\u5f3a\u8c03\u8272", L"\u989c\u8272 \u8272\u677f accent", L"\u901a\u7528", L"\u5f3a\u8c03\u8272", AS_SETTINGS_PAGE_GENERAL},
    {L"\u51cf\u5c11\u52a8\u753b", L"\u52a8\u753b \u6548\u679c", L"\u901a\u7528", L"\u51cf\u5c11\u52a8\u753b", AS_SETTINGS_PAGE_GENERAL},
    {L"Windows \u4efb\u52a1\u680f", L"\u4efb\u52a1\u680f \u4fee\u590d \u9690\u85cf \u6062\u590d taskbar", L"\u901a\u7528", L"\u9690\u85cf Windows \u4efb\u52a1\u680f", AS_SETTINGS_PAGE_GENERAL},
    {L"\u767b\u5f55\u65f6\u542f\u52a8", L"\u5f00\u673a \u81ea\u542f autostart", L"\u901a\u7528", L"\u767b\u5f55 Windows \u65f6\u542f\u52a8 AquaShell", AS_SETTINGS_PAGE_GENERAL},
    {L"\u4fbf\u7b7e\u5feb\u6377\u952e", L"\u65b0\u5efa\u5feb\u901f\u4fbf\u7b7e notes hotkey alt+n", L"\u901a\u7528", L"\u65b0\u5efa\u5feb\u901f\u4fbf\u7b7e", AS_SETTINGS_PAGE_GENERAL},
    {L"空格预览", L"快速查看 文件预览 quick look quicklook space", L"通用", L"空格预览", AS_SETTINGS_PAGE_GENERAL},
    {L"\u542f\u52a8\u53f0\u5feb\u6377\u952e", L"\u542f\u52a8\u53f0 \u5feb\u6377\u952e \u5e94\u7528 launchpad", L"\u542f\u52a8\u53f0", NULL, AS_SETTINGS_PAGE_LAUNCHPAD},
    {L"\u805a\u7126\u641c\u7d22\u5feb\u6377\u952e", L"\u805a\u7126 \u641c\u7d22 \u5feb\u6377\u952e \u6587\u4ef6 spotlight", L"\u805a\u7126\u641c\u7d22", NULL, AS_SETTINGS_PAGE_SEARCH},
    {L"\u7248\u672c\u4e0e\u65e5\u5fd7", L"\u5173\u4e8e \u65e5\u5fd7 \u914d\u7f6e license", L"\u5173\u4e8e AquaShell", NULL, AS_SETTINGS_PAGE_ABOUT}
};

static void search_changed(void *context)
{
    sp_invalidate((SpState *)context);
}

static void search_rects(void *context, RECT *caret, RECT *box)
{
    SpState *st = (SpState *)context;
    *box = st->search_rect;
    MapWindowPoints(st->hwnd, NULL, (POINT *)box, 2);
    *caret = *box;
    caret->left = caret->right - 12;
}

void sp_settings_search_init(SpState *st)
{
    st->settings_search_tsf = as_tsf_create(st->hwnd, st->settings_query, ARRAYSIZE(st->settings_query),
        search_changed, search_rects, st);
}

void sp_settings_search_focus(SpState *st, BOOL focus)
{
    if (focus == st->search_focused) return;
    st->search_focused = focus;
    if (focus && !st->selftest && !st->settings_search_tsf) sp_settings_search_init(st);
    st->search_select_all = FALSE;
    if (st->hwnd) {
        as_tsf_on_focus(st->settings_search_tsf, focus && GetFocus() == st->hwnd);
        sp_invalidate(st);
    }
}

static void replace_query(SpState *st, int start, int end, wchar_t ch)
{
    int len = (int)wcslen(st->settings_query);
    if (start < 0 || end < start || end > len) return;
    int n = ch ? 1 : 0;
    if ((size_t)(len - (end - start) + n) >= ARRAYSIZE(st->settings_query)) return;
    wmemmove(st->settings_query + start + n, st->settings_query + end, (size_t)(len - end + 1));
    if (ch) st->settings_query[start] = ch;
    as_tsf_notify_app_edit(st->settings_search_tsf, start, end, start + n, start + n, start + n);
    st->search_select_all = FALSE;
    sp_invalidate(st);
}

static BOOL matches(const SearchSetting *item, const wchar_t *query)
{
    return query[0] && (StrStrIW(item->name, query) || StrStrIW(item->words, query));
}

static void jump_to(SpState *st, const SearchSetting *item)
{
    sp_set_page(st, item->page);
    replace_query(st, 0, (int)wcslen(st->settings_query), 0);
    sp_settings_search_focus(st, FALSE);
    st->search_mark = item->mark;
    st->search_jump = item->mark != NULL;
    st->search_flash_until = GetTickCount64() + 1000;
    if (!st->selftest && st->hwnd) SetTimer(st->hwnd, k_sp_timer_search_flash, 45, NULL);
    sp_invalidate(st);
}

BOOL sp_settings_search_key(SpState *st, UINT vk, BOOL ctrl)
{
    if (ctrl && vk == 'F') {
        sp_settings_search_focus(st, TRUE);
        return TRUE;
    }
    if (!st->search_focused) return FALSE;
    if (as_tsf_is_composing(st->settings_search_tsf)) return FALSE;
    int len = (int)wcslen(st->settings_query);
    switch (vk) {
    case VK_ESCAPE:
        replace_query(st, 0, len, 0);
        sp_settings_search_focus(st, FALSE);
        return TRUE;
    case VK_RETURN:
        for (size_t i = 0; i < ARRAYSIZE(settings); i++) {
            if (matches(&settings[i], st->settings_query)) { jump_to(st, &settings[i]); break; }
        }
        return TRUE;
    case VK_TAB:
        sp_settings_search_focus(st, FALSE);
        return FALSE;
    case 'A':
        if (ctrl) {
            st->search_select_all = TRUE;
            as_tsf_notify_selection(st->settings_search_tsf, 0, len);
            sp_invalidate(st);
            return TRUE;
        }
        break;
    }
    return FALSE;
}

BOOL sp_settings_search_char(SpState *st, wchar_t ch)
{
    if (!st->search_focused) return FALSE;
    int len = (int)wcslen(st->settings_query);
    int start = len, end = len;
    if (as_tsf_is_active(st->settings_search_tsf)) as_tsf_get_selection(st->settings_search_tsf, &start, &end);
    if (st->search_select_all) { start = 0; end = len; }
    if (ch == L'\b') {
        if (start == end && start > 0) start--;
        if (start != end) replace_query(st, start, end, 0);
    } else if (ch >= 32 && ch != 127) {
        replace_query(st, start, end, ch);
    }
    return TRUE;
}

BOOL sp_settings_search_sidebar(SpState *st)
{
    float x = S(st, 10), y = S(st, k_sp_header_h), w = S(st, k_sp_sidebar_w - 20), h = S(st, 32);
    st->search_rect = (RECT){(LONG)x, (LONG)y, (LONG)(x + w), (LONG)(y + h)};
    BOOL hover = FALSE;
    if (ui_item(st, x, y, w, h, &hover)) {
        sp_settings_search_focus(st, TRUE);
    } else if (st->mode == UI_CLICK && st->search_focused &&
        !pt_in(st->click_pt, x, y, w, h)) {
        sp_settings_search_focus(st, FALSE);
    }
    ui_focus_shape(st, x, y, w, h, S(st, 8));
    if (painting(st)) {
        AsColor edge = st->search_focused ? st->pal.accent : st->pal.border;
        as_canvas_round_rect(st->canvas, x, y, w, h, S(st, 8), st->pal.btn, edge, S(st, 1));
        draw_glyph(st, x + S(st, 5), y, S(st, 24), h, 0xE721, 11, st->pal.sub);
        BOOL has_query = st->settings_query[0] != 0;
        AsTextStyle ts = sp_style(st, 13, 400, has_query ? st->pal.text : st->pal.sub, AS_TEXT_ALIGN_LEFT);
        const wchar_t *text = has_query ? st->settings_query : L"\u641c\u7d22\u8bbe\u7f6e";
        float tx = x + S(st, 31);
        float text_area = w - S(st, 42);
        if (st->search_focused && st->search_select_all && has_query)
            as_canvas_round_rect(st->canvas, tx, y + S(st, 6), fminf(text_area, text_width(st, text, ts)),
                h - S(st, 12), S(st, 2), st->pal.accent_soft, SP_NONE, 0);
        draw_text(st, tx, y, text_area, h, text, ts);
        if (st->search_focused && !st->search_select_all) {
            float caret = tx + (has_query ? fminf(text_area - 1, text_width(st, text, ts)) : 0);
            as_canvas_line(st->canvas, caret, y + S(st, 8), caret, y + h - S(st, 8), st->pal.accent, S(st, 1));
        }
    }
    if (!st->settings_query[0]) return FALSE;
    y += h + S(st, 10);
    int n = 0;
    for (size_t i = 0; i < ARRAYSIZE(settings) && y + S(st, 36) <= st->client_h; i++) {
        const SearchSetting *item = &settings[i];
        if (!matches(item, st->settings_query)) continue;
        BOOL row_hover = FALSE;
        if (ui_item(st, x, y, w, S(st, 38), &row_hover)) {
            jump_to(st, item);
            return FALSE;
        }
        ui_focus_shape(st, x, y, w, S(st, 38), S(st, 8));
        if (painting(st)) {
            if (row_hover) as_canvas_round_rect(st->canvas, x, y, w, S(st, 38), S(st, 8), st->pal.hover, SP_NONE, 0);
            draw_text(st, x + S(st, 10), y + S(st, 1), w - S(st, 20), S(st, 20), item->name,
                sp_style(st, 13, 600, st->pal.text, AS_TEXT_ALIGN_LEFT));
            draw_text(st, x + S(st, 10), y + S(st, 19), w - S(st, 20), S(st, 16), item->section,
                sp_style(st, 11, 400, st->pal.sub, AS_TEXT_ALIGN_LEFT));
        }
        y += S(st, 40);
        n++;
    }
    if (!n) draw_text(st, x + S(st, 10), y, w - S(st, 20), S(st, 28), L"\u6ca1\u6709\u627e\u5230\u5339\u914d\u7684\u8bbe\u7f6e",
        sp_style(st, 12, 400, st->pal.sub, AS_TEXT_ALIGN_LEFT));
    return TRUE;
}

static const SpMark *result_mark(const SpState *st)
{
    if (!st->search_mark) return NULL;
    const SpMark *mark = sp_find_mark(st, st->search_mark);
    if (!mark && st->page == AS_SETTINGS_PAGE_APPEARANCE) mark = sp_find_mark(st, L"\u7eaf\u8272");
    return mark;
}

void sp_settings_search_apply_jump(SpState *st)
{
    if (!st->search_jump) return;
    const SpMark *m = result_mark(st);
    if (m) st->scroll += m->y - st->view_top - S(st, 40);
    st->search_jump = FALSE;
}

void sp_settings_search_paint_flash(SpState *st)
{
    if (!st->search_mark) return;
    ULONGLONG now = GetTickCount64();
    if (now >= st->search_flash_until) { st->search_mark = NULL; return; }
    const SpMark *m = result_mark(st);
    if (!m) return;
    float pad = S(st, 4), strength = (float)(st->search_flash_until - now) / 1000;
    as_canvas_round_rect(st->canvas, st->x0 + pad, m->y - pad, st->w - pad * 2, m->h + pad * 2,
        S(st, 8), sp_alpha(st->pal.accent_soft, strength), sp_alpha(st->pal.accent, strength), S(st, 1.5f));
}
