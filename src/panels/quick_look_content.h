#ifndef AQUASHELL_QUICK_LOOK_CONTENT_H
#define AQUASHELL_QUICK_LOOK_CONTENT_H

#include <stdint.h>
#include <windows.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum as_ql_kind {
    AS_QL_INFO,
    AS_QL_IMAGE,
    AS_QL_TEXT,
    AS_QL_PDF,
    AS_QL_DIRECTORY,
    AS_QL_ARCHIVE,
} as_ql_kind;

typedef struct as_ql_directory_item {
    wchar_t name[MAX_PATH];
    BOOL directory;
    uint64_t file_size;
    FILETIME modified;
} as_ql_directory_item;

typedef struct as_ql_content {
    as_ql_kind kind;
    uint64_t file_size;
    FILETIME modified;
    BOOL directory;
    BOOL truncated;
    UINT width, height, stride;
    INT page_index, page_count;
    BYTE *pixels; /* Premultiplied BGRA, top row first. */
    wchar_t *text;
    const wchar_t *message;
    as_ql_directory_item *items;
    UINT item_count;
} as_ql_content;

typedef BOOL (*as_ql_cancel_fn)(void *context);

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
/* Handle the internal PDF worker mode before initializing the shell. */
BOOL as_ql_pdf_worker_dispatch(int argc, const wchar_t *const *argv, int *exit_code);
void as_ql_content_free(as_ql_content *content);

#ifdef __cplusplus
}
#endif

#endif
