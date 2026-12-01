#ifndef AQUASHELL_UI_SURFACE_ENV_H
#define AQUASHELL_UI_SURFACE_ENV_H

#include "surface_style.h"

typedef enum {
    AS_SURFACE_SLOT_MENUBAR = 0,
    AS_SURFACE_SLOT_DOCK = 1,
    AS_SURFACE_SLOT_COUNT
} AsSurfaceSlot;

/* Reads transparency, high contrast, battery saver and accent colour; backdrop_luma is left unknown. */
void as_surface_env_query(AsSurfaceEnv *env, BOOL dark_theme);

/* Caller owns the HBITMAP. This is a Shell thumbnail query and should run on an STA worker. */
HBITMAP as_surface_wallpaper_thumbnail(HMONITOR monitor);

/* Samples the wallpaper under screen_region on a background thread, then posts
   msg(wParam = slot) to notify_hwnd. force re-samples even if the region is unchanged. */
void as_surface_env_request_luma(AsSurfaceSlot slot, RECT screen_region, HWND notify_hwnd, UINT msg, BOOL force);
float as_surface_env_luma(AsSurfaceSlot slot);   /* < 0 until a sample has finished */
void as_surface_env_shutdown(void);

#endif
