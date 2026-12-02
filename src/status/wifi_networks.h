#ifndef AS_WIFI_NETWORKS_H
#define AS_WIFI_NETWORKS_H

#include <windows.h>

#ifdef __cplusplus
extern "C" {
#endif

enum { AS_WIFI_MAX_NETWORKS = 48 };

typedef struct {
    wchar_t ssid[33];
    BYTE ssid_bytes[32];
    int ssid_len;
    wchar_t profile[256]; /* saved profile name, empty when none */
    int signal;           /* 0..100 */
    int auth;             /* DOT11_AUTH_ALGORITHM */
    int cipher;           /* DOT11_CIPHER_ALGORITHM */
    BOOL secured;
    BOOL connected;
    BOOL has_profile;
} AsWifiNetwork;

typedef enum {
    AS_WIFI_CONNECT_OK = 0,
    AS_WIFI_CONNECT_FAILED,
    AS_WIFI_CONNECT_NEED_KEY,    /* saved key missing or rejected */
    AS_WIFI_CONNECT_UNSUPPORTED, /* enterprise / unknown security, use Settings */
    AS_WIFI_CONNECT_NO_ADAPTER
} AsWifiConnectResult;

/* Lists nearby networks, one entry per SSID, connected first then by signal.
 * scan_wait_ms > 0 asks the adapter for a fresh scan and waits for it.
 * Returns the count, or -1 when there is no wireless adapter. */
int as_wifi_list_networks(AsWifiNetwork *out, int cap, DWORD scan_wait_ms);

/* Blocks until the attempt completes. password may be NULL to use the saved
 * profile (or for open networks). A profile created here for a failed attempt
 * is removed again. */
AsWifiConnectResult as_wifi_connect(const AsWifiNetwork *net, const wchar_t *password, BOOL auto_connect);

BOOL as_wifi_disconnect(void);

/* Builds a WLAN profile XML for a personal / open network. Returns FALSE for
 * security types that need more than a passphrase. */
BOOL as_wifi_build_profile_xml(const AsWifiNetwork *net, const wchar_t *password, BOOL auto_connect,
    wchar_t *out, size_t cap);

/* 0..4 bars for a 0..100 signal quality. */
int as_wifi_signal_bars(int signal);

#ifdef __cplusplus
}
#endif

#endif
