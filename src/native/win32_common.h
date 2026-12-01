#ifndef AQUASHELL_NATIVE_WIN32_COMMON_H
#define AQUASHELL_NATIVE_WIN32_COMMON_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif

#include <windows.h>
#include <stddef.h>

#ifndef DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2
#define DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 ((DPI_AWARENESS_CONTEXT)-4)
#endif

enum { AS_PATH_CAP = 1024 };

static inline int as_dpi_scale(int logical_px, UINT dpi)
{
    UINT effective = dpi ? dpi : USER_DEFAULT_SCREEN_DPI;
    return MulDiv(logical_px, (int)effective, USER_DEFAULT_SCREEN_DPI);
}

#endif
