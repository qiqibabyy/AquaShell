#ifndef AQUASHELL_APPS_SHORTCUT_READER_H
#define AQUASHELL_APPS_SHORTCUT_READER_H

#include "../native/win32_common.h"

typedef struct {
    wchar_t lnk_path[AS_PATH_CAP];
    wchar_t target[AS_PATH_CAP];
    wchar_t args[256];
    wchar_t working_dir[AS_PATH_CAP];
    wchar_t aumid[160];
} AsShortcutInfo;

/* Must be called on an STA-initialized COM thread */
BOOL as_shortcut_read_lnk(const wchar_t *lnk_path, AsShortcutInfo *out_info);

/* Reads PE FileDescription or falls back to file stem without extension */
void as_shortcut_friendly_exe_name(const wchar_t *exe_path, wchar_t *out_name, size_t cap);

#endif
