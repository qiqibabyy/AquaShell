#ifndef AS_QUICK_LOOK_TRIGGER_H
#define AS_QUICK_LOOK_TRIGGER_H

#include <windows.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Start and stop on the shell UI thread. The keyboard hook has its own pump. */
BOOL as_quick_look_trigger_start(HINSTANCE instance);
void as_quick_look_trigger_stop(void);

#ifdef __cplusplus
}
#endif

#endif
