#ifndef AQUASHELL_QUICK_LOOK_HOST_H
#define AQUASHELL_QUICK_LOOK_HOST_H

#include <windows.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct AsQlShellHost AsQlShellHost;

/* 检查该扩展名是否在系统注册了可用的 IPreviewHandler（例如 Microsoft Word / Excel / PowerPoint） */
BOOL as_ql_host_supported(const wchar_t *path);

/* 在父窗口 parent 的 stage_rc 区域创建并挂载系统 IPreviewHandler（须在 UI STA 线程调用）。
   优先通过内存只读流初始化，绝不锁定原文件；失败返回 NULL 以便面板回退纯原生渲染。 */
AsQlShellHost *as_ql_host_create(HWND parent, RECT stage_rc, const wchar_t *path, HWND restore_focus);

/* 跟随窗口缩放或全屏调整内嵌预览器区域 */
void as_ql_host_resize(AsQlShellHost *host, RECT stage_rc);

/* 立即卸载预览器、释放流与宿主子窗口 */
void as_ql_host_destroy(AsQlShellHost *host);

#ifdef __cplusplus
}
#endif

#endif
