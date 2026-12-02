#ifndef AQUASHELL_SHELL_HOTKEYS_H
#define AQUASHELL_SHELL_HOTKEYS_H

#include "../native/win32_common.h"

#ifdef __cplusplus
extern "C" {
#endif

enum {
    AS_HOTKEY_ID_SPOTLIGHT = 0xA001,
    AS_HOTKEY_ID_LAUNCHPAD = 0xA002,
    AS_HOTKEY_ID_NOTES = 0xA003
};

/* Parses "Alt+Space", "Ctrl+Alt+L", "Win+F2", etc. Requires >= 1 modifier and a valid VK. */
BOOL as_hotkey_parse(const char *combo, UINT *out_mods, UINT *out_vk);

/* Formats (mods, vk) into canonical string like "Alt+Space", "Ctrl+Alt+L". Rejects bare modifier keys. */
BOOL as_hotkey_format_vk(UINT mods, UINT vk, char *out_buf, size_t cap);

/* Registers Spotlight hotkey with PRD D1 fallback chain (preferred -> Ctrl+Space -> Alt+Q).
   Returns TRUE if any hotkey succeeded; writes the winning combo into out_active ("" on failure). */
BOOL as_hotkeys_register_spotlight(HWND hwnd, const char *preferred, char *out_active, size_t active_cap);

/* Registers Launchpad hotkey (optional, no fallback chain). */
BOOL as_hotkeys_register_launchpad(HWND hwnd, const char *combo, char *out_active, size_t active_cap);

/* Registers the Quick Note hotkey. A conflict leaves out_active empty. */
BOOL as_hotkeys_register_notes(HWND hwnd, const char *combo, char *out_active, size_t active_cap);

/* Rebinds exact combo (no fallback); if registration fails, restores fallback_old and returns FALSE. */
BOOL as_hotkeys_rebind_exact(HWND hwnd, int id, const char *new_combo,
    const char *fallback_old, char *out_active, size_t active_cap);

/* Unregisters all shell global hotkeys (PRD D-AC6: must be called on exit). */
void as_hotkeys_unregister_all(HWND hwnd);

#ifdef __cplusplus
}
#endif

#endif
