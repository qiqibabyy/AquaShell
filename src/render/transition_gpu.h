#ifndef AQUASHELL_RENDER_TRANSITION_GPU_H
#define AQUASHELL_RENDER_TRANSITION_GPU_H

#include "../native/win32_common.h"

#ifdef __cplusplus
extern "C" {
#endif

enum { AS_TRANSITION_MAX_ROWS = 48 };

typedef struct AsTransitionGpu AsTransitionGpu;
typedef struct AsTransitionTexture AsTransitionTexture;

typedef struct {
    float left;
    float right;
    float y;
    float v;
} AsTransitionRow;

typedef struct {
    AsTransitionRow rows[AS_TRANSITION_MAX_ROWS + 1];
    int row_count;          /* 2 .. AS_TRANSITION_MAX_ROWS + 1 */
    BOOL horizontal;        /* TRUE: slices are vertical columns (left=top, right=bottom, y=x, v=u) */
    float opacity;          /* 0..1 */
    float corner_radius;    /* physical px */
    float border_alpha;     /* 0..1 subtle macOS window rim */
} AsTransitionMesh;

/* Create/reuse a DirectComposition + D3D11 swap-chain renderer bound to overlay_hwnd. */
AsTransitionGpu *as_transition_gpu_create(HWND overlay_hwnd);
void as_transition_gpu_destroy(AsTransitionGpu *gpu);
void as_transition_gpu_release_pipeline(void);

/* Ensure swap chain matches the overlay window client size (only called on transition begin). */
BOOL as_transition_gpu_resize(AsTransitionGpu *gpu, int width_px, int height_px);

/* Render one frame of the transition mesh with GPU mipmap filtering & SDF rounded AA. */
BOOL as_transition_gpu_render(AsTransitionGpu *gpu, const AsTransitionTexture *tex,
    const AsTransitionMesh *mesh);

/* Present a fully transparent frame before hiding the overlay so no stale frame flashes. */
void as_transition_gpu_clear(AsTransitionGpu *gpu);

/* Capture a visible window's visual bounds into a mipmapped GPU texture. */
AsTransitionTexture *as_transition_tex_capture(HWND target, RECT visual_bounds,
    BOOL allow_screen_fallback);

/* Create a refined macOS-style frosted card texture (protected windows / uncached restores). */
AsTransitionTexture *as_transition_tex_placeholder(int width_px, int height_px, BOOL dark);

void as_transition_tex_destroy(AsTransitionTexture *tex);

#ifdef __cplusplus
}
#endif

#endif
