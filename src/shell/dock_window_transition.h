#ifndef AQUASHELL_SHELL_DOCK_WINDOW_TRANSITION_H
#define AQUASHELL_SHELL_DOCK_WINDOW_TRANSITION_H

#include "../core/config.h"

typedef enum {
    AS_DOCK_TRANSITION_OPEN,
    AS_DOCK_TRANSITION_RESTORE,
    AS_DOCK_TRANSITION_MINIMIZE
} AsDockTransitionKind;

/* The icon rectangle and target window bounds are in physical screen pixels. */
BOOL as_dock_transition_begin(HWND target, RECT dock_icon, AsDockTransitionKind kind, AsDockWindowAnimation style);
BOOL as_dock_transition_active(void);
void as_dock_transition_step(double now_sec);
void as_dock_transition_finish(void);
void as_dock_transition_shutdown(void);
BOOL as_dock_transition_selftest(HINSTANCE instance);

#endif
