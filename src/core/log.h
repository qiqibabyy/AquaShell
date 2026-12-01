#ifndef AQUASHELL_CORE_LOG_H
#define AQUASHELL_CORE_LOG_H

#include "../native/win32_common.h"

#ifdef __cplusplus
extern "C" {
#endif

void as_log_init(void);
void as_log_shutdown(void);

void as_log_info(const char *fmt, ...);
void as_log_warn(const char *fmt, ...);
void as_log_error(const char *fmt, ...);

/* Unit-testable path/username redaction: turns C:\Users\<name>\... into %USERPROFILE%\... */
void as_log_redact_utf8(const char *input, char *out, size_t out_cap);

#ifdef __cplusplus
}
#endif

#endif
