#ifndef AQUASHELL_PANELS_CALENDAR_PANEL_H
#define AQUASHELL_PANELS_CALENDAR_PANEL_H

#include "../native/win32_common.h"

#define AS_CALENDAR_PANEL_CLASS L"AquaShell.Calendar"

int as_panel_calendar_run(HINSTANCE instance, POINT anchor_phys);
BOOL as_panel_calendar_selftest(HINSTANCE instance, UINT dpi, BOOL dark);

#endif
