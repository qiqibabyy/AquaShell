#ifndef AQUASHELL_QUICK_LOOK_CONTENT_H
#define AQUASHELL_QUICK_LOOK_CONTENT_H

#include <stdint.h>
#include <windows.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum as_ql_kind {
    AS_QL_INFO = 0,
    AS_QL_IMAGE = 1,
    AS_QL_TEXT = 2,
    AS_QL_PDF = 3,
    AS_QL_DIRECTORY = 4,
    AS_QL_ARCHIVE = 5,
    AS_QL_AUDIO = 6,
    AS_QL_VIDEO = 7,
    AS_QL_FONT = 8,
} as_ql_kind;

typedef struct as_ql_image_frame {
    BYTE *pixels; /* Premultiplied BGRA, top row first. */
    UINT delay_ms;
} as_ql_image_frame;

typedef struct as_ql_directory_item {
    wchar_t name[MAX_PATH];
    BOOL directory;
    BOOL can_preview;
    uint64_t file_size;
    uint64_t compressed_size;
    FILETIME modified;
} as_ql_directory_item;

typedef struct as_ql_content {
    as_ql_kind kind;
    uint64_t file_size;
    FILETIME created;
    FILETIME modified;
    BOOL directory;
    BOOL truncated;
    BOOL has_alpha;
    BOOL is_table;
    BOOL prefer_shell_preview;
    wchar_t table_delimiter;

    /* 图像 / PDF / 视频首帧尺寸与像素 */
    UINT width, height, stride;
    UINT source_width, source_height;
    INT page_index, page_count;
    BYTE *pixels; /* Premultiplied BGRA, top row first. */

    /* 动图多帧（frame_count > 1 时启用，frames[0].pixels == pixels 或独立持有） */
    as_ql_image_frame *frames;
    UINT frame_count;

    /* 信息卡片 / 音频封面的 Shell 缩略图或大图标 */
    BYTE *thumb_pixels;
    UINT thumb_width, thumb_height, thumb_stride;

    /* 文本内容与回退提示 */
    wchar_t *text;
    const wchar_t *message;

    /* 目录与压缩包列表 */
    as_ql_directory_item *items;
    UINT item_count;
    UINT dir_folder_count;
    UINT dir_file_count;
    uint64_t total_dir_bytes;

    /* 系统元数据 */
    wchar_t type_name[96];
    wchar_t default_app[96];

    /* 字体预览（内存加载，不锁磁盘原文件） */
    wchar_t font_family[128];
    BYTE *font_bytes;
    DWORD font_size;
} as_ql_content;

typedef BOOL (*as_ql_cancel_fn)(void *context);

/* 查询文件扩展名对应的预览大类（纯函数，不访问磁盘） */
as_ql_kind as_ql_classify_path(const wchar_t *path);

/* Decode on a background thread with no preexisting STA initialization.
   The destination must be empty. Release a successful result after display.
   Ordinary decode errors return file metadata and a display message. */
BOOL as_ql_decode(const wchar_t *path, UINT width, UINT height, INT page_index, as_ql_content *out);
/* The callback runs on the decoding thread. A cancelled PDF, directory or archive returns FALSE. */
BOOL as_ql_decode_cancellable(const wchar_t *path, UINT width, UINT height, INT page_index,
    as_ql_content *out, as_ql_cancel_fn check_cancelled, void *cancel_context);
/* The panel isolates the system PDF renderer from its Direct2D window targets. */
BOOL as_ql_decode_for_panel(const wchar_t *path, UINT width, UINT height, INT page_index,
    as_ql_content *out, as_ql_cancel_fn check_cancelled, void *cancel_context);
/* 直接在内存中预览 ZIP 压缩包内的单个小文件（文本或图片，不落盘） */
BOOL as_ql_decode_zip_entry(const wchar_t *zip_path, const wchar_t *entry_name,
    UINT width, UINT height, as_ql_content *out);
/* 使用内存字体数据渲染多字号中英文样张（PBGRA，调用方用 free() 释放） */
BYTE *as_ql_render_font_specimen(const as_ql_content *content, UINT width, UINT height,
    BOOL dark, UINT dpi, UINT *out_stride);
/* Handle the internal PDF worker mode before initializing the shell. */
BOOL as_ql_pdf_worker_dispatch(int argc, const wchar_t *const *argv, int *exit_code);
void as_ql_content_free(as_ql_content *content);

#ifdef __cplusplus
}
#endif

#endif
