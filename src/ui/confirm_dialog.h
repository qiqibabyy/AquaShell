#ifndef AQUASHELL_UI_CONFIRM_DIALOG_H
#define AQUASHELL_UI_CONFIRM_DIALOG_H

#include "../native/win32_common.h"

typedef void (*AsConfirmCallback)(void *ctx);

/* Custom rounded Acrylic confirmation sheet (PRD A10, B2) */
BOOL as_confirm_dialog_show(HINSTANCE instance, HWND owner,
    const wchar_t *title, const wchar_t *message, const wchar_t *ok_text,
    BOOL danger, const wchar_t *asset_icon,
    UINT dpi, BOOL dark,
    AsConfirmCallback on_ok, void *ctx);

void as_confirm_dialog_close(void);
BOOL as_confirm_dialog_is_open(void);
BOOL as_confirm_dialog_selftest(HINSTANCE instance, HWND owner, UINT dpi, BOOL dark);

#endif
