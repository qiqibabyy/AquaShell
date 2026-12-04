#ifndef AQUASHELL_UI_DOCK_DROP_H
#define AQUASHELL_UI_DOCK_DROP_H

#include "../native/win32_common.h"
#include "../apps/pin_resolve.h"

typedef enum {
    AS_DOCK_DROP_REJECT = 0,
    AS_DOCK_DROP_PIN,
    AS_DOCK_DROP_DUPLICATE,
    AS_DOCK_DROP_OPEN_WITH,
    AS_DOCK_DROP_FULL,
    AS_DOCK_DROP_TRASH,
    AS_DOCK_DROP_FOLDER_MOVE,
    AS_DOCK_DROP_FOLDER_COPY
} AsDockDropAction;

typedef struct {
    AsDockDropAction action;
    wchar_t app_name[128];   /* Target app, folder, or Trash label for DROPDESCRIPTION */
} AsDockDropFeedback;

/* client_pt (-1, -1) with no items means the drag left the Dock */
typedef void (*AsDockDragOverCallback)(POINT client_pt, const AsPinCandidate *items, int count,
    DWORD key_state, DWORD allowed, AsDockDropFeedback *out, void *ctx);
typedef void (*AsDockDropCallback)(const AsPinCandidate *items, int count, POINT client_pt,
    AsDockDropAction action, void *ctx);

/* Any file, folder or shortcut path can be pinned (PRD A8, task A1 3.3) */
BOOL as_dock_drop_is_droppable_path(const wchar_t *path);
/* LINK, then COPY; never MOVE so a pin drop can never relocate the user's files */
DWORD as_dock_drop_pick_effect(DWORD allowed);
/* Picks the OLE drop effect appropriate for a resolved Dock action (Trash/Folder allow MOVE/COPY) */
DWORD as_dock_drop_pick_effect_for_action(AsDockDropAction action, DWORD allowed);

/* Reads Shell item lists, then file paths, then web addresses from an IDataObject; STA thread */
int as_dock_drop_collect(void *data_object, AsPinCandidate *out, int cap);
/* Test data objects: kind 0 = Shell item list, 1 = file paths only, 2 = web address only */
void *as_dock_drop_make_test_object(int kind, const wchar_t *const *items, int count, const wchar_t *title);
void as_dock_drop_release_object(void *data_object);

BOOL as_dock_drop_register(HWND hwnd, AsDockDropCallback on_drop, AsDockDragOverCallback on_drag_over, void *ctx);
void as_dock_drop_revoke(HWND hwnd);
/* IDropTarget* of the registered Dock target, for the in-process self-test */
void *as_dock_drop_registered_target(void);

#endif
