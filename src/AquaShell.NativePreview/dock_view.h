#ifndef AQUASHELL_NATIVE_DOCK_VIEW_H
#define AQUASHELL_NATIVE_DOCK_VIEW_H

#include <windows.h>

typedef struct {
    const wchar_t *label;
    const wchar_t *target;
    const wchar_t *panel;
    const wchar_t *asset;
    const wchar_t *cache_key;
    const wchar_t *icon_file;
    int icon_index;
    HWND window;
    BOOL separator_before;
} DockItem;

BOOL dock_view_init(const DockItem *items, int count);
HICON dock_view_art_icon(const wchar_t *asset);
void dock_view_set_items(const DockItem *items, int count);
void dock_view_layout(HWND window, const RECT *work, UINT dpi, BOOL dark, BOOL animations);
void dock_view_paint(HWND window);
void dock_view_move(HWND window, int x, int y);
void dock_view_leave(HWND window);
void dock_view_tick(HWND window);
int dock_view_hit(int x, int y);
void dock_view_shutdown(void);
BOOL dock_view_check_hover(HWND window);

enum { dock_animation_timer = 2 };

#endif
