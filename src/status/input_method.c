#include "input_method.h"
#include <imm.h>
#include <wchar.h>

#ifndef IMC_GETCONVERSIONMODE
#define IMC_GETCONVERSIONMODE 0x0001
#endif
#ifndef IMC_SETCONVERSIONMODE
#define IMC_SETCONVERSIONMODE 0x0002
#endif
#ifndef IMC_GETOPENSTATUS
#define IMC_GETOPENSTATUS 0x0005
#endif
#ifndef IMC_SETOPENSTATUS
#define IMC_SETOPENSTATUS 0x0006
#endif

static void copy_text(wchar_t *out, size_t cap, const wchar_t *text)
{
    if (!out || cap == 0) return;
    wcsncpy_s(out, cap, text ? text : L"", _TRUNCATE);
}

BOOL as_input_lang_has_modes(LANGID lang)
{
    WORD primary = PRIMARYLANGID(lang);
    return primary == LANG_CHINESE || primary == LANG_JAPANESE || primary == LANG_KOREAN;
}

void as_input_label(LANGID lang, BOOL has_ime, BOOL native, wchar_t *out, size_t cap)
{
    if (!has_ime) native = TRUE;
    switch (PRIMARYLANGID(lang)) {
    case LANG_CHINESE:
        copy_text(out, cap, native ? L"\u4e2d" : L"\u82f1");
        return;
    case LANG_JAPANESE:
        copy_text(out, cap, native ? L"\u3042" : L"A");
        return;
    case LANG_KOREAN:
        copy_text(out, cap, native ? L"\ud55c" : L"A");
        return;
    default:
        break;
    }
    wchar_t iso[9] = { 0 };
    if (GetLocaleInfoW(MAKELCID(lang, SORT_DEFAULT), LOCALE_SISO639LANGNAME, iso, ARRAYSIZE(iso)) <= 0 || !iso[0]) {
        copy_text(out, cap, L"EN");
        return;
    }
    iso[2] = 0;
    for (int i = 0; iso[i]; i++) iso[i] = (wchar_t)towupper(iso[i]);
    copy_text(out, cap, iso);
}

void as_input_language_name(LANGID lang, wchar_t *out, size_t cap)
{
    wchar_t name[96] = { 0 };
    if (GetLocaleInfoW(MAKELCID(lang, SORT_DEFAULT), LOCALE_SLOCALIZEDDISPLAYNAME, name, ARRAYSIZE(name)) <= 0) {
        swprintf(name, ARRAYSIZE(name), L"0x%04X", (unsigned)lang);
    }
    copy_text(out, cap, name);
}

static HWND top_level(HWND hwnd)
{
    HWND root = hwnd ? GetAncestor(hwnd, GA_ROOT) : NULL;
    return root ? root : hwnd;
}

BOOL as_input_query(HWND target, AsInputState *out)
{
    if (!out) return FALSE;
    HWND hwnd = top_level(target ? target : GetForegroundWindow());
    DWORD pid = 0;
    DWORD tid = hwnd ? GetWindowThreadProcessId(hwnd, &pid) : 0;
    if (!hwnd || !tid || pid == GetCurrentProcessId()) return FALSE;

    ZeroMemory(out, sizeof(*out));
    out->hkl = GetKeyboardLayout(tid);
    out->lang = LOWORD((ULONG_PTR)out->hkl);
    out->native = TRUE;
    if (as_input_lang_has_modes(out->lang)) {
        HWND ime = ImmGetDefaultIMEWnd(hwnd);
        DWORD_PTR open = 0, mode = 0;
        if (ime &&
            SendMessageTimeoutW(ime, WM_IME_CONTROL, IMC_GETOPENSTATUS, 0, SMTO_ABORTIFHUNG, 80, &open) &&
            SendMessageTimeoutW(ime, WM_IME_CONTROL, IMC_GETCONVERSIONMODE, 0, SMTO_ABORTIFHUNG, 80, &mode)) {
            out->has_ime = TRUE;
            out->native = open != 0 && (mode & IME_CMODE_NATIVE) != 0;
        }
    }
    as_input_label(out->lang, out->has_ime, out->native, out->label, ARRAYSIZE(out->label));
    return TRUE;
}

int as_input_list_layouts(AsInputLayout *out, int cap)
{
    HKL list[AS_INPUT_MAX_LAYOUTS];
    int n = GetKeyboardLayoutList(AS_INPUT_MAX_LAYOUTS, list);
    int count = 0;
    for (int i = 0; i < n && count < cap; i++) {
        out[count].hkl = list[i];
        as_input_language_name(LOWORD((ULONG_PTR)list[i]), out[count].name, ARRAYSIZE(out[count].name));
        count++;
    }
    return count;
}

void as_input_activate(HWND target, HKL hkl)
{
    HWND hwnd = top_level(target);
    if (!hwnd || !hkl) return;
    SetForegroundWindow(hwnd);
    PostMessageW(hwnd, WM_INPUTLANGCHANGEREQUEST, 0, (LPARAM)hkl);
}

void as_input_set_native(HWND target, BOOL native)
{
    HWND hwnd = top_level(target);
    if (!hwnd) return;
    SetForegroundWindow(hwnd);
    HWND ime = ImmGetDefaultIMEWnd(hwnd);
    if (!ime) return;
    DWORD_PTR mode = 0, ignored = 0;
    SendMessageTimeoutW(ime, WM_IME_CONTROL, IMC_GETCONVERSIONMODE, 0, SMTO_ABORTIFHUNG, 80, &mode);
    if (native) {
        SendMessageTimeoutW(ime, WM_IME_CONTROL, IMC_SETOPENSTATUS, TRUE, SMTO_ABORTIFHUNG, 80, &ignored);
        mode |= IME_CMODE_NATIVE;
    } else {
        mode &= ~(DWORD_PTR)IME_CMODE_NATIVE;
    }
    SendMessageTimeoutW(ime, WM_IME_CONTROL, IMC_SETCONVERSIONMODE, (WPARAM)mode, SMTO_ABORTIFHUNG, 80, &ignored);
}
