#ifndef AQUASHELL_UI_POPUP_MENU_H
#define AQUASHELL_UI_POPUP_MENU_H

#include "../native/win32_common.h"

enum {
    AS_MAX_POPUP_MENU_ITEMS = 40
};

typedef struct {
    wchar_t text[160];
    wchar_t hint[64];
    int command_id;
    BOOL enabled;
    BOOL checked;
    BOOL bold;
    BOOL danger;
    BOOL separator;
} AsMenuEntry;

typedef void (*AsPopupSelectCallback)(int command_id, void *ctx);
typedef void (*AsPopupDismissCallback)(void *ctx);

/* Custom rounded Acrylic D2D/DComp context menu (PRD A7) */
BOOL as_popup_menu_show(HINSTANCE instance, HWND owner,
    const AsMenuEntry *entries, int count,
    POINT anchor_phys, BOOL above, BOOL center_x,
    UINT dpi, BOOL dark,
    AsPopupSelectCallback on_select,
    AsPopupDismissCallback on_dismiss,
    void *ctx);

void as_popup_menu_close(void);
BOOL as_popup_menu_is_open(void);
BOOL as_popup_menu_selftest(HINSTANCE instance, HWND owner, UINT dpi, BOOL dark);

#endif
