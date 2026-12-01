#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif

#define COBJMACROS
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include "../native/win32_common.h"
#include <initguid.h>
#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include <wlanapi.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <wctype.h>
#include "menu_status.h"

/* ---- Audio (cached IAudioEndpointVolume, refreshed every 60s, no CoInit churn) ---- */

static IMMDeviceEnumerator *g_audio_enum;
static IMMDevice *g_audio_dev;
static IAudioEndpointVolume *g_audio_ep;
static ULONGLONG g_audio_acquired_ms;
static HANDLE g_wlan_handle;

static void release_audio_cache(void)
{
    if (g_audio_ep) { IAudioEndpointVolume_Release(g_audio_ep); g_audio_ep = NULL; }
    if (g_audio_dev) { IMMDevice_Release(g_audio_dev); g_audio_dev = NULL; }
    if (g_audio_enum) { IMMDeviceEnumerator_Release(g_audio_enum); g_audio_enum = NULL; }
    g_audio_acquired_ms = 0;
}

static void release_wlan_cache(void)
{
    if (g_wlan_handle) {
        WlanCloseHandle(g_wlan_handle, NULL);
        g_wlan_handle = NULL;
    }
}

static IAudioEndpointVolume *ensure_audio_endpoint(BOOL force_reacquire)
{
    ULONGLONG now = GetTickCount64();
    if (!force_reacquire && g_audio_ep && (now - g_audio_acquired_ms) < 60000ULL) {
        return g_audio_ep;
    }

    release_audio_cache();

    HRESULT hr = CoCreateInstance(&CLSID_MMDeviceEnumerator, NULL, CLSCTX_ALL,
        &IID_IMMDeviceEnumerator, (void **)&g_audio_enum);
    if (FAILED(hr) || !g_audio_enum) {
        release_audio_cache();
        return NULL;
    }
    hr = IMMDeviceEnumerator_GetDefaultAudioEndpoint(g_audio_enum, eRender, eMultimedia, &g_audio_dev);
    if (FAILED(hr) || !g_audio_dev) {
        release_audio_cache();
        return NULL;
    }
    hr = IMMDevice_Activate(g_audio_dev, &IID_IAudioEndpointVolume, CLSCTX_ALL, NULL, (void **)&g_audio_ep);
    if (FAILED(hr) || !g_audio_ep) {
        release_audio_cache();
        return NULL;
    }
    g_audio_acquired_ms = now;
    return g_audio_ep;
}

void as_status_shutdown(void)
{
    release_audio_cache();
    release_wlan_cache();
}

BOOL as_status_audio_read(float *out_volume, BOOL *out_muted)
{
    if (out_volume) *out_volume = 0.0f;
    if (out_muted) *out_muted = TRUE;

    for (int attempt = 0; attempt < 2; attempt++) {
        IAudioEndpointVolume *ep = ensure_audio_endpoint(attempt > 0);
        if (!ep) return FALSE;
        float vol = 0.0f;
        BOOL muted = FALSE;
        if (SUCCEEDED(IAudioEndpointVolume_GetMasterVolumeLevelScalar(ep, &vol)) &&
            SUCCEEDED(IAudioEndpointVolume_GetMute(ep, &muted))) {
            if (vol < 0.0f) vol = 0.0f;
            if (vol > 1.0f) vol = 1.0f;
            if (out_volume) *out_volume = vol;
            if (out_muted) *out_muted = muted;
            return TRUE;
        }
        release_audio_cache();
    }
    return FALSE;
}

BOOL as_status_audio_set_volume(float volume)
{
    if (volume < 0.0f) volume = 0.0f;
    if (volume > 1.0f) volume = 1.0f;

    for (int attempt = 0; attempt < 2; attempt++) {
        IAudioEndpointVolume *ep = ensure_audio_endpoint(attempt > 0);
        if (!ep) return FALSE;
        if (SUCCEEDED(IAudioEndpointVolume_SetMasterVolumeLevelScalar(ep, volume, NULL))) {
            if (volume > 0.001f) {
                IAudioEndpointVolume_SetMute(ep, FALSE, NULL);
            }
            return TRUE;
        }
        release_audio_cache();
    }
    return FALSE;
}

BOOL as_status_audio_step(float delta)
{
    float cur = 0.0f;
    BOOL muted = FALSE;
    if (!as_status_audio_read(&cur, &muted)) return FALSE;
    float next = cur + delta;
    if (next < 0.0f) next = 0.0f;
    if (next > 1.0f) next = 1.0f;
    return as_status_audio_set_volume(next);
}

BOOL as_status_audio_set_mute(BOOL muted)
{
    for (int attempt = 0; attempt < 2; attempt++) {
        IAudioEndpointVolume *ep = ensure_audio_endpoint(attempt > 0);
        if (!ep) return FALSE;
        if (SUCCEEDED(IAudioEndpointVolume_SetMute(ep, muted ? TRUE : FALSE, NULL))) {
            return TRUE;
        }
        release_audio_cache();
    }
    return FALSE;
}

wchar_t as_status_volume_glyph_for(float volume, BOOL muted)
{
    if (muted) return 0xE74F;
    if (volume < 0.01f) return 0xE992;
    if (volume < 0.34f) return 0xE993;
    if (volume < 0.67f) return 0xE994;
    return 0xE995;
}

wchar_t as_status_volume_glyph(void)
{
    float vol = 0.0f;
    BOOL muted = TRUE;
    if (!as_status_audio_read(&vol, &muted)) return 0xE74F;
    return as_status_volume_glyph_for(vol, muted);
}

/* ---- Network (GetAdaptersAddresses + WlanQueryInterface) ---- */

static BOOL wstr_contains_ci(const wchar_t *haystack, const wchar_t *needle)
{
    if (!haystack || !needle || !needle[0]) return FALSE;
    size_t nlen = wcslen(needle);
    for (const wchar_t *p = haystack; *p; p++) {
        size_t i = 0;
        while (i < nlen && p[i] && towlower(p[i]) == towlower(needle[i])) {
            i++;
        }
        if (i == nlen) return TRUE;
    }
    return FALSE;
}

BOOL as_status_is_virtual_adapter_name(const wchar_t *name)
{
    static const wchar_t *const k_skip[] = {
        L"virtual", L"hyper-v", L"vmware", L"virtualbox",
        L"tap-", L"tap ", L"wireguard", L"tailscale",
        L"loopback", L"vpn", L"clash", L"wintun",
        L"zerotier", L"npcap", L"bluetooth", L"radmin",
        L"mihomo", L"sing-box", L"meta"
    };
    if (!name || !name[0]) return FALSE;
    for (size_t i = 0; i < ARRAYSIZE(k_skip); i++) {
        if (wstr_contains_ci(name, k_skip[i])) return TRUE;
    }
    return FALSE;
}

static BOOL sockaddr_is_nonzero_gateway(const SOCKET_ADDRESS *addr)
{
    if (!addr || !addr->lpSockaddr) return FALSE;
    if (addr->lpSockaddr->sa_family == AF_INET) {
        const struct sockaddr_in *in4 = (const struct sockaddr_in *)addr->lpSockaddr;
        return in4->sin_addr.S_un.S_addr != 0;
    }
    if (addr->lpSockaddr->sa_family == AF_INET6) {
        const struct sockaddr_in6 *in6 = (const struct sockaddr_in6 *)addr->lpSockaddr;
        for (int i = 0; i < 16; i++) {
            if (in6->sin6_addr.u.Byte[i] != 0) return TRUE;
        }
        return FALSE;
    }
    return FALSE;
}

static BOOL adapter_has_gateway(const IP_ADAPTER_ADDRESSES *a)
{
    for (const IP_ADAPTER_GATEWAY_ADDRESS_LH *gw = a->FirstGatewayAddress; gw; gw = gw->Next) {
        if (sockaddr_is_nonzero_gateway(&gw->Address)) return TRUE;
    }
    return FALSE;
}

static BOOL query_connected_wlan_ssid(wchar_t *out, int cap)
{
    if (out && cap > 0) out[0] = 0;
    WLAN_INTERFACE_INFO_LIST *interfaces = NULL;
    BOOL connected = FALSE;

    if (!g_wlan_handle) {
        DWORD version = 0;
        if (WlanOpenHandle(2, NULL, &version, &g_wlan_handle) != ERROR_SUCCESS) {
            g_wlan_handle = NULL;
            return FALSE;
        }
    }

    DWORD enum_rc = WlanEnumInterfaces(g_wlan_handle, NULL, &interfaces);
    if (enum_rc != ERROR_SUCCESS) {
        /* WlanSvc may have restarted; reopen once */
        release_wlan_cache();
        DWORD version = 0;
        if (WlanOpenHandle(2, NULL, &version, &g_wlan_handle) != ERROR_SUCCESS) {
            g_wlan_handle = NULL;
            return FALSE;
        }
        enum_rc = WlanEnumInterfaces(g_wlan_handle, NULL, &interfaces);
    }

    if (enum_rc == ERROR_SUCCESS && interfaces) {
        for (DWORD i = 0; i < interfaces->dwNumberOfItems; i++) {
            WLAN_INTERFACE_INFO *adapter = &interfaces->InterfaceInfo[i];
            if (adapter->isState != wlan_interface_state_connected) continue;
            connected = TRUE;
            if (out && cap > 0) lstrcpynW(out, L"Wi-Fi", cap);
            DWORD bytes = 0;
            WLAN_CONNECTION_ATTRIBUTES *conn = NULL;
            if (WlanQueryInterface(g_wlan_handle, &adapter->InterfaceGuid, wlan_intf_opcode_current_connection,
                NULL, &bytes, (void **)&conn, NULL) == ERROR_SUCCESS && conn) {
                DOT11_SSID *ssid = &conn->wlanAssociationAttributes.dot11Ssid;
                if (ssid->uSSIDLength > 0 && ssid->uSSIDLength <= sizeof(ssid->ucSSID)) {
                    wchar_t label[33];
                    int len = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
                        (const char *)ssid->ucSSID, (int)ssid->uSSIDLength,
                        label, ARRAYSIZE(label) - 1);
                    if (len <= 0) {
                        len = MultiByteToWideChar(CP_ACP, 0,
                            (const char *)ssid->ucSSID, (int)ssid->uSSIDLength,
                            label, ARRAYSIZE(label) - 1);
                    }
                    if (len > 0 && out && cap > 0) {
                        label[len] = 0;
                        lstrcpynW(out, label, cap);
                    }
                }
                WlanFreeMemory(conn);
            }
            break;
        }
    }
    if (interfaces) WlanFreeMemory(interfaces);
    return connected;
}

BOOL as_status_network_read(AsNetworkInfo *out)
{
    if (!out) return FALSE;
    memset(out, 0, sizeof(*out));
    out->kind = AS_NET_NONE;
    out->glyph = 0xEB5E;
    lstrcpynW(out->label, L"\x672A\x8FDE\x63A5", ARRAYSIZE(out->label)); /* 未连接 */

    ULONG buf_len = 16384;
    IP_ADAPTER_ADDRESSES *addrs = (IP_ADAPTER_ADDRESSES *)malloc(buf_len);
    if (!addrs) return FALSE;

    ULONG flags = GAA_FLAG_INCLUDE_GATEWAYS | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER;
    DWORD err = GetAdaptersAddresses(AF_UNSPEC, flags, NULL, addrs, &buf_len);
    if (err == ERROR_BUFFER_OVERFLOW && buf_len > 0 && buf_len < 1024 * 1024) {
        IP_ADAPTER_ADDRESSES *grown = (IP_ADAPTER_ADDRESSES *)realloc(addrs, buf_len);
        if (grown) {
            addrs = grown;
            err = GetAdaptersAddresses(AF_UNSPEC, flags, NULL, addrs, &buf_len);
        }
    }

    BOOL found_eth = FALSE;
    BOOL found_wifi = FALSE;
    BOOL found_other = FALSE;

    if (err == NO_ERROR) {
        for (IP_ADAPTER_ADDRESSES *a = addrs; a; a = a->Next) {
            if (a->OperStatus != IfOperStatusUp) continue;
            if (a->IfType == IF_TYPE_SOFTWARE_LOOPBACK || a->IfType == IF_TYPE_TUNNEL) continue;
            if (as_status_is_virtual_adapter_name(a->Description) ||
                as_status_is_virtual_adapter_name(a->FriendlyName)) {
                continue;
            }
            if (!adapter_has_gateway(a)) continue;

            if (a->IfType == IF_TYPE_IEEE80211) {
                found_wifi = TRUE;
            } else if (a->IfType == IF_TYPE_ETHERNET_CSMACD ||
                       a->IfType == IF_TYPE_ETHERNET_3MBIT ||
                       a->IfType == IF_TYPE_GIGABITETHERNET) {
                found_eth = TRUE;
            } else {
                found_other = TRUE;
            }
        }
    }
    free(addrs);

    /* Prefer connected Ethernet if wired, or Wi-Fi with SSID if wireless */
    if (found_eth) {
        out->kind = AS_NET_ETHERNET;
        out->glyph = 0xE839;
        lstrcpynW(out->label, L"\x4EE5\x592A\x7F51", ARRAYSIZE(out->label)); /* 以太网 */
        return TRUE;
    }
    if (found_wifi) {
        out->kind = AS_NET_WIFI;
        out->glyph = 0xE701;
        if (!query_connected_wlan_ssid(out->label, ARRAYSIZE(out->label)) || !out->label[0]) {
            lstrcpynW(out->label, L"Wi-Fi", ARRAYSIZE(out->label));
        }
        return TRUE;
    }
    if (found_other) {
        out->kind = AS_NET_OTHER;
        out->glyph = 0xE774;
        lstrcpynW(out->label, L"\x5DF2\x8FDE\x63A5", ARRAYSIZE(out->label)); /* 已连接 */
        return TRUE;
    }

    /* Fallback: check WLAN directly in case gateway metadata lagged */
    wchar_t ssid[64] = {0};
    if (query_connected_wlan_ssid(ssid, ARRAYSIZE(ssid))) {
        out->kind = AS_NET_WIFI;
        out->glyph = 0xE701;
        lstrcpynW(out->label, ssid[0] ? ssid : L"Wi-Fi", ARRAYSIZE(out->label));
        return TRUE;
    }

    return TRUE;
}

wchar_t as_status_network_glyph(wchar_t *name, int capacity)
{
    AsNetworkInfo info;
    as_status_network_read(&info);
    if (name && capacity > 0) {
        if (info.kind == AS_NET_WIFI || info.kind == AS_NET_ETHERNET) {
            lstrcpynW(name, info.label, capacity);
        } else {
            name[0] = 0;
        }
    }
    return info.glyph;
}

wchar_t as_status_battery_glyph(int percent, BOOL charging)
{
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    int step = percent / 10;
    if (step > 10) step = 10;
    /* Non-charging: 0xEBA0..0xEBAA; Charging (bolt icon): 0xEBAB..0xEBB5 */
    return (wchar_t)((charging ? 0xEBAB : 0xEBA0) + step);
}

/* ---- Power Actions (PRD B2) ---- */

typedef BOOLEAN (WINAPI *SetSuspendStateFn)(BOOLEAN hibernate, BOOLEAN force_critical, BOOLEAN disable_wake);

BOOL as_power_sleep(void)
{
    HMODULE mod = LoadLibraryW(L"powrprof.dll");
    if (!mod) return FALSE;
    SetSuspendStateFn fn = (SetSuspendStateFn)(void *)GetProcAddress(mod, "SetSuspendState");
    BOOL ok = fn ? (fn(FALSE, FALSE, FALSE) != FALSE) : FALSE;
    FreeLibrary(mod);
    return ok;
}

static BOOL run_shutdown_cmd(const wchar_t *args)
{
    wchar_t cmd[128];
    swprintf(cmd, ARRAYSIZE(cmd), L"shutdown.exe %ls", args);
    STARTUPINFOW si = {0};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi = {0};
    if (!CreateProcessW(NULL, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
        return FALSE;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return TRUE;
}

BOOL as_power_restart(void)
{
    return run_shutdown_cmd(L"/r /t 0");
}

BOOL as_power_shutdown(void)
{
    return run_shutdown_cmd(L"/s /t 0");
}

BOOL as_power_lock(void)
{
    return LockWorkStation();
}

/* ---- Pure Calendar Helpers ---- */

int as_calendar_days_in_month(int year, int month)
{
    static const int k_days[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    if (month < 1 || month > 12) return 30;
    if (month == 2) {
        BOOL leap = ((year % 4 == 0 && year % 100 != 0) || (year % 400 == 0));
        return leap ? 29 : 28;
    }
    return k_days[month - 1];
}

int as_calendar_weekday_monday0(int year, int month, int day)
{
    /* Sakamoto's algorithm: 0=Sun, 1=Mon, ..., 6=Sat -> convert to 0=Mon..6=Sun */
    static const int t[12] = { 0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4 };
    int y = year;
    if (month < 3) y -= 1;
    int sun0 = (y + y / 4 - y / 100 + y / 400 + t[month - 1] + day) % 7;
    if (sun0 < 0) sun0 += 7;
    return (sun0 + 6) % 7;
}

void as_calendar_build_month_grid(int year, int month,
    int today_year, int today_month, int today_day,
    int days[42], BOOL in_month[42], BOOL is_today[42])
{
    int first_wd = as_calendar_weekday_monday0(year, month, 1); /* 0..6 Mon..Sun */
    int cur_days = as_calendar_days_in_month(year, month);
    int prev_y = (month == 1) ? (year - 1) : year;
    int prev_m = (month == 1) ? 12 : (month - 1);
    int prev_days = as_calendar_days_in_month(prev_y, prev_m);
    int next_y = (month == 12) ? (year + 1) : year;
    int next_m = (month == 12) ? 1 : (month + 1);

    for (int i = 0; i < 42; i++) {
        int cy, cm, cd;
        BOOL cur = FALSE;
        if (i < first_wd) {
            cy = prev_y;
            cm = prev_m;
            cd = prev_days - first_wd + 1 + i;
        } else if (i < first_wd + cur_days) {
            cy = year;
            cm = month;
            cd = i - first_wd + 1;
            cur = TRUE;
        } else {
            cy = next_y;
            cm = next_m;
            cd = i - (first_wd + cur_days) + 1;
        }
        days[i] = cd;
        in_month[i] = cur;
        is_today[i] = (cy == today_year && cm == today_month && cd == today_day);
    }
}
