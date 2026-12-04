#ifndef AQUASHELL_QUICK_LOOK_SYNTAX_H
#define AQUASHELL_QUICK_LOOK_SYNTAX_H

#include <stddef.h>
#include <stdint.h>
#include <windows.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum AsQlTextViewKind {
    AS_QL_TEXT_PLAIN = 0,
    AS_QL_TEXT_CODE = 1,
    AS_QL_TEXT_MARKDOWN = 2,
    AS_QL_TEXT_TABLE = 3,
} AsQlTextViewKind;

typedef enum AsQlCodeLang {
    AS_QL_LANG_NONE = 0,
    AS_QL_LANG_C,
    AS_QL_LANG_JS,
    AS_QL_LANG_PY,
    AS_QL_LANG_RUST,
    AS_QL_LANG_ZIG,
    AS_QL_LANG_GO,
    AS_QL_LANG_JAVA,
    AS_QL_LANG_JSON,
    AS_QL_LANG_MARKUP,
    AS_QL_LANG_CSS,
    AS_QL_LANG_SQL,
    AS_QL_LANG_SHELL,
    AS_QL_LANG_CONFIG,
} AsQlCodeLang;

typedef enum AsQlTokenKind {
    AS_QL_TOK_PLAIN = 0,
    AS_QL_TOK_KEYWORD = 1,
    AS_QL_TOK_TYPE = 2,
    AS_QL_TOK_STRING = 3,
    AS_QL_TOK_NUMBER = 4,
    AS_QL_TOK_COMMENT = 5,
    AS_QL_TOK_PREPROC = 6,
    AS_QL_TOK_KEY = 7,
    AS_QL_TOK_PUNCT = 8,
} AsQlTokenKind;

typedef struct AsQlToken {
    uint16_t start;
    uint16_t len;
    uint8_t kind;
} AsQlToken;

typedef enum AsQlMdKind {
    AS_QL_MD_BLANK = 0,
    AS_QL_MD_PARAGRAPH = 1,
    AS_QL_MD_H1 = 2,
    AS_QL_MD_H2 = 3,
    AS_QL_MD_H3 = 4,
    AS_QL_MD_BULLET = 5,
    AS_QL_MD_ORDERED = 6,
    AS_QL_MD_QUOTE = 7,
    AS_QL_MD_CODE = 8,
    AS_QL_MD_RULE = 9,
} AsQlMdKind;

typedef struct AsQlMdLine {
    AsQlMdKind kind;
    int indent;
    wchar_t prefix[16];
    wchar_t text[512];
} AsQlMdLine;

/* 根据路径扩展名识别文本展示形态与编程语言 */
AsQlTextViewKind as_ql_detect_text_view(const wchar_t *path, AsQlCodeLang *out_lang, wchar_t *out_delimiter);
const wchar_t *as_ql_lang_display_name(AsQlCodeLang lang, const wchar_t *path);

/* 对单行代码做轻量词法切分；in_block_comment 跨行维护块注释状态 */
int as_ql_tokenize_line(const wchar_t *line, size_t len, AsQlCodeLang lang,
    BOOL *in_block_comment, AsQlToken *out_tokens, int max_tokens);

/* 解析单行 Markdown 为结构化显示块；in_fence 跨行维护围栏代码块状态 */
void as_ql_parse_markdown_line(const wchar_t *line, size_t len, BOOL *in_fence, AsQlMdLine *out);

/* 解析 CSV / TSV 单行（支持 RFC 4180 双引号转义） */
int as_ql_parse_table_row(const wchar_t *line, size_t len, wchar_t delimiter,
    wchar_t *scratch, size_t scratch_cap, const wchar_t **cells, int max_cells);

/* 从 TTF / OTF / TTC 二进制数据中提取字体族名称（不依赖系统注册表或文件句柄） */
BOOL as_ql_extract_font_family(const uint8_t *data, size_t size, wchar_t *out_family, size_t cap);

/* 计算不同内容形态下的 macOS 风格自适应窗口物理尺寸 */
SIZE as_ql_compute_ideal_window_size(int content_kind, UINT media_w, UINT media_h,
    RECT work_area, UINT dpi);

#ifdef __cplusplus
}
#endif

#endif
