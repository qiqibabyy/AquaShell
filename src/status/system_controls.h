#ifndef AQUASHELL_STATUS_SYSTEM_CONTROLS_H
#define AQUASHELL_STATUS_SYSTEM_CONTROLS_H

#include "../native/win32_common.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    AS_RADIO_UNKNOWN = 0,
    AS_RADIO_ON = 1,
    AS_RADIO_OFF = 2,
    AS_RADIO_UNAVAILABLE = 3
} AsRadioState;

/* Brightness via WMI root\WMI WmiMonitorBrightness (-1 if unavailable) */
int as_ctrl_get_brightness(void);
BOOL as_ctrl_set_brightness(int percent_0_100);

/* Wi-Fi radio state & native WLAN software toggle */
AsRadioState as_ctrl_get_wifi_state(void);
BOOL as_ctrl_set_wifi_state(BOOL on);

/* Bluetooth radio state & toggle (returns FALSE when OS requires Settings UI) */
AsRadioState as_ctrl_get_bluetooth_state(void);
BOOL as_ctrl_set_bluetooth_state(BOOL on);

/* Open a Windows ms-settings: URI */
BOOL as_ctrl_open_settings_uri(const wchar_t *uri);

#ifdef __cplusplus
}
#endif

#endif
