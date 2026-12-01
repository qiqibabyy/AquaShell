#ifndef AQUASHELL_APPS_PIN_RESOLVE_SHELL_H
#define AQUASHELL_APPS_PIN_RESOLVE_SHELL_H

#include "pin_resolve.h"
#include <shobjidl.h>

/* Classifies one Shell item into a Dock pin candidate; STA thread only */
BOOL as_pin_resolve_item(IShellItem *item, AsPinCandidate *out);

#endif
