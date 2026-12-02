#include "wifi_networks.h"
#include <wlanapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

enum {
    k_auth_open = 1,
    k_auth_wpa_psk = 4,
    k_auth_rsna_psk = 7,
    k_auth_wpa3_sae = 9,
    k_cipher_none = 0,
    k_cipher_tkip = 2,
    k_reason_security_base = 0x40000,
    k_reason_security_end = 0x50000,
    k_profile_xml_cap = 4096
};

typedef struct {
    HANDLE event;
    const wchar_t *profile;
    volatile DWORD reason;
    volatile BOOL done;
    BOOL scan;
} WifiWait;

static BOOL open_first_interface(HANDLE *out_handle, GUID *out_iface)
{
    DWORD version = 0;
    HANDLE h = NULL;
    if (WlanOpenHandle(2, NULL, &version, &h) != ERROR_SUCCESS || !h) return FALSE;
    PWLAN_INTERFACE_INFO_LIST list = NULL;
    BOOL found = FALSE;
    if (WlanEnumInterfaces(h, NULL, &list) == ERROR_SUCCESS && list) {
        for (DWORD i = 0; i < list->dwNumberOfItems; i++) {
            if (!found || list->InterfaceInfo[i].isState == wlan_interface_state_connected) {
                *out_iface = list->InterfaceInfo[i].InterfaceGuid;
                found = TRUE;
            }
        }
        WlanFreeMemory(list);
    }
    if (!found) {
        WlanCloseHandle(h, NULL);
        return FALSE;
    }
    *out_handle = h;
    return TRUE;
}

static void WINAPI wifi_notify(PWLAN_NOTIFICATION_DATA data, PVOID ctx)
{
    WifiWait *w = (WifiWait *)ctx;
    if (!data || !w || data->NotificationSource != WLAN_NOTIFICATION_SOURCE_ACM || w->done) return;
    DWORD code = data->NotificationCode;
    if (w->scan) {
        if (code == wlan_notification_acm_scan_complete || code == wlan_notification_acm_scan_fail) {
            w->done = TRUE;
            SetEvent(w->event);
        }
        return;
    }
    if (code != wlan_notification_acm_connection_complete &&
        code != wlan_notification_acm_connection_attempt_fail) {
        return;
    }
    const WLAN_CONNECTION_NOTIFICATION_DATA *cd = (const WLAN_CONNECTION_NOTIFICATION_DATA *)data->pData;
    if (!cd || data->dwDataSize < sizeof(*cd)) return;
    if (w->profile && _wcsicmp(cd->strProfileName, w->profile) != 0) return;
    w->reason = cd->wlanReasonCode;
    if (code == wlan_notification_acm_connection_attempt_fail && w->reason == WLAN_REASON_CODE_SUCCESS) {
        w->reason = WLAN_REASON_CODE_UNKNOWN;
    }
    w->done = TRUE;
    SetEvent(w->event);
}

static void decode_ssid(const DOT11_SSID *raw, wchar_t *out, int cap)
{
    out[0] = L'\0';
    int len = (int)raw->uSSIDLength;
    if (len <= 0 || len > 32) return;
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char *)raw->ucSSID, len, out, cap - 1);
    if (n <= 0) n = MultiByteToWideChar(CP_ACP, 0, (const char *)raw->ucSSID, len, out, cap - 1);
    out[n > 0 ? n : 0] = L'\0';
}

static int network_order(const void *a, const void *b)
{
    const AsWifiNetwork *x = (const AsWifiNetwork *)a;
    const AsWifiNetwork *y = (const AsWifiNetwork *)b;
    if (x->connected != y->connected) return x->connected ? -1 : 1;
    if (x->signal != y->signal) return y->signal - x->signal;
    return _wcsicmp(x->ssid, y->ssid);
}

int as_wifi_list_networks(AsWifiNetwork *out, int cap, DWORD scan_wait_ms)
{
    if (!out || cap <= 0) return 0;
    HANDLE h = NULL;
    GUID iface;
    if (!open_first_interface(&h, &iface)) return -1;

    WifiWait w = {0};
    if (scan_wait_ms > 0) {
        w.scan = TRUE;
        w.event = CreateEventW(NULL, TRUE, FALSE, NULL);
        if (w.event &&
            WlanRegisterNotification(h, WLAN_NOTIFICATION_SOURCE_ACM, TRUE, wifi_notify, &w, NULL, NULL) == ERROR_SUCCESS) {
            if (WlanScan(h, &iface, NULL, NULL, NULL) == ERROR_SUCCESS) {
                WaitForSingleObject(w.event, scan_wait_ms);
            }
            w.done = TRUE;
            WlanRegisterNotification(h, WLAN_NOTIFICATION_SOURCE_NONE, TRUE, NULL, NULL, NULL, NULL);
        }
    }

    int count = 0;
    PWLAN_AVAILABLE_NETWORK_LIST list = NULL;
    if (WlanGetAvailableNetworkList(h, &iface, 0, NULL, &list) == ERROR_SUCCESS && list) {
        for (DWORD i = 0; i < list->dwNumberOfItems; i++) {
            const WLAN_AVAILABLE_NETWORK *n = &list->Network[i];
            if (n->dot11BssType != dot11_BSS_type_infrastructure) continue;
            if (n->dot11Ssid.uSSIDLength == 0 || n->dot11Ssid.uSSIDLength > 32) continue;

            AsWifiNetwork *dst = NULL;
            for (int j = 0; j < count; j++) {
                if (out[j].ssid_len == (int)n->dot11Ssid.uSSIDLength &&
                    memcmp(out[j].ssid_bytes, n->dot11Ssid.ucSSID, n->dot11Ssid.uSSIDLength) == 0) {
                    dst = &out[j];
                    break;
                }
            }
            if (!dst) {
                if (count >= cap) continue;
                dst = &out[count++];
                memset(dst, 0, sizeof(*dst));
                dst->ssid_len = (int)n->dot11Ssid.uSSIDLength;
                memcpy(dst->ssid_bytes, n->dot11Ssid.ucSSID, n->dot11Ssid.uSSIDLength);
                decode_ssid(&n->dot11Ssid, dst->ssid, ARRAYSIZE(dst->ssid));
                dst->auth = (int)n->dot11DefaultAuthAlgorithm;
                dst->cipher = (int)n->dot11DefaultCipherAlgorithm;
                dst->secured = n->bSecurityEnabled ? TRUE : FALSE;
            }
            if ((int)n->wlanSignalQuality > dst->signal) dst->signal = (int)n->wlanSignalQuality;
            BOOL connected = (n->dwFlags & WLAN_AVAILABLE_NETWORK_CONNECTED) != 0;
            BOOL has_profile = (n->dwFlags & WLAN_AVAILABLE_NETWORK_HAS_PROFILE) != 0 && n->strProfileName[0];
            if (has_profile && (!dst->has_profile || connected)) {
                dst->has_profile = TRUE;
                lstrcpynW(dst->profile, n->strProfileName, ARRAYSIZE(dst->profile));
            }
            if (connected) dst->connected = TRUE;
        }
        WlanFreeMemory(list);
    }
    WlanCloseHandle(h, NULL);
    if (w.event) CloseHandle(w.event);

    qsort(out, (size_t)count, sizeof(out[0]), network_order);
    return count;
}

static void append(wchar_t *out, size_t cap, size_t *len, const wchar_t *s)
{
    while (*s && *len + 1 < cap) out[(*len)++] = *s++;
    out[*len] = L'\0';
}

static void append_escaped(wchar_t *out, size_t cap, size_t *len, const wchar_t *s)
{
    for (; *s; s++) {
        switch (*s) {
        case L'&': append(out, cap, len, L"&amp;"); break;
        case L'<': append(out, cap, len, L"&lt;"); break;
        case L'>': append(out, cap, len, L"&gt;"); break;
        case L'"': append(out, cap, len, L"&quot;"); break;
        case L'\'': append(out, cap, len, L"&apos;"); break;
        default: {
            wchar_t one[2] = { *s, 0 };
            append(out, cap, len, one);
        }
        }
    }
}

static BOOL is_hex_key(const wchar_t *s)
{
    if (wcslen(s) != 64) return FALSE;
    for (; *s; s++) {
        if (!iswxdigit(*s)) return FALSE;
    }
    return TRUE;
}

BOOL as_wifi_build_profile_xml(const AsWifiNetwork *net, const wchar_t *password, BOOL auto_connect,
    wchar_t *out, size_t cap)
{
    if (!net || !out || cap < 512 || net->ssid_len <= 0) return FALSE;
    const wchar_t *auth = NULL;
    const wchar_t *enc = NULL;
    if (!net->secured) {
        auth = L"open";
        enc = L"none";
    } else {
        switch (net->auth) {
        case k_auth_wpa_psk: auth = L"WPAPSK"; break;
        case k_auth_rsna_psk: auth = L"WPA2PSK"; break;
        case k_auth_wpa3_sae: auth = L"WPA3SAE"; break;
        default: return FALSE;
        }
        enc = (net->cipher == k_cipher_tkip) ? L"TKIP" : L"AES";
        if (!password) return FALSE;
        size_t plen = wcslen(password);
        if (!is_hex_key(password) && (plen < 8 || plen > 63)) return FALSE;
    }

    wchar_t hex[65];
    for (int i = 0; i < net->ssid_len; i++) {
        swprintf(hex + i * 2, 3, L"%02X", net->ssid_bytes[i]);
    }
    hex[net->ssid_len * 2] = L'\0';
    const wchar_t *name = net->has_profile && net->profile[0] ? net->profile : net->ssid;

    size_t len = 0;
    out[0] = L'\0';
    append(out, cap, &len, L"<?xml version=\"1.0\"?>\r\n"
        L"<WLANProfile xmlns=\"http://www.microsoft.com/networking/WLAN/profile/v1\">\r\n<name>");
    append_escaped(out, cap, &len, name);
    append(out, cap, &len, L"</name>\r\n<SSIDConfig><SSID><hex>");
    append(out, cap, &len, hex);
    append(out, cap, &len, L"</hex><name>");
    append_escaped(out, cap, &len, net->ssid);
    append(out, cap, &len, L"</name></SSID></SSIDConfig>\r\n<connectionType>ESS</connectionType>\r\n<connectionMode>");
    append(out, cap, &len, auto_connect ? L"auto" : L"manual");
    append(out, cap, &len, L"</connectionMode>\r\n<MSM><security>\r\n<authEncryption><authentication>");
    append(out, cap, &len, auth);
    append(out, cap, &len, L"</authentication><encryption>");
    append(out, cap, &len, enc);
    append(out, cap, &len, L"</encryption><useOneX>false</useOneX></authEncryption>\r\n");
    if (net->secured) {
        append(out, cap, &len, L"<sharedKey><keyType>");
        append(out, cap, &len, is_hex_key(password) ? L"networkKey" : L"passPhrase");
        append(out, cap, &len, L"</keyType><protected>false</protected><keyMaterial>");
        append_escaped(out, cap, &len, password);
        append(out, cap, &len, L"</keyMaterial></sharedKey>\r\n");
    }
    append(out, cap, &len, L"</security></MSM>\r\n</WLANProfile>\r\n");
    return len + 1 < cap;
}

AsWifiConnectResult as_wifi_connect(const AsWifiNetwork *net, const wchar_t *password, BOOL auto_connect)
{
    if (!net) return AS_WIFI_CONNECT_FAILED;
    BOOL use_saved = net->has_profile && net->profile[0] && !(password && password[0]);
    if (!use_saved && net->secured && !(password && password[0])) return AS_WIFI_CONNECT_NEED_KEY;

    HANDLE h = NULL;
    GUID iface;
    if (!open_first_interface(&h, &iface)) return AS_WIFI_CONNECT_NO_ADAPTER;

    wchar_t profile[256];
    lstrcpynW(profile, net->has_profile && net->profile[0] ? net->profile : net->ssid, ARRAYSIZE(profile));
    BOOL created = FALSE;
    if (!use_saved) {
        wchar_t *xml = (wchar_t *)calloc(k_profile_xml_cap, sizeof(wchar_t));
        if (!xml) {
            WlanCloseHandle(h, NULL);
            return AS_WIFI_CONNECT_FAILED;
        }
        BOOL built = as_wifi_build_profile_xml(net, password, auto_connect, xml, k_profile_xml_cap);
        DWORD reason = 0;
        DWORD rc = built ? WlanSetProfile(h, &iface, 0, xml, NULL, TRUE, NULL, &reason) : ERROR_NOT_SUPPORTED;
        SecureZeroMemory(xml, k_profile_xml_cap * sizeof(wchar_t));
        free(xml);
        if (rc != ERROR_SUCCESS) {
            WlanCloseHandle(h, NULL);
            return built ? AS_WIFI_CONNECT_FAILED : AS_WIFI_CONNECT_UNSUPPORTED;
        }
        created = !net->has_profile;
    }

    WifiWait w = {0};
    w.profile = profile;
    w.reason = WLAN_REASON_CODE_UNKNOWN;
    w.event = CreateEventW(NULL, TRUE, FALSE, NULL);
    BOOL registered = w.event &&
        WlanRegisterNotification(h, WLAN_NOTIFICATION_SOURCE_ACM, TRUE, wifi_notify, &w, NULL, NULL) == ERROR_SUCCESS;

    DOT11_SSID ssid = {0};
    ssid.uSSIDLength = (ULONG)net->ssid_len;
    memcpy(ssid.ucSSID, net->ssid_bytes, (size_t)net->ssid_len);
    WLAN_CONNECTION_PARAMETERS params = {0};
    params.wlanConnectionMode = wlan_connection_mode_profile;
    params.strProfile = profile;
    params.pDot11Ssid = &ssid;
    params.dot11BssType = dot11_BSS_type_infrastructure;

    AsWifiConnectResult result = AS_WIFI_CONNECT_FAILED;
    if (WlanConnect(h, &iface, &params, NULL) == ERROR_SUCCESS) {
        if (registered && WaitForSingleObject(w.event, 30000) == WAIT_OBJECT_0) {
            if (w.reason == WLAN_REASON_CODE_SUCCESS) {
                result = AS_WIFI_CONNECT_OK;
            } else if (net->secured && w.reason >= k_reason_security_base && w.reason < k_reason_security_end) {
                result = AS_WIFI_CONNECT_NEED_KEY;
            }
        } else if (!registered) {
            result = AS_WIFI_CONNECT_OK;
        }
    }
    w.done = TRUE;
    if (registered) {
        WlanRegisterNotification(h, WLAN_NOTIFICATION_SOURCE_NONE, TRUE, NULL, NULL, NULL, NULL);
    }

    if (result != AS_WIFI_CONNECT_OK && created) {
        WlanDeleteProfile(h, &iface, profile, NULL);
    }
    if (result == AS_WIFI_CONNECT_FAILED && use_saved && net->secured) {
        result = AS_WIFI_CONNECT_NEED_KEY;
    }
    WlanCloseHandle(h, NULL);
    if (w.event) CloseHandle(w.event);
    return result;
}

BOOL as_wifi_disconnect(void)
{
    HANDLE h = NULL;
    GUID iface;
    if (!open_first_interface(&h, &iface)) return FALSE;
    BOOL ok = WlanDisconnect(h, &iface, NULL) == ERROR_SUCCESS;
    WlanCloseHandle(h, NULL);
    return ok;
}

int as_wifi_signal_bars(int signal)
{
    if (signal >= 75) return 4;
    if (signal >= 50) return 3;
    if (signal >= 25) return 2;
    if (signal > 0) return 1;
    return 0;
}
