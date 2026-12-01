#include "instance.h"
#include "../core/paths.h"

static const wchar_t k_main_mutex[]       = L"Local\\AquaShell";
static const wchar_t k_quit_event[]       = L"Local\\AquaShell.Native.Quit";
static const wchar_t k_activate_event[]   = L"Local\\AquaShell.Native.Activate";

static const wchar_t k_selftest_mutex[]   = L"Local\\AquaShell.SelfTest";
static const wchar_t k_selftest_quit[]    = L"Local\\AquaShell.SelfTest.Quit";
static const wchar_t k_selftest_act[]     = L"Local\\AquaShell.SelfTest.Activate";

static const wchar_t k_wpf_mutex[]        = L"Local\\AquaShell.SingleInstance";
static const wchar_t k_wpf_quit_event[]   = L"Local\\AquaShell.Quit";
static const wchar_t k_preview_mutex[]    = L"Local\\AquaShell.NativePreview";

static BOOL named_mutex_exists(const wchar_t *name)
{
    HANDLE existing = OpenMutexW(SYNCHRONIZE, FALSE, name);
    if (existing) {
        CloseHandle(existing);
        return TRUE;
    }
    return GetLastError() == ERROR_ACCESS_DENIED;
}

static BOOL named_event_exists(const wchar_t *name)
{
    HANDLE existing = OpenEventW(SYNCHRONIZE, FALSE, name);
    if (existing) {
        CloseHandle(existing);
        return TRUE;
    }
    return GetLastError() == ERROR_ACCESS_DENIED;
}

int as_instance_signal_quit(void)
{
    const wchar_t *quit_name = as_paths_has_data_override() ? k_selftest_quit : k_quit_event;
    HANDLE event = OpenEventW(EVENT_MODIFY_STATE, FALSE, quit_name);
    if (!event && quit_name != k_quit_event) {
        event = OpenEventW(EVENT_MODIFY_STATE, FALSE, k_quit_event);
    }
    if (!event) {
        return GetLastError() == ERROR_FILE_NOT_FOUND ? 0 : 1;
    }
    BOOL posted = SetEvent(event);
    CloseHandle(event);
    return posted ? 0 : 1;
}

void as_instance_wait_exit_briefly(DWORD timeout_ms)
{
    HANDLE existing = OpenMutexW(SYNCHRONIZE, FALSE, k_main_mutex);
    if (!existing) return;
    WaitForSingleObject(existing, timeout_ms);
    CloseHandle(existing);
}

AsInstanceStatus as_instance_acquire(BOOL self_test, AsInstanceHandles *out)
{
    if (!out) return AS_INSTANCE_ERROR;
    *out = (AsInstanceHandles){0};

    BOOL isolated = self_test || as_paths_has_data_override();
    const wchar_t *mutex_name = isolated ? k_selftest_mutex : k_main_mutex;
    const wchar_t *quit_name  = isolated ? k_selftest_quit  : k_quit_event;
    const wchar_t *act_name   = isolated ? k_selftest_act   : k_activate_event;

    HANDLE mutex = CreateMutexW(NULL, TRUE, mutex_name);
    if (!mutex) return AS_INSTANCE_ERROR;

    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(mutex);
        if (self_test) return AS_INSTANCE_ERROR;
        HANDLE activate = OpenEventW(EVENT_MODIFY_STATE, FALSE, act_name);
        if (activate) {
            SetEvent(activate);
            CloseHandle(activate);
        }
        return AS_INSTANCE_SECOND_LAUNCH;
    }

    if (!isolated) {
        if (named_mutex_exists(k_wpf_mutex) || named_event_exists(k_wpf_quit_event)) {
            ReleaseMutex(mutex);
            CloseHandle(mutex);
            return AS_INSTANCE_CONFLICT_WPF;
        }
        if (named_mutex_exists(k_preview_mutex)) {
            ReleaseMutex(mutex);
            CloseHandle(mutex);
            return AS_INSTANCE_CONFLICT_PREVIEW;
        }
    }

    HANDLE quit_ev = CreateEventW(NULL, FALSE, FALSE, quit_name);
    HANDLE act_ev  = CreateEventW(NULL, FALSE, FALSE, act_name);
    if (!quit_ev || !act_ev) {
        if (quit_ev) CloseHandle(quit_ev);
        if (act_ev) CloseHandle(act_ev);
        ReleaseMutex(mutex);
        CloseHandle(mutex);
        return AS_INSTANCE_ERROR;
    }

    out->mutex = mutex;
    out->quit_event = quit_ev;
    out->activate_event = act_ev;
    out->owns_mutex = TRUE;
    return AS_INSTANCE_ACQUIRED;
}

void as_instance_release(AsInstanceHandles *handles)
{
    if (!handles) return;
    if (handles->activate_event) {
        CloseHandle(handles->activate_event);
        handles->activate_event = NULL;
    }
    if (handles->quit_event) {
        CloseHandle(handles->quit_event);
        handles->quit_event = NULL;
    }
    if (handles->mutex) {
        if (handles->owns_mutex) ReleaseMutex(handles->mutex);
        CloseHandle(handles->mutex);
        handles->mutex = NULL;
        handles->owns_mutex = FALSE;
    }
}
