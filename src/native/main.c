#include "win32_common.h"
#include <ole2.h>
#include <shellapi.h>
#include "../core/cli.h"
#include "../core/log.h"
#include "../core/config.h"
#include "../core/autostart.h"
#include "../core/recovery.h"
#include "../core/watchdog.h"
#include "../shell/appbar.h"
#include "../shell/instance.h"
#include "../shell/shell_host.h"
#include "../panels/control_center.h"
#include "../panels/calendar_panel.h"
#include "../panels/launchpad_panel.h"
#include "../panels/spotlight_panel.h"
#include "../panels/settings_panel.h"
#include "../panels/notes_panel.h"

static LONG WINAPI emergency_exception_filter(EXCEPTION_POINTERS *info)
{
    DWORD code = (info && info->ExceptionRecord) ? info->ExceptionRecord->ExceptionCode : 0;
    as_log_error("Unhandled SEH exception 0x%08lX; running in-process desktop recovery", (unsigned long)code);
    as_appbar_remove_all();
    as_recovery_restore();
    return EXCEPTION_CONTINUE_SEARCH;
}

static BOOL WINAPI emergency_ctrl_handler(DWORD type)
{
    if (type == CTRL_C_EVENT || type == CTRL_BREAK_EVENT || type == CTRL_CLOSE_EVENT ||
        type == CTRL_LOGOFF_EVENT || type == CTRL_SHUTDOWN_EVENT) {
        as_log_warn("Console/session control event %lu; restoring taskbar", (unsigned long)type);
        as_appbar_remove_all();
        as_recovery_restore();
    }
    return FALSE;
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE previous, PWSTR command, int show)
{
    (void)previous;
    (void)command;
    (void)show;

    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    as_log_init();

    int argc = 0;
    wchar_t **argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    AsCliOptions cli = as_cli_parse(argc, (const wchar_t *const *)argv);
    if (argv) LocalFree(argv);

    if (cli.self_test_notes) {
        HRESULT hr = OleInitialize(NULL);
        BOOL ok = as_notes_panel_selftest(instance, FALSE);
        if (SUCCEEDED(hr)) OleUninitialize();
        as_log_info("AquaShell Notes self-test: %s", ok ? "pass" : "fail");
        as_log_shutdown();
        return ok ? 0 : 104;
    }

    /* Lightweight out-of-process crash watchdog (~1 MB RAM, no COM/GPU/UI) */
    if (cli.watchdog) {
        return as_watchdog_run_main(cli.watchdog_pid);
    }

    /* On-demand native popover panels (exit cleanly on dismiss, 0 residual RAM) */
    if (cli.panel_control_center) {
        HRESULT hr = OleInitialize(NULL);
        int rc = as_panel_control_center_run(instance, cli.panel_anchor);
        if (SUCCEEDED(hr)) OleUninitialize();
        as_log_shutdown();
        return rc;
    }
    if (cli.panel_calendar) {
        HRESULT hr = OleInitialize(NULL);
        int rc = as_panel_calendar_run(instance, cli.panel_anchor);
        if (SUCCEEDED(hr)) OleUninitialize();
        as_log_shutdown();
        return rc;
    }
    if (cli.panel_launchpad) {
        HRESULT hr = OleInitialize(NULL);
        int rc = as_panel_launchpad_run(instance, cli.panel_anchor, cli.panel_prev_hwnd);
        if (SUCCEEDED(hr)) OleUninitialize();
        as_log_shutdown();
        return rc;
    }
    if (cli.panel_spotlight) {
        HRESULT hr = OleInitialize(NULL);
        int rc = as_panel_spotlight_run(instance, cli.panel_anchor, cli.panel_prev_hwnd);
        if (SUCCEEDED(hr)) OleUninitialize();
        as_log_shutdown();
        return rc;
    }

    if (cli.panel_settings) {
        HRESULT hr = OleInitialize(NULL);
        int rc = as_panel_settings_run(instance, cli.panel_settings_page);
        if (SUCCEEDED(hr)) OleUninitialize();
        as_log_shutdown();
        return rc;
    }

    if (cli.quit) {
        return as_instance_signal_quit();
    }

    if (cli.recover) {
        as_instance_signal_quit();
        as_instance_wait_exit_briefly(2000);
        return as_recovery_run_cli(cli.restart_explorer) ? 0 : 1;
    }

    AsInstanceHandles ipc = {0};
    AsInstanceStatus status = as_instance_acquire(cli.self_test, &ipc);
    if (status == AS_INSTANCE_SECOND_LAUNCH) {
        return 0;
    }
    if (status == AS_INSTANCE_CONFLICT_WPF || status == AS_INSTANCE_CONFLICT_PREVIEW) {
        as_log_warn("Refused startup due to conflicting shell instance (status=%d)", (int)status);
        if (!cli.autostart && !cli.self_test) {
            const wchar_t *msg = (status == AS_INSTANCE_CONFLICT_WPF)
                ? L"检测到旧版 WPF AquaShell 正在运行。\n同一时刻只允许一个壳层管理桌面，请先退出运行中的 AquaShell。"
                : L"检测到 AquaShell-NativePreview 正在运行。\n同一时刻只允许一个壳层管理桌面，请先退出预览版。";
            MessageBoxW(NULL, msg, L"AquaShell", MB_OK | MB_ICONWARNING);
        }
        return 2;
    }
    if (status != AS_INSTANCE_ACQUIRED) {
        return 1;
    }

    SetUnhandledExceptionFilter(emergency_exception_filter);
    SetConsoleCtrlHandler(emergency_ctrl_handler, TRUE);
    as_config_store_init(cli.self_test);
    as_autostart_sync(as_config_store_get()->general.start_on_boot, cli.self_test);

    if (!cli.self_test) {
        as_watchdog_start();
    }

    HRESULT com_hr = OleInitialize(NULL);
    int exit_code = as_shell_run(instance, &cli, &ipc);
    if (SUCCEEDED(com_hr)) OleUninitialize();

    as_config_store_shutdown();
    as_watchdog_stop();
    as_instance_release(&ipc);
    as_log_info("AquaShell exited cleanly (code=%d)", exit_code);
    as_log_shutdown();
    return exit_code;
}
