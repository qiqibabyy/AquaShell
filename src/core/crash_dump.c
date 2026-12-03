#include "crash_dump.h"
#include "paths.h"
#include <dbghelp.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

typedef BOOL (WINAPI *MiniDumpWriteDumpFn)(
    HANDLE hProcess,
    DWORD ProcessId,
    HANDLE hFile,
    MINIDUMP_TYPE DumpType,
    PMINIDUMP_EXCEPTION_INFORMATION ExceptionParam,
    PMINIDUMP_USER_STREAM_INFORMATION UserStreamParam,
    PMINIDUMP_CALLBACK_INFORMATION CallbackParam);

typedef struct {
    const wchar_t *path;
    EXCEPTION_POINTERS *exception_info;
    DWORD thread_id;
    BOOL ok;
} DumpWriteTask;

typedef struct {
    wchar_t name[MAX_PATH];
    ULONGLONG mtime;
} DumpFileEntry;

static volatile LONG g_dump_in_progress = 0;

BOOL as_crash_dump_build_path(const wchar_t *dir, const SYSTEMTIME *local_time, DWORD pid,
    wchar_t *out, size_t cap)
{
    if (!dir || !dir[0] || !local_time || !out || cap == 0) return FALSE;
    size_t len = wcslen(dir);
    while (len > 0 && (dir[len - 1] == L'\\' || dir[len - 1] == L'/')) len--;
    if (len == 0) return FALSE;

    int n = swprintf(out, cap, L"%.*ls\\crash-%04u%02u%02u-%02u%02u%02u-pid%lu.dmp",
        (int)len, dir,
        (unsigned)local_time->wYear,
        (unsigned)local_time->wMonth,
        (unsigned)local_time->wDay,
        (unsigned)local_time->wHour,
        (unsigned)local_time->wMinute,
        (unsigned)local_time->wSecond,
        (unsigned long)pid);
    return n > 0 && (size_t)n < cap;
}

int as_crash_dump_prune(const wchar_t *dir, int keep_max)
{
    if (!dir || !dir[0] || keep_max < 0) return 0;

    wchar_t pattern[AS_PATH_CAP];
    if (swprintf(pattern, ARRAYSIZE(pattern), L"%ls\\crash-*.dmp", dir) <= 0) return 0;

    DumpFileEntry entries[64];
    int count = 0;

    WIN32_FIND_DATAW fd = {0};
    HANDLE hfind = FindFirstFileW(pattern, &fd);
    if (hfind == INVALID_HANDLE_VALUE) return 0;

    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        if (count >= (int)ARRAYSIZE(entries)) break;
        lstrcpynW(entries[count].name, fd.cFileName, ARRAYSIZE(entries[count].name));
        ULARGE_INTEGER ui;
        ui.LowPart = fd.ftLastWriteTime.dwLowDateTime;
        ui.HighPart = fd.ftLastWriteTime.dwHighDateTime;
        entries[count].mtime = ui.QuadPart;
        count++;
    } while (FindNextFileW(hfind, &fd));
    FindClose(hfind);

    if (count <= keep_max) return 0;

    /* Sort newest first (mtime descending, then filename descending as tie-breaker). */
    for (int i = 0; i < count; i++) {
        for (int j = i + 1; j < count; j++) {
            BOOL swap = (entries[j].mtime > entries[i].mtime) ||
                (entries[j].mtime == entries[i].mtime && _wcsicmp(entries[j].name, entries[i].name) > 0);
            if (swap) {
                DumpFileEntry tmp = entries[i];
                entries[i] = entries[j];
                entries[j] = tmp;
            }
        }
    }

    int deleted = 0;
    for (int i = keep_max; i < count; i++) {
        wchar_t full[AS_PATH_CAP];
        if (swprintf(full, ARRAYSIZE(full), L"%ls\\%ls", dir, entries[i].name) > 0 && DeleteFileW(full)) {
            deleted++;
        }
    }
    return deleted;
}

static BOOL write_dump_impl(const wchar_t *path, EXCEPTION_POINTERS *exception_info, DWORD thread_id)
{
    if (!path || !path[0]) return FALSE;

    HMODULE dbghelp = LoadLibraryExW(L"dbghelp.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!dbghelp) dbghelp = LoadLibraryW(L"dbghelp.dll");
    if (!dbghelp) return FALSE;

    MiniDumpWriteDumpFn write_dump = (MiniDumpWriteDumpFn)(void *)GetProcAddress(dbghelp, "MiniDumpWriteDump");
    if (!write_dump) {
        FreeLibrary(dbghelp);
        return FALSE;
    }

    HANDLE file = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ, NULL,
        CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) {
        FreeLibrary(dbghelp);
        return FALSE;
    }

    MINIDUMP_EXCEPTION_INFORMATION mei;
    MINIDUMP_EXCEPTION_INFORMATION *mei_ptr = NULL;
    if (exception_info) {
        mei.ThreadId = thread_id;
        mei.ExceptionPointers = exception_info;
        mei.ClientPointers = FALSE;
        mei_ptr = &mei;
    }

    DWORD dump_type = (DWORD)(MiniDumpNormal | MiniDumpWithThreadInfo | MiniDumpWithUnloadedModules);
    BOOL ok = write_dump(GetCurrentProcess(), GetCurrentProcessId(), file,
        (MINIDUMP_TYPE)dump_type, mei_ptr, NULL, NULL);

    CloseHandle(file);
    FreeLibrary(dbghelp);

    if (!ok) {
        DeleteFileW(path);
    }
    return ok;
}

static DWORD WINAPI dump_worker_proc(LPVOID param)
{
    DumpWriteTask *task = (DumpWriteTask *)param;
    if (!task) return 0;
    task->ok = write_dump_impl(task->path, task->exception_info, task->thread_id);
    return 0;
}

BOOL as_crash_dump_write_to_path(const wchar_t *path, EXCEPTION_POINTERS *exception_info)
{
    if (!path || !path[0]) return FALSE;

    DWORD thread_id = GetCurrentThreadId();
    BOOL stack_overflow = exception_info && exception_info->ExceptionRecord &&
        exception_info->ExceptionRecord->ExceptionCode == EXCEPTION_STACK_OVERFLOW;

    if (stack_overflow) {
        /* Avoid running MiniDumpWriteDump on an exhausted thread stack. */
        DumpWriteTask task = { path, exception_info, thread_id, FALSE };
        HANDLE worker = CreateThread(NULL, 0, dump_worker_proc, &task, 0, NULL);
        if (worker) {
            WaitForSingleObject(worker, 10000);
            CloseHandle(worker);
            return task.ok;
        }
        return FALSE;
    }

    return write_dump_impl(path, exception_info, thread_id);
}

BOOL as_crash_dump_write(EXCEPTION_POINTERS *exception_info, wchar_t *out_path, size_t out_cap)
{
    if (out_path && out_cap > 0) out_path[0] = 0;

    if (InterlockedCompareExchange(&g_dump_in_progress, 1, 0) != 0) {
        return FALSE;
    }

    BOOL ok = FALSE;
    wchar_t log_dir[AS_PATH_CAP];
    wchar_t dump_path[AS_PATH_CAP];
    if (as_paths_log_dir(log_dir, ARRAYSIZE(log_dir), TRUE)) {
        SYSTEMTIME st = {0};
        GetLocalTime(&st);
        if (as_crash_dump_build_path(log_dir, &st, GetCurrentProcessId(), dump_path, ARRAYSIZE(dump_path))) {
            ok = as_crash_dump_write_to_path(dump_path, exception_info);
            if (ok) {
                as_crash_dump_prune(log_dir, AS_CRASH_DUMP_MAX_FILES);
                if (out_path && out_cap > 0) {
                    lstrcpynW(out_path, dump_path, (int)out_cap);
                }
            }
        }
    }

    InterlockedExchange(&g_dump_in_progress, 0);
    return ok;
}
