#ifndef AQUASHELL_CORE_AUTOSTART_H
#define AQUASHELL_CORE_AUTOSTART_H

#include "../native/win32_common.h"

BOOL as_autostart_build_command(const wchar_t *exe_path, wchar_t *out_cmd, size_t cap);
BOOL as_autostart_is_enabled(void);
BOOL as_autostart_sync(BOOL enable, BOOL skip_registry_write);

#endif
