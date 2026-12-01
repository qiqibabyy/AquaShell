#ifndef AQUASHELL_SHELL_INSTANCE_H
#define AQUASHELL_SHELL_INSTANCE_H

#include "../native/win32_common.h"

typedef enum {
    AS_INSTANCE_ACQUIRED = 0,
    AS_INSTANCE_SECOND_LAUNCH,
    AS_INSTANCE_CONFLICT_WPF,
    AS_INSTANCE_CONFLICT_PREVIEW,
    AS_INSTANCE_ERROR
} AsInstanceStatus;

typedef struct {
    HANDLE mutex;
    HANDLE quit_event;
    HANDLE activate_event;
    BOOL owns_mutex;
} AsInstanceHandles;

int as_instance_signal_quit(void);
void as_instance_wait_exit_briefly(DWORD timeout_ms);
AsInstanceStatus as_instance_acquire(BOOL self_test, AsInstanceHandles *out);
void as_instance_release(AsInstanceHandles *handles);

#endif
