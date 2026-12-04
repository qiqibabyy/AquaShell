#ifndef AQUASHELL_SHELL_MESSAGES_H
#define AQUASHELL_SHELL_MESSAGES_H

#include "../native/win32_common.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Central registry of WM_APP messages posted to the Shell host windows
 * (AquaShell.MenuBar / AquaShell.Dock).
 *
 * Numeric offsets are part of the cross-process IPC contract between
 * on-demand panel processes and the resident shell core; append new
 * messages at the end and do not renumber existing entries.
 *
 * Independent panel window message ranges (for reference):
 *   - Control Center window: WM_APP + 10..23
 *   - Launchpad window:      WM_APP + 40..59
 *   - Spotlight window:      WM_APP + 60..79
 *   - Settings window:       WM_APP + 80..99
 *   - Notes windows:         WM_APP + 0x320..
 */
typedef enum {
    AS_MSG_SHELL_FOREGROUND_CHANGED = WM_APP + 1,
    AS_MSG_SHELL_BARS_CHANGED       = WM_APP + 2,
    AS_MSG_SHELL_FULLSCREEN_CHECK   = WM_APP + 3,
    AS_MSG_SHELL_WINDOWS_DIRTY      = WM_APP + 4,
    AS_MSG_SHELL_LAUNCH_RESULT      = WM_APP + 5,
    AS_MSG_SHELL_TRASH_EMPTIED      = WM_APP + 6,
    AS_MSG_SHELL_AUDIO_SYNC         = WM_APP + 7,  /* Control Center -> Shell audio state sync */
    AS_MSG_SHELL_CATALOG_READY      = WM_APP + 8,
    AS_MSG_SHELL_FILE_INDEX_DONE    = WM_APP + 9,
    AS_MSG_SHELL_EXEC_CMD           = WM_APP + 10, /* Spotlight -> Shell execute command */
    /* WM_APP + 11..12 reserved */
    AS_MSG_SHELL_RELOAD_CONFIG      = WM_APP + 13, /* Settings -> Shell */
    AS_MSG_SHELL_RESCAN_CATALOG     = WM_APP + 14, /* Settings -> Shell */
    AS_MSG_SHELL_REBUILD_INDEX      = WM_APP + 15, /* Settings -> Shell */
    AS_MSG_SHELL_REPAIR_TASKBAR     = WM_APP + 16, /* wParam: 0=repair, 1=repair+explorer, 2=restore&exit */
    AS_MSG_SHELL_SUSPEND_HOTKEYS    = WM_APP + 17, /* wParam: 1=suspend during hotkey capture, 0=resume */
    AS_MSG_SHELL_REPAIR_DONE        = WM_APP + 18,
    AS_MSG_SHELL_TRAY_CHANGED       = WM_APP + 19,
    AS_MSG_SHELL_ATTENTION_CHANGED  = WM_APP + 20,
    AS_MSG_SHELL_JUMP_READY         = WM_APP + 21,
    AS_MSG_SHELL_JUMP_RESULT        = WM_APP + 22,
    AS_MSG_SHELL_SURFACE_LUMA       = WM_APP + 23,
    AS_MSG_SHELL_QUICK_STATE        = WM_APP + 24,
    AS_MSG_SHELL_SETTINGS_MENU      = WM_APP + 25, /* Control Center -> menu bar settings menu; wParam/lParam = fallback x/y */
    AS_MSG_SHELL_OPEN_NOTE          = WM_APP + 26,
    AS_MSG_SHELL_MENUBAR_OVERLAP    = WM_APP + 27,
    AS_MSG_SHELL_DESKTOP_ICONS      = WM_APP + 28,
    AS_MSG_SHELL_FILE_OP_DONE       = WM_APP + 29  /* wParam: 1=ok, 0=fail; lParam: heap wchar_t* dock_key */
} AsShellMessage;

#ifdef __cplusplus
}
#endif

#endif
