#ifndef AQUASHELL_UI_POPUP_MENU_H
#define AQUASHELL_UI_POPUP_MENU_H

#include "../native/win32_common.h"

enum {
    AS_MAX_POPUP_MENU_ITEMS = 80
};

typedef struct AsBitmap AsBitmap;

typedef struct {
    wchar_t text[160];
    wchar_t hint[64];
    int command_id;
    BOOL enabled;
    BOOL checked;
    BOOL bold;
    BOOL danger;
    BOOL separator;
    BOOL header;
    const AsBitmap *icon;
    int submenu_id;
    wchar_t tooltip[260];
    int unavailable_command_id;
} AsMenuEntry;

typedef struct {
    int id;
    const AsMenuEntry *entries;
    int count;
} AsMenuSubmenu;

typedef enum {
    AS_POPUP_ALIGN_LEFT = 0,
    AS_POPUP_ALIGN_CENTER = 1,
    AS_POPUP_ALIGN_RIGHT = 2
} AsPopupAlignX;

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

/* Menus copy entry data. The caller keeps the referenced bitmaps alive until dismissal. */
BOOL as_popup_menu_show_with_submenus(HINSTANCE instance, HWND owner,
    const AsMenuEntry *entries, int count, const AsMenuSubmenu *submenus, int submenu_count,
    POINT anchor_phys, BOOL above, BOOL center_x, UINT dpi, BOOL dark,
    AsPopupSelectCallback on_select, AsPopupDismissCallback on_dismiss, void *ctx);

BOOL as_popup_menu_show_with_submenus_ex(HINSTANCE instance, HWND owner,
    const AsMenuEntry *entries, int count, const AsMenuSubmenu *submenus, int submenu_count,
    POINT anchor_phys, BOOL above, AsPopupAlignX align_x, UINT dpi, BOOL dark,
    AsPopupSelectCallback on_select, AsPopupDismissCallback on_dismiss, void *ctx);

/* Replace the root rows without dismissing the menu or replacing its callbacks. */
BOOL as_popup_menu_replace_entries(const AsMenuEntry *entries, int count);

void as_popup_menu_close(void);
BOOL as_popup_menu_is_open(void);
BOOL as_popup_menu_selftest(HINSTANCE instance, HWND owner, UINT dpi, BOOL dark);

#endif
