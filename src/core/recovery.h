#ifndef AQUASHELL_CORE_RECOVERY_H
#define AQUASHELL_CORE_RECOVERY_H

#include "../native/win32_common.h"

enum { AS_TASKBAR_JOURNAL_MAGIC = 0x41515348u };

/* Legacy binary helpers kept for migration & unit tests */
void as_recovery_encode_journal(DWORD taskbar_state, DWORD out_words[2]);
BOOL as_recovery_decode_journal(const void *bytes, size_t len, DWORD *out_state);

/* Unified taskbar-state.json codec (compatible with WPF reference TaskbarController) */
size_t as_recovery_format_state_json(DWORD original_state, char *out_utf8, size_t out_cap);
BOOL as_recovery_parse_wpf_json(const char *json, size_t len, DWORD *out_state);
BOOL as_recovery_parse_hide_taskbar_config(const char *json, size_t len);

BOOL as_taskbar_is_hidden(void);
BOOL as_taskbar_hide_preference(void);
BOOL as_taskbar_third_party_detected(wchar_t *out_name, size_t cap);

BOOL as_recovery_has_pending(void);
BOOL as_recovery_restore(void);
BOOL as_recovery_run_cli(BOOL restart_explorer);

BOOL as_taskbar_acquire_autohide(void);
void as_taskbar_release_on_exit(void);
void as_taskbar_release_with_policy(BOOL restore_on_exit);

/* Keep Explorer's auto-hide tray from revealing over the Dock while we own it. */
void as_taskbar_suppress_tick(void);
void as_taskbar_on_taskbar_created(void);

#endif
