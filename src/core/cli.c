#include "cli.h"
#include <stdlib.h>
#include <wchar.h>

AsCliOptions as_cli_parse(int argc, const wchar_t *const *argv)
{
    AsCliOptions opts = {0};
    if (!argv || argc <= 1) return opts;

    for (int i = 1; i < argc; i++) {
        const wchar_t *arg = argv[i];
        if (!arg || !arg[0]) continue;
        if (!_wcsicmp(arg, L"--quit")) {
            opts.quit = TRUE;
        } else if (!_wcsicmp(arg, L"--recover")) {
            opts.recover = TRUE;
        } else if (!_wcsicmp(arg, L"--restart-explorer")) {
            opts.restart_explorer = TRUE;
        } else if (!_wcsicmp(arg, L"--selftest")) {
            opts.self_test = TRUE;
        } else if (!_wcsicmp(arg, L"--selftest-notes")) {
            opts.self_test_notes = TRUE;
        } else if (!_wcsicmp(arg, L"--selftest-quick-look")) {
            opts.self_test_quick_look = TRUE;
        } else if (!_wcsicmp(arg, L"--autostart")) {
            opts.autostart = TRUE;
        } else if (!_wcsicmp(arg, L"--watchdog")) {
            if (i + 1 < argc && argv[i + 1] && argv[i + 1][0]) {
                wchar_t *endp = NULL;
                unsigned long pid = wcstoul(argv[i + 1], &endp, 10);
                if (endp != argv[i + 1] && *endp == 0 && pid > 0) {
                    opts.watchdog = TRUE;
                    opts.watchdog_pid = (DWORD)pid;
                    i++;
                } else {
                    opts.unknown_arg = TRUE;
                }
            } else {
                opts.unknown_arg = TRUE;
            }
        } else if (!_wcsicmp(arg, L"--panel-control-center") || !_wcsicmp(arg, L"--panel-calendar")) {
            BOOL is_cc = (_wcsicmp(arg, L"--panel-control-center") == 0);
            if (is_cc) opts.panel_control_center = TRUE;
            else opts.panel_calendar = TRUE;
            if (i + 2 < argc && argv[i + 1] && argv[i + 2]) {
                opts.panel_anchor.x = (LONG)wcstol(argv[i + 1], NULL, 10);
                opts.panel_anchor.y = (LONG)wcstol(argv[i + 2], NULL, 10);
                i += 2;
            }
        } else if (!_wcsicmp(arg, L"--panel-launchpad") || !_wcsicmp(arg, L"--panel-spotlight")) {
            if (!_wcsicmp(arg, L"--panel-launchpad")) opts.panel_launchpad = TRUE;
            else opts.panel_spotlight = TRUE;
            if (i + 2 < argc && argv[i + 1] && argv[i + 2] &&
                argv[i + 1][0] != L'-' && argv[i + 2][0] != L'-') {
                opts.panel_anchor.x = (LONG)wcstol(argv[i + 1], NULL, 10);
                opts.panel_anchor.y = (LONG)wcstol(argv[i + 2], NULL, 10);
                i += 2;
                if (i + 1 < argc && argv[i + 1] && argv[i + 1][0] && argv[i + 1][0] != L'-') {
                    unsigned long long raw_hwnd = wcstoull(argv[i + 1], NULL, 16);
                    opts.panel_prev_hwnd = (HWND)(uintptr_t)raw_hwnd;
                    i++;
                }
            }
        } else if (!_wcsicmp(arg, L"--panel-settings")) {
            opts.panel_settings = TRUE;
            if (i + 1 < argc && argv[i + 1] && argv[i + 1][0] && argv[i + 1][0] != L'-') {
                WideCharToMultiByte(CP_UTF8, 0, argv[i + 1], -1,
                    opts.panel_settings_page, (int)sizeof(opts.panel_settings_page), NULL, NULL);
                opts.panel_settings_page[sizeof(opts.panel_settings_page) - 1] = 0;
                i++;
            }
        } else {
            opts.unknown_arg = TRUE;
        }
    }
    return opts;
}
