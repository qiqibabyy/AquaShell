#include "updater.h"
#include "log.h"
#include "paths.h"

#include <bcrypt.h>
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <winhttp.h>

#ifndef AS_VERSION_STR
#define AS_VERSION_STR "0.1.0"
#endif

#ifndef AS_VERSION_WIDE
#define AS_VERSION_WIDE L"0.1.0"
#endif

/* ---------- 纯逻辑：版本解析、GitHub JSON 解析、SHA-256 校验 ---------- */

BOOL as_updater_parse_version(const char *text, int out_parts[3])
{
    if (!text || !out_parts) return FALSE;
    while (*text == ' ' || *text == '\t') ++text;
    if (*text == 'v' || *text == 'V') ++text;
    int parts[3] = { 0, 0, 0 };
    int count = 0;
    const char *p = text;
    while (*p && count < 3) {
        if (*p < '0' || *p > '9') return FALSE;
        int val = 0;
        while (*p >= '0' && *p <= '9') {
            val = val * 10 + (*p - '0');
            if (val > 999999) return FALSE;
            ++p;
        }
        parts[count++] = val;
        if (*p == '.') {
            ++p;
        } else {
            break;
        }
    }
    if (count < 2) return FALSE;
    out_parts[0] = parts[0];
    out_parts[1] = parts[1];
    out_parts[2] = parts[2];
    return TRUE;
}

int as_updater_compare_version(const char *a, const char *b)
{
    int va[3] = { 0, 0, 0 }, vb[3] = { 0, 0, 0 };
    if (!as_updater_parse_version(a, va) || !as_updater_parse_version(b, vb)) return 0;
    for (int i = 0; i < 3; ++i) {
        if (va[i] < vb[i]) return -1;
        if (va[i] > vb[i]) return 1;
    }
    return 0;
}

/* 轻量 JSON 字符串字段解码（处理 \n \r \t \" \\ \/ \uXXXX） */
static const char *skip_json_ws(const char *p, const char *end)
{
    while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) ++p;
    return p;
}

static size_t decode_json_string(const char *p, const char *end, const char **next_out, char *dst, size_t cap)
{
    if (p >= end || *p != '"') return 0;
    ++p;
    size_t out = 0;
    while (p < end && *p != '"') {
        if (*p == '\\' && p + 1 < end) {
            ++p;
            char esc = *p++;
            char ch = 0;
            if (esc == '"' || esc == '\\' || esc == '/') ch = esc;
            else if (esc == 'n') ch = '\n';
            else if (esc == 'r') ch = '\r';
            else if (esc == 't') ch = '\t';
            else if (esc == 'u' && p + 4 <= end) {
                unsigned code = 0;
                BOOL ok = TRUE;
                for (int k = 0; k < 4; ++k) {
                    char c = p[k];
                    code <<= 4;
                    if (c >= '0' && c <= '9') code |= (unsigned)(c - '0');
                    else if (c >= 'a' && c <= 'f') code |= (unsigned)(c - 'a' + 10);
                    else if (c >= 'A' && c <= 'F') code |= (unsigned)(c - 'A' + 10);
                    else ok = FALSE;
                }
                p += 4;
                if (ok && code > 0 && code < 0x10000) {
                    if (code < 0x80) {
                        if (dst && out + 1 < cap) dst[out++] = (char)code;
                    } else if (code < 0x800) {
                        if (dst && out + 2 < cap) {
                            dst[out++] = (char)(0xC0 | (code >> 6));
                            dst[out++] = (char)(0x80 | (code & 0x3F));
                        }
                    } else if (!(code >= 0xD800 && code <= 0xDFFF)) {
                        if (dst && out + 3 < cap) {
                            dst[out++] = (char)(0xE0 | (code >> 12));
                            dst[out++] = (char)(0x80 | ((code >> 6) & 0x3F));
                            dst[out++] = (char)(0x80 | (code & 0x3F));
                        }
                    }
                }
                continue;
            }
            if (ch && dst && out + 1 < cap) dst[out++] = ch;
        } else {
            if (dst && out + 1 < cap) dst[out++] = *p;
            ++p;
        }
    }
    if (p < end && *p == '"') ++p;
    if (dst && cap) dst[out] = '\0';
    if (next_out) *next_out = p;
    return out;
}

static const char *skip_json_value(const char *p, const char *end)
{
    p = skip_json_ws(p, end);
    if (p >= end) return end;
    if (*p == '"') {
        const char *next = p;
        decode_json_string(p, end, &next, NULL, 0);
        return next;
    }
    if (*p == '{' || *p == '[') {
        char open = *p, close = (open == '{') ? '}' : ']';
        int depth = 0;
        while (p < end) {
            if (*p == '"') {
                const char *next = p;
                decode_json_string(p, end, &next, NULL, 0);
                p = next;
                continue;
            }
            if (*p == open) ++depth;
            else if (*p == close && --depth == 0) return p + 1;
            ++p;
        }
        return end;
    }
    while (p < end && *p != ',' && *p != '}' && *p != ']' && *p != ' ' && *p != '\r' && *p != '\n') ++p;
    return p;
}

static void utf8_to_wide_safe(const char *utf8, wchar_t *dst, size_t cap)
{
    if (!dst || !cap) return;
    dst[0] = L'\0';
    if (!utf8 || !utf8[0]) return;
    int n = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, dst, (int)cap);
    if (n <= 0) {
        dst[cap - 1] = L'\0';
    }
}

static BOOL ends_with_ci(const char *s, const char *suffix)
{
    size_t ls = strlen(s), lf = strlen(suffix);
    return ls >= lf && _stricmp(s + ls - lf, suffix) == 0;
}

static void parse_assets_array(const char *p, const char *end,
    char *setup_name, size_t sn_cap, char *setup_url, size_t su_cap, char *setup_sha, size_t ss_cap,
    char *zip_name, size_t zn_cap, char *zip_url, size_t zu_cap, char *zip_sha, size_t zs_cap)
{
    p = skip_json_ws(p, end);
    if (p >= end || *p != '[') return;
    ++p;
    while (p < end) {
        p = skip_json_ws(p, end);
        if (p >= end || *p == ']') break;
        if (*p == ',') { ++p; continue; }
        if (*p != '{') { p = skip_json_value(p, end); continue; }
        ++p;

        char name[192] = { 0 };
        char url[512] = { 0 };
        while (p < end) {
            p = skip_json_ws(p, end);
            if (p >= end || *p == '}') { if (p < end) ++p; break; }
            if (*p == ',') { ++p; continue; }
            char key[64] = { 0 };
            if (*p != '"') break;
            decode_json_string(p, end, &p, key, sizeof(key));
            p = skip_json_ws(p, end);
            if (p >= end || *p != ':') break;
            p = skip_json_ws(p + 1, end);
            if (strcmp(key, "name") == 0 && *p == '"') {
                decode_json_string(p, end, &p, name, sizeof(name));
            } else if (strcmp(key, "browser_download_url") == 0 && *p == '"') {
                decode_json_string(p, end, &p, url, sizeof(url));
            } else {
                p = skip_json_value(p, end);
            }
        }

        if (name[0] && url[0] && strncmp(url, "https://", 8) == 0) {
            if (ends_with_ci(name, ".exe") && strstr(name, "Setup")) {
                snprintf(setup_name, sn_cap, "%s", name);
                snprintf(setup_url, su_cap, "%s", url);
            } else if (ends_with_ci(name, ".exe.sha256") && strstr(name, "Setup")) {
                snprintf(setup_sha, ss_cap, "%s", url);
            } else if (ends_with_ci(name, ".zip")) {
                snprintf(zip_name, zn_cap, "%s", name);
                snprintf(zip_url, zu_cap, "%s", url);
            } else if (ends_with_ci(name, ".zip.sha256")) {
                snprintf(zip_sha, zs_cap, "%s", url);
            }
        }
    }
}

BOOL as_updater_parse_github_release(const char *json, size_t json_len, const char *current_version, AsUpdateInfo *out)
{
    if (!json || !json_len || !out) return FALSE;
    const char *p = json;
    const char *end = json + json_len;
    p = skip_json_ws(p, end);
    if (p >= end || *p != '{') return FALSE;
    ++p;

    char tag[64] = { 0 };
    char title[192] = { 0 };
    char body[2048] = { 0 };
    char html_url[320] = { 0 };
    char setup_name[192] = { 0 }, setup_url[512] = { 0 }, setup_sha[512] = { 0 };
    char zip_name[192] = { 0 }, zip_url[512] = { 0 }, zip_sha[512] = { 0 };

    while (p < end) {
        p = skip_json_ws(p, end);
        if (p >= end || *p == '}') break;
        if (*p == ',') { ++p; continue; }
        if (*p != '"') break;
        char key[64] = { 0 };
        decode_json_string(p, end, &p, key, sizeof(key));
        p = skip_json_ws(p, end);
        if (p >= end || *p != ':') break;
        p = skip_json_ws(p + 1, end);

        if (strcmp(key, "tag_name") == 0 && *p == '"') {
            decode_json_string(p, end, &p, tag, sizeof(tag));
        } else if (strcmp(key, "name") == 0 && *p == '"') {
            decode_json_string(p, end, &p, title, sizeof(title));
        } else if (strcmp(key, "body") == 0 && *p == '"') {
            decode_json_string(p, end, &p, body, sizeof(body));
        } else if (strcmp(key, "html_url") == 0 && *p == '"') {
            decode_json_string(p, end, &p, html_url, sizeof(html_url));
        } else if (strcmp(key, "assets") == 0 && *p == '[') {
            const char *arr_end = skip_json_value(p, end);
            parse_assets_array(p, arr_end,
                setup_name, sizeof(setup_name), setup_url, sizeof(setup_url), setup_sha, sizeof(setup_sha),
                zip_name, sizeof(zip_name), zip_url, sizeof(zip_url), zip_sha, sizeof(zip_sha));
            p = arr_end;
        } else {
            p = skip_json_value(p, end);
        }
    }

    int parsed[3] = { 0, 0, 0 };
    if (!as_updater_parse_version(tag, parsed)) return FALSE;

    const char *cur = (current_version && current_version[0]) ? current_version : AS_VERSION_STR;
    char clean_ver[32];
    snprintf(clean_ver, sizeof(clean_ver), "%d.%d.%d", parsed[0], parsed[1], parsed[2]);

    utf8_to_wide_safe(cur, out->current_version, ARRAYSIZE(out->current_version));
    utf8_to_wide_safe(clean_ver, out->latest_version, ARRAYSIZE(out->latest_version));
    utf8_to_wide_safe(title[0] ? title : tag, out->release_title, ARRAYSIZE(out->release_title));
    utf8_to_wide_safe(body, out->release_notes, ARRAYSIZE(out->release_notes));
    utf8_to_wide_safe(html_url[0] ? html_url : "https://github.com/qiqibabyy/AquaShell/releases",
        out->html_url, ARRAYSIZE(out->html_url));

    if (setup_url[0]) {
        out->asset_is_setup = TRUE;
        utf8_to_wide_safe(setup_name, out->asset_name, ARRAYSIZE(out->asset_name));
        utf8_to_wide_safe(setup_url, out->download_url, ARRAYSIZE(out->download_url));
        utf8_to_wide_safe(setup_sha, out->sha256_url, ARRAYSIZE(out->sha256_url));
    } else if (zip_url[0]) {
        out->asset_is_setup = FALSE;
        utf8_to_wide_safe(zip_name, out->asset_name, ARRAYSIZE(out->asset_name));
        utf8_to_wide_safe(zip_url, out->download_url, ARRAYSIZE(out->download_url));
        utf8_to_wide_safe(zip_sha, out->sha256_url, ARRAYSIZE(out->sha256_url));
    }

    out->has_update = as_updater_compare_version(cur, clean_ver) < 0 ? TRUE : FALSE;
    out->state = out->has_update ? AS_UPD_AVAILABLE : AS_UPD_UP_TO_DATE;
    return TRUE;
}

BOOL as_updater_parse_sha256_text(const char *text, size_t len, char out_hex[65])
{
    if (!text || !len || !out_hex) return FALSE;
    size_t i = 0;
    while (i < len && (text[i] == ' ' || text[i] == '\t' || text[i] == '\r' || text[i] == '\n')) ++i;
    if (len - i < 64) return FALSE;
    for (size_t k = 0; k < 64; ++k) {
        char ch = text[i + k];
        if (ch >= 'A' && ch <= 'F') ch = (char)(ch - 'A' + 'a');
        if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f'))) return FALSE;
        out_hex[k] = ch;
    }
    out_hex[64] = '\0';
    return TRUE;
}

BOOL as_updater_file_sha256(const wchar_t *path, char out_hex[65])
{
    if (!path || !*path || !out_hex) return FALSE;
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    if (file == INVALID_HANDLE_VALUE) return FALSE;

    BCRYPT_ALG_HANDLE alg = NULL;
    BCRYPT_HASH_HANDLE hash = NULL;
    BOOL ok = FALSE;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, NULL, 0) == 0 &&
        BCryptCreateHash(alg, &hash, NULL, 0, NULL, 0, 0) == 0) {
        BYTE buf[32768];
        DWORD got = 0;
        ok = TRUE;
        while (ReadFile(file, buf, sizeof(buf), &got, NULL) && got > 0) {
            if (BCryptHashData(hash, buf, got, 0) != 0) {
                ok = FALSE;
                break;
            }
        }
        BYTE digest[32] = { 0 };
        if (ok && BCryptFinishHash(hash, digest, sizeof(digest), 0) == 0) {
            static const char hex[] = "0123456789abcdef";
            for (int i = 0; i < 32; ++i) {
                out_hex[i * 2] = hex[digest[i] >> 4];
                out_hex[i * 2 + 1] = hex[digest[i] & 0x0F];
            }
            out_hex[64] = '\0';
        } else {
            ok = FALSE;
        }
    }
    if (hash) BCryptDestroyHash(hash);
    if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    CloseHandle(file);
    return ok;
}

/* ---------- WinHTTP 异步请求与自动更新执行 ---------- */

static SRWLOCK g_upd_lock = SRWLOCK_INIT;
static AsUpdateInfo g_upd_info;
static BOOL g_upd_inited;
static BOOL g_upd_busy;
static HWND g_notify_hwnd;
static UINT g_notify_msg;

static void ensure_init_locked(void)
{
    if (g_upd_inited) return;
    memset(&g_upd_info, 0, sizeof(g_upd_info));
    lstrcpynW(g_upd_info.current_version, AS_VERSION_WIDE, ARRAYSIZE(g_upd_info.current_version));
    lstrcpynW(g_upd_info.html_url, AS_UPDATE_RELEASE_FALLBACK_URL, ARRAYSIZE(g_upd_info.html_url));
    g_upd_inited = TRUE;
}

static void notify_listener(void)
{
    HWND hwnd = NULL;
    UINT msg = 0;
    AcquireSRWLockShared(&g_upd_lock);
    hwnd = g_notify_hwnd;
    msg = g_notify_msg;
    ReleaseSRWLockShared(&g_upd_lock);
    if (hwnd && msg && IsWindow(hwnd)) {
        PostMessageW(hwnd, msg, 0, 0);
    }
}

static BOOL winhttp_get_buffer(const wchar_t *url, char **out_buf, size_t *out_len, size_t max_bytes,
    DWORD *out_status)
{
    *out_buf = NULL;
    *out_len = 0;
    if (out_status) *out_status = 0;

    URL_COMPONENTSW uc;
    memset(&uc, 0, sizeof(uc));
    uc.dwStructSize = sizeof(uc);
    wchar_t host[256] = { 0 };
    wchar_t path[1024] = { 0 };
    uc.lpszHostName = host;
    uc.dwHostNameLength = ARRAYSIZE(host);
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = ARRAYSIZE(path);
    if (!WinHttpCrackUrl(url, 0, 0, &uc)) return FALSE;

    HINTERNET session = WinHttpOpen(L"AquaShell/" AS_VERSION_WIDE,
        WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) return FALSE;
    WinHttpSetTimeouts(session, 8000, 8000, 10000, 15000);

    HINTERNET conn = WinHttpConnect(session, host, uc.nPort, 0);
    HINTERNET req = conn ? WinHttpOpenRequest(conn, L"GET", path, NULL, WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES, (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0) : NULL;
    BOOL ok = FALSE;
    if (req) {
        DWORD redir = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
        WinHttpSetOption(req, WINHTTP_OPTION_REDIRECT_POLICY, &redir, sizeof(redir));
        WinHttpAddRequestHeaders(req, L"Accept: application/vnd.github+json\r\n", (DWORD)-1, WINHTTP_ADDREQ_FLAG_ADD);
        if (WinHttpSendRequest(req, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
            WinHttpReceiveResponse(req, NULL)) {
            DWORD status = 0, slen = sizeof(status);
            WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                WINHTTP_HEADER_NAME_BY_INDEX, &status, &slen, WINHTTP_NO_HEADER_INDEX);
            if (out_status) *out_status = status;
            if (status == 200) {
                size_t cap = 16384, used = 0;
                char *buf = malloc(cap + 1);
                if (buf) {
                    ok = TRUE;
                    for (;;) {
                        DWORD avail = 0;
                        if (!WinHttpQueryDataAvailable(req, &avail)) { ok = FALSE; break; }
                        if (!avail) break;
                        if (used + avail > max_bytes) { ok = FALSE; break; }
                        if (used + avail > cap) {
                            size_t next = cap * 2;
                            while (next < used + avail) next *= 2;
                            if (next > max_bytes) next = max_bytes;
                            char *grown = realloc(buf, next + 1);
                            if (!grown) { ok = FALSE; break; }
                            buf = grown;
                            cap = next;
                        }
                        DWORD read = 0;
                        if (!WinHttpReadData(req, buf + used, avail, &read)) { ok = FALSE; break; }
                        used += read;
                    }
                    if (ok) {
                        buf[used] = '\0';
                        *out_buf = buf;
                        *out_len = used;
                    } else {
                        free(buf);
                    }
                }
            }
        }
    }
    if (req) WinHttpCloseHandle(req);
    if (conn) WinHttpCloseHandle(conn);
    WinHttpCloseHandle(session);
    return ok;
}

static BOOL winhttp_download_file(const wchar_t *url, const wchar_t *dest_path, uint64_t max_bytes)
{
    URL_COMPONENTSW uc;
    memset(&uc, 0, sizeof(uc));
    uc.dwStructSize = sizeof(uc);
    wchar_t host[256] = { 0 };
    wchar_t path[1024] = { 0 };
    uc.lpszHostName = host;
    uc.dwHostNameLength = ARRAYSIZE(host);
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = ARRAYSIZE(path);
    if (!WinHttpCrackUrl(url, 0, 0, &uc)) return FALSE;

    HINTERNET session = WinHttpOpen(L"AquaShell/" AS_VERSION_WIDE,
        WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) return FALSE;
    WinHttpSetTimeouts(session, 10000, 10000, 15000, 30000);

    HINTERNET conn = WinHttpConnect(session, host, uc.nPort, 0);
    HINTERNET req = conn ? WinHttpOpenRequest(conn, L"GET", path, NULL, WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES, (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0) : NULL;

    BOOL ok = FALSE;
    HANDLE file = INVALID_HANDLE_VALUE;
    if (req) {
        DWORD redir = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
        WinHttpSetOption(req, WINHTTP_OPTION_REDIRECT_POLICY, &redir, sizeof(redir));
        if (WinHttpSendRequest(req, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
            WinHttpReceiveResponse(req, NULL)) {
            DWORD status = 0, slen = sizeof(status);
            WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                WINHTTP_HEADER_NAME_BY_INDEX, &status, &slen, WINHTTP_NO_HEADER_INDEX);
            wchar_t cl_buf[32] = { 0 };
            DWORD cl_len = sizeof(cl_buf);
            uint64_t total = 0;
            if (WinHttpQueryHeaders(req, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX,
                    cl_buf, &cl_len, WINHTTP_NO_HEADER_INDEX)) {
                total = _wcstoui64(cl_buf, NULL, 10);
            }
            AcquireSRWLockExclusive(&g_upd_lock);
            g_upd_info.total_bytes = total;
            g_upd_info.downloaded_bytes = 0;
            ReleaseSRWLockExclusive(&g_upd_lock);
            notify_listener();

            if (status == 200 && total <= max_bytes) {
                file = CreateFileW(dest_path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
                if (file != INVALID_HANDLE_VALUE) {
                    BYTE buf[32768];
                    uint64_t done = 0;
                    ULONGLONG last_tick = GetTickCount64();
                    ok = TRUE;
                    for (;;) {
                        DWORD avail = 0;
                        if (!WinHttpQueryDataAvailable(req, &avail)) { ok = FALSE; break; }
                        if (!avail) break;
                        while (avail > 0) {
                            DWORD chunk = avail > sizeof(buf) ? (DWORD)sizeof(buf) : avail;
                            DWORD read = 0, written = 0;
                            if (!WinHttpReadData(req, buf, chunk, &read) || !read) { ok = FALSE; break; }
                            if (done + read > max_bytes || !WriteFile(file, buf, read, &written, NULL) || written != read) {
                                ok = FALSE;
                                break;
                            }
                            done += read;
                            avail -= read;
                        }
                        if (!ok) break;
                        ULONGLONG now = GetTickCount64();
                        if (now - last_tick >= 80) {
                            last_tick = now;
                            AcquireSRWLockExclusive(&g_upd_lock);
                            g_upd_info.downloaded_bytes = done;
                            ReleaseSRWLockExclusive(&g_upd_lock);
                            notify_listener();
                        }
                    }
                    CloseHandle(file);
                    file = INVALID_HANDLE_VALUE;
                    if (ok) {
                        AcquireSRWLockExclusive(&g_upd_lock);
                        g_upd_info.downloaded_bytes = done;
                        if (g_upd_info.total_bytes == 0) g_upd_info.total_bytes = done;
                        ReleaseSRWLockExclusive(&g_upd_lock);
                        notify_listener();
                    } else {
                        DeleteFileW(dest_path);
                    }
                }
            }
        }
    }
    if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
    if (req) WinHttpCloseHandle(req);
    if (conn) WinHttpCloseHandle(conn);
    WinHttpCloseHandle(session);
    return ok;
}

static DWORD WINAPI check_worker(void *arg)
{
    (void)arg;
    wchar_t api_url[256];
    swprintf(api_url, ARRAYSIZE(api_url), L"https://%ls%ls", AS_UPDATE_REPO_HOST, AS_UPDATE_REPO_PATH);

    char *body = NULL;
    size_t body_len = 0;
    DWORD status = 0;
    BOOL fetched = winhttp_get_buffer(api_url, &body, &body_len, 256 * 1024, &status);

    AcquireSRWLockExclusive(&g_upd_lock);
    ensure_init_locked();
    if (fetched && body) {
        AsUpdateInfo parsed;
        memset(&parsed, 0, sizeof(parsed));
        if (as_updater_parse_github_release(body, body_len, AS_VERSION_STR, &parsed)) {
            g_upd_info = parsed;
            as_log_info("Updater checked GitHub: current=%s latest=%ls hasUpdate=%d",
                AS_VERSION_STR, parsed.latest_version, parsed.has_update ? 1 : 0);
        } else {
            g_upd_info.state = AS_UPD_ERROR;
            lstrcpynW(g_upd_info.error_message, L"解析发布信息失败，请稍后重试", ARRAYSIZE(g_upd_info.error_message));
        }
    } else {
        g_upd_info.state = AS_UPD_ERROR;
        if (status == 404) {
            lstrcpynW(g_upd_info.error_message, L"尚未发布正式版本（GitHub Releases 为空）", ARRAYSIZE(g_upd_info.error_message));
        } else if (status == 403) {
            lstrcpynW(g_upd_info.error_message, L"GitHub API 频率受限，请稍后再试或直接访问发布页", ARRAYSIZE(g_upd_info.error_message));
        } else {
            lstrcpynW(g_upd_info.error_message, L"无法连接到 GitHub，请检查网络或代理设置", ARRAYSIZE(g_upd_info.error_message));
        }
    }
    g_upd_busy = FALSE;
    ReleaseSRWLockExclusive(&g_upd_lock);

    free(body);
    notify_listener();
    return 0;
}

static BOOL launch_zip_self_updater(const wchar_t *zip_path, const wchar_t *install_dir)
{
    wchar_t upd_dir[AS_PATH_CAP];
    if (!as_paths_local_dir(upd_dir, ARRAYSIZE(upd_dir), TRUE)) return FALSE;
    wchar_t ps_path[AS_PATH_CAP];
    swprintf(ps_path, ARRAYSIZE(ps_path), L"%ls\\updates\\apply-update.ps1", upd_dir);

    wchar_t script[2048];
    swprintf(script, ARRAYSIZE(script),
        L"$ErrorActionPreference='SilentlyContinue'\r\n"
        L"$dir='%ls'\r\n"
        L"$zip='%ls'\r\n"
        L"$exe=Join-Path $dir 'AquaShell.exe'\r\n"
        L"if (Test-Path $exe) { Start-Process -FilePath $exe -ArgumentList '--quit' -Wait }\r\n"
        L"for($i=0;$i -lt 40;$i++){ if(-not (Get-Process -Name AquaShell -ErrorAction SilentlyContinue)){ break }; Start-Sleep -Milliseconds 200 }\r\n"
        L"Expand-Archive -LiteralPath $zip -DestinationPath $dir -Force\r\n"
        L"if (Test-Path $exe) { Start-Process -FilePath $exe -WorkingDirectory $dir }\r\n"
        L"Remove-Item -LiteralPath $zip -Force -ErrorAction SilentlyContinue\r\n",
        install_dir, zip_path);

    int utf8_len = WideCharToMultiByte(CP_UTF8, 0, script, -1, NULL, 0, NULL, NULL);
    if (utf8_len <= 1) return FALSE;
    char *utf8 = malloc((size_t)utf8_len);
    if (!utf8) return FALSE;
    WideCharToMultiByte(CP_UTF8, 0, script, -1, utf8, utf8_len, NULL, NULL);

    HANDLE f = CreateFileW(ps_path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    BOOL wrote = FALSE;
    if (f != INVALID_HANDLE_VALUE) {
        DWORD n = 0;
        wrote = WriteFile(f, utf8, (DWORD)(utf8_len - 1), &n, NULL) && n == (DWORD)(utf8_len - 1);
        CloseHandle(f);
    }
    free(utf8);
    if (!wrote) return FALSE;

    wchar_t cmd[AS_PATH_CAP + 128];
    swprintf(cmd, ARRAYSIZE(cmd),
        L"powershell.exe -NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File \"%ls\"", ps_path);
    STARTUPINFOW si = { .cb = sizeof(si) };
    PROCESS_INFORMATION pi = { 0 };
    BOOL started = CreateProcessW(NULL, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi);
    if (started) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    return started;
}

static DWORD WINAPI download_apply_worker(void *arg)
{
    (void)arg;
    AsUpdateInfo snap;
    as_updater_get_info(&snap);
    if (!snap.download_url[0]) {
        AcquireSRWLockExclusive(&g_upd_lock);
        g_upd_info.state = AS_UPD_ERROR;
        lstrcpynW(g_upd_info.error_message, L"当前版本未附带可自动下载的安装包，请前往发布页手动下载", ARRAYSIZE(g_upd_info.error_message));
        g_upd_busy = FALSE;
        ReleaseSRWLockExclusive(&g_upd_lock);
        notify_listener();
        return 0;
    }

    wchar_t local_dir[AS_PATH_CAP], updates_dir[AS_PATH_CAP], dest_path[AS_PATH_CAP];
    if (!as_paths_local_dir(local_dir, ARRAYSIZE(local_dir), TRUE)) {
        AcquireSRWLockExclusive(&g_upd_lock);
        g_upd_info.state = AS_UPD_ERROR;
        lstrcpynW(g_upd_info.error_message, L"无法创建本地更新缓存目录", ARRAYSIZE(g_upd_info.error_message));
        g_upd_busy = FALSE;
        ReleaseSRWLockExclusive(&g_upd_lock);
        notify_listener();
        return 0;
    }
    swprintf(updates_dir, ARRAYSIZE(updates_dir), L"%ls\\updates", local_dir);
    CreateDirectoryW(updates_dir, NULL);
    const wchar_t *fname = snap.asset_name[0] ? snap.asset_name :
        (snap.asset_is_setup ? L"AquaShell-Setup-update.exe" : L"AquaShell-update.zip");
    swprintf(dest_path, ARRAYSIZE(dest_path), L"%ls\\%ls", updates_dir, fname);

    if (!winhttp_download_file(snap.download_url, dest_path, 64ull * 1024 * 1024)) {
        AcquireSRWLockExclusive(&g_upd_lock);
        g_upd_info.state = AS_UPD_ERROR;
        lstrcpynW(g_upd_info.error_message, L"更新包下载失败，请检查网络连接", ARRAYSIZE(g_upd_info.error_message));
        g_upd_busy = FALSE;
        ReleaseSRWLockExclusive(&g_upd_lock);
        notify_listener();
        return 0;
    }

    /* 若发布页附带了 .sha256 文件，执行真 SHA-256 完整性校验 */
    if (snap.sha256_url[0]) {
        AcquireSRWLockExclusive(&g_upd_lock);
        g_upd_info.state = AS_UPD_VERIFYING;
        ReleaseSRWLockExclusive(&g_upd_lock);
        notify_listener();

        char *sha_body = NULL;
        size_t sha_len = 0;
        char expected[65] = { 0 }, actual[65] = { 0 };
        BOOL sha_ok = FALSE;
        if (winhttp_get_buffer(snap.sha256_url, &sha_body, &sha_len, 4096, NULL) && sha_body) {
            if (as_updater_parse_sha256_text(sha_body, sha_len, expected) &&
                as_updater_file_sha256(dest_path, actual) &&
                strcmp(expected, actual) == 0) {
                sha_ok = TRUE;
            }
            free(sha_body);
        }
        if (!sha_ok) {
            DeleteFileW(dest_path);
            AcquireSRWLockExclusive(&g_upd_lock);
            g_upd_info.state = AS_UPD_ERROR;
            lstrcpynW(g_upd_info.error_message, L"更新包 SHA-256 校验未通过，已中止安装", ARRAYSIZE(g_upd_info.error_message));
            g_upd_busy = FALSE;
            ReleaseSRWLockExclusive(&g_upd_lock);
            notify_listener();
            return 0;
        }
    }

    AcquireSRWLockExclusive(&g_upd_lock);
    g_upd_info.state = AS_UPD_APPLYING;
    ReleaseSRWLockExclusive(&g_upd_lock);
    notify_listener();

    wchar_t install_dir[AS_PATH_CAP];
    if (!as_paths_exe_dir(install_dir, ARRAYSIZE(install_dir))) {
        AcquireSRWLockExclusive(&g_upd_lock);
        g_upd_info.state = AS_UPD_ERROR;
        lstrcpynW(g_upd_info.error_message, L"无法定位当前安装目录", ARRAYSIZE(g_upd_info.error_message));
        g_upd_busy = FALSE;
        ReleaseSRWLockExclusive(&g_upd_lock);
        notify_listener();
        return 0;
    }

    BOOL launched = FALSE;
    if (snap.asset_is_setup) {
        wchar_t cmd[AS_PATH_CAP * 2 + 64];
        swprintf(cmd, ARRAYSIZE(cmd), L"\"%ls\" --silent --update-dir \"%ls\"", dest_path, install_dir);
        STARTUPINFOW si = { .cb = sizeof(si) };
        PROCESS_INFORMATION pi = { 0 };
        launched = CreateProcessW(dest_path, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi);
        if (launched) {
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }
    } else {
        launched = launch_zip_self_updater(dest_path, install_dir);
    }

    AcquireSRWLockExclusive(&g_upd_lock);
    if (!launched) {
        g_upd_info.state = AS_UPD_ERROR;
        lstrcpynW(g_upd_info.error_message, L"无法启动更新安装程序，请手动前往发布页下载", ARRAYSIZE(g_upd_info.error_message));
    }
    g_upd_busy = FALSE;
    ReleaseSRWLockExclusive(&g_upd_lock);
    notify_listener();
    return 0;
}

BOOL as_updater_check_async(HWND notify_hwnd, UINT notify_msg)
{
    AcquireSRWLockExclusive(&g_upd_lock);
    ensure_init_locked();
    if (notify_hwnd) {
        g_notify_hwnd = notify_hwnd;
        g_notify_msg = notify_msg;
    }
    if (g_upd_busy) {
        ReleaseSRWLockExclusive(&g_upd_lock);
        return TRUE;
    }
    g_upd_busy = TRUE;
    g_upd_info.state = AS_UPD_CHECKING;
    g_upd_info.error_message[0] = L'\0';
    HANDLE th = CreateThread(NULL, 0, check_worker, NULL, 0, NULL);
    if (!th) {
        g_upd_busy = FALSE;
        g_upd_info.state = AS_UPD_ERROR;
        ReleaseSRWLockExclusive(&g_upd_lock);
        return FALSE;
    }
    CloseHandle(th);
    ReleaseSRWLockExclusive(&g_upd_lock);
    notify_listener();
    return TRUE;
}

BOOL as_updater_download_and_apply_async(HWND notify_hwnd, UINT notify_msg)
{
    AcquireSRWLockExclusive(&g_upd_lock);
    ensure_init_locked();
    if (notify_hwnd) {
        g_notify_hwnd = notify_hwnd;
        g_notify_msg = notify_msg;
    }
    if (g_upd_busy) {
        ReleaseSRWLockExclusive(&g_upd_lock);
        return FALSE;
    }
    g_upd_busy = TRUE;
    g_upd_info.state = AS_UPD_DOWNLOADING;
    g_upd_info.downloaded_bytes = 0;
    g_upd_info.total_bytes = 0;
    g_upd_info.error_message[0] = L'\0';
    HANDLE th = CreateThread(NULL, 0, download_apply_worker, NULL, 0, NULL);
    if (!th) {
        g_upd_busy = FALSE;
        g_upd_info.state = AS_UPD_ERROR;
        ReleaseSRWLockExclusive(&g_upd_lock);
        return FALSE;
    }
    CloseHandle(th);
    ReleaseSRWLockExclusive(&g_upd_lock);
    notify_listener();
    return TRUE;
}

void as_updater_get_info(AsUpdateInfo *out)
{
    if (!out) return;
    AcquireSRWLockShared(&g_upd_lock);
    if (g_upd_inited) {
        *out = g_upd_info;
    } else {
        memset(out, 0, sizeof(*out));
        lstrcpynW(out->current_version, AS_VERSION_WIDE, ARRAYSIZE(out->current_version));
        lstrcpynW(out->html_url, AS_UPDATE_RELEASE_FALLBACK_URL, ARRAYSIZE(out->html_url));
    }
    ReleaseSRWLockShared(&g_upd_lock);
}

void as_updater_detach_window(HWND notify_hwnd)
{
    AcquireSRWLockExclusive(&g_upd_lock);
    if (g_notify_hwnd == notify_hwnd) {
        g_notify_hwnd = NULL;
        g_notify_msg = 0;
    }
    ReleaseSRWLockExclusive(&g_upd_lock);
}
