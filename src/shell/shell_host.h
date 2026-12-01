#ifndef AQUASHELL_SHELL_SHELL_HOST_H
#define AQUASHELL_SHELL_SHELL_HOST_H

#include "../native/win32_common.h"
#include "../core/cli.h"
#include "instance.h"

int as_shell_run(HINSTANCE instance, const AsCliOptions *cli, const AsInstanceHandles *ipc);

#endif
