#include <windows.h>
#include <commctrl.h>
#include <dwmapi.h>
#include <objbase.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <tlhelp32.h>
#include <wchar.h>

#ifndef AS_VERSION_WIDE
#define AS_VERSION_WIDE L"0.1.0"
#endif

#define SETUP_PAYLOAD_RES_ID 101

enum {
    ID_EDIT_DIR = 1001,
    ID_BTN_BROWSE = 1002,
    ID_CHK_DESKTOP = 1003,
    ID_CHK_AUTOSTART = 1004,
    ID_CHK_LAUNCH = 1005,
    ID_BTN_INSTALL = 1006,
    ID_PROGRESS = 1007,
    ID_STATUS = 1008,

    WM_SETUP_PROGRESS = WM_APP + 10,
    WM_SETUP_DONE = WM_APP + 11,
};

/* ---------- 轻量 RFC 1951 DEFLATE 解压 + ZIP 内存解包 ---------- */

typedef struct {
    short count[16];
    short symbol[288];
} HuffTable;

typedef struct {
    const BYTE *in;
    size_t in_size;
    size_t in_pos;
    uint32_t bitbuf;
    int bitcnt;
    BYTE *out;
    size_t out_size;
    size_t out_pos;
    BOOL err;
} ZipInflate;

static int inf_bits(ZipInflate *z, int need)
{
    uint32_t v = z->bitbuf;
    while (z->bitcnt < need) {
        if (z->in_pos >= z->in_size) { z->err = TRUE; return 0; }
        v |= (uint32_t)z->in[z->in_pos++] << z->bitcnt;
        z->bitcnt += 8;
    }
    z->bitbuf = v >> need;
    z->bitcnt -= need;
    return (int)(v & ((1u << need) - 1u));
}

static int inf_decode(ZipInflate *z, const HuffTable *h)
{
    int code = 0, first = 0, idx = 0;
    for (int len = 1; len < 16; ++len) {
        code |= inf_bits(z, 1);
        if (z->err) return -1;
        int cnt = h->count[len];
        if (code - cnt < first) return h->symbol[idx + (code - first)];
        idx += cnt;
        first = (first + cnt) << 1;
        code <<= 1;
    }
    return -1;
}

static int huff_build(HuffTable *h, const short *lengths, int n)
{
    memset(h->count, 0, sizeof(h->count));
    for (int i = 0; i < n; ++i) h->count[lengths[i]]++;
    if (h->count[0] == n) return 0;
    int left = 1;
    for (int len = 1; len < 16; ++len) {
        left <<= 1;
        left -= h->count[len];
        if (left < 0) return left;
    }
    short offs[16] = { 0 };
    for (int len = 1; len < 15; ++len) offs[len + 1] = (short)(offs[len] + h->count[len]);
    for (int i = 0; i < n; ++i) {
        if (lengths[i]) h->symbol[offs[lengths[i]]++] = (short)i;
    }
    return left;
}

static BOOL inf_codes(ZipInflate *z, const HuffTable *lencode, const HuffTable *distcode)
{
    static const short lbase[29] = { 3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258 };
    static const short lext[29] = { 0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0 };
    static const short dbase[30] = { 1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577 };
    static const short dext[30] = { 0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13 };
    for (;;) {
        int sym = inf_decode(z, lencode);
        if (sym < 0 || z->err) return FALSE;
        if (sym < 256) {
            if (z->out_pos >= z->out_size) return FALSE;
            z->out[z->out_pos++] = (BYTE)sym;
        } else if (sym == 256) {
            return TRUE;
        } else {
            sym -= 257;
            if (sym >= 29) return FALSE;
            size_t len = (size_t)(lbase[sym] + inf_bits(z, lext[sym]));
            sym = inf_decode(z, distcode);
            if (sym < 0 || sym >= 30 || z->err) return FALSE;
            size_t dist = (size_t)(dbase[sym] + inf_bits(z, dext[sym]));
            if (z->err || dist > z->out_pos || len > z->out_size - z->out_pos) return FALSE;
            BYTE *to = z->out + z->out_pos;
            const BYTE *from = to - dist;
            for (size_t i = 0; i < len; ++i) to[i] = from[i];
            z->out_pos += len;
        }
    }
}

static BOOL inf_stored(ZipInflate *z)
{
    z->bitbuf = 0;
    z->bitcnt = 0;
    if (z->in_size - z->in_pos < 4) return FALSE;
    size_t len = z->in[z->in_pos] | ((size_t)z->in[z->in_pos + 1] << 8);
    size_t nlen = z->in[z->in_pos + 2] | ((size_t)z->in[z->in_pos + 3] << 8);
    z->in_pos += 4;
    if (len != (~nlen & 0xffffu) || z->in_size - z->in_pos < len || z->out_size - z->out_pos < len) return FALSE;
    memcpy(z->out + z->out_pos, z->in + z->in_pos, len);
    z->in_pos += len;
    z->out_pos += len;
    return TRUE;
}

static BOOL inf_fixed(ZipInflate *z)
{
    short lens[288];
    HuffTable lc, dc;
    for (int i = 0; i < 288; ++i) lens[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8;
    huff_build(&lc, lens, 288);
    for (int i = 0; i < 30; ++i) lens[i] = 5;
    huff_build(&dc, lens, 30);
    return inf_codes(z, &lc, &dc);
}

static BOOL inf_dynamic(ZipInflate *z)
{
    static const short order[19] = { 16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15 };
    int nlen = inf_bits(z, 5) + 257;
    int ndist = inf_bits(z, 5) + 1;
    int ncode = inf_bits(z, 4) + 4;
    if (z->err || nlen > 286 || ndist > 30) return FALSE;
    short lens[316] = { 0 };
    for (int i = 0; i < ncode; ++i) lens[order[i]] = (short)inf_bits(z, 3);
    if (z->err) return FALSE;
    HuffTable lc, dc;
    if (huff_build(&lc, lens, 19) != 0) return FALSE;
    int total = nlen + ndist;
    for (int i = 0; i < total;) {
        int sym = inf_decode(z, &lc);
        if (sym < 0 || z->err) return FALSE;
        if (sym < 16) {
            lens[i++] = (short)sym;
        } else {
            short val = 0;
            int rep = 0;
            if (sym == 16) {
                if (!i) return FALSE;
                val = lens[i - 1];
                rep = 3 + inf_bits(z, 2);
            } else if (sym == 17) {
                rep = 3 + inf_bits(z, 3);
            } else {
                rep = 11 + inf_bits(z, 7);
            }
            if (z->err || i + rep > total) return FALSE;
            while (rep-- > 0) lens[i++] = val;
        }
    }
    if (!lens[256]) return FALSE;
    int left = huff_build(&lc, lens, nlen);
    if (left < 0 || (left > 0 && nlen - lc.count[0] != 1)) return FALSE;
    left = huff_build(&dc, lens + nlen, ndist);
    if (left < 0 || (left > 0 && ndist - dc.count[0] != 1)) return FALSE;
    return inf_codes(z, &lc, &dc);
}

static BOOL deflate_decompress(const BYTE *in, size_t in_size, BYTE *out, size_t out_size)
{
    ZipInflate z = { .in = in, .in_size = in_size, .out = out, .out_size = out_size };
    for (;;) {
        int last = inf_bits(&z, 1);
        int type = inf_bits(&z, 2);
        if (z.err) return FALSE;
        BOOL ok = (type == 0) ? inf_stored(&z) : (type == 1) ? inf_fixed(&z) : (type == 2) ? inf_dynamic(&z) : FALSE;
        if (!ok || z.err) return FALSE;
        if (last) return z.out_pos == z.out_size;
    }
}

static uint16_t rd16(const BYTE *p) { return (uint16_t)(p[0] | ((uint16_t)p[1] << 8)); }
static uint32_t rd32(const BYTE *p) { return (uint32_t)rd16(p) | ((uint32_t)rd16(p + 2) << 16); }

static void ensure_parent_dirs(const wchar_t *path)
{
    wchar_t tmp[MAX_PATH];
    lstrcpynW(tmp, path, ARRAYSIZE(tmp));
    for (wchar_t *p = tmp + 3; *p; ++p) {
        if (*p == L'\\' || *p == L'/') {
            wchar_t saved = *p;
            *p = L'\0';
            CreateDirectoryW(tmp, NULL);
            *p = saved;
        }
    }
}

static BOOL write_file_with_retry(const wchar_t *path, const BYTE *data, DWORD size)
{
    ensure_parent_dirs(path);
    for (int attempt = 0; attempt < 15; ++attempt) {
        HANDLE f = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (f != INVALID_HANDLE_VALUE) {
            DWORD written = 0;
            BOOL ok = (size == 0) || (WriteFile(f, data, size, &written, NULL) && written == size);
            CloseHandle(f);
            if (ok) return TRUE;
        }
        Sleep(150);
    }
    return FALSE;
}

extern const BYTE *as_setup_payload_data(size_t *out_size);

static BOOL extract_embedded_zip(const wchar_t *dest_dir, HWND notify_hwnd)
{
    size_t zip_size_sz = 0;
    const BYTE *zip = as_setup_payload_data(&zip_size_sz);
    if (!zip || zip_size_sz < 22 || zip_size_sz > 0x7FFFFFFFu) return FALSE;
    DWORD zip_size = (DWORD)zip_size_sz;

    /* 定位 EOCD */
    const BYTE *eocd = NULL;
    DWORD search_min = (zip_size > 65557) ? (zip_size - 65557) : 0;
    for (DWORD i = zip_size - 22 + 1; i-- > search_min;) {
        if (rd32(zip + i) == 0x06054b50u) {
            eocd = zip + i;
            break;
        }
    }
    if (!eocd) return FALSE;
    uint16_t count = rd16(eocd + 10);
    uint32_t cd_size = rd32(eocd + 12);
    uint32_t cd_off = rd32(eocd + 16);
    if ((uint64_t)cd_off + cd_size > zip_size) return FALSE;

    CreateDirectoryW(dest_dir, NULL);
    uint32_t cur = cd_off;
    uint32_t end = cd_off + cd_size;
    for (uint16_t idx = 0; idx < count; ++idx) {
        if (cur + 46 > end || rd32(zip + cur) != 0x02014b50u) return FALSE;
        uint16_t flags = rd16(zip + cur + 8);
        uint16_t method = rd16(zip + cur + 10);
        uint32_t comp = rd32(zip + cur + 20);
        uint32_t uncomp = rd32(zip + cur + 24);
        uint16_t nlen = rd16(zip + cur + 28);
        uint16_t elen = rd16(zip + cur + 30);
        uint16_t clen = rd16(zip + cur + 32);
        uint32_t loff = rd32(zip + cur + 42);
        if (cur + 46 + nlen + elen + clen > end) return FALSE;

        const char *raw_name = (const char *)(zip + cur + 46);
        wchar_t rel[MAX_PATH] = { 0 };
        UINT cp = (flags & (1u << 11)) ? CP_UTF8 : CP_ACP;
        int wn = MultiByteToWideChar(cp, 0, raw_name, nlen, rel, ARRAYSIZE(rel) - 1);
        cur += 46 + nlen + elen + clen;
        if (wn <= 0) continue;
        rel[wn] = L'\0';
        for (int k = 0; k < wn; ++k) {
            if (rel[k] == L'/') rel[k] = L'\\';
        }
        /* 安全拦截路径穿越 */
        if (rel[0] == L'\\' || wcsstr(rel, L"..") != NULL || wcschr(rel, L':') != NULL) return FALSE;

        wchar_t full[MAX_PATH];
        swprintf(full, ARRAYSIZE(full), L"%ls\\%ls", dest_dir, rel);
        if (rel[wn - 1] == L'\\') {
            CreateDirectoryW(full, NULL);
            continue;
        }
        if ((uint64_t)loff + 30 > zip_size || rd32(zip + loff) != 0x04034b50u) return FALSE;
        uint32_t data_off = loff + 30 + rd16(zip + loff + 26) + rd16(zip + loff + 28);
        if ((uint64_t)data_off + comp > zip_size) return FALSE;

        BOOL ok = FALSE;
        if (method == 0) {
            ok = write_file_with_retry(full, zip + data_off, uncomp);
        } else if (method == 8) {
            BYTE *out = malloc(uncomp ? uncomp : 1);
            if (out) {
                if (deflate_decompress(zip + data_off, comp, out, uncomp)) {
                    ok = write_file_with_retry(full, out, uncomp);
                }
                free(out);
            }
        }
        if (!ok) return FALSE;
        if (notify_hwnd) {
            int pct = 15 + (int)(((idx + 1) * 70) / (count ? count : 1));
            PostMessageW(notify_hwnd, WM_SETUP_PROGRESS, (WPARAM)pct, 0);
        }
    }
    return TRUE;
}

/* ---------- 进程退出、快捷方式、自启与系统卸载注册 ---------- */

static BOOL is_aquashell_running(void)
{
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return FALSE;
    PROCESSENTRY32W pe = { .dwSize = sizeof(pe) };
    BOOL found = FALSE;
    if (Process32FirstW(snap, &pe)) {
        do {
            if (_wcsicmp(pe.szExeFile, L"AquaShell.exe") == 0) {
                found = TRUE;
                break;
            }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return found;
}

static void stop_running_aquashell(const wchar_t *install_dir)
{
    if (!is_aquashell_running()) return;
    wchar_t exe[MAX_PATH];
    swprintf(exe, ARRAYSIZE(exe), L"%ls\\AquaShell.exe", install_dir);
    if (GetFileAttributesW(exe) != INVALID_FILE_ATTRIBUTES) {
        wchar_t cmd[MAX_PATH + 32];
        swprintf(cmd, ARRAYSIZE(cmd), L"\"%ls\" --quit", exe);
        STARTUPINFOW si = { .cb = sizeof(si) };
        PROCESS_INFORMATION pi = { 0 };
        if (CreateProcessW(exe, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, install_dir, &si, &pi)) {
            WaitForSingleObject(pi.hProcess, 3000);
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }
    }
    /* 也通知原生退出事件（兜底覆盖非同目录运行的旧实例） */
    HANDLE ev = OpenEventW(EVENT_MODIFY_STATE, FALSE, L"Local\\AquaShell.Native.Quit");
    if (ev) {
        SetEvent(ev);
        CloseHandle(ev);
    }
    for (int i = 0; i < 35; ++i) {
        if (!is_aquashell_running()) break;
        Sleep(150);
    }
}

static BOOL create_shortcut(const wchar_t *lnk_path, const wchar_t *target, const wchar_t *args,
    const wchar_t *work_dir, const wchar_t *desc, const wchar_t *icon)
{
    ensure_parent_dirs(lnk_path);
    IShellLinkW *link = NULL;
    if (FAILED(CoCreateInstance(&CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER, &IID_IShellLinkW, (void **)&link)) || !link)
        return FALSE;
    link->lpVtbl->SetPath(link, target);
    if (args && args[0]) link->lpVtbl->SetArguments(link, args);
    if (work_dir && work_dir[0]) link->lpVtbl->SetWorkingDirectory(link, work_dir);
    if (desc && desc[0]) link->lpVtbl->SetDescription(link, desc);
    if (icon && icon[0]) link->lpVtbl->SetIconLocation(link, icon, 0);

    IPersistFile *pf = NULL;
    BOOL ok = FALSE;
    if (SUCCEEDED(link->lpVtbl->QueryInterface(link, &IID_IPersistFile, (void **)&pf)) && pf) {
        ok = SUCCEEDED(pf->lpVtbl->Save(pf, lnk_path, TRUE));
        pf->lpVtbl->Release(pf);
    }
    link->lpVtbl->Release(link);
    return ok;
}

static void reg_set_sz(HKEY key, const wchar_t *name, const wchar_t *val)
{
    RegSetValueExW(key, name, 0, REG_SZ, (const BYTE *)val, (DWORD)((wcslen(val) + 1) * sizeof(wchar_t)));
}

static void reg_set_dword(HKEY key, const wchar_t *name, DWORD val)
{
    RegSetValueExW(key, name, 0, REG_DWORD, (const BYTE *)&val, sizeof(val));
}

static BOOL read_existing_install_dir(wchar_t *out, size_t cap)
{
    HKEY key = NULL;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\AquaShell",
            0, KEY_READ, &key) != ERROR_SUCCESS)
        return FALSE;
    DWORD type = 0, bytes = (DWORD)(cap * sizeof(wchar_t));
    BOOL ok = RegQueryValueExW(key, L"InstallLocation", NULL, &type, (BYTE *)out, &bytes) == ERROR_SUCCESS &&
        type == REG_SZ && out[0] != L'\0';
    RegCloseKey(key);
    return ok;
}

static void get_default_install_dir(wchar_t *out, size_t cap)
{
    if (read_existing_install_dir(out, cap)) return;
    wchar_t local[MAX_PATH] = { 0 };
    if (SHGetFolderPathW(NULL, CSIDL_LOCAL_APPDATA, NULL, 0, local) == S_OK) {
        swprintf(out, cap, L"%ls\\Programs\\AquaShell", local);
    } else {
        lstrcpynW(out, L"C:\\AquaShell", (int)cap);
    }
}

static void register_uninstall_and_shortcuts(const wchar_t *install_dir, BOOL desktop_lnk, BOOL autostart)
{
    wchar_t exe[MAX_PATH], uninst[MAX_PATH], self_path[MAX_PATH], recover[MAX_PATH];
    swprintf(exe, ARRAYSIZE(exe), L"%ls\\AquaShell.exe", install_dir);
    swprintf(uninst, ARRAYSIZE(uninst), L"%ls\\AquaShell-Uninstall.exe", install_dir);
    swprintf(recover, ARRAYSIZE(recover), L"%ls\\AquaShell-Recover.bat", install_dir);

    if (GetModuleFileNameW(NULL, self_path, ARRAYSIZE(self_path)) && _wcsicmp(self_path, uninst) != 0) {
        CopyFileW(self_path, uninst, FALSE);
    }

    HRESULT com = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    wchar_t programs[MAX_PATH] = { 0 };
    if (SHGetFolderPathW(NULL, CSIDL_PROGRAMS, NULL, 0, programs) == S_OK) {
        wchar_t sm_app[MAX_PATH], sm_rec[MAX_PATH];
        swprintf(sm_app, ARRAYSIZE(sm_app), L"%ls\\AquaShell\\AquaShell.lnk", programs);
        swprintf(sm_rec, ARRAYSIZE(sm_rec), L"%ls\\AquaShell\\恢复系统任务栏.lnk", programs);
        create_shortcut(sm_app, exe, NULL, install_dir, L"AquaShell macOS 风格桌面壳层", exe);
        create_shortcut(sm_rec, recover, NULL, install_dir, L"紧急恢复 Windows 系统任务栏", exe);
    }
    if (desktop_lnk) {
        wchar_t desk[MAX_PATH] = { 0 };
        if (SHGetFolderPathW(NULL, CSIDL_DESKTOPDIRECTORY, NULL, 0, desk) == S_OK) {
            wchar_t d_lnk[MAX_PATH];
            swprintf(d_lnk, ARRAYSIZE(d_lnk), L"%ls\\AquaShell.lnk", desk);
            create_shortcut(d_lnk, exe, NULL, install_dir, L"AquaShell", exe);
        }
    }
    if (SUCCEEDED(com)) CoUninitialize();

    HKEY ukey = NULL;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\AquaShell",
            0, NULL, 0, KEY_WRITE, NULL, &ukey, NULL) == ERROR_SUCCESS) {
        wchar_t uninst_cmd[MAX_PATH + 32];
        swprintf(uninst_cmd, ARRAYSIZE(uninst_cmd), L"\"%ls\" --uninstall", uninst);
        reg_set_sz(ukey, L"DisplayName", L"AquaShell");
        reg_set_sz(ukey, L"DisplayVersion", AS_VERSION_WIDE);
        reg_set_sz(ukey, L"Publisher", L"AquaShell Contributors");
        reg_set_sz(ukey, L"DisplayIcon", exe);
        reg_set_sz(ukey, L"InstallLocation", install_dir);
        reg_set_sz(ukey, L"UninstallString", uninst_cmd);
        reg_set_sz(ukey, L"URLInfoAbout", L"https://github.com/qiqibabyy/AquaShell");
        reg_set_dword(ukey, L"EstimatedSize", 2600);
        reg_set_dword(ukey, L"NoModify", 1);
        reg_set_dword(ukey, L"NoRepair", 1);
        RegCloseKey(ukey);
    }

    HKEY rkey = NULL;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run",
            0, NULL, 0, KEY_WRITE, NULL, &rkey, NULL) == ERROR_SUCCESS) {
        if (autostart) {
            wchar_t run_cmd[MAX_PATH + 32];
            swprintf(run_cmd, ARRAYSIZE(run_cmd), L"\"%ls\" --autostart", exe);
            reg_set_sz(rkey, L"AquaShell", run_cmd);
        } else {
            RegDeleteValueW(rkey, L"AquaShell");
        }
        RegCloseKey(rkey);
    }
}

static void launch_installed_app(const wchar_t *install_dir)
{
    wchar_t exe[MAX_PATH];
    swprintf(exe, ARRAYSIZE(exe), L"%ls\\AquaShell.exe", install_dir);
    STARTUPINFOW si = { .cb = sizeof(si) };
    PROCESS_INFORMATION pi = { 0 };
    if (CreateProcessW(exe, NULL, NULL, NULL, FALSE,
            DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP, NULL, install_dir, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
}

static int run_uninstall(BOOL silent)
{
    if (!silent) {
        int ans = MessageBoxW(NULL,
            L"确定要卸载 AquaShell 吗？\n\n卸载过程会自动恢复 Windows 原生任务栏并移除程序文件与快捷方式。",
            L"卸载 AquaShell", MB_YESNO | MB_ICONQUESTION);
        if (ans != IDYES) return 0;
    }

    wchar_t dir[MAX_PATH] = { 0 };
    if (!read_existing_install_dir(dir, ARRAYSIZE(dir))) {
        GetModuleFileNameW(NULL, dir, ARRAYSIZE(dir));
        wchar_t *slash = wcsrchr(dir, L'\\');
        if (slash) *slash = L'\0';
    }

    stop_running_aquashell(dir);
    wchar_t exe[MAX_PATH];
    swprintf(exe, ARRAYSIZE(exe), L"%ls\\AquaShell.exe", dir);
    if (GetFileAttributesW(exe) != INVALID_FILE_ATTRIBUTES) {
        wchar_t cmd[MAX_PATH + 32];
        swprintf(cmd, ARRAYSIZE(cmd), L"\"%ls\" --recover", exe);
        STARTUPINFOW si = { .cb = sizeof(si) };
        PROCESS_INFORMATION pi = { 0 };
        if (CreateProcessW(exe, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, dir, &si, &pi)) {
            WaitForSingleObject(pi.hProcess, 4000);
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }
    }

    /* 移除注册表项与快捷方式 */
    RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\AquaShell");
    HKEY rkey = NULL;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_WRITE, &rkey) == ERROR_SUCCESS) {
        RegDeleteValueW(rkey, L"AquaShell");
        RegCloseKey(rkey);
    }
    wchar_t desk[MAX_PATH] = { 0 }, progs[MAX_PATH] = { 0 };
    if (SHGetFolderPathW(NULL, CSIDL_DESKTOPDIRECTORY, NULL, 0, desk) == S_OK) {
        wchar_t p[MAX_PATH];
        swprintf(p, ARRAYSIZE(p), L"%ls\\AquaShell.lnk", desk);
        DeleteFileW(p);
    }
    if (SHGetFolderPathW(NULL, CSIDL_PROGRAMS, NULL, 0, progs) == S_OK) {
        wchar_t sm[MAX_PATH], a[MAX_PATH], b[MAX_PATH];
        swprintf(sm, ARRAYSIZE(sm), L"%ls\\AquaShell", progs);
        swprintf(a, ARRAYSIZE(a), L"%ls\\AquaShell.lnk", sm);
        swprintf(b, ARRAYSIZE(b), L"%ls\\恢复系统任务栏.lnk", sm);
        DeleteFileW(a);
        DeleteFileW(b);
        RemoveDirectoryW(sm);
    }

    /* 通过延迟命令自清理安装目录与卸载程序自身 */
    if (dir[0] && wcslen(dir) > 6) {
        wchar_t cmd[MAX_PATH + 128];
        swprintf(cmd, ARRAYSIZE(cmd), L"cmd.exe /c ping 127.0.0.1 -n 2 >nul & rmdir /s /q \"%ls\"", dir);
        STARTUPINFOW si = { .cb = sizeof(si) };
        PROCESS_INFORMATION pi = { 0 };
        if (CreateProcessW(NULL, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }
    }
    if (!silent) {
        MessageBoxW(NULL, L"AquaShell 已成功卸载，Windows 任务栏已恢复。", L"卸载完成", MB_OK | MB_ICONINFORMATION);
    }
    return 0;
}

static int run_silent_update(const wchar_t *target_dir)
{
    if (!target_dir || !target_dir[0]) return 2;
    stop_running_aquashell(target_dir);
    if (!extract_embedded_zip(target_dir, NULL)) return 3;

    /* 若当前更新目录正好是已注册安装目录，同步刷新卸载版本号与卸载程序 */
    wchar_t existing[MAX_PATH] = { 0 };
    if (read_existing_install_dir(existing, ARRAYSIZE(existing)) && _wcsicmp(existing, target_dir) == 0) {
        HKEY ukey = NULL;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\AquaShell",
                0, KEY_WRITE, &ukey) == ERROR_SUCCESS) {
            reg_set_sz(ukey, L"DisplayVersion", AS_VERSION_WIDE);
            RegCloseKey(ukey);
        }
        wchar_t self_path[MAX_PATH], uninst[MAX_PATH];
        swprintf(uninst, ARRAYSIZE(uninst), L"%ls\\AquaShell-Uninstall.exe", target_dir);
        if (GetModuleFileNameW(NULL, self_path, ARRAYSIZE(self_path)) && _wcsicmp(self_path, uninst) != 0) {
            CopyFileW(self_path, uninst, FALSE);
        }
    }

    launch_installed_app(target_dir);
    return 0;
}

/* ---------- 图形界面一键安装向导 ---------- */

typedef struct {
    HWND hwnd;
    wchar_t dir[MAX_PATH];
    BOOL desktop_lnk;
    BOOL autostart;
    BOOL launch;
} InstallTask;

static HWND g_wnd, g_edit_dir, g_btn_browse, g_chk_desk, g_chk_auto, g_chk_launch, g_btn_go, g_prog, g_status;
static HFONT g_font_title, g_font_sub, g_font_ui;
static HICON g_app_icon;
static BOOL g_installing;
static BOOL g_is_upgrade;

static DWORD WINAPI install_worker(void *arg)
{
    InstallTask *task = (InstallTask *)arg;
    PostMessageW(task->hwnd, WM_SETUP_PROGRESS, 5, (LPARAM)L"正在检查并退出运行中的 AquaShell…");
    stop_running_aquashell(task->dir);

    PostMessageW(task->hwnd, WM_SETUP_PROGRESS, 15, (LPARAM)L"正在解压程序文件…");
    BOOL ok = extract_embedded_zip(task->dir, task->hwnd);
    if (ok) {
        PostMessageW(task->hwnd, WM_SETUP_PROGRESS, 90, (LPARAM)L"正在创建快捷方式并注册卸载信息…");
        register_uninstall_and_shortcuts(task->dir, task->desktop_lnk, task->autostart);
        PostMessageW(task->hwnd, WM_SETUP_PROGRESS, 100, (LPARAM)L"安装完成！");
        if (task->launch) launch_installed_app(task->dir);
    }
    PostMessageW(task->hwnd, WM_SETUP_DONE, (WPARAM)ok, 0);
    free(task);
    return 0;
}

static int sdip(HWND hwnd, int v)
{
    UINT dpi = hwnd ? GetDpiForWindow(hwnd) : 96;
    return MulDiv(v, (int)(dpi ? dpi : 96), 96);
}

static LRESULT CALLBACK setup_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_CREATE: {
        UINT dpi = GetDpiForWindow(hwnd);
        int s = (int)(dpi ? dpi : 96);
        g_font_title = CreateFontW(-MulDiv(18, s, 72), 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET,
            0, 0, CLEARTYPE_QUALITY, 0, L"Microsoft YaHei UI");
        g_font_sub = CreateFontW(-MulDiv(9, s, 72), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET,
            0, 0, CLEARTYPE_QUALITY, 0, L"Microsoft YaHei UI");
        g_font_ui = CreateFontW(-MulDiv(10, s, 72), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET,
            0, 0, CLEARTYPE_QUALITY, 0, L"Microsoft YaHei UI");
        g_app_icon = (HICON)LoadImageW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(1), IMAGE_ICON,
            sdip(hwnd, 48), sdip(hwnd, 48), LR_DEFAULTCOLOR);

        wchar_t def_dir[MAX_PATH];
        get_default_install_dir(def_dir, ARRAYSIZE(def_dir));

        int pad = sdip(hwnd, 26);
        int w = sdip(hwnd, 468);
        int y = sdip(hwnd, 96);

        HWND lbl_dir = CreateWindowW(L"STATIC", L"安装位置：", WS_CHILD | WS_VISIBLE,
            pad, y, w, sdip(hwnd, 20), hwnd, NULL, NULL, NULL);
        SendMessageW(lbl_dir, WM_SETFONT, (WPARAM)g_font_ui, TRUE);
        y += sdip(hwnd, 24);

        g_edit_dir = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", def_dir,
            WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
            pad, y, w - sdip(hwnd, 96), sdip(hwnd, 28), hwnd, (HMENU)ID_EDIT_DIR, NULL, NULL);
        SendMessageW(g_edit_dir, WM_SETFONT, (WPARAM)g_font_ui, TRUE);

        g_btn_browse = CreateWindowW(L"BUTTON", L"更改…", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            pad + w - sdip(hwnd, 88), y, sdip(hwnd, 88), sdip(hwnd, 28), hwnd, (HMENU)ID_BTN_BROWSE, NULL, NULL);
        SendMessageW(g_btn_browse, WM_SETFONT, (WPARAM)g_font_ui, TRUE);
        y += sdip(hwnd, 42);

        g_chk_desk = CreateWindowW(L"BUTTON", L"创建桌面快捷方式", WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
            pad, y, w, sdip(hwnd, 24), hwnd, (HMENU)ID_CHK_DESKTOP, NULL, NULL);
        SendMessageW(g_chk_desk, WM_SETFONT, (WPARAM)g_font_ui, TRUE);
        SendMessageW(g_chk_desk, BM_SETCHECK, BST_CHECKED, 0);
        y += sdip(hwnd, 28);

        g_chk_auto = CreateWindowW(L"BUTTON", L"开机自动启动 AquaShell", WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
            pad, y, w, sdip(hwnd, 24), hwnd, (HMENU)ID_CHK_AUTOSTART, NULL, NULL);
        SendMessageW(g_chk_auto, WM_SETFONT, (WPARAM)g_font_ui, TRUE);
        SendMessageW(g_chk_auto, BM_SETCHECK, BST_CHECKED, 0);
        y += sdip(hwnd, 28);

        g_chk_launch = CreateWindowW(L"BUTTON", L"安装完成后立即启动 AquaShell", WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
            pad, y, w, sdip(hwnd, 24), hwnd, (HMENU)ID_CHK_LAUNCH, NULL, NULL);
        SendMessageW(g_chk_launch, WM_SETFONT, (WPARAM)g_font_ui, TRUE);
        SendMessageW(g_chk_launch, BM_SETCHECK, BST_CHECKED, 0);
        y += sdip(hwnd, 36);

        g_status = CreateWindowW(L"STATIC",
            g_is_upgrade ? L"检测到已安装旧版本，点击下方按钮即可一键覆盖更新" : L"普通用户权限安装，无需管理员权限，随时可干净卸载",
            WS_CHILD | WS_VISIBLE, pad, y, w, sdip(hwnd, 20), hwnd, (HMENU)ID_STATUS, NULL, NULL);
        SendMessageW(g_status, WM_SETFONT, (WPARAM)g_font_sub, TRUE);
        y += sdip(hwnd, 24);

        g_prog = CreateWindowW(PROGRESS_CLASSW, NULL, WS_CHILD | WS_VISIBLE | PBS_SMOOTH,
            pad, y, w, sdip(hwnd, 14), hwnd, (HMENU)ID_PROGRESS, NULL, NULL);
        SendMessageW(g_prog, PBM_SETRANGE, 0, MAKELPARAM(0, 100));
        y += sdip(hwnd, 26);

        g_btn_go = CreateWindowW(L"BUTTON", g_is_upgrade ? L"立即更新 AquaShell" : L"一键安装 AquaShell",
            WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
            pad + w - sdip(hwnd, 168), y, sdip(hwnd, 168), sdip(hwnd, 34), hwnd, (HMENU)ID_BTN_INSTALL, NULL, NULL);
        SendMessageW(g_btn_go, WM_SETFONT, (WPARAM)g_font_ui, TRUE);
        return 0;
    }
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        RECT rc;
        GetClientRect(hwnd, &rc);
        HBRUSH bg = CreateSolidBrush(RGB(247, 247, 249));
        FillRect(dc, &rc, bg);
        DeleteObject(bg);

        /* 顶部浅色标题区 */
        RECT top = { 0, 0, rc.right, sdip(hwnd, 82) };
        HBRUSH hbg = CreateSolidBrush(RGB(255, 255, 255));
        FillRect(dc, &top, hbg);
        DeleteObject(hbg);

        HPEN pen = CreatePen(PS_SOLID, 1, RGB(228, 228, 234));
        HGDIOBJ old_pen = SelectObject(dc, pen);
        MoveToEx(dc, 0, top.bottom, NULL);
        LineTo(dc, rc.right, top.bottom);
        SelectObject(dc, old_pen);
        DeleteObject(pen);

        if (g_app_icon) {
            DrawIconEx(dc, sdip(hwnd, 26), sdip(hwnd, 17), g_app_icon, sdip(hwnd, 48), sdip(hwnd, 48), 0, NULL, DI_NORMAL);
        }
        SetBkMode(dc, TRANSPARENT);
        HGDIOBJ old_font = SelectObject(dc, g_font_title);
        SetTextColor(dc, RGB(29, 29, 31));
        wchar_t heading[64];
        swprintf(heading, ARRAYSIZE(heading), L"AquaShell v%ls", AS_VERSION_WIDE);
        RECT tr = { sdip(hwnd, 88), sdip(hwnd, 16), rc.right - sdip(hwnd, 24), sdip(hwnd, 46) };
        DrawTextW(dc, heading, -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

        SelectObject(dc, g_font_sub);
        SetTextColor(dc, RGB(110, 110, 118));
        RECT sr = { sdip(hwnd, 88), sdip(hwnd, 46), rc.right - sdip(hwnd, 24), sdip(hwnd, 68) };
        DrawTextW(dc, L"Windows 原生 macOS 风格桌面壳层 · 一键安装向导", -1, &sr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        SelectObject(dc, old_font);

        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_CTLCOLORSTATIC: {
        HDC dc = (HDC)wp;
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(45, 45, 50));
        return (LRESULT)GetStockObject(NULL_BRUSH);
    }
    case WM_COMMAND:
        if (LOWORD(wp) == ID_BTN_BROWSE && !g_installing) {
            BROWSEINFOW bi = { 0 };
            bi.hwndOwner = hwnd;
            bi.lpszTitle = L"选择 AquaShell 安装文件夹";
            bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
            PIDLIST_ABSOLUTE pidl = SHBrowseForFolderW(&bi);
            if (pidl) {
                wchar_t chosen[MAX_PATH] = { 0 };
                if (SHGetPathFromIDListW(pidl, chosen)) {
                    size_t len = wcslen(chosen);
                    if (len > 0 && wcsstr(chosen, L"AquaShell") == NULL && len + 12 < MAX_PATH) {
                        if (chosen[len - 1] != L'\\') wcscat(chosen, L"\\");
                        wcscat(chosen, L"AquaShell");
                    }
                    SetWindowTextW(g_edit_dir, chosen);
                }
                CoTaskMemFree(pidl);
            }
            return 0;
        }
        if (LOWORD(wp) == ID_BTN_INSTALL && !g_installing) {
            InstallTask *task = calloc(1, sizeof(*task));
            if (!task) return 0;
            GetWindowTextW(g_edit_dir, task->dir, ARRAYSIZE(task->dir));
            if (!task->dir[0]) {
                free(task);
                MessageBoxW(hwnd, L"请填写有效的安装目录。", L"提示", MB_OK | MB_ICONWARNING);
                return 0;
            }
            task->hwnd = hwnd;
            task->desktop_lnk = SendMessageW(g_chk_desk, BM_GETCHECK, 0, 0) == BST_CHECKED;
            task->autostart = SendMessageW(g_chk_auto, BM_GETCHECK, 0, 0) == BST_CHECKED;
            task->launch = SendMessageW(g_chk_launch, BM_GETCHECK, 0, 0) == BST_CHECKED;

            g_installing = TRUE;
            EnableWindow(g_edit_dir, FALSE);
            EnableWindow(g_btn_browse, FALSE);
            EnableWindow(g_chk_desk, FALSE);
            EnableWindow(g_chk_auto, FALSE);
            EnableWindow(g_chk_launch, FALSE);
            EnableWindow(g_btn_go, FALSE);
            SetWindowTextW(g_btn_go, L"正在安装…");

            HANDLE th = CreateThread(NULL, 0, install_worker, task, 0, NULL);
            if (th) CloseHandle(th);
            else {
                free(task);
                g_installing = FALSE;
                EnableWindow(g_btn_go, TRUE);
            }
            return 0;
        }
        break;
    case WM_SETUP_PROGRESS:
        SendMessageW(g_prog, PBM_SETPOS, wp, 0);
        if (lp) SetWindowTextW(g_status, (const wchar_t *)lp);
        return 0;
    case WM_SETUP_DONE:
        g_installing = FALSE;
        if (wp) {
            SetWindowTextW(g_btn_go, L"安装完成");
            Sleep(350);
            DestroyWindow(hwnd);
        } else {
            EnableWindow(g_edit_dir, TRUE);
            EnableWindow(g_btn_browse, TRUE);
            EnableWindow(g_chk_desk, TRUE);
            EnableWindow(g_chk_auto, TRUE);
            EnableWindow(g_chk_launch, TRUE);
            EnableWindow(g_btn_go, TRUE);
            SetWindowTextW(g_btn_go, L"重试安装");
            SetWindowTextW(g_status, L"安装失败：目标文件可能被占用或没有写入权限");
            MessageBoxW(hwnd, L"安装过程中写入文件失败，请确认目标路径可写并已关闭占用程序。",
                L"安装失败", MB_OK | MB_ICONERROR);
        }
        return 0;
    case WM_CLOSE:
        if (g_installing) return 0;
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        if (g_font_title) DeleteObject(g_font_title);
        if (g_font_sub) DeleteObject(g_font_sub);
        if (g_font_ui) DeleteObject(g_font_ui);
        if (g_app_icon) DestroyIcon(g_app_icon);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int as_setup_entry(void)
{
    HINSTANCE instance = GetModuleHandleW(NULL);

    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    int argc = 0;
    LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    BOOL silent = FALSE, uninstall = FALSE;
    const wchar_t *update_dir = NULL;
    if (argv) {
        for (int i = 1; i < argc; ++i) {
            if (_wcsicmp(argv[i], L"--silent") == 0) silent = TRUE;
            else if (_wcsicmp(argv[i], L"--uninstall") == 0) uninstall = TRUE;
            else if (_wcsicmp(argv[i], L"--update-dir") == 0 && i + 1 < argc) update_dir = argv[++i];
        }
    }

    if (uninstall) {
        int rc = run_uninstall(silent);
        if (argv) LocalFree(argv);
        return rc;
    }
    if (silent && update_dir) {
        int rc = run_silent_update(update_dir);
        if (argv) LocalFree(argv);
        return rc;
    }
    if (argv) LocalFree(argv);

    INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_PROGRESS_CLASS };
    InitCommonControlsEx(&icc);

    wchar_t existing[MAX_PATH] = { 0 };
    g_is_upgrade = read_existing_install_dir(existing, ARRAYSIZE(existing));

    WNDCLASSEXW wc = {
        .cbSize = sizeof(wc),
        .lpfnWndProc = setup_wnd_proc,
        .hInstance = instance,
        .hIcon = LoadIconW(instance, MAKEINTRESOURCEW(1)),
        .hCursor = LoadCursorW(NULL, IDC_ARROW),
        .lpszClassName = L"AquaShell.SetupWizard",
    };
    RegisterClassExW(&wc);

    HDC screen = GetDC(NULL);
    UINT dpi = screen ? (UINT)GetDeviceCaps(screen, LOGPIXELSX) : 96;
    if (screen) ReleaseDC(NULL, screen);
    int w = MulDiv(520, (int)dpi, 96);
    int h = MulDiv(395, (int)dpi, 96);
    RECT work = { 0, 0, 1920, 1080 };
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    int x = work.left + (work.right - work.left - w) / 2;
    int y = work.top + (work.bottom - work.top - h) / 2;

    g_wnd = CreateWindowExW(0, wc.lpszClassName,
        g_is_upgrade ? L"AquaShell 更新向导" : L"AquaShell 安装向导",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
        x, y, w, h, NULL, NULL, instance, NULL);
    if (!g_wnd) return 1;

    DWORD corner = DWMWCP_ROUND;
    DwmSetWindowAttribute(g_wnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof(corner));
    ShowWindow(g_wnd, SW_SHOW);
    UpdateWindow(g_wnd);

    MSG m;
    while (GetMessageW(&m, NULL, 0, 0) > 0) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    return 0;
}
