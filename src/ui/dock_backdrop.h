#ifndef AQUASHELL_UI_DOCK_BACKDROP_H
#define AQUASHELL_UI_DOCK_BACKDROP_H

#include "../native/win32_common.h"
#include "../render/render.h"

/* Blur-behind window under the Dock plate (plan A). The Dock HWND spans the whole
   bottom of the screen, so the accent lives on this plate-sized window instead.
   want == FALSE destroys the window. Returns FALSE when the accent was rejected. */
BOOL as_dock_backdrop_sync(HWND dock, BOOL want, BOOL visible, RECT screen_rc, int radius_px,
    const AsBackdropSpec *spec);
/* Puts the backdrop directly below the Dock again (after the Dock re-asserted HWND_TOPMOST). */
void as_dock_backdrop_restack(HWND dock);
void as_dock_backdrop_destroy(void);
HWND as_dock_backdrop_hwnd(void);
BOOL as_dock_backdrop_rect(RECT *out_screen_rc);

#endif
