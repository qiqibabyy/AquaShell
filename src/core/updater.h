#ifndef AQUASHELL_CORE_UPDATER_H
#define AQUASHELL_CORE_UPDATER_H

#include "../native/win32_common.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AS_UPDATE_REPO_HOST L"api.github.com"
#define AS_UPDATE_REPO_PATH L"/repos/qiqibabyy/AquaShell/releases/latest"
#define AS_UPDATE_RELEASE_FALLBACK_URL L"https://github.com/qiqibabyy/AquaShell/releases"

typedef enum {
    AS_UPD_IDLE = 0,
    AS_UPD_CHECKING,
    AS_UPD_UP_TO_DATE,
    AS_UPD_AVAILABLE,
    AS_UPD_DOWNLOADING,
    AS_UPD_VERIFYING,
    AS_UPD_APPLYING,
    AS_UPD_ERROR,
} AsUpdateState;

typedef struct {
    AsUpdateState state;
    BOOL has_update;
    BOOL asset_is_setup;
    wchar_t current_version[32];
    wchar_t latest_version[32];
    wchar_t release_title[128];
    wchar_t release_notes[1024];
    wchar_t html_url[256];
    wchar_t download_url[512];
    wchar_t sha256_url[512];
    wchar_t asset_name[128];
    uint64_t downloaded_bytes;
    uint64_t total_bytes;
    wchar_t error_message[160];
} AsUpdateInfo;

/* 纯逻辑函数（支持无头单元测试）：解析与比对语义化版本（忽略前导 v/V 与预发布后缀） */
BOOL as_updater_parse_version(const char *text, int out_parts[3]);
int as_updater_compare_version(const char *a, const char *b);
/* 解析 GitHub releases/latest JSON，提取版本号、更新说明及最佳下载资产（优先 Setup.exe，其次 portable.zip） */
BOOL as_updater_parse_github_release(const char *json, size_t json_len, const char *current_version, AsUpdateInfo *out);
/* 解析 .sha256 文本文件中的 64 位十六进制摘要 */
BOOL as_updater_parse_sha256_text(const char *text, size_t len, char out_hex[65]);
/* 计算本地文件的 SHA-256（小写 64 字符） */
BOOL as_updater_file_sha256(const wchar_t *path, char out_hex[65]);

/* 异步检查更新：完成后向 notify_hwnd 投递 notify_msg（允许 notify_hwnd 为 NULL） */
BOOL as_updater_check_async(HWND notify_hwnd, UINT notify_msg);
/* 异步下载、SHA-256 校验并启动自动覆盖升级（过程中多次投递 notify_msg 刷新进度） */
BOOL as_updater_download_and_apply_async(HWND notify_hwnd, UINT notify_msg);
/* 获取当前最新更新状态快照（线程安全） */
void as_updater_get_info(AsUpdateInfo *out);
/* 取消并清理通知句柄（窗口关闭前调用） */
void as_updater_detach_window(HWND notify_hwnd);

#ifdef __cplusplus
}
#endif

#endif
