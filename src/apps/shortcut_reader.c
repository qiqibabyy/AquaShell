#include "shortcut_reader.h"
#include <objbase.h>
#include <shobjidl.h>
#include <shlguid.h>
#include <propsys.h>
#include <winver.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

/* PKEY_AppUserModel_ID = {9F4C2855-9F79-4B39-A8D0-E1D42DE1D5F3}, 5 */
static const PROPERTYKEY k_pkey_aumid = {
    { 0x9F4C2855u, 0x9F79u, 0x4B39u, { 0xA8u, 0xD0u, 0xE1u, 0xD4u, 0x2Du, 0xE1u, 0xD5u, 0xF3u } },
    5u
};

static void trim_wide_inplace(wchar_t *s)
{
    if (!s || !s[0]) return;
    wchar_t *start = s;
    while (*start == L' ' || *start == L'\t' || *start == L'\r' || *start == L'\n') start++;
    size_t len = wcslen(start);
    while (len > 0 && (start[len - 1] == L' ' || start[len - 1] == L'\t' ||
                       start[len - 1] == L'\r' || start[len - 1] == L'\n')) {
        len--;
    }
    if (start != s) memmove(s, start, len * sizeof(wchar_t));
    s[len] = 0;
}

BOOL as_shortcut_read_lnk(const wchar_t *lnk_path, AsShortcutInfo *out_info)
{
    if (!lnk_path || !lnk_path[0] || !out_info) return FALSE;
    memset(out_info, 0, sizeof(*out_info));

    IShellLinkW *sl = NULL;
    HRESULT hr = CoCreateInstance(&CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER,
        &IID_IShellLinkW, (void **)&sl);
    if (FAILED(hr) || !sl) return FALSE;

    IPersistFile *pf = NULL;
    hr = sl->lpVtbl->QueryInterface(sl, &IID_IPersistFile, (void **)&pf);
    if (FAILED(hr) || !pf) {
        sl->lpVtbl->Release(sl);
        return FALSE;
    }

    hr = pf->lpVtbl->Load(pf, lnk_path, STGM_READ);
    pf->lpVtbl->Release(pf);
    if (FAILED(hr)) {
        sl->lpVtbl->Release(sl);
        return FALSE;
    }

    lstrcpynW(out_info->lnk_path, lnk_path, ARRAYSIZE(out_info->lnk_path));

    wchar_t raw_target[AS_PATH_CAP] = {0};
    if (SUCCEEDED(sl->lpVtbl->GetPath(sl, raw_target, ARRAYSIZE(raw_target), NULL, SLGP_RAWPATH)) && raw_target[0]) {
        DWORD exp = ExpandEnvironmentStringsW(raw_target, out_info->target, ARRAYSIZE(out_info->target));
        if (!exp || exp >= ARRAYSIZE(out_info->target)) {
            lstrcpynW(out_info->target, raw_target, ARRAYSIZE(out_info->target));
        }
    } else if (SUCCEEDED(sl->lpVtbl->GetPath(sl, raw_target, ARRAYSIZE(raw_target), NULL, 0)) && raw_target[0]) {
        lstrcpynW(out_info->target, raw_target, ARRAYSIZE(out_info->target));
    }

    sl->lpVtbl->GetArguments(sl, out_info->args, ARRAYSIZE(out_info->args));
    sl->lpVtbl->GetWorkingDirectory(sl, out_info->working_dir, ARRAYSIZE(out_info->working_dir));

    IPropertyStore *ps = NULL;
    if (SUCCEEDED(sl->lpVtbl->QueryInterface(sl, &IID_IPropertyStore, (void **)&ps)) && ps) {
        PROPVARIANT pv;
        PropVariantInit(&pv);
        if (SUCCEEDED(ps->lpVtbl->GetValue(ps, &k_pkey_aumid, &pv))) {
            if (pv.vt == VT_LPWSTR && pv.pwszVal && pv.pwszVal[0]) {
                lstrcpynW(out_info->aumid, pv.pwszVal, ARRAYSIZE(out_info->aumid));
                trim_wide_inplace(out_info->aumid);
            }
            PropVariantClear(&pv);
        }
        ps->lpVtbl->Release(ps);
    }

    sl->lpVtbl->Release(sl);
    return TRUE;
}

static void fallback_stem(const wchar_t *exe_path, wchar_t *out_name, size_t cap)
{
    if (!out_name || cap == 0) return;
    out_name[0] = 0;
    if (!exe_path || !exe_path[0]) return;

    const wchar_t *base = wcsrchr(exe_path, L'\\');
    const wchar_t *slash = wcsrchr(exe_path, L'/');
    if (slash && (!base || slash > base)) base = slash;
    base = base ? base + 1 : exe_path;

    lstrcpynW(out_name, base, (int)cap);
    wchar_t *dot = wcsrchr(out_name, L'.');
    if (dot && dot > out_name) *dot = 0;
}

void as_shortcut_friendly_exe_name(const wchar_t *exe_path, wchar_t *out_name, size_t cap)
{
    if (!out_name || cap == 0) return;
    out_name[0] = 0;
    if (!exe_path || !exe_path[0]) return;

    DWORD handle_unused = 0;
    DWORD ver_size = GetFileVersionInfoSizeW(exe_path, &handle_unused);
    if (ver_size > 0 && ver_size < 512 * 1024) {
        void *ver_buf = malloc(ver_size);
        if (ver_buf) {
            if (GetFileVersionInfoW(exe_path, 0, ver_size, ver_buf)) {
                struct LangCodePage {
                    WORD lang;
                    WORD codepage;
                } *trans = NULL;
                UINT trans_bytes = 0;

                wchar_t query[96];
                wchar_t *desc = NULL;
                UINT desc_ch = 0;

                if (VerQueryValueW(ver_buf, L"\\VarFileInfo\\Translation", (void **)&trans, &trans_bytes) &&
                    trans && trans_bytes >= sizeof(*trans)) {
                    UINT count = trans_bytes / sizeof(*trans);
                    for (UINT i = 0; i < count; i++) {
                        swprintf(query, ARRAYSIZE(query), L"\\StringFileInfo\\%04x%04x\\FileDescription",
                            (unsigned)trans[i].lang, (unsigned)trans[i].codepage);
                        if (VerQueryValueW(ver_buf, query, (void **)&desc, &desc_ch) && desc && desc_ch > 1 && desc[0]) {
                            lstrcpynW(out_name, desc, (int)cap);
                            trim_wide_inplace(out_name);
                            if (out_name[0]) {
                                free(ver_buf);
                                return;
                            }
                        }
                    }
                }

                static const wchar_t *k_fallbacks[] = {
                    L"\\StringFileInfo\\080404b0\\FileDescription",
                    L"\\StringFileInfo\\040904b0\\FileDescription",
                    L"\\StringFileInfo\\040904e4\\FileDescription",
                };
                for (unsigned i = 0; i < ARRAYSIZE(k_fallbacks); i++) {
                    if (VerQueryValueW(ver_buf, k_fallbacks[i], (void **)&desc, &desc_ch) && desc && desc_ch > 1 && desc[0]) {
                        lstrcpynW(out_name, desc, (int)cap);
                        trim_wide_inplace(out_name);
                        if (out_name[0]) {
                            free(ver_buf);
                            return;
                        }
                    }
                }
            }
            free(ver_buf);
        }
    }

    fallback_stem(exe_path, out_name, cap);
}
