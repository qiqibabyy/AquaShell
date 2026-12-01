#ifndef AQUASHELL_APPS_JUMPLIST_H
#define AQUASHELL_APPS_JUMPLIST_H

#include "../core/config.h"
#include "../render/render.h"

#ifdef __cplusplus
extern "C" {
#endif

enum { AS_JUMP_MAX_GROUPS = 10, AS_JUMP_MAX_ENTRIES = 48 };

typedef struct {
    wchar_t label[260];
    wchar_t tooltip[260];
    const AsBitmap *icon;
    BOOL available;
    BOOL separator;
    unsigned group;
} AsJumpEntry;

typedef struct AsJumpList AsJumpList;

/* Async refresh. Return a retained cache hit, if any. A successful worker posts
   msg to notify with token in wParam. Retrieve the current result with lookup. */
AsJumpList *as_jump_list_request(HWND notify, UINT msg, UINT_PTR token, const wchar_t *appid,
    const wchar_t *exe, const wchar_t *shortcut, AsJumpListMethod method, int per_group, UINT dpi);
AsJumpList *as_jump_list_lookup(UINT_PTR token);
void as_jump_list_release(AsJumpList *list);
void as_jump_list_clear(void);
int as_jump_list_count(const AsJumpList *list);
const AsJumpEntry *as_jump_list_entry(const AsJumpList *list, int index);
const wchar_t *as_jump_list_group(const AsJumpList *list, unsigned group);
BOOL as_jump_list_execute_async(AsJumpList *list, int index, HWND notify, UINT msg);
BOOL as_jump_list_selftest(const wchar_t *directory);

#ifdef __cplusplus
}
#endif

#endif
