#ifndef AQUASHELL_STATUS_MENU_STATUS_H
#define AQUASHELL_STATUS_MENU_STATUS_H

#include "../native/win32_common.h"

typedef enum {
    AS_NET_NONE = 0,
    AS_NET_WIFI = 1,
    AS_NET_ETHERNET = 2,
    AS_NET_OTHER = 3
} AsNetKind;

typedef struct {
    AsNetKind kind;
    wchar_t glyph;
    wchar_t label[64];
} AsNetworkInfo;

/* Audio (cached IAudioEndpointVolume; call as_status_shutdown on process exit) */
void as_status_shutdown(void);
BOOL as_status_audio_read(float *out_volume, BOOL *out_muted);
BOOL as_status_audio_set_volume(float volume);
BOOL as_status_audio_step(float delta);
BOOL as_status_audio_set_mute(BOOL muted);
wchar_t as_status_volume_glyph_for(float volume, BOOL muted);
wchar_t as_status_volume_glyph(void);

/* Network (GetAdaptersAddresses + WlanQueryInterface, Ethernet + Wi-Fi + VPN filter) */
BOOL as_status_is_virtual_adapter_name(const wchar_t *name);
BOOL as_status_network_read(AsNetworkInfo *out);
wchar_t as_status_network_glyph(wchar_t *name, int capacity);

/* Battery */
wchar_t as_status_battery_glyph(int percent, BOOL charging);

/* Power actions (PRD B2) */
BOOL as_power_sleep(void);
BOOL as_power_restart(void);
BOOL as_power_shutdown(void);
BOOL as_power_lock(void);

/* Pure calendar helpers (Monday-first 6x7 grid) */
int as_calendar_days_in_month(int year, int month);
int as_calendar_weekday_monday0(int year, int month, int day);
void as_calendar_build_month_grid(int year, int month,
    int today_year, int today_month, int today_day,
    int days[42], BOOL in_month[42], BOOL is_today[42]);

#endif
