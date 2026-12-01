#include "log.h"
#include "paths.h"
#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

enum {
    AS_LOG_MAX_FILE_BYTES = 2 * 1024 * 1024, /* 2 MB per daily file cap */
    AS_LOG_RETENTION_DAYS = 7
};

static SRWLOCK g_log_lock = SRWLOCK_INIT;
static BOOL g_cleaned_once = FALSE;

static int ascii_strncasecmp(const char *a, const char *b, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        unsigned char ca = (unsigned char)a[i];
        unsigned char cb = (unsigned char)b[i];
        if (!ca || !cb) return (int)ca - (int)cb;
        int da = tolower(ca) - tolower(cb);
        if (da != 0) return da;
    }
    return 0;
}

void as_log_redact_utf8(const char *input, char *out, size_t out_cap)
{
    if (!out || out_cap == 0) return;
    out[0] = 0;
    if (!input) return;

    size_t w = 0;
    const char *p = input;
    while (*p && w + 1 < out_cap) {
        /* Match <Drive>:\Users\<name>\ or <Drive>:/Users/<name>/ */
        if (isalpha((unsigned char)p[0]) && p[1] == ':' &&
            (p[2] == '\\' || p[2] == '/') &&
            ascii_strncasecmp(p + 3, "users", 5) == 0 &&
            (p[8] == '\\' || p[8] == '/')) {
            char sep = p[2];
            const char *user_start = p + 9;
            const char *user_end = user_start;
            while (*user_end && *user_end != '\\' && *user_end != '/' &&
                   *user_end != '"' && *user_end != ' ' && *user_end != '\r' && *user_end != '\n') {
                user_end++;
            }
            if (user_end > user_start) {
                const char *token = "%USERPROFILE%";
                size_t tlen = strlen(token);
                if (w + tlen + 1 >= out_cap) break;
                memcpy(out + w, token, tlen);
                w += tlen;
                if (*user_end == '\\' || *user_end == '/') {
                    if (w + 1 < out_cap) out[w++] = sep;
                    p = user_end + 1;
                } else {
                    p = user_end;
                }
                continue;
            }
        }
        out[w++] = *p++;
    }
    out[w] = 0;
}

static ULONGLONG systemtime_to_ticks(const SYSTEMTIME *st)
{
    FILETIME ft = {0};
    if (!SystemTimeToFileTime(st, &ft)) return 0;
    ULARGE_INTEGER ui;
    ui.LowPart = ft.dwLowDateTime;
    ui.HighPart = ft.dwHighDateTime;
    return ui.QuadPart;
}

static void prune_old_logs_locked(const wchar_t *log_dir, const SYSTEMTIME *now_utc)
{
    ULONGLONG now_ticks = systemtime_to_ticks(now_utc);
    if (now_ticks == 0) return;
    const ULONGLONG retention_ticks = (ULONGLONG)AS_LOG_RETENTION_DAYS * 24ULL * 3600ULL * 10000000ULL;

    wchar_t pattern[AS_PATH_CAP];
    if (swprintf(pattern, ARRAYSIZE(pattern), L"%ls\\aquashell-*.log*", log_dir) <= 0) return;

    WIN32_FIND_DATAW fd = {0};
    HANDLE hfind = FindFirstFileW(pattern, &fd);
    if (hfind == INVALID_HANDLE_VALUE) return;

    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        ULARGE_INTEGER ftime;
        ftime.LowPart = fd.ftLastWriteTime.dwLowDateTime;
        ftime.HighPart = fd.ftLastWriteTime.dwHighDateTime;
        if (now_ticks > ftime.QuadPart && (now_ticks - ftime.QuadPart) > retention_ticks) {
            wchar_t full[AS_PATH_CAP];
            if (swprintf(full, ARRAYSIZE(full), L"%ls\\%ls", log_dir, fd.cFileName) > 0) {
                DeleteFileW(full);
            }
        }
    } while (FindNextFileW(hfind, &fd));

    FindClose(hfind);
}

static void rotate_if_oversize_locked(const wchar_t *file_path)
{
    WIN32_FILE_ATTRIBUTE_DATA fad = {0};
    if (!GetFileAttributesExW(file_path, GetFileExInfoStandard, &fad)) return;
    if (fad.nFileSizeHigh == 0 && fad.nFileSizeLow < AS_LOG_MAX_FILE_BYTES) return;

    wchar_t rot1[AS_PATH_CAP], rot2[AS_PATH_CAP];
    if (swprintf(rot1, ARRAYSIZE(rot1), L"%ls.1", file_path) <= 0) return;
    if (swprintf(rot2, ARRAYSIZE(rot2), L"%ls.2", file_path) <= 0) return;

    MoveFileExW(rot1, rot2, MOVEFILE_REPLACE_EXISTING);
    MoveFileExW(file_path, rot1, MOVEFILE_REPLACE_EXISTING);
}

static void write_log_v(const char *level, const char *fmt, va_list args)
{
    if (!fmt) return;

    char raw_msg[1536];
    int formatted = vsnprintf(raw_msg, sizeof(raw_msg), fmt, args);
    if (formatted < 0) return;
    raw_msg[sizeof(raw_msg) - 1] = 0;

    char clean_msg[1536];
    as_log_redact_utf8(raw_msg, clean_msg, sizeof(clean_msg));

    SYSTEMTIME local_now = {0}, utc_now = {0};
    GetLocalTime(&local_now);
    GetSystemTime(&utc_now);

    char line[1792];
    int line_len = snprintf(
        line, sizeof(line),
        "%02u:%02u:%02u.%03u [%s] [pid:%lu tid:%lu] %s\r\n",
        (unsigned)local_now.wHour,
        (unsigned)local_now.wMinute,
        (unsigned)local_now.wSecond,
        (unsigned)local_now.wMilliseconds,
        level,
        (unsigned long)GetCurrentProcessId(),
        (unsigned long)GetCurrentThreadId(),
        clean_msg);
    if (line_len <= 0) return;
    if ((size_t)line_len >= sizeof(line)) line_len = (int)(sizeof(line) - 1);

    AcquireSRWLockExclusive(&g_log_lock);

    wchar_t log_dir[AS_PATH_CAP];
    if (as_paths_log_dir(log_dir, ARRAYSIZE(log_dir), TRUE)) {
        if (!g_cleaned_once) {
            g_cleaned_once = TRUE;
            prune_old_logs_locked(log_dir, &utc_now);
        }

        wchar_t log_file[AS_PATH_CAP];
        if (swprintf(log_file, ARRAYSIZE(log_file), L"%ls\\aquashell-%04u%02u%02u.log",
                log_dir,
                (unsigned)local_now.wYear,
                (unsigned)local_now.wMonth,
                (unsigned)local_now.wDay) > 0) {
            rotate_if_oversize_locked(log_file);

            HANDLE h = CreateFileW(
                log_file,
                FILE_APPEND_DATA,
                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                NULL,
                OPEN_ALWAYS,
                FILE_ATTRIBUTE_NORMAL,
                NULL);
            if (h != INVALID_HANDLE_VALUE) {
                DWORD written = 0;
                WriteFile(h, line, (DWORD)line_len, &written, NULL);
                CloseHandle(h);
            }
        }
    }

    ReleaseSRWLockExclusive(&g_log_lock);
}

void as_log_init(void)
{
    g_cleaned_once = FALSE;
}

void as_log_shutdown(void)
{
}

void as_log_info(const char *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    write_log_v("INFO", fmt, args);
    va_end(args);
}

void as_log_warn(const char *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    write_log_v("WARN", fmt, args);
    va_end(args);
}

void as_log_error(const char *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    write_log_v("ERROR", fmt, args);
    va_end(args);
}
