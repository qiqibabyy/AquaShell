#ifndef AQUASHELL_RENDER_HOST_BACKDROP_H
#define AQUASHELL_RENDER_HOST_BACKDROP_H

#include "../native/win32_common.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct AsHostBackdrop AsHostBackdrop;

/* Windows.UI.Composition HostBackdropBrush clipped to an anti-aliased rounded rectangle. The window
   needs WS_EX_NOREDIRECTIONBITMAP. Main thread only; NULL when the system cannot provide it. */
BOOL as_host_backdrop_available(void);
AsHostBackdrop *as_host_backdrop_create(HWND hwnd);
BOOL as_host_backdrop_resize(AsHostBackdrop *hb, float w, float h, float radius);
void as_host_backdrop_destroy(AsHostBackdrop *hb);

#ifdef __cplusplus
}
#endif

#endif
