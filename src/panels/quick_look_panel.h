#ifndef AQUASHELL_QUICK_LOOK_PANEL_H
#define AQUASHELL_QUICK_LOOK_PANEL_H

#include "../native/win32_common.h"

#ifdef __cplusplus
extern "C" {
#endif

#define AS_QUICK_LOOK_PANEL_CLASS L"AquaShell.QuickLook"

void as_quick_look_show(HWND source, const wchar_t *path);
void as_quick_look_close(void);
void as_quick_look_open_file(void);
void as_quick_look_open_path(const wchar_t *path);
BOOL as_quick_look_navigation_key(UINT key);
enum {
    AS_QL_CAP_ZOOM = 1 << 0,
    AS_QL_CAP_ROTATE = 1 << 1,
    AS_QL_CAP_PLAY = 1 << 2,
    AS_QL_CAP_BACK = 1 << 3,
};

/* 预览期扩展快捷键（缩放、旋转、全屏、音视频播控、返回上级等） */
BOOL as_quick_look_command_key(UINT key, BOOL ctrl_down);
/* Safe to read from the keyboard hook thread. The remaining API is UI-thread only. */
HWND as_quick_look_source(void);
LONG as_quick_look_active_caps(void);
BOOL as_quick_look_panel_selftest(HWND source);

#ifdef __cplusplus
}
#endif

#endif
