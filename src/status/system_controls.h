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

/* Bluetooth radio via Windows.Devices.Radios; blocks up to a few seconds */
AsRadioState as_ctrl_get_bluetooth_state(void);
BOOL as_ctrl_set_bluetooth_state(BOOL on);

/* Windows 11 "Do not disturb" (priority-only profile) */
AsRadioState as_ctrl_get_focus_state(void);
BOOL as_ctrl_set_focus_state(BOOL on);

typedef enum {
    AS_POWER_MODE_UNKNOWN = 0,
    AS_POWER_MODE_EFFICIENCY,
    AS_POWER_MODE_BALANCED,
    AS_POWER_MODE_PERFORMANCE
} AsPowerMode;

/* Settings > Power mode (powrprof overlay schemes) */
AsPowerMode as_ctrl_get_power_mode(void);
BOOL as_ctrl_set_power_mode(AsPowerMode mode);

/* Open a Windows ms-settings: URI */
BOOL as_ctrl_open_settings_uri(const wchar_t *uri);

#ifdef __cplusplus
}
#endif

#endif
