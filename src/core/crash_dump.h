#ifndef AQUASHELL_CORE_CRASH_DUMP_H
#define AQUASHELL_CORE_CRASH_DUMP_H

#include "../native/win32_common.h"

#ifdef __cplusplus
extern "C" {
#endif

enum {
    AS_CRASH_DUMP_MAX_FILES = 5
};

/* Build "<dir>\\crash-YYYYMMDD-HHMMSS-pid<pid>.dmp". */
BOOL as_crash_dump_build_path(const wchar_t *dir, const SYSTEMTIME *local_time, DWORD pid,
    wchar_t *out, size_t cap);

/* Keep at most keep_max newest crash-*.dmp files in dir; returns deleted count. */
int as_crash_dump_prune(const wchar_t *dir, int keep_max);

/* Dynamically load system dbghelp.dll and write a minidump to path. */
BOOL as_crash_dump_write_to_path(const wchar_t *path, EXCEPTION_POINTERS *exception_info);

/* Write a minidump into the AquaShell logs directory and prune older dumps. */
BOOL as_crash_dump_write(EXCEPTION_POINTERS *exception_info, wchar_t *out_path, size_t out_cap);

#ifdef __cplusplus
}
#endif

#endif
