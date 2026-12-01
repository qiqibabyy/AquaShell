#include "taskband_relay.h"
#include "../core/log.h"
#include <string.h>

enum {
    k_msg_overlay_icon = WM_USER + 79,
    k_msg_overlay_desc = WM_USER + 85,
    k_forward_timeout_ms = 200,
    k_desc_cap = 260
};

static const wchar_t k_relay_class[] = L"AquaShell.TaskbandRelay";
static const wchar_t k_prop_taskband[] = L"TaskbandHWND";

typedef void *(WINAPI *PFN_SHLockShared)(HANDLE, DWORD);
typedef BOOL (WINAPI *PFN_SHUnlockShared)(void *);

static HWND g_relay;
static HWND g_explorer_taskband;
static AsTaskbandOverlayFn g_on_overlay;
static AsTaskbandOverlayDescFn g_on_desc;
static PFN_SHLockShared g_lock_shared;
static PFN_SHUnlockShared g_unlock_shared;
static BYTE g_seen_msgs[128];

void as_taskband_relay_set_handlers(AsTaskbandOverlayFn on_overlay, AsTaskbandOverlayDescFn on_desc)
{
    g_on_overlay = on_overlay;
    g_on_desc = on_desc;
}

HWND as_taskband_relay_hwnd(void)
{
    return g_relay;
}

static void load_shared_memory_api(void)
{
    if (g_lock_shared) return;
    HMODULE shlwapi = GetModuleHandleW(L"shlwapi.dll");
    if (!shlwapi) shlwapi = LoadLibraryW(L"shlwapi.dll");
    if (!shlwapi) return;
    /* Exported by ordinal only on older systems (8 / 9) */
    g_lock_shared = (PFN_SHLockShared)(void *)GetProcAddress(shlwapi, "SHLockShared");
    if (!g_lock_shared) g_lock_shared = (PFN_SHLockShared)(void *)GetProcAddress(shlwapi, (LPCSTR)(ULONG_PTR)8);
    g_unlock_shared = (PFN_SHUnlockShared)(void *)GetProcAddress(shlwapi, "SHUnlockShared");
    if (!g_unlock_shared) g_unlock_shared = (PFN_SHUnlockShared)(void *)GetProcAddress(shlwapi, (LPCSTR)(ULONG_PTR)9);
}

/* The description arrives as a shared-memory handle created for the taskband
   owner (now us).  Read at most one bounded string out of it. */
static BOOL read_shared_string(HANDLE h, DWORD app_pid, wchar_t *out, size_t cap, int *out_method)
{
    out[0] = 0;
    *out_method = 0;
    load_shared_memory_api();
    if (!h || !g_lock_shared || !g_unlock_shared) return FALSE;
    void *p = g_lock_shared(h, GetCurrentProcessId());
    if (p) {
        *out_method = 1;
    } else if (app_pid) {
        p = g_lock_shared(h, app_pid);
        if (p) *out_method = 2;
    }
    if (!p) return FALSE;

    MEMORY_BASIC_INFORMATION mbi;
    size_t avail = 0;
    if (VirtualQuery(p, &mbi, sizeof(mbi)) == sizeof(mbi) && mbi.State == MEM_COMMIT) {
        avail = (size_t)((BYTE *)mbi.BaseAddress + mbi.RegionSize - (BYTE *)p) / sizeof(wchar_t);
    }
    const wchar_t *s = (const wchar_t *)p;
    size_t n = 0;
    while (n + 1 < cap && n < avail && s[n]) {
        out[n] = s[n];
        n++;
    }
    out[n] = 0;
    g_unlock_shared(p);
    return TRUE;
}

static HWND resolve_explorer_taskband(HWND explorer_tray)
{
    if (!explorer_tray || !IsWindow(explorer_tray)) return NULL;
    HWND band = (HWND)GetPropW(explorer_tray, k_prop_taskband);
    if (band && IsWindow(band)) return band;
    return NULL;
}

void as_taskband_relay_set_explorer_tray(HWND explorer_tray)
{
    HWND band = resolve_explorer_taskband(explorer_tray);
    if (band != g_explorer_taskband) {
        as_log_info("taskband: explorer taskband %p -> %p", (void *)g_explorer_taskband, (void *)band);
    }
    g_explorer_taskband = band;
}

/* Re-create the description block for Explorer by duplicating our handle */
static LRESULT forward_desc(UINT msg, WPARAM wp, LPARAM lp)
{
    HWND target = g_explorer_taskband;
    if (!target || !IsWindow(target) || !lp) return 0;
    DWORD explorer_pid = 0;
    GetWindowThreadProcessId(target, &explorer_pid);
    if (!explorer_pid) return 0;
    HANDLE proc = OpenProcess(PROCESS_DUP_HANDLE, FALSE, explorer_pid);
    if (!proc) return 0;
    HANDLE dup = NULL;
    BOOL ok = DuplicateHandle(GetCurrentProcess(), (HANDLE)lp, proc, &dup, 0, FALSE, DUPLICATE_SAME_ACCESS);
    CloseHandle(proc);
    if (!ok || !dup) return 0;
    DWORD_PTR result = 0;
    SendMessageTimeoutW(target, msg, wp, (LPARAM)dup, SMTO_ABORTIFHUNG | SMTO_NORMAL,
        k_forward_timeout_ms, &result);
    return (LRESULT)result;
}

static LRESULT forward_plain(UINT msg, WPARAM wp, LPARAM lp)
{
    HWND target = g_explorer_taskband;
    if (!target || !IsWindow(target)) return 0;
    if (!InSendMessage()) {
        PostMessageW(target, msg, wp, lp);
        return 0;
    }
    DWORD_PTR result = 0;
    if (!SendMessageTimeoutW(target, msg, wp, lp, SMTO_ABORTIFHUNG | SMTO_NORMAL,
            k_forward_timeout_ms, &result)) {
        return 0;
    }
    return (LRESULT)result;
}

static LRESULT CALLBACK relay_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg >= WM_USER && msg < WM_APP) {
        UINT n = msg - WM_USER;
        if (n < ARRAYSIZE(g_seen_msgs) && !g_seen_msgs[n]) {
            g_seen_msgs[n] = 1;
            as_log_info("taskband: first WM_USER+%u (explorer=%d)", n, g_explorer_taskband ? 1 : 0);
        }
        HWND app = (HWND)wp;
        if (msg == k_msg_overlay_icon) {
            if (g_on_overlay && app && IsWindow(app)) g_on_overlay(app, lp != 0);
            return forward_plain(msg, wp, lp);
        }
        if (msg == k_msg_overlay_desc) {
            DWORD app_pid = 0;
            if (app) GetWindowThreadProcessId(app, &app_pid);
            wchar_t desc[k_desc_cap];
            int method = 0;
            BOOL got = read_shared_string((HANDLE)lp, app_pid, desc, ARRAYSIZE(desc), &method);
            static BOOL s_logged_method;
            if (!s_logged_method) {
                s_logged_method = TRUE;
                as_log_info("taskband: overlay description read=%d method=%d len=%u",
                    got ? 1 : 0, method, (unsigned)wcslen(desc));
            }
            if (got && g_on_desc && app && IsWindow(app)) g_on_desc(app, desc);
            return method == 1 ? forward_desc(msg, wp, lp) : forward_plain(msg, wp, lp);
        }
        return forward_plain(msg, wp, lp);
    }
    switch (msg) {
    case WM_CLOSE:
        return 0;
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

BOOL as_taskband_relay_start(HINSTANCE instance, HWND our_tray, HWND explorer_tray)
{
    if (!our_tray) return FALSE;
    if (!g_relay) {
        WNDCLASSEXW wc;
        memset(&wc, 0, sizeof(wc));
        wc.cbSize = sizeof(wc);
        if (!GetClassInfoExW(instance, k_relay_class, &wc)) {
            memset(&wc, 0, sizeof(wc));
            wc.cbSize = sizeof(wc);
            wc.lpfnWndProc = relay_wnd_proc;
            wc.hInstance = instance;
            wc.lpszClassName = k_relay_class;
            if (!RegisterClassExW(&wc)) {
                as_log_warn("taskband: RegisterClass failed (%lu)", GetLastError());
                return FALSE;
            }
        }
        g_relay = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, k_relay_class, L"",
            WS_POPUP, 0, 0, 0, 0, NULL, NULL, instance, NULL);
        if (!g_relay) {
            as_log_warn("taskband: CreateWindow failed (%lu)", GetLastError());
            return FALSE;
        }
        for (UINT n = 40; n <= 100; n++) {
            ChangeWindowMessageFilterEx(g_relay, WM_USER + n, MSGFLT_ALLOW, NULL);
        }
    }
    as_taskband_relay_set_explorer_tray(explorer_tray);
    SetPropW(our_tray, k_prop_taskband, (HANDLE)g_relay);
    as_log_info("taskband: relay %p installed (explorer taskband=%p)", (void *)g_relay, (void *)g_explorer_taskband);
    return TRUE;
}

void as_taskband_relay_stop(HWND our_tray)
{
    if (our_tray && IsWindow(our_tray)) RemovePropW(our_tray, k_prop_taskband);
    if (g_relay) {
        DestroyWindow(g_relay);
        g_relay = NULL;
    }
    g_explorer_taskband = NULL;
}
