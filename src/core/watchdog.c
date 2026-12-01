#include "watchdog.h"
#include "paths.h"
#include "recovery.h"
#include "log.h"
#include <stdio.h>
#include <wchar.h>

static HANDLE g_clean_exit_event = NULL;
static HANDLE g_heartbeat_event = NULL;
static HANDLE g_watchdog_proc = NULL;

static void build_event_names(DWORD pid, wchar_t *clean_buf, size_t clean_cap,
    wchar_t *hb_buf, size_t hb_cap)
{
    const wchar_t *tag = as_paths_has_data_override() ? L"Test" : L"Live";
    swprintf(clean_buf, clean_cap, L"Local\\AquaShell.WD.Clean.%ls.%lu", tag, (unsigned long)pid);
    swprintf(hb_buf, hb_cap, L"Local\\AquaShell.WD.Beat.%ls.%lu", tag, (unsigned long)pid);
}

BOOL as_watchdog_start(void)
{
    if (g_clean_exit_event) return TRUE;

    DWORD self_pid = GetCurrentProcessId();
    wchar_t clean_name[128], hb_name[128];
    build_event_names(self_pid, clean_name, ARRAYSIZE(clean_name), hb_name, ARRAYSIZE(hb_name));

    g_clean_exit_event = CreateEventW(NULL, TRUE, FALSE, clean_name);
    g_heartbeat_event = CreateEventW(NULL, FALSE, FALSE, hb_name);
    if (!g_clean_exit_event || !g_heartbeat_event) {
        as_watchdog_stop();
        return FALSE;
    }

    wchar_t exe_path[AS_PATH_CAP];
    if (!as_paths_exe_file(exe_path, ARRAYSIZE(exe_path))) {
        as_watchdog_stop();
        return FALSE;
    }

    wchar_t cmd_line[AS_PATH_CAP + 64];
    if (swprintf(cmd_line, ARRAYSIZE(cmd_line), L"\"%ls\" --watchdog %lu", exe_path, (unsigned long)self_pid) <= 0) {
        as_watchdog_stop();
        return FALSE;
    }

    STARTUPINFOW si = {0};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi = {0};

    BOOL spawned = CreateProcessW(
        exe_path,
        cmd_line,
        NULL,
        NULL,
        FALSE,
        CREATE_NO_WINDOW,
        NULL,
        NULL,
        &si,
        &pi);
    if (!spawned) {
        as_log_warn("Could not spawn crash watchdog (err=%lu)", (unsigned long)GetLastError());
        return FALSE;
    }

    CloseHandle(pi.hThread);
    g_watchdog_proc = pi.hProcess;
    as_log_info("Crash watchdog started (watchdogPid=%lu)", (unsigned long)pi.dwProcessId);
    return TRUE;
}

void as_watchdog_heartbeat(void)
{
    if (g_heartbeat_event) {
        SetEvent(g_heartbeat_event);
    }
}

void as_watchdog_signal_clean_exit(void)
{
    if (g_clean_exit_event) {
        SetEvent(g_clean_exit_event);
    }
}

void as_watchdog_stop(void)
{
    as_watchdog_signal_clean_exit();

    if (g_watchdog_proc) {
        WaitForSingleObject(g_watchdog_proc, 500);
        CloseHandle(g_watchdog_proc);
        g_watchdog_proc = NULL;
    }
    if (g_heartbeat_event) {
        CloseHandle(g_heartbeat_event);
        g_heartbeat_event = NULL;
    }
    if (g_clean_exit_event) {
        CloseHandle(g_clean_exit_event);
        g_clean_exit_event = NULL;
    }
}

int as_watchdog_run_main(DWORD core_pid)
{
    if (core_pid == 0) return 1;

    HANDLE core_proc = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, core_pid);
    if (!core_proc) {
        /* Core vanished before watchdog attached; recover if pending state exists */
        if (as_recovery_has_pending()) {
            as_log_warn("Watchdog found core pid=%lu already gone with pending taskbar state; recovering",
                (unsigned long)core_pid);
            as_recovery_run_cli(FALSE);
        }
        return 0;
    }

    wchar_t clean_name[128], hb_name[128];
    build_event_names(core_pid, clean_name, ARRAYSIZE(clean_name), hb_name, ARRAYSIZE(hb_name));

    HANDLE clean_evt = OpenEventW(SYNCHRONIZE, FALSE, clean_name);
    HANDLE hb_evt = OpenEventW(SYNCHRONIZE, FALSE, hb_name);

    HANDLE handles[3];
    DWORD count = 0;
    handles[count++] = core_proc;
    DWORD clean_idx = 0xFFFFFFFFu;
    DWORD hb_idx = 0xFFFFFFFFu;

    if (clean_evt) {
        clean_idx = count;
        handles[count++] = clean_evt;
    }
    if (hb_evt) {
        hb_idx = count;
        handles[count++] = hb_evt;
    }

    BOOL clean_shutdown = FALSE;
    for (;;) {
        /* Sleep in kernel with 0% CPU until process exits, clean-exit signals, or heartbeat pulses */
        DWORD res = WaitForMultipleObjects(count, handles, FALSE, 10000);
        if (clean_idx != 0xFFFFFFFFu && res == WAIT_OBJECT_0 + clean_idx) {
            clean_shutdown = TRUE;
            break;
        }
        if (res == WAIT_OBJECT_0) {
            /* Core process exited — double-check if clean_evt was set simultaneously */
            if (clean_evt && WaitForSingleObject(clean_evt, 0) == WAIT_OBJECT_0) {
                clean_shutdown = TRUE;
            }
            break;
        }
        if (hb_idx != 0xFFFFFFFFu && res == WAIT_OBJECT_0 + hb_idx) {
            continue;
        }
        if (res == WAIT_TIMEOUT) {
            continue;
        }
        /* Wait error */
        break;
    }

    if (hb_evt) CloseHandle(hb_evt);
    if (clean_evt) CloseHandle(clean_evt);
    CloseHandle(core_proc);

    if (!clean_shutdown) {
        as_log_warn("Core pid=%lu exited without clean flag; executing automatic desktop recovery",
            (unsigned long)core_pid);
        as_recovery_run_cli(FALSE);
    }

    return 0;
}
