#include "dock_folder.h"
#include <ole2.h>
#include <shlobj.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <wctype.h>

/* Known folder GUIDs (avoiding link-time dependency quirks across MinGW headers) */
static const GUID k_kf_downloads  = { 0x374DE290u, 0x123Fu, 0x4565u, { 0x91u, 0x64u, 0x39u, 0xC4u, 0x92u, 0x5Eu, 0x46u, 0x7Bu } };
static const GUID k_kf_documents  = { 0xFDD39AD0u, 0x238Fu, 0x46AFu, { 0xADu, 0xB4u, 0x6Cu, 0x85u, 0x48u, 0x03u, 0x69u, 0xC7u } };
static const GUID k_kf_desktop    = { 0xB4BFCC3Au, 0xDB2Cu, 0x424Cu, { 0xB0u, 0x29u, 0x7Fu, 0xE9u, 0x9Au, 0x87u, 0xC6u, 0x41u } };
static const GUID k_kf_pictures   = { 0x33E28130u, 0x4E1Eu, 0x4676u, { 0x83u, 0x5Au, 0x98u, 0x39u, 0x5Cu, 0x3Bu, 0xC3u, 0xBBu } };
static const GUID k_kf_music      = { 0x4BD8D571u, 0x6D19u, 0x48D3u, { 0xBEu, 0x97u, 0x42u, 0x22u, 0x20u, 0x08u, 0x0Eu, 0x43u } };
static const GUID k_kf_videos     = { 0x18989B1Du, 0x99B5u, 0x455Bu, { 0x84u, 0x1Cu, 0xABu, 0x7Cu, 0x74u, 0xE4u, 0xDDu, 0xFCu } };
static const GUID k_kf_profile    = { 0x5E6C858Fu, 0x0E22u, 0x4760u, { 0x9Au, 0xFEu, 0xEAu, 0x33u, 0x17u, 0xB6u, 0x71u, 0x73u } };
static const GUID k_kf_progfiles  = { 0x905E63B6u, 0xC1BFu, 0x494Eu, { 0xB2u, 0x9Cu, 0x65u, 0xB7u, 0x32u, 0xD3u, 0xD2u, 0x1Au } };
static const GUID k_kf_progfiles86 = { 0x7C5A40EFu, 0xA0BFu, 0x4BFCu, { 0x87u, 0x4Au, 0xC0u, 0xF2u, 0xE0u, 0xB9u, 0xFAu, 0x8Eu } };

AsDockFolderDisplay as_dock_folder_parse_display(const wchar_t *s)
{
    if (s && _wcsicmp(s, L"folder") == 0) return AS_FOLDER_DISPLAY_FOLDER;
    return AS_FOLDER_DISPLAY_STACK;
}

const wchar_t *as_dock_folder_display_name(AsDockFolderDisplay v)
{
    return v == AS_FOLDER_DISPLAY_FOLDER ? L"folder" : L"stack";
}

AsDockFolderSort as_dock_folder_parse_sort(const wchar_t *s)
{
    if (!s || !s[0]) return AS_FOLDER_SORT_MODIFIED;
    if (_wcsicmp(s, L"name") == 0) return AS_FOLDER_SORT_NAME;
    if (_wcsicmp(s, L"created") == 0) return AS_FOLDER_SORT_CREATED;
    if (_wcsicmp(s, L"kind") == 0) return AS_FOLDER_SORT_KIND;
    return AS_FOLDER_SORT_MODIFIED;
}

const wchar_t *as_dock_folder_sort_name(AsDockFolderSort v)
{
    switch (v) {
    case AS_FOLDER_SORT_NAME:    return L"name";
    case AS_FOLDER_SORT_CREATED: return L"created";
    case AS_FOLDER_SORT_KIND:    return L"kind";
    case AS_FOLDER_SORT_MODIFIED:
    default:                     return L"modified";
    }
}

AsDockFolderColor as_dock_folder_parse_color(const wchar_t *s)
{
    if (!s || !s[0]) return AS_FOLDER_COLOR_AUTO;
    if (_wcsicmp(s, L"blue") == 0)   return AS_FOLDER_COLOR_BLUE;
    if (_wcsicmp(s, L"teal") == 0)   return AS_FOLDER_COLOR_TEAL;
    if (_wcsicmp(s, L"green") == 0)  return AS_FOLDER_COLOR_GREEN;
    if (_wcsicmp(s, L"yellow") == 0) return AS_FOLDER_COLOR_YELLOW;
    if (_wcsicmp(s, L"orange") == 0) return AS_FOLDER_COLOR_ORANGE;
    if (_wcsicmp(s, L"red") == 0)    return AS_FOLDER_COLOR_RED;
    if (_wcsicmp(s, L"purple") == 0) return AS_FOLDER_COLOR_PURPLE;
    if (_wcsicmp(s, L"gray") == 0)   return AS_FOLDER_COLOR_GRAY;
    if (_wcsicmp(s, L"system") == 0) return AS_FOLDER_COLOR_SYSTEM;
    return AS_FOLDER_COLOR_AUTO;
}

const wchar_t *as_dock_folder_color_name(AsDockFolderColor v)
{
    switch (v) {
    case AS_FOLDER_COLOR_BLUE:   return L"blue";
    case AS_FOLDER_COLOR_TEAL:   return L"teal";
    case AS_FOLDER_COLOR_GREEN:  return L"green";
    case AS_FOLDER_COLOR_YELLOW: return L"yellow";
    case AS_FOLDER_COLOR_ORANGE: return L"orange";
    case AS_FOLDER_COLOR_RED:    return L"red";
    case AS_FOLDER_COLOR_PURPLE: return L"purple";
    case AS_FOLDER_COLOR_GRAY:   return L"gray";
    case AS_FOLDER_COLOR_SYSTEM: return L"system";
    case AS_FOLDER_COLOR_AUTO:
    default:                     return L"auto";
    }
}

const wchar_t *as_dock_folder_color_label(AsDockFolderColor v)
{
    AsDockFolderPalette p;
    as_dock_folder_palette(v, &p);
    return p.label;
}

AsDockFolderClick as_dock_folder_parse_click(const wchar_t *s)
{
    if (s && _wcsicmp(s, L"open") == 0) return AS_FOLDER_CLICK_OPEN;
    return AS_FOLDER_CLICK_POPUP;
}

const wchar_t *as_dock_folder_click_name(AsDockFolderClick v)
{
    return v == AS_FOLDER_CLICK_OPEN ? L"open" : L"popup";
}

static size_t trim_trailing_slashes(const wchar_t *path, wchar_t *out, size_t cap)
{
    if (!path || !out || cap == 0) return 0;
    size_t n = 0;
    while (path[n] && n + 1 < cap) {
        out[n] = (path[n] == L'/') ? L'\\' : path[n];
        n++;
    }
    out[n] = 0;
    /* Keep drive root "C:\" intact, trim trailing slashes from non-root paths */
    while (n > 3 && out[n - 1] == L'\\') {
        out[--n] = 0;
    }
    if (n == 3 && out[1] == L':' && out[2] == L'\\') {
        return n;
    }
    return n;
}

static BOOL paths_equal_norm(const wchar_t *a, const wchar_t *b)
{
    if (!a || !b || !a[0] || !b[0]) return FALSE;
    wchar_t na[AS_PATH_CAP], nb[AS_PATH_CAP];
    trim_trailing_slashes(a, na, ARRAYSIZE(na));
    trim_trailing_slashes(b, nb, ARRAYSIZE(nb));
    return _wcsicmp(na, nb) == 0;
}

static BOOL matches_known_folder(const wchar_t *folder_path, const GUID *kf_id)
{
    if (!folder_path || !folder_path[0]) return FALSE;
    PWSTR kf_path = NULL;
    if (FAILED(SHGetKnownFolderPath(kf_id, KF_FLAG_DONT_VERIFY, NULL, &kf_path)) || !kf_path) {
        return FALSE;
    }
    BOOL eq = paths_equal_norm(folder_path, kf_path);
    CoTaskMemFree(kf_path);
    return eq;
}

static const wchar_t *path_leaf(const wchar_t *path)
{
    if (!path || !path[0]) return L"";
    wchar_t tmp[AS_PATH_CAP];
    size_t n = trim_trailing_slashes(path, tmp, ARRAYSIZE(tmp));
    if (n == 0) return L"";
    const wchar_t *slash = wcsrchr(path, L'\\');
    const wchar_t *fslash = wcsrchr(path, L'/');
    if (fslash && (!slash || fslash > slash)) slash = fslash;
    if (!slash) return path;
    /* Handle trailing slash in original path */
    if (!slash[1] && slash > path) {
        const wchar_t *p = slash - 1;
        while (p > path && *p != L'\\' && *p != L'/') p--;
        return (*p == L'\\' || *p == L'/') ? p + 1 : p;
    }
    return slash + 1;
}

static BOOL name_in(const wchar_t *name, const wchar_t *const *list, size_t count)
{
    if (!name || !name[0]) return FALSE;
    for (size_t i = 0; i < count; i++) {
        if (_wcsicmp(name, list[i]) == 0) return TRUE;
    }
    return FALSE;
}

static BOOL child_exists(const wchar_t *dir, const wchar_t *child)
{
    if (!dir || !dir[0] || !child || !child[0]) return FALSE;
    wchar_t full[AS_PATH_CAP];
    wchar_t base[AS_PATH_CAP];
    trim_trailing_slashes(dir, base, ARRAYSIZE(base));
    if (swprintf(full, ARRAYSIZE(full), L"%ls\\%ls", base, child) <= 0) return FALSE;
    return GetFileAttributesW(full) != INVALID_FILE_ATTRIBUTES;
}

static BOOL folder_looks_like_code(const wchar_t *dir)
{
    static const wchar_t *const k_markers[] = {
        L".git", L"package.json", L"Cargo.toml", L"build.zig", L"CMakeLists.txt",
        L"pyproject.toml", L"go.mod", L"pom.xml"
    };
    if (!dir || !dir[0]) return FALSE;
    DWORD attrs = GetFileAttributesW(dir);
    if (attrs == INVALID_FILE_ATTRIBUTES || !(attrs & FILE_ATTRIBUTE_DIRECTORY)) return FALSE;
    for (size_t i = 0; i < ARRAYSIZE(k_markers); i++) {
        if (child_exists(dir, k_markers[i])) return TRUE;
    }
    return FALSE;
}

AsDockFolderGlyph as_dock_folder_classify(const wchar_t *folder_path, const wchar_t *display_name)
{
    if (folder_path && folder_path[0]) {
        if (matches_known_folder(folder_path, &k_kf_downloads))   return AS_FOLDER_GLYPH_DOWNLOADS;
        if (matches_known_folder(folder_path, &k_kf_documents))   return AS_FOLDER_GLYPH_DOCUMENTS;
        if (matches_known_folder(folder_path, &k_kf_desktop))     return AS_FOLDER_GLYPH_DESKTOP;
        if (matches_known_folder(folder_path, &k_kf_pictures))    return AS_FOLDER_GLYPH_PICTURES;
        if (matches_known_folder(folder_path, &k_kf_music))       return AS_FOLDER_GLYPH_MUSIC;
        if (matches_known_folder(folder_path, &k_kf_videos))      return AS_FOLDER_GLYPH_VIDEOS;
        if (matches_known_folder(folder_path, &k_kf_profile))     return AS_FOLDER_GLYPH_HOME;
        if (matches_known_folder(folder_path, &k_kf_progfiles) ||
            matches_known_folder(folder_path, &k_kf_progfiles86)) return AS_FOLDER_GLYPH_APPS;
    }

    const wchar_t *leaf = (folder_path && folder_path[0]) ? path_leaf(folder_path) : L"";
    const wchar_t *cands[2] = { display_name ? display_name : L"", leaf };

    static const wchar_t *const k_dl[]   = { L"Downloads", L"Download", L"\u4E0B\u8F7D" };
    static const wchar_t *const k_doc[]  = { L"Documents", L"Document", L"Docs", L"\u6587\u6863", L"\u6211\u7684\u6587\u6863" };
    static const wchar_t *const k_desk[] = { L"Desktop", L"\u684C\u9762" };
    static const wchar_t *const k_pic[]  = { L"Pictures", L"Photos", L"Images", L"Screenshots", L"\u56FE\u7247", L"\u76F8\u518C", L"\u622A\u56FE" };
    static const wchar_t *const k_mus[]  = { L"Music", L"Audio", L"\u97F3\u4E50" };
    static const wchar_t *const k_vid[]  = { L"Videos", L"Movies", L"Video", L"\u89C6\u9891", L"\u5F71\u7247" };
    static const wchar_t *const k_app[]  = { L"Applications", L"Apps", L"Tools", L"Software", L"\u5E94\u7528\u7A0B\u5E8F", L"\u8F6F\u4EF6", L"\u5DE5\u5177" };
    static const wchar_t *const k_code[] = { L"Code", L"Dev", L"Projects", L"Project", L"Workspace", L"Repos", L"GitHub", L"src", L"\u4EE3\u7801", L"\u9879\u76EE", L"\u5F00\u53D1" };

    for (int i = 0; i < 2; i++) {
        if (name_in(cands[i], k_dl, ARRAYSIZE(k_dl)))     return AS_FOLDER_GLYPH_DOWNLOADS;
        if (name_in(cands[i], k_doc, ARRAYSIZE(k_doc)))   return AS_FOLDER_GLYPH_DOCUMENTS;
        if (name_in(cands[i], k_desk, ARRAYSIZE(k_desk))) return AS_FOLDER_GLYPH_DESKTOP;
        if (name_in(cands[i], k_pic, ARRAYSIZE(k_pic)))   return AS_FOLDER_GLYPH_PICTURES;
        if (name_in(cands[i], k_mus, ARRAYSIZE(k_mus)))   return AS_FOLDER_GLYPH_MUSIC;
        if (name_in(cands[i], k_vid, ARRAYSIZE(k_vid)))   return AS_FOLDER_GLYPH_VIDEOS;
        if (name_in(cands[i], k_app, ARRAYSIZE(k_app)))   return AS_FOLDER_GLYPH_APPS;
        if (name_in(cands[i], k_code, ARRAYSIZE(k_code))) return AS_FOLDER_GLYPH_CODE;
    }

    if (folder_looks_like_code(folder_path)) return AS_FOLDER_GLYPH_CODE;
    return AS_FOLDER_GLYPH_NONE;
}

static uint32_t fnv1a_lower(const wchar_t *s)
{
    uint32_t h = 2166136261u;
    if (!s) return h;
    for (const wchar_t *p = s; *p; p++) {
        wchar_t ch = towlower(*p);
        h ^= (uint32_t)(ch & 0xFFu);
        h *= 16777619u;
        h ^= (uint32_t)((ch >> 8) & 0xFFu);
        h *= 16777619u;
    }
    return h;
}

AsDockFolderColor as_dock_folder_auto_color(const wchar_t *folder_path, const wchar_t *display_name,
    AsDockFolderGlyph glyph)
{
    /* Authentic macOS: standard system folders keep iconic macOS Sky Blue;
       code repos get cool Teal/Indigo; custom user folders get deterministic distinct macOS hues */
    switch (glyph) {
    case AS_FOLDER_GLYPH_DOWNLOADS:
    case AS_FOLDER_GLYPH_DOCUMENTS:
    case AS_FOLDER_GLYPH_DESKTOP:
    case AS_FOLDER_GLYPH_PICTURES:
    case AS_FOLDER_GLYPH_MUSIC:
    case AS_FOLDER_GLYPH_VIDEOS:
    case AS_FOLDER_GLYPH_HOME:
    case AS_FOLDER_GLYPH_APPS:
        return AS_FOLDER_COLOR_BLUE;
    case AS_FOLDER_GLYPH_CODE:
        return AS_FOLDER_COLOR_TEAL;
    case AS_FOLDER_GLYPH_NONE:
    default:
        break;
    }

    static const AsDockFolderColor k_auto_pool[] = {
        AS_FOLDER_COLOR_BLUE,
        AS_FOLDER_COLOR_TEAL,
        AS_FOLDER_COLOR_GREEN,
        AS_FOLDER_COLOR_ORANGE,
        AS_FOLDER_COLOR_PURPLE,
        AS_FOLDER_COLOR_YELLOW,
        AS_FOLDER_COLOR_RED
    };
    wchar_t norm[AS_PATH_CAP] = {0};
    const wchar_t *seed = L"folder";
    if (folder_path && folder_path[0]) {
        trim_trailing_slashes(folder_path, norm, ARRAYSIZE(norm));
        seed = norm;
    } else if (display_name && display_name[0]) {
        seed = display_name;
    }
    uint32_t h = fnv1a_lower(seed);
    return k_auto_pool[h % ARRAYSIZE(k_auto_pool)];
}

void as_dock_folder_palette(AsDockFolderColor color, AsDockFolderPalette *out)
{
    if (!out) return;
    static const AsDockFolderPalette k_palettes[AS_FOLDER_COLOR_COUNT] = {
        /* AUTO (fallback swatch = sky blue) */
        {
            {  84, 184, 245, 255 }, {  56, 152, 232, 255 },
            { 116, 211, 255, 255 }, {  52, 165, 248, 255 },
            { 206, 242, 255, 210 }, {  24, 108, 188,  92 },
            {  20, 105, 185, 168 }, { 196, 238, 255, 130 },
            {  68, 178, 250, 255 }, L"\u81EA\u52A8\u914D\u8272"
        },
        /* BLUE - classic macOS Sequoia Sky Blue */
        {
            {  84, 184, 245, 255 }, {  56, 152, 232, 255 },
            { 116, 211, 255, 255 }, {  52, 165, 248, 255 },
            { 206, 242, 255, 210 }, {  24, 108, 188,  92 },
            {  20, 105, 185, 168 }, { 196, 238, 255, 130 },
            {  56, 168, 248, 255 }, L"\u7ECF\u5178\u84DD"
        },
        /* TEAL - macOS Aqua Teal */
        {
            {  64, 198, 206, 255 }, {  40, 162, 176, 255 },
            {  96, 224, 228, 255 }, {  42, 178, 192, 255 },
            { 194, 248, 248, 210 }, {  18, 118, 130,  96 },
            {  16, 112, 126, 172 }, { 190, 246, 246, 130 },
            {  48, 190, 202, 255 }, L"\u9752\u78A7"
        },
        /* GREEN - macOS Mint/Emerald */
        {
            {  88, 204, 126, 255 }, {  56, 172,  96, 255 },
            { 122, 226, 150, 255 }, {  58, 188, 100, 255 },
            { 206, 250, 216, 210 }, {  28, 124,  58,  96 },
            {  22, 118,  54, 172 }, { 200, 248, 212, 130 },
            {  64, 198, 108, 255 }, L"\u7FE0\u7EFF"
        },
        /* YELLOW - macOS Warm Amber */
        {
            { 242, 196,  64, 255 }, { 224, 164,  34, 255 },
            { 255, 222, 106, 255 }, { 244, 182,  46, 255 },
            { 255, 244, 192, 220 }, { 174, 114,  12,  92 },
            { 152,  96,   8, 168 }, { 255, 242, 184, 135 },
            { 246, 194,  54, 255 }, L"\u7425\u73C0\u9EC4"
        },
        /* ORANGE - macOS Tangerine */
        {
            { 244, 148,  68, 255 }, { 226, 116,  38, 255 },
            { 255, 178, 104, 255 }, { 242, 132,  46, 255 },
            { 255, 226, 192, 215 }, { 176,  76,  14,  96 },
            { 158,  66,  12, 172 }, { 255, 224, 186, 130 },
            { 246, 146,  56, 255 }, L"\u6696\u6A59"
        },
        /* RED - macOS Coral Rose */
        {
            { 240, 108, 116, 255 }, { 218,  74,  86, 255 },
            { 255, 138, 144, 255 }, { 234,  84,  96, 255 },
            { 255, 208, 212, 210 }, { 164,  36,  48,  98 },
            { 148,  30,  42, 174 }, { 255, 208, 212, 128 },
            { 238,  92, 102, 255 }, L"\u73CA\u745A\u7EA2"
        },
        /* PURPLE - macOS Lavender Indigo */
        {
            { 168, 126, 238, 255 }, { 136,  92, 214, 255 },
            { 196, 158, 255, 255 }, { 148, 102, 232, 255 },
            { 232, 214, 255, 210 }, {  92,  52, 166,  98 },
            {  84,  46, 152, 174 }, { 230, 214, 255, 128 },
            { 158, 112, 236, 255 }, L"\u85B0\u8863\u8349\u7D2B"
        },
        /* GRAY - macOS Graphite */
        {
            { 148, 154, 164, 255 }, { 118, 124, 136, 255 },
            { 176, 182, 192, 255 }, { 132, 138, 150, 255 },
            { 226, 230, 236, 205 }, {  76,  82,  92,  98 },
            {  68,  74,  84, 176 }, { 224, 228, 236, 126 },
            { 142, 148, 160, 255 }, L"\u77F3\u58A8\u7070"
        },
        /* SYSTEM (swatch = neutral silver-gold) */
        {
            { 236, 194,  82, 255 }, { 216, 168,  52, 255 },
            { 248, 214, 112, 255 }, { 232, 184,  68, 255 },
            { 255, 240, 190, 210 }, { 164, 114,  24,  92 },
            { 146,  98,  18, 165 }, { 255, 238, 182, 128 },
            { 234, 190,  76, 255 }, L"\u7CFB\u7EDF\u539F\u59CB\u56FE\u6807"
        }
    };
    int idx = ((int)color >= 0 && (int)color < AS_FOLDER_COLOR_COUNT) ? (int)color : AS_FOLDER_COLOR_BLUE;
    *out = k_palettes[idx];
}

void as_dock_folder_monogram(const wchar_t *display_name, const wchar_t *folder_path, wchar_t *out, size_t cap)
{
    if (!out || cap == 0) return;
    out[0] = 0;

    const wchar_t *src = (display_name && display_name[0]) ? display_name : path_leaf(folder_path);
    if (!src || !src[0]) return;

    while (*src == L' ' || *src == L'\t' || *src == L'.' || *src == L'_' || *src == L'-') src++;
    if (!*src) return;

    /* Single CJK / non-ASCII character looks crisp and unmistakable on a macOS folder */
    if ((unsigned)src[0] >= 0x2E80u) {
        if (cap >= 2) {
            out[0] = src[0];
            out[1] = 0;
        }
        return;
    }

    /* Latin / alphanumeric: extract 1-2 uppercase initials (camelCase or word-separated) */
    wchar_t first = 0, second = 0;
    for (const wchar_t *p = src; *p; p++) {
        if (iswalnum(*p)) {
            if (!first) {
                first = towupper(*p);
            } else {
                BOOL boundary = (p > src) && (p[-1] == L' ' || p[-1] == L'-' || p[-1] == L'_' || p[-1] == L'.');
                BOOL camel = (p > src) && iswlower(p[-1]) && iswupper(*p);
                if (boundary || camel) {
                    second = towupper(*p);
                    break;
                }
            }
        }
    }
    if (first && !second) {
        /* Fall back to second alphanumeric char for short acronyms like "UI", "macOS" -> "MA" */
        const wchar_t *p = src;
        while (*p && !iswalnum(*p)) p++;
        if (*p) p++;
        if (*p && iswalnum(*p)) second = towupper(*p);
    }

    if (first && second && cap >= 3) {
        out[0] = first;
        out[1] = second;
        out[2] = 0;
    } else if (first && cap >= 2) {
        out[0] = first;
        out[1] = 0;
    }
}

void as_dock_folder_build_style(const wchar_t *folder_path, const wchar_t *display_name,
    AsDockFolderColor configured_color, AsMacFolderStyle *out)
{
    if (!out) return;
    memset(out, 0, sizeof(*out));
    out->glyph = as_dock_folder_classify(folder_path, display_name);
    AsDockFolderColor resolved = (configured_color == AS_FOLDER_COLOR_AUTO)
        ? as_dock_folder_auto_color(folder_path, display_name, out->glyph)
        : configured_color;
    as_dock_folder_palette(resolved, &out->palette);
    if (out->glyph == AS_FOLDER_GLYPH_NONE) {
        as_dock_folder_monogram(display_name, folder_path, out->monogram, ARRAYSIZE(out->monogram));
    }
}

ULONGLONG as_dock_folder_write_stamp(const wchar_t *folder_path)
{
    if (!folder_path || !folder_path[0]) return 0;
    WIN32_FILE_ATTRIBUTE_DATA fad = {0};
    if (!GetFileAttributesExW(folder_path, GetFileExInfoStandard, &fad)) return 0;
    if (!(fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) return 0;
    ULARGE_INTEGER ui;
    ui.LowPart = fad.ftLastWriteTime.dwLowDateTime;
    ui.HighPart = fad.ftLastWriteTime.dwHighDateTime;
    return ui.QuadPart;
}

static BOOL is_ignored_child_name(const wchar_t *name, DWORD attrs)
{
    if (!name || !name[0]) return TRUE;
    if (wcscmp(name, L".") == 0 || wcscmp(name, L"..") == 0) return TRUE;
    if (attrs & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) return TRUE;
    if (_wcsicmp(name, L"desktop.ini") == 0 ||
        _wcsicmp(name, L"thumbs.db") == 0 ||
        _wcsicmp(name, L".ds_store") == 0) {
        return TRUE;
    }
    return FALSE;
}

static AsDockFolderSort g_sort_mode = AS_FOLDER_SORT_MODIFIED;

static int cmp_folder_children(const void *a, const void *b)
{
    const AsFolderChildEntry *ea = (const AsFolderChildEntry *)a;
    const AsFolderChildEntry *eb = (const AsFolderChildEntry *)b;

    if (g_sort_mode == AS_FOLDER_SORT_MODIFIED) {
        if (ea->modified_ticks > eb->modified_ticks) return -1;
        if (ea->modified_ticks < eb->modified_ticks) return 1;
        return _wcsicmp(ea->name, eb->name);
    }
    if (g_sort_mode == AS_FOLDER_SORT_CREATED) {
        if (ea->created_ticks > eb->created_ticks) return -1;
        if (ea->created_ticks < eb->created_ticks) return 1;
        return _wcsicmp(ea->name, eb->name);
    }
    if (g_sort_mode == AS_FOLDER_SORT_KIND) {
        if (ea->is_dir != eb->is_dir) return ea->is_dir ? -1 : 1;
        int ext_cmp = _wcsicmp(ea->ext, eb->ext);
        if (ext_cmp != 0) return ext_cmp;
        return _wcsicmp(ea->name, eb->name);
    }
    return _wcsicmp(ea->name, eb->name);
}

int as_dock_folder_list_items(const wchar_t *folder_path, AsDockFolderSort sort,
    AsFolderChildEntry *out, int max_out, int *out_total_count)
{
    if (out_total_count) *out_total_count = 0;
    if (!folder_path || !folder_path[0] || !out || max_out <= 0) return 0;

    wchar_t base[AS_PATH_CAP];
    size_t blen = trim_trailing_slashes(folder_path, base, ARRAYSIZE(base));
    if (blen == 0) return 0;

    wchar_t pattern[AS_PATH_CAP];
    if (base[blen - 1] == L'\\') {
        if (swprintf(pattern, ARRAYSIZE(pattern), L"%ls*", base) <= 0) return 0;
    } else {
        if (swprintf(pattern, ARRAYSIZE(pattern), L"%ls\\*", base) <= 0) return 0;
    }

    WIN32_FIND_DATAW fd = {0};
    HANDLE hf = FindFirstFileExW(pattern, FindExInfoBasic, &fd, FindExSearchNameMatch, NULL, 0);
    if (hf == INVALID_HANDLE_VALUE) return 0;

    enum { k_scan_cap = 256 };
    AsFolderChildEntry *buf = (AsFolderChildEntry *)calloc(k_scan_cap, sizeof(AsFolderChildEntry));
    if (!buf) {
        FindClose(hf);
        return 0;
    }

    int scanned = 0;
    int total = 0;
    do {
        if (is_ignored_child_name(fd.cFileName, fd.dwFileAttributes)) continue;
        total++;
        if (scanned >= k_scan_cap) continue;

        AsFolderChildEntry *e = &buf[scanned++];
        lstrcpynW(e->name, fd.cFileName, ARRAYSIZE(e->name));
        if (base[blen - 1] == L'\\') {
            swprintf(e->path, ARRAYSIZE(e->path), L"%ls%ls", base, fd.cFileName);
        } else {
            swprintf(e->path, ARRAYSIZE(e->path), L"%ls\\%ls", base, fd.cFileName);
        }
        e->is_dir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        ULARGE_INTEGER um = { .LowPart = fd.ftLastWriteTime.dwLowDateTime, .HighPart = fd.ftLastWriteTime.dwHighDateTime };
        ULARGE_INTEGER uc = { .LowPart = fd.ftCreationTime.dwLowDateTime, .HighPart = fd.ftCreationTime.dwHighDateTime };
        e->modified_ticks = um.QuadPart;
        e->created_ticks = uc.QuadPart;
        if (!e->is_dir) {
            const wchar_t *dot = wcsrchr(fd.cFileName, L'.');
            if (dot && dot > fd.cFileName) lstrcpynW(e->ext, dot + 1, ARRAYSIZE(e->ext));
        }
    } while (FindNextFileW(hf, &fd));
    FindClose(hf);

    if (out_total_count) *out_total_count = total;

    if (scanned > 1) {
        g_sort_mode = sort;
        qsort(buf, (size_t)scanned, sizeof(buf[0]), cmp_folder_children);
    }

    int count = scanned < max_out ? scanned : max_out;
    for (int i = 0; i < count; i++) out[i] = buf[i];
    free(buf);
    return count;
}

/* --- Pure drop-into-folder path guards & Move/Copy effect rules --- */

static BOOL extract_volume_root(const wchar_t *path, wchar_t *out, size_t cap)
{
    if (!path || !out || cap < 4) return FALSE;
    out[0] = 0;
    if (path[0] && path[1] == L':') {
        out[0] = towupper(path[0]);
        out[1] = L':';
        out[2] = 0;
        return TRUE;
    }
    if ((path[0] == L'\\' && path[1] == L'\\') || (path[0] == L'/' && path[1] == L'/')) {
        /* UNC root: \\server\share */
        const wchar_t *p = path + 2;
        int slashes = 0;
        size_t n = 0;
        out[n++] = L'\\';
        out[n++] = L'\\';
        while (*p && n + 1 < cap) {
            wchar_t ch = (*p == L'/') ? L'\\' : *p;
            if (ch == L'\\') {
                slashes++;
                if (slashes == 2) break;
            }
            out[n++] = towlower(ch);
            p++;
        }
        out[n] = 0;
        return slashes >= 1 && n > 3;
    }
    return FALSE;
}

BOOL as_dock_folder_same_volume(const wchar_t *path_a, const wchar_t *path_b)
{
    wchar_t ra[MAX_PATH], rb[MAX_PATH];
    if (!extract_volume_root(path_a, ra, ARRAYSIZE(ra))) return FALSE;
    if (!extract_volume_root(path_b, rb, ARRAYSIZE(rb))) return FALSE;
    return _wcsicmp(ra, rb) == 0;
}

BOOL as_dock_folder_is_same_or_descendant(const wchar_t *ancestor_dir, const wchar_t *candidate_path)
{
    if (!ancestor_dir || !candidate_path || !ancestor_dir[0] || !candidate_path[0]) return FALSE;
    wchar_t anc[AS_PATH_CAP], cand[AS_PATH_CAP];
    size_t alen = trim_trailing_slashes(ancestor_dir, anc, ARRAYSIZE(anc));
    size_t clen = trim_trailing_slashes(candidate_path, cand, ARRAYSIZE(cand));
    if (alen == 0 || clen < alen) return FALSE;
    if (_wcsnicmp(anc, cand, alen) != 0) return FALSE;
    if (clen == alen) return TRUE;
    /* Drive root "C:\" already ends with backslash */
    if (anc[alen - 1] == L'\\') return TRUE;
    return cand[alen] == L'\\';
}

BOOL as_dock_folder_has_parent(const wchar_t *item_path, const wchar_t *parent_dir)
{
    if (!item_path || !parent_dir || !item_path[0] || !parent_dir[0]) return FALSE;
    wchar_t item[AS_PATH_CAP], parent[AS_PATH_CAP];
    size_t ilen = trim_trailing_slashes(item_path, item, ARRAYSIZE(item));
    trim_trailing_slashes(parent_dir, parent, ARRAYSIZE(parent));
    if (ilen <= 3) return FALSE;
    wchar_t *slash = wcsrchr(item, L'\\');
    if (!slash) return FALSE;
    if (slash == item + 2 && item[1] == L':') {
        /* Parent is drive root like "C:\" */
        slash[1] = 0;
    } else {
        *slash = 0;
    }
    return _wcsicmp(item, parent) == 0;
}

BOOL as_dock_folder_can_accept_path(const wchar_t *dest_dir, const wchar_t *src_path, BOOL is_copy)
{
    if (!dest_dir || !src_path || !dest_dir[0] || !src_path[0]) return FALSE;
    /* Cannot drop a folder into itself or into one of its own subdirectories */
    if (as_dock_folder_is_same_or_descendant(src_path, dest_dir)) return FALSE;
    /* Moving an item into the exact directory it already lives in is a no-op */
    if (!is_copy && as_dock_folder_has_parent(src_path, dest_dir)) return FALSE;
    return TRUE;
}

DWORD as_dock_folder_pick_drop_effect(const wchar_t *dest_dir, const wchar_t *const *src_paths,
    int count, DWORD key_state, DWORD allowed)
{
    if (!dest_dir || !dest_dir[0] || !src_paths || count <= 0) return DROPEFFECT_NONE;

    BOOL want_copy = FALSE;
    if ((key_state & MK_CONTROL) && (allowed & DROPEFFECT_COPY)) {
        want_copy = TRUE;
    } else if ((key_state & MK_SHIFT) && (allowed & DROPEFFECT_MOVE)) {
        want_copy = FALSE;
    } else {
        BOOL all_same_vol = TRUE;
        for (int i = 0; i < count; i++) {
            if (!as_dock_folder_same_volume(src_paths[i], dest_dir)) {
                all_same_vol = FALSE;
                break;
            }
        }
        if (all_same_vol && (allowed & DROPEFFECT_MOVE)) {
            want_copy = FALSE;
        } else if (allowed & DROPEFFECT_COPY) {
            want_copy = TRUE;
        } else if (allowed & DROPEFFECT_MOVE) {
            want_copy = FALSE;
        } else {
            return DROPEFFECT_NONE;
        }
    }

    for (int i = 0; i < count; i++) {
        if (!as_dock_folder_can_accept_path(dest_dir, src_paths[i], want_copy)) {
            return DROPEFFECT_NONE;
        }
    }
    return want_copy ? DROPEFFECT_COPY : DROPEFFECT_MOVE;
}
