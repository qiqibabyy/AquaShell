#include "sp_internal.h"
#include <wchar.h>

typedef struct {
    const wchar_t *title;
    const wchar_t *labels[2];
    wchar_t *values[2];
    size_t caps[2];
} SpFields;

static HWND child(HWND dlg, const wchar_t *cls, const wchar_t *caption, DWORD style, int id,
    int x, int y, int w, int h)
{
    RECT r = {x, y, x + w, y + h};
    MapDialogRect(dlg, &r);
    HWND hwnd = CreateWindowExW(_wcsicmp(cls, L"EDIT") == 0 ? WS_EX_CLIENTEDGE : 0,
        cls, caption, WS_VISIBLE | WS_CHILD | style, r.left, r.top, r.right - r.left, r.bottom - r.top,
        dlg, (HMENU)(INT_PTR)id, NULL, NULL);
    if (hwnd) SendMessageW(hwnd, WM_SETFONT, (WPARAM)GetStockObject(DEFAULT_GUI_FONT), TRUE);
    return hwnd;
}

static INT_PTR CALLBACK field_proc(HWND dlg, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_INITDIALOG) {
        SpFields *fields = (SpFields *)lp;
        SetWindowLongPtrW(dlg, DWLP_USER, (LONG_PTR)fields);
        SetWindowTextW(dlg, fields->title);
        int y = 10;
        for (int i = 0; i < 2 && fields->labels[i]; i++, y += 32) {
            child(dlg, L"STATIC", fields->labels[i], 0, -1, 10, y, 214, 12);
            HWND edit = child(dlg, L"EDIT", fields->values[i], WS_TABSTOP | ES_AUTOHSCROLL, 100 + i, 10, y + 12, 214, 14);
            SendMessageW(edit, EM_SETLIMITTEXT, fields->caps[i] - 1, 0);
            SendMessageW(edit, EM_SETSEL, 0, -1);
        }
        child(dlg, L"BUTTON", L"\u53d6\u6d88", WS_TABSTOP | BS_PUSHBUTTON, IDCANCEL, 120, y + 3, 48, 16);
        child(dlg, L"BUTTON", L"\u786e\u5b9a", WS_TABSTOP | BS_DEFPUSHBUTTON, IDOK, 176, y + 3, 48, 16);
        return TRUE;
    }
    if (msg == WM_COMMAND && LOWORD(wp) == IDOK) {
        SpFields *fields = (SpFields *)GetWindowLongPtrW(dlg, DWLP_USER);
        for (int i = 0; i < 2 && fields->labels[i]; i++) {
            GetDlgItemTextW(dlg, 100 + i, fields->values[i], (int)fields->caps[i]);
            wchar_t *s = fields->values[i];
            size_t left = wcsspn(s, L" \t");
            wchar_t *end = s + wcslen(s);
            while (end > s + left && (end[-1] == L' ' || end[-1] == L'\t')) --end;
            size_t n = (size_t)(end - s) - left;
            wmemmove(s, s + left, n);
            s[n] = 0;
        }
        EndDialog(dlg, IDOK);
        return TRUE;
    }
    if ((msg == WM_COMMAND && LOWORD(wp) == IDCANCEL) || msg == WM_CLOSE) {
        EndDialog(dlg, IDCANCEL);
        return TRUE;
    }
    return FALSE;
}

BOOL sp_prompt_fields(SpState *st, const wchar_t *title,
    const wchar_t *first_label, wchar_t *first, size_t first_cap,
    const wchar_t *second_label, wchar_t *second, size_t second_cap)
{
    if (st->selftest) return FALSE;
    struct { DLGTEMPLATE dlg; WORD menu, cls, text; } tpl = {0};
    tpl.dlg.style = WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME | DS_CENTER;
    tpl.dlg.cx = 234;
    tpl.dlg.cy = second_label ? 100 : 68;
    SpFields fields = {title, {first_label, second_label}, {first, second}, {first_cap, second_cap}};
    return DialogBoxIndirectParamW(st->instance, &tpl.dlg, st->hwnd, field_proc, (LPARAM)&fields) == IDOK;
}
