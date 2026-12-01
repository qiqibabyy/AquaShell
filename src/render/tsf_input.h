#ifndef AQUASHELL_RENDER_TSF_INPUT_H
#define AQUASHELL_RENDER_TSF_INPUT_H

#include "../native/win32_common.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct AsTsfInput AsTsfInput;

typedef void (*AsTsfTextChangedCallback)(void *ctx);
typedef void (*AsTsfGetRectsCallback)(void *ctx, RECT *out_caret_screen, RECT *out_box_screen);

/* Native Windows Text Services Framework (TSF) ITextStoreACP host for custom D2D/DComp search boxes.
   Gracefully degrades (returns non-NULL with as_tsf_is_active()==FALSE) if TSF is unavailable,
   allowing callers to fall back to IMM32 seamlessly. */
AsTsfInput *as_tsf_create(
    HWND hwnd,
    wchar_t *text_buf,
    size_t text_cap,
    AsTsfTextChangedCallback on_changed,
    AsTsfGetRectsCallback get_rects,
    void *ctx);

void as_tsf_destroy(AsTsfInput *tsf);

BOOL as_tsf_is_active(const AsTsfInput *tsf);
BOOL as_tsf_is_composing(const AsTsfInput *tsf);
void as_tsf_get_selection(const AsTsfInput *tsf, int *out_start, int *out_end);
void as_tsf_get_composition(const AsTsfInput *tsf, int *out_start, int *out_end);

void as_tsf_on_focus(AsTsfInput *tsf, BOOL focused);
void as_tsf_notify_app_edit(AsTsfInput *tsf, int edit_start, int old_end, int new_end, int sel_start, int sel_end);
void as_tsf_notify_selection(AsTsfInput *tsf, int sel_start, int sel_end);
void as_tsf_notify_layout_changed(AsTsfInput *tsf);

#ifdef __cplusplus
}
#endif

#endif
