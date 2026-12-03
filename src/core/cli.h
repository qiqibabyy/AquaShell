#ifndef AQUASHELL_CORE_CLI_H
#define AQUASHELL_CORE_CLI_H

#include "../native/win32_common.h"

typedef struct {
    BOOL quit;
    BOOL recover;
    BOOL restart_explorer;
    BOOL self_test;
    BOOL self_test_notes;
    BOOL self_test_quick_look;
    BOOL autostart;
    BOOL watchdog;
    DWORD watchdog_pid;
    BOOL panel_control_center;
    BOOL panel_calendar;
    BOOL panel_launchpad;
    BOOL panel_spotlight;
    BOOL panel_settings;
    char panel_settings_page[24];
    POINT panel_anchor;
    HWND panel_prev_hwnd;
    BOOL unknown_arg;
} AsCliOptions;

AsCliOptions as_cli_parse(int argc, const wchar_t *const *argv);

#endif
