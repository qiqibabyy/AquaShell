#ifndef AQUASHELL_CORE_WATCHDOG_H
#define AQUASHELL_CORE_WATCHDOG_H

#include "../native/win32_common.h"

/* Core-side lifecycle */
BOOL as_watchdog_start(void);
void as_watchdog_heartbeat(void);
void as_watchdog_signal_clean_exit(void);
void as_watchdog_stop(void);

/* Watchdog child process entry (`AquaShell.exe --watchdog <pid>`) */
int as_watchdog_run_main(DWORD core_pid);

#endif
