#ifndef AQUASHELL_UI_DOCK_DROP_H
#define AQUASHELL_UI_DOCK_DROP_H

#include "../native/win32_common.h"

typedef void (*AsDockFilesDropCallback)(const wchar_t *const *paths, int count, POINT client_pt, void *ctx);
typedef void (*AsDockDragOverCallback)(POINT client_pt, void *ctx);

/* Unit-testable extension filter: only .exe and .lnk files are pinnable via drag-and-drop (PRD A8) */
BOOL as_dock_drop_is_droppable_path(const wchar_t *path);

BOOL as_dock_drop_register(HWND hwnd, AsDockFilesDropCallback on_drop, AsDockDragOverCallback on_drag_over, void *ctx);
void as_dock_drop_revoke(HWND hwnd);

#endif
