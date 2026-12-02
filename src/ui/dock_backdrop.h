#ifndef AQUASHELL_UI_DOCK_BACKDROP_H
#define AQUASHELL_UI_DOCK_BACKDROP_H

#include "../native/win32_common.h"
#include "../render/render.h"
#include "../render/host_backdrop.h"

typedef struct {
    HWND hwnd;
    AsHostBackdrop *host;       /* NULL: legacy accent blur clipped by region */
    RECT rect;
    int radius;
    BOOL shown;
    int accent_state;
    AsColor gradient;
    BOOL dark;
} AsRoundedBackdrop;

/* A click-through, clipped blur window directly below a shell surface. Zero-initialize before use. */
BOOL as_rounded_backdrop_sync(AsRoundedBackdrop *bg, HWND front, BOOL want, BOOL visible, RECT screen_rc,
    int radius_px, const AsBackdropSpec *spec);
void as_rounded_backdrop_restack(AsRoundedBackdrop *bg, HWND front);
void as_rounded_backdrop_destroy(AsRoundedBackdrop *bg);
BOOL as_rounded_backdrop_rect(const AsRoundedBackdrop *bg, RECT *out_screen_rc);

#endif
