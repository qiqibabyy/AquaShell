#include "quick_look_syntax.h"
#include "quick_look_content.h"
#include "../native/win32_common.h"

#include <string.h>
#include <wchar.h>

static const wchar_t *path_extension(const wchar_t *path)
{
    if (!path) return NULL;
    const wchar_t *slash = wcsrchr(path, L'\\');
    const wchar_t *fslash = wcsrchr(path, L'/');
    const wchar_t *name = path;
    if (slash && slash + 1 > name) name = slash + 1;
    if (fslash && fslash + 1 > name) name = fslash + 1;
    const wchar_t *dot = wcsrchr(name, L'.');
    return dot && dot > name ? dot : NULL;
}

AsQlTextViewKind as_ql_detect_text_view(const wchar_t *path, AsQlCodeLang *out_lang, wchar_t *out_delimiter)
{
    if (out_lang) *out_lang = AS_QL_LANG_NONE;
    if (out_delimiter) *out_delimiter = L',';
    const wchar_t *ext = path_extension(path);
    if (!ext) return AS_QL_TEXT_PLAIN;

    if (_wcsicmp(ext, L".md") == 0 || _wcsicmp(ext, L".markdown") == 0) {
        return AS_QL_TEXT_MARKDOWN;
    }
    if (_wcsicmp(ext, L".csv") == 0) {
        if (out_delimiter) *out_delimiter = L',';
        return AS_QL_TEXT_TABLE;
    }
    if (_wcsicmp(ext, L".tsv") == 0) {
        if (out_delimiter) *out_delimiter = L'\t';
        return AS_QL_TEXT_TABLE;
    }

    static const struct {
        const wchar_t *ext;
        AsQlCodeLang lang;
    } map[] = {
        { L".c", AS_QL_LANG_C }, { L".h", AS_QL_LANG_C },
        { L".cpp", AS_QL_LANG_C }, { L".hpp", AS_QL_LANG_C },
        { L".cc", AS_QL_LANG_C }, { L".cxx", AS_QL_LANG_C }, { L".inl", AS_QL_LANG_C },
        { L".cs", AS_QL_LANG_JAVA }, { L".java", AS_QL_LANG_JAVA }, { L".kt", AS_QL_LANG_JAVA },
        { L".js", AS_QL_LANG_JS }, { L".mjs", AS_QL_LANG_JS }, { L".cjs", AS_QL_LANG_JS },
        { L".jsx", AS_QL_LANG_JS }, { L".ts", AS_QL_LANG_JS }, { L".tsx", AS_QL_LANG_JS },
        { L".vue", AS_QL_LANG_JS },
        { L".py", AS_QL_LANG_PY }, { L".pyw", AS_QL_LANG_PY }, { L".rb", AS_QL_LANG_PY },
        { L".rs", AS_QL_LANG_RUST },
        { L".zig", AS_QL_LANG_ZIG },
        { L".go", AS_QL_LANG_GO },
        { L".json", AS_QL_LANG_JSON }, { L".jsonl", AS_QL_LANG_JSON }, { L".jsonc", AS_QL_LANG_JSON },
        { L".xml", AS_QL_LANG_MARKUP }, { L".html", AS_QL_LANG_MARKUP }, { L".htm", AS_QL_LANG_MARKUP },
        { L".svg", AS_QL_LANG_MARKUP }, { L".xaml", AS_QL_LANG_MARKUP }, { L".csproj", AS_QL_LANG_MARKUP },
        { L".css", AS_QL_LANG_CSS }, { L".scss", AS_QL_LANG_CSS }, { L".less", AS_QL_LANG_CSS },
        { L".sql", AS_QL_LANG_SQL },
        { L".sh", AS_QL_LANG_SHELL }, { L".bash", AS_QL_LANG_SHELL }, { L".zsh", AS_QL_LANG_SHELL },
        { L".ps1", AS_QL_LANG_SHELL }, { L".psm1", AS_QL_LANG_SHELL },
        { L".bat", AS_QL_LANG_SHELL }, { L".cmd", AS_QL_LANG_SHELL },
        { L".yaml", AS_QL_LANG_CONFIG }, { L".yml", AS_QL_LANG_CONFIG }, { L".toml", AS_QL_LANG_CONFIG },
        { L".ini", AS_QL_LANG_CONFIG }, { L".cfg", AS_QL_LANG_CONFIG }, { L".conf", AS_QL_LANG_CONFIG },
        { L".reg", AS_QL_LANG_CONFIG }, { L".php", AS_QL_LANG_JS },
    };

    for (size_t i = 0; i < ARRAYSIZE(map); ++i) {
        if (_wcsicmp(ext, map[i].ext) == 0) {
            if (out_lang) *out_lang = map[i].lang;
            return AS_QL_TEXT_CODE;
        }
    }
    return AS_QL_TEXT_PLAIN;
}

const wchar_t *as_ql_lang_display_name(AsQlCodeLang lang, const wchar_t *path)
{
    const wchar_t *ext = path_extension(path);
    if (ext) {
        if (_wcsicmp(ext, L".md") == 0 || _wcsicmp(ext, L".markdown") == 0) return L"Markdown";
        if (_wcsicmp(ext, L".csv") == 0) return L"CSV 表格";
        if (_wcsicmp(ext, L".tsv") == 0) return L"TSV 表格";
        if (_wcsicmp(ext, L".ts") == 0 || _wcsicmp(ext, L".tsx") == 0) return L"TypeScript";
        if (_wcsicmp(ext, L".js") == 0 || _wcsicmp(ext, L".jsx") == 0 || _wcsicmp(ext, L".mjs") == 0) return L"JavaScript";
        if (_wcsicmp(ext, L".cs") == 0) return L"C#";
        if (_wcsicmp(ext, L".kt") == 0) return L"Kotlin";
        if (_wcsicmp(ext, L".html") == 0 || _wcsicmp(ext, L".htm") == 0) return L"HTML";
        if (_wcsicmp(ext, L".xml") == 0 || _wcsicmp(ext, L".xaml") == 0) return L"XML";
        if (_wcsicmp(ext, L".svg") == 0) return L"SVG";
        if (_wcsicmp(ext, L".ps1") == 0) return L"PowerShell";
        if (_wcsicmp(ext, L".yaml") == 0 || _wcsicmp(ext, L".yml") == 0) return L"YAML";
        if (_wcsicmp(ext, L".toml") == 0) return L"TOML";
    }
    switch (lang) {
    case AS_QL_LANG_C: return L"C / C++";
    case AS_QL_LANG_JS: return L"JavaScript";
    case AS_QL_LANG_PY: return L"Python";
    case AS_QL_LANG_RUST: return L"Rust";
    case AS_QL_LANG_ZIG: return L"Zig";
    case AS_QL_LANG_GO: return L"Go";
    case AS_QL_LANG_JAVA: return L"Java";
    case AS_QL_LANG_JSON: return L"JSON";
    case AS_QL_LANG_MARKUP: return L"标记语言";
    case AS_QL_LANG_CSS: return L"CSS";
    case AS_QL_LANG_SQL: return L"SQL";
    case AS_QL_LANG_SHELL: return L"脚本";
    case AS_QL_LANG_CONFIG: return L"配置";
    default: return L"纯文本";
    }
}

static BOOL is_ident_start(wchar_t ch)
{
    return (ch >= L'a' && ch <= L'z') || (ch >= L'A' && ch <= L'Z') || ch == L'_' || ch == L'$';
}

static BOOL is_ident_char(wchar_t ch)
{
    return is_ident_start(ch) || (ch >= L'0' && ch <= L'9');
}

static BOOL is_digit(wchar_t ch)
{
    return ch >= L'0' && ch <= L'9';
}

static BOOL is_hex_digit(wchar_t ch)
{
    return is_digit(ch) || (ch >= L'a' && ch <= L'f') || (ch >= L'A' && ch <= L'F');
}

static BOOL word_in_list(const wchar_t *word, size_t len, const wchar_t *const *list, BOOL case_insensitive)
{
    for (size_t i = 0; list[i]; ++i) {
        const wchar_t *item = list[i];
        if (wcslen(item) != len) continue;
        if (case_insensitive) {
            if (_wcsnicmp(word, item, len) == 0) return TRUE;
        } else {
            if (wcsncmp(word, item, len) == 0) return TRUE;
        }
    }
    return FALSE;
}

static BOOL classify_identifier(const wchar_t *word, size_t len, AsQlCodeLang lang, AsQlTokenKind *out_kind)
{
    static const wchar_t *const k_c_kw[] = {
        L"if", L"else", L"for", L"while", L"do", L"switch", L"case", L"default",
        L"break", L"continue", L"return", L"goto", L"sizeof", L"typedef", L"struct",
        L"union", L"enum", L"static", L"extern", L"const", L"volatile", L"inline",
        L"constexpr", L"namespace", L"class", L"public", L"private", L"protected",
        L"virtual", L"override", L"final", L"template", L"typename", L"using",
        L"auto", L"nullptr", L"true", L"false", L"new", L"delete", L"this", L"try", L"catch", NULL
    };
    static const wchar_t *const k_c_ty[] = {
        L"void", L"bool", L"char", L"short", L"int", L"long", L"float", L"double",
        L"signed", L"unsigned", L"size_t", L"wchar_t", L"uint8_t", L"uint16_t", L"uint32_t",
        L"uint64_t", L"int8_t", L"int16_t", L"int32_t", L"int64_t", L"BOOL", L"DWORD",
        L"UINT", L"INT", L"BYTE", L"HWND", L"HDC", L"RECT", L"POINT", L"SIZE", L"HRESULT", L"HANDLE", NULL
    };
    static const wchar_t *const k_js_kw[] = {
        L"if", L"else", L"for", L"while", L"do", L"switch", L"case", L"default",
        L"break", L"continue", L"return", L"function", L"const", L"let", L"var",
        L"class", L"extends", L"new", L"this", L"super", L"import", L"export", L"from",
        L"async", L"await", L"try", L"catch", L"finally", L"throw", L"typeof",
        L"instanceof", L"in", L"of", L"true", L"false", L"null", L"undefined",
        L"interface", L"type", L"enum", L"implements", L"readonly", L"public", L"private", NULL
    };
    static const wchar_t *const k_js_ty[] = {
        L"string", L"number", L"boolean", L"any", L"unknown", L"never", L"void",
        L"Promise", L"Array", L"Map", L"Set", L"Object", L"Record", NULL
    };
    static const wchar_t *const k_py_kw[] = {
        L"def", L"class", L"if", L"elif", L"else", L"for", L"while", L"break", L"continue",
        L"return", L"yield", L"import", L"from", L"as", L"with", L"try", L"except", L"finally",
        L"raise", L"pass", L"lambda", L"and", L"or", L"not", L"in", L"is", L"None", L"True",
        L"False", L"async", L"await", L"global", L"nonlocal", L"assert", L"del", NULL
    };
    static const wchar_t *const k_py_ty[] = {
        L"int", L"str", L"float", L"bool", L"list", L"dict", L"tuple", L"set", L"bytes", L"self", NULL
    };
    static const wchar_t *const k_rs_kw[] = {
        L"fn", L"let", L"mut", L"const", L"static", L"if", L"else", L"match", L"for", L"while",
        L"loop", L"break", L"continue", L"return", L"struct", L"enum", L"impl", L"trait",
        L"pub", L"mod", L"use", L"crate", L"super", L"self", L"Self", L"where", L"async",
        L"await", L"move", L"ref", L"unsafe", L"extern", L"type", L"true", L"false", L"as", L"in", NULL
    };
    static const wchar_t *const k_rs_ty[] = {
        L"u8", L"u16", L"u32", L"u64", L"usize", L"i8", L"i16", L"i32", L"i64", L"isize",
        L"f32", L"f64", L"bool", L"char", L"str", L"String", L"Vec", L"Option", L"Result", L"Box", NULL
    };
    static const wchar_t *const k_zig_kw[] = {
        L"const", L"var", L"fn", L"pub", L"struct", L"enum", L"union", L"error",
        L"if", L"else", L"switch", L"while", L"for", L"break", L"continue", L"return",
        L"defer", L"errdefer", L"try", L"catch", L"orelse", L"and", L"or", L"comptime",
        L"inline", L"extern", L"export", L"test", L"true", L"false", L"null", L"undefined", NULL
    };
    static const wchar_t *const k_zig_ty[] = {
        L"void", L"bool", L"u8", L"u16", L"u32", L"u64", L"usize", L"i8", L"i16", L"i32",
        L"i64", L"isize", L"f32", L"f64", L"anyerror", L"type", L"c_int", L"c_uint", NULL
    };
    static const wchar_t *const k_go_kw[] = {
        L"package", L"import", L"func", L"return", L"if", L"else", L"for", L"range",
        L"switch", L"case", L"default", L"break", L"continue", L"go", L"defer", L"select",
        L"chan", L"struct", L"interface", L"type", L"var", L"const", L"map", L"true", L"false", L"nil", NULL
    };
    static const wchar_t *const k_go_ty[] = {
        L"string", L"int", L"int32", L"int64", L"uint", L"uint32", L"uint64", L"byte",
        L"rune", L"bool", L"float32", L"float64", L"error", L"any", NULL
    };
    static const wchar_t *const k_java_kw[] = {
        L"class", L"interface", L"enum", L"record", L"struct", L"namespace", L"using", L"package",
        L"import", L"public", L"private", L"protected", L"internal", L"static", L"final",
        L"readonly", L"abstract", L"override", L"virtual", L"async", L"await", L"if", L"else",
        L"for", L"foreach", L"while", L"do", L"switch", L"case", L"default", L"break",
        L"continue", L"return", L"new", L"this", L"super", L"base", L"try", L"catch",
        L"finally", L"throw", L"true", L"false", L"null", L"var", L"val", L"fun", NULL
    };
    static const wchar_t *const k_java_ty[] = {
        L"void", L"int", L"long", L"short", L"byte", L"float", L"double", L"bool", L"boolean",
        L"char", L"string", L"String", L"Object", L"List", L"Map", L"Task", NULL
    };
    static const wchar_t *const k_sql_kw[] = {
        L"SELECT", L"FROM", L"WHERE", L"INSERT", L"INTO", L"VALUES", L"UPDATE", L"SET",
        L"DELETE", L"CREATE", L"TABLE", L"DROP", L"ALTER", L"JOIN", L"LEFT", L"RIGHT",
        L"INNER", L"OUTER", L"ON", L"GROUP", L"BY", L"ORDER", L"ASC", L"DESC", L"LIMIT",
        L"AND", L"OR", L"NOT", L"NULL", L"AS", L"DISTINCT", L"COUNT", L"SUM", L"AVG",
        L"HAVING", L"UNION", L"INDEX", L"PRIMARY", L"KEY", NULL
    };
    static const wchar_t *const k_sh_kw[] = {
        L"if", L"then", L"else", L"elif", L"fi", L"for", L"in", L"do", L"done", L"while",
        L"case", L"esac", L"function", L"return", L"exit", L"export", L"local", L"echo",
        L"param", L"foreach", L"try", L"catch", L"finally", L"throw", L"set", L"call",
        L"goto", L"rem", L"true", L"false", NULL
    };
    static const wchar_t *const k_json_kw[] = { L"true", L"false", L"null", NULL };

    switch (lang) {
    case AS_QL_LANG_C:
        if (word_in_list(word, len, k_c_kw, FALSE)) { *out_kind = AS_QL_TOK_KEYWORD; return TRUE; }
        if (word_in_list(word, len, k_c_ty, FALSE)) { *out_kind = AS_QL_TOK_TYPE; return TRUE; }
        return FALSE;
    case AS_QL_LANG_JS:
        if (word_in_list(word, len, k_js_kw, FALSE)) { *out_kind = AS_QL_TOK_KEYWORD; return TRUE; }
        if (word_in_list(word, len, k_js_ty, FALSE)) { *out_kind = AS_QL_TOK_TYPE; return TRUE; }
        return FALSE;
    case AS_QL_LANG_PY:
        if (word_in_list(word, len, k_py_kw, FALSE)) { *out_kind = AS_QL_TOK_KEYWORD; return TRUE; }
        if (word_in_list(word, len, k_py_ty, FALSE)) { *out_kind = AS_QL_TOK_TYPE; return TRUE; }
        return FALSE;
    case AS_QL_LANG_RUST:
        if (word_in_list(word, len, k_rs_kw, FALSE)) { *out_kind = AS_QL_TOK_KEYWORD; return TRUE; }
        if (word_in_list(word, len, k_rs_ty, FALSE)) { *out_kind = AS_QL_TOK_TYPE; return TRUE; }
        return FALSE;
    case AS_QL_LANG_ZIG:
        if (word_in_list(word, len, k_zig_kw, FALSE)) { *out_kind = AS_QL_TOK_KEYWORD; return TRUE; }
        if (word_in_list(word, len, k_zig_ty, FALSE)) { *out_kind = AS_QL_TOK_TYPE; return TRUE; }
        return FALSE;
    case AS_QL_LANG_GO:
        if (word_in_list(word, len, k_go_kw, FALSE)) { *out_kind = AS_QL_TOK_KEYWORD; return TRUE; }
        if (word_in_list(word, len, k_go_ty, FALSE)) { *out_kind = AS_QL_TOK_TYPE; return TRUE; }
        return FALSE;
    case AS_QL_LANG_JAVA:
        if (word_in_list(word, len, k_java_kw, FALSE)) { *out_kind = AS_QL_TOK_KEYWORD; return TRUE; }
        if (word_in_list(word, len, k_java_ty, FALSE)) { *out_kind = AS_QL_TOK_TYPE; return TRUE; }
        return FALSE;
    case AS_QL_LANG_SQL:
        if (word_in_list(word, len, k_sql_kw, TRUE)) { *out_kind = AS_QL_TOK_KEYWORD; return TRUE; }
        return FALSE;
    case AS_QL_LANG_SHELL:
        if (word_in_list(word, len, k_sh_kw, TRUE)) { *out_kind = AS_QL_TOK_KEYWORD; return TRUE; }
        return FALSE;
    case AS_QL_LANG_JSON:
    case AS_QL_LANG_CONFIG:
        if (word_in_list(word, len, k_json_kw, TRUE)) { *out_kind = AS_QL_TOK_KEYWORD; return TRUE; }
        return FALSE;
    default:
        return FALSE;
    }
}

static void push_token(AsQlToken *out, int *count, int cap, size_t start, size_t len, AsQlTokenKind kind)
{
    if (!len || !out || *count >= cap) return;
    if (*count > 0 && out[*count - 1].kind == (uint8_t)kind &&
        (size_t)out[*count - 1].start + (size_t)out[*count - 1].len == start) {
        size_t merged = (size_t)out[*count - 1].len + len;
        if (merged <= UINT16_MAX) {
            out[*count - 1].len = (uint16_t)merged;
            return;
        }
    }
    out[*count].start = (uint16_t)start;
    out[*count].len = (uint16_t)len;
    out[*count].kind = (uint8_t)kind;
    (*count)++;
}

static BOOL uses_c_block_comments(AsQlCodeLang lang)
{
    return lang == AS_QL_LANG_C || lang == AS_QL_LANG_JS || lang == AS_QL_LANG_RUST ||
        lang == AS_QL_LANG_GO || lang == AS_QL_LANG_JAVA || lang == AS_QL_LANG_CSS ||
        lang == AS_QL_LANG_SQL;
}

static BOOL uses_slash_line_comments(AsQlCodeLang lang)
{
    return lang == AS_QL_LANG_C || lang == AS_QL_LANG_JS || lang == AS_QL_LANG_RUST ||
        lang == AS_QL_LANG_ZIG || lang == AS_QL_LANG_GO || lang == AS_QL_LANG_JAVA ||
        lang == AS_QL_LANG_JSON || lang == AS_QL_LANG_CSS;
}

static BOOL uses_hash_comments(AsQlCodeLang lang)
{
    return lang == AS_QL_LANG_PY || lang == AS_QL_LANG_SHELL || lang == AS_QL_LANG_CONFIG;
}

int as_ql_tokenize_line(const wchar_t *line, size_t len, AsQlCodeLang lang,
    BOOL *in_block_comment, AsQlToken *out_tokens, int max_tokens)
{
    if (!line || !len || !out_tokens || max_tokens <= 0) return 0;
    if (len > UINT16_MAX) len = UINT16_MAX;
    if (lang == AS_QL_LANG_NONE) {
        out_tokens[0] = (AsQlToken){ 0, (uint16_t)len, AS_QL_TOK_PLAIN };
        return 1;
    }

    int count = 0;
    size_t i = 0;
    BOOL block = in_block_comment ? *in_block_comment : FALSE;

    if (lang == AS_QL_LANG_C && !block) {
        size_t ws = 0;
        while (ws < len && (line[ws] == L' ' || line[ws] == L'\t')) ++ws;
        if (ws < len && line[ws] == L'#') {
            if (ws) push_token(out_tokens, &count, max_tokens, 0, ws, AS_QL_TOK_PLAIN);
            push_token(out_tokens, &count, max_tokens, ws, len - ws, AS_QL_TOK_PREPROC);
            return count;
        }
    }

    if (lang == AS_QL_LANG_CONFIG && !block) {
        size_t ws = 0;
        while (ws < len && (line[ws] == L' ' || line[ws] == L'\t')) ++ws;
        if (ws < len && (line[ws] == L'[' || line[ws] == L';' || line[ws] == L'#')) {
            AsQlTokenKind k = line[ws] == L'[' ? AS_QL_TOK_PREPROC : AS_QL_TOK_COMMENT;
            if (ws) push_token(out_tokens, &count, max_tokens, 0, ws, AS_QL_TOK_PLAIN);
            push_token(out_tokens, &count, max_tokens, ws, len - ws, k);
            return count;
        }
        /* YAML/TOML/INI key: value 或 key = value */
        size_t p = ws;
        while (p < len && (is_ident_char(line[p]) || line[p] == L'-' || line[p] == L'.')) ++p;
        size_t q = p;
        while (q < len && (line[q] == L' ' || line[q] == L'\t')) ++q;
        if (p > ws && q < len && (line[q] == L':' || line[q] == L'=')) {
            if (ws) push_token(out_tokens, &count, max_tokens, 0, ws, AS_QL_TOK_PLAIN);
            push_token(out_tokens, &count, max_tokens, ws, p - ws, AS_QL_TOK_KEY);
            i = p;
        }
    }

    while (i < len && count < max_tokens) {
        if (block) {
            size_t start = i;
            while (i + 1 < len && !(line[i] == L'*' && line[i + 1] == L'/')) ++i;
            if (i + 1 < len && line[i] == L'*' && line[i + 1] == L'/') {
                i += 2;
                block = FALSE;
            } else {
                i = len;
            }
            push_token(out_tokens, &count, max_tokens, start, i - start, AS_QL_TOK_COMMENT);
            continue;
        }

        wchar_t ch = line[i];

        if (lang == AS_QL_LANG_MARKUP && ch == L'<') {
            if (i + 3 < len && line[i + 1] == L'!' && line[i + 2] == L'-' && line[i + 3] == L'-') {
                size_t start = i;
                i += 4;
                while (i + 2 < len && !(line[i] == L'-' && line[i + 1] == L'-' && line[i + 2] == L'>')) ++i;
                i = (i + 2 < len) ? i + 3 : len;
                push_token(out_tokens, &count, max_tokens, start, i - start, AS_QL_TOK_COMMENT);
                continue;
            }
            size_t start = i++;
            if (i < len && (line[i] == L'/' || line[i] == L'!' || line[i] == L'?')) ++i;
            while (i < len && (is_ident_char(line[i]) || line[i] == L'-' || line[i] == L':')) ++i;
            push_token(out_tokens, &count, max_tokens, start, i - start, AS_QL_TOK_KEYWORD);
            continue;
        }

        if (uses_c_block_comments(lang) && ch == L'/' && i + 1 < len && line[i + 1] == L'*') {
            size_t start = i;
            i += 2;
            block = TRUE;
            while (i + 1 < len && !(line[i] == L'*' && line[i + 1] == L'/')) ++i;
            if (i + 1 < len && line[i] == L'*' && line[i + 1] == L'/') {
                i += 2;
                block = FALSE;
            } else {
                i = len;
            }
            push_token(out_tokens, &count, max_tokens, start, i - start, AS_QL_TOK_COMMENT);
            continue;
        }

        if ((uses_slash_line_comments(lang) && ch == L'/' && i + 1 < len && line[i + 1] == L'/') ||
            (uses_hash_comments(lang) && ch == L'#') ||
            (lang == AS_QL_LANG_SQL && ch == L'-' && i + 1 < len && line[i + 1] == L'-')) {
            push_token(out_tokens, &count, max_tokens, i, len - i, AS_QL_TOK_COMMENT);
            i = len;
            break;
        }

        if (ch == L'"' || ch == L'\'' || (lang == AS_QL_LANG_JS && ch == L'`')) {
            size_t start = i++;
            while (i < len) {
                if (line[i] == L'\\' && i + 1 < len) {
                    i += 2;
                    continue;
                }
                if (line[i] == ch) {
                    ++i;
                    break;
                }
                ++i;
            }
            AsQlTokenKind kind = AS_QL_TOK_STRING;
            if (lang == AS_QL_LANG_JSON && ch == L'"') {
                size_t probe = i;
                while (probe < len && (line[probe] == L' ' || line[probe] == L'\t')) ++probe;
                if (probe < len && line[probe] == L':') kind = AS_QL_TOK_KEY;
            }
            push_token(out_tokens, &count, max_tokens, start, i - start, kind);
            continue;
        }

        if (lang == AS_QL_LANG_ZIG && ch == L'@' && i + 1 < len && is_ident_start(line[i + 1])) {
            size_t start = i++;
            while (i < len && is_ident_char(line[i])) ++i;
            push_token(out_tokens, &count, max_tokens, start, i - start, AS_QL_TOK_PREPROC);
            continue;
        }

        if (is_digit(ch)) {
            size_t start = i++;
            if (ch == L'0' && i < len && (line[i] == L'x' || line[i] == L'X')) {
                ++i;
                while (i < len && (is_hex_digit(line[i]) || line[i] == L'_')) ++i;
            } else {
                while (i < len && (is_digit(line[i]) || line[i] == L'.' || line[i] == L'_' ||
                    line[i] == L'e' || line[i] == L'E')) {
                    ++i;
                }
            }
            while (i < len && ((line[i] >= L'a' && line[i] <= L'z') || (line[i] >= L'A' && line[i] <= L'Z'))) ++i;
            push_token(out_tokens, &count, max_tokens, start, i - start, AS_QL_TOK_NUMBER);
            continue;
        }

        if (is_ident_start(ch)) {
            size_t start = i++;
            while (i < len && is_ident_char(line[i])) ++i;
            AsQlTokenKind kind = AS_QL_TOK_PLAIN;
            classify_identifier(line + start, i - start, lang, &kind);
            push_token(out_tokens, &count, max_tokens, start, i - start, kind);
            continue;
        }

        size_t start = i++;
        while (i < len && !is_ident_start(line[i]) && !is_digit(line[i]) &&
            line[i] != L'"' && line[i] != L'\'' && line[i] != L'`' &&
            line[i] != L'/' && line[i] != L'#' && line[i] != L'<' &&
            line[i] != L'-' && line[i] != L'@') {
            ++i;
        }
        push_token(out_tokens, &count, max_tokens, start, i - start, AS_QL_TOK_PLAIN);
    }

    if (in_block_comment) *in_block_comment = block;
    return count;
}

/* 剥离 Markdown 行内常见标记（**粗体**、*斜体*、`行内代码`、[链接](url)） */
static void strip_markdown_inline(const wchar_t *src, size_t len, wchar_t *dst, size_t cap)
{
    size_t out = 0;
    for (size_t i = 0; i < len && out + 1 < cap;) {
        if (src[i] == L'`') {
            ++i;
            continue;
        }
        if (src[i] == L'*' && i + 1 < len && src[i + 1] == L'*') {
            i += 2;
            continue;
        }
        if (src[i] == L'_' && i + 1 < len && src[i + 1] == L'_') {
            i += 2;
            continue;
        }
        if (src[i] == L'[' ) {
            size_t close = i + 1;
            while (close < len && src[close] != L']') ++close;
            if (close + 1 < len && src[close] == L']' && src[close + 1] == L'(') {
                size_t paren = close + 2;
                while (paren < len && src[paren] != L')') ++paren;
                if (paren < len) {
                    for (size_t k = i + 1; k < close && out + 1 < cap; ++k) dst[out++] = src[k];
                    i = paren + 1;
                    continue;
                }
            }
        }
        dst[out++] = src[i++];
    }
    while (out > 0 && (dst[out - 1] == L' ' || dst[out - 1] == L'\t')) --out;
    dst[out] = L'\0';
}

void as_ql_parse_markdown_line(const wchar_t *line, size_t len, BOOL *in_fence, AsQlMdLine *out)
{
    if (!out) return;
    memset(out, 0, sizeof(*out));
    while (len && (line[len - 1] == L'\r' || line[len - 1] == L'\n')) --len;
    size_t ws = 0;
    while (ws < len && (line[ws] == L' ' || line[ws] == L'\t')) ++ws;

    BOOL fence = in_fence ? *in_fence : FALSE;
    if (len - ws >= 3 && line[ws] == L'`' && line[ws + 1] == L'`' && line[ws + 2] == L'`') {
        if (in_fence) *in_fence = !fence;
        out->kind = AS_QL_MD_BLANK;
        return;
    }
    if (fence) {
        out->kind = AS_QL_MD_CODE;
        size_t copy = len < ARRAYSIZE(out->text) - 1 ? len : ARRAYSIZE(out->text) - 1;
        wmemcpy(out->text, line, copy);
        out->text[copy] = L'\0';
        return;
    }
    if (ws == len) {
        out->kind = AS_QL_MD_BLANK;
        return;
    }

    const wchar_t *p = line + ws;
    size_t rem = len - ws;
    out->indent = (int)ws / 2;

    /* 分隔线 --- / *** / ___ */
    if (rem >= 3 && (p[0] == L'-' || p[0] == L'*' || p[0] == L'_')) {
        wchar_t sym = p[0];
        size_t sym_count = 0;
        BOOL only_rule = TRUE;
        for (size_t k = 0; k < rem; ++k) {
            if (p[k] == sym) ++sym_count;
            else if (p[k] != L' ' && p[k] != L'\t') { only_rule = FALSE; break; }
        }
        if (only_rule && sym_count >= 3) {
            out->kind = AS_QL_MD_RULE;
            return;
        }
    }

    /* 标题 # / ## / ### */
    if (p[0] == L'#') {
        size_t level = 0;
        while (level < rem && level < 6 && p[level] == L'#') ++level;
        if (level < rem && p[level] == L' ') {
            out->kind = level == 1 ? AS_QL_MD_H1 : level == 2 ? AS_QL_MD_H2 : AS_QL_MD_H3;
            strip_markdown_inline(p + level + 1, rem - level - 1, out->text, ARRAYSIZE(out->text));
            return;
        }
    }

    /* 引用 > */
    if (p[0] == L'>') {
        size_t skip = (rem > 1 && p[1] == L' ') ? 2 : 1;
        out->kind = AS_QL_MD_QUOTE;
        strip_markdown_inline(p + skip, rem - skip, out->text, ARRAYSIZE(out->text));
        return;
    }

    /* 无序列表 - / * / + */
    if (rem >= 2 && (p[0] == L'-' || p[0] == L'*' || p[0] == L'+') && p[1] == L' ') {
        out->kind = AS_QL_MD_BULLET;
        lstrcpynW(out->prefix, L"•", ARRAYSIZE(out->prefix));
        strip_markdown_inline(p + 2, rem - 2, out->text, ARRAYSIZE(out->text));
        return;
    }

    /* 有序列表 1. */
    size_t d = 0;
    while (d < rem && d < 5 && is_digit(p[d])) ++d;
    if (d > 0 && d + 1 < rem && p[d] == L'.' && p[d + 1] == L' ') {
        out->kind = AS_QL_MD_ORDERED;
        size_t plen = d + 1;
        if (plen >= ARRAYSIZE(out->prefix)) plen = ARRAYSIZE(out->prefix) - 1;
        wmemcpy(out->prefix, p, plen);
        out->prefix[plen] = L'\0';
        strip_markdown_inline(p + d + 2, rem - d - 2, out->text, ARRAYSIZE(out->text));
        return;
    }

    out->kind = AS_QL_MD_PARAGRAPH;
    strip_markdown_inline(p, rem, out->text, ARRAYSIZE(out->text));
}

int as_ql_parse_table_row(const wchar_t *line, size_t len, wchar_t delimiter,
    wchar_t *scratch, size_t scratch_cap, const wchar_t **cells, int max_cells)
{
    if (!line || !scratch || !scratch_cap || !cells || max_cells <= 0) return 0;
    while (len && (line[len - 1] == L'\r' || line[len - 1] == L'\n')) --len;
    if (!len) return 0;

    int count = 0;
    size_t out_pos = 0;
    size_t i = 0;

    while (i <= len && count < max_cells) {
        if (out_pos >= scratch_cap) break;
        cells[count++] = scratch + out_pos;

        if (i < len && line[i] == L'"' && delimiter == L',') {
            ++i;
            while (i < len) {
                if (line[i] == L'"') {
                    if (i + 1 < len && line[i + 1] == L'"') {
                        if (out_pos + 1 < scratch_cap) scratch[out_pos++] = L'"';
                        i += 2;
                    } else {
                        ++i;
                        break;
                    }
                } else {
                    if (out_pos + 1 < scratch_cap) scratch[out_pos++] = line[i];
                    ++i;
                }
            }
            while (i < len && line[i] != delimiter) ++i;
        } else {
            while (i < len && line[i] != delimiter) {
                if (out_pos + 1 < scratch_cap) scratch[out_pos++] = line[i];
                ++i;
            }
        }
        if (out_pos < scratch_cap) scratch[out_pos++] = L'\0';
        if (i < len && line[i] == delimiter) ++i;
        else break;
    }
    return count;
}

static uint16_t be16(const uint8_t *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static uint32_t be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

BOOL as_ql_extract_font_family(const uint8_t *data, size_t size, wchar_t *out_family, size_t cap)
{
    if (!data || size < 12 || !out_family || cap < 2) return FALSE;
    out_family[0] = L'\0';

    size_t sfnt_offset = 0;
    uint32_t tag = be32(data);
    if (tag == 0x74746366u) { /* 'ttcf' TrueType Collection */
        if (size < 16) return FALSE;
        uint32_t num_fonts = be32(data + 8);
        if (!num_fonts) return FALSE;
        sfnt_offset = be32(data + 12);
        if (sfnt_offset > size || size - sfnt_offset < 12) return FALSE;
        tag = be32(data + sfnt_offset);
    }

    if (tag != 0x00010000u && tag != 0x4F54544Fu && tag != 0x74727565u) return FALSE;
    uint16_t num_tables = be16(data + sfnt_offset + 4);
    if (sfnt_offset + 12 + (size_t)num_tables * 16 > size) return FALSE;

    uint32_t name_off = 0, name_len = 0;
    for (uint16_t i = 0; i < num_tables; ++i) {
        const uint8_t *rec = data + sfnt_offset + 12 + (size_t)i * 16;
        if (be32(rec) == 0x6E616D65u) { /* 'name' */
            name_off = be32(rec + 8);
            name_len = be32(rec + 12);
            break;
        }
    }
    if (!name_off || name_len < 6 || name_off > size || name_len > size - name_off) return FALSE;

    const uint8_t *table = data + name_off;
    uint16_t rec_count = be16(table + 2);
    uint16_t storage_off = be16(table + 4);
    if (storage_off > name_len || 6u + (size_t)rec_count * 12u > name_len) return FALSE;

    int best_score = -1;
    uint16_t best_platform = 0;
    const uint8_t *best_bytes = NULL;
    uint16_t best_len = 0;

    for (uint16_t i = 0; i < rec_count; ++i) {
        const uint8_t *rec = table + 6 + (size_t)i * 12;
        uint16_t platform = be16(rec);
        uint16_t encoding = be16(rec + 2);
        uint16_t language = be16(rec + 4);
        uint16_t name_id = be16(rec + 6);
        uint16_t length = be16(rec + 8);
        uint16_t offset = be16(rec + 10);

        if (name_id != 1 && name_id != 16) continue;
        if (!length || (size_t)storage_off + offset + length > name_len) continue;

        int score = 0;
        if (platform == 3 && (encoding == 1 || encoding == 10)) {
            score = (name_id == 16 ? 200 : 100);
            if (language == 0x0804) score += 30;
            else if (language == 0x0409) score += 20;
        } else if (platform == 1 && encoding == 0) {
            score = (name_id == 16 ? 60 : 40);
        } else {
            continue;
        }

        if (score > best_score) {
            best_score = score;
            best_platform = platform;
            best_bytes = table + storage_off + offset;
            best_len = length;
        }
    }

    if (!best_bytes || !best_len) return FALSE;

    size_t written = 0;
    if (best_platform == 3) {
        for (uint16_t i = 0; i + 1 < best_len && written + 1 < cap; i += 2) {
            wchar_t ch = (wchar_t)be16(best_bytes + i);
            if (ch >= L' ') out_family[written++] = ch;
        }
    } else {
        for (uint16_t i = 0; i < best_len && written + 1 < cap; ++i) {
            uint8_t ch = best_bytes[i];
            if (ch >= 0x20 && ch < 0x7f) out_family[written++] = (wchar_t)ch;
        }
    }
    out_family[written] = L'\0';
    return written > 0;
}

SIZE as_ql_compute_ideal_window_size(int content_kind, UINT media_w, UINT media_h,
    RECT work_area, UINT dpi)
{
    int work_w = work_area.right - work_area.left;
    int work_h = work_area.bottom - work_area.top;
    if (work_w < 320) work_w = 1280;
    if (work_h < 240) work_h = 800;

    int min_w = as_dpi_scale(460, dpi);
    int min_h = as_dpi_scale(300, dpi);
    int max_w = work_w * 84 / 100;
    int max_h = work_h * 84 / 100;
    if (max_w < min_w) max_w = work_w;
    if (max_h < min_h) max_h = work_h;

    int chrome_h = as_dpi_scale(48 + 38 + 20, dpi);
    int chrome_w = as_dpi_scale(28, dpi);
    int target_w = as_dpi_scale(820, dpi);
    int target_h = as_dpi_scale(600, dpi);

    switch (content_kind) {
    case AS_QL_INFO:
        target_w = as_dpi_scale(560, dpi);
        target_h = as_dpi_scale(320, dpi);
        break;
    case AS_QL_AUDIO:
        target_w = as_dpi_scale(540, dpi);
        target_h = as_dpi_scale(380, dpi);
        break;
    case AS_QL_IMAGE:
    case AS_QL_VIDEO:
        if (media_w > 0 && media_h > 0) {
            int max_stage_w = max_w - chrome_w;
            int max_stage_h = max_h - chrome_h;
            double sw = (double)media_w;
            double sh = (double)media_h;
            /* 过小图片适当放大到舒适预览尺寸 */
            int pref_min = as_dpi_scale(360, dpi);
            if (sw < pref_min && sh < pref_min) {
                double boost = (double)pref_min / (sw > sh ? sw : sh);
                if (boost > 2.5) boost = 2.5;
                sw *= boost;
                sh *= boost;
            }
            if (sw > max_stage_w) {
                sh = sh * ((double)max_stage_w / sw);
                sw = (double)max_stage_w;
            }
            if (sh > max_stage_h) {
                sw = sw * ((double)max_stage_h / sh);
                sh = (double)max_stage_h;
            }
            target_w = (int)(sw + 0.5) + chrome_w;
            target_h = (int)(sh + 0.5) + chrome_h;
        } else {
            target_w = as_dpi_scale(860, dpi);
            target_h = as_dpi_scale(560, dpi);
        }
        break;
    case AS_QL_PDF:
    case AS_QL_FONT:
        target_w = as_dpi_scale(840, dpi);
        target_h = as_dpi_scale(680, dpi);
        break;
    case AS_QL_TEXT:
        target_w = as_dpi_scale(880, dpi);
        target_h = as_dpi_scale(640, dpi);
        break;
    case AS_QL_DIRECTORY:
    case AS_QL_ARCHIVE:
        target_w = as_dpi_scale(760, dpi);
        target_h = as_dpi_scale(540, dpi);
        break;
    default:
        break;
    }

    if (target_w < min_w) target_w = min_w;
    if (target_h < min_h) target_h = min_h;
    if (target_w > max_w) target_w = max_w;
    if (target_h > max_h) target_h = max_h;
    return (SIZE){ target_w, target_h };
}
