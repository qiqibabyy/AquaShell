#ifndef AQUASHELL_APPS_LOGIN_ITEMS_H
#define AQUASHELL_APPS_LOGIN_ITEMS_H

#include "../native/win32_common.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    wchar_t target[AS_PATH_CAP], exe[AS_PATH_CAP], args[AS_PATH_CAP];
    wchar_t working_dir[AS_PATH_CAP], aumid[160];
} AsLoginItem;

typedef enum { AS_LOGIN_UNAVAILABLE, AS_LOGIN_OFF, AS_LOGIN_OWNED, AS_LOGIN_EXTERNAL } AsLoginState;
AsLoginState as_login_item_query(const AsLoginItem *item);
BOOL as_login_item_set(const AsLoginItem *item, BOOL enabled);
BOOL as_login_item_selftest(const wchar_t *directory);

#ifdef __cplusplus
}
#endif

#endif
