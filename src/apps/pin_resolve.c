#include "pin_resolve.h"
#include <stdio.h>
#include <string.h>
#include <wchar.h>

static const wchar_t *path_extension(const wchar_t *path)
{
    if (!path) return NULL;
    const wchar_t *base = wcsrchr(path, L'\\');
    const wchar_t *slash = wcsrchr(path, L'/');
    if (slash && (!base || slash > base)) base = slash;
    base = base ? base + 1 : path;
    const wchar_t *dot = wcsrchr(base, L'.');
    return (dot && dot != base) ? dot : NULL;
}

static BOOL ext_in(const wchar_t *ext, const wchar_t *const *list, size_t n)
{
    if (!ext) return FALSE;
    for (size_t i = 0; i < n; i++) {
        if (_wcsicmp(ext, list[i]) == 0) return TRUE;
    }
    return FALSE;
}

BOOL as_pin_is_program_extension(const wchar_t *path)
{
    static const wchar_t *const k_programs[] = {
        L".exe", L".com", L".bat", L".cmd", L".ps1", L".msc", L".cpl", L".appref-ms"
    };
    return ext_in(path_extension(path), k_programs, ARRAYSIZE(k_programs));
}

AsPinClass as_pin_class_for_path(const wchar_t *path, BOOL is_directory)
{
    if (!path || !path[0]) return AS_PIN_CLASS_UNSUPPORTED;
    if (is_directory) return AS_PIN_CLASS_FOLDER;
    static const wchar_t *const k_urls[] = { L".url", L".website" };
    const wchar_t *ext = path_extension(path);
    if (ext && _wcsicmp(ext, L".lnk") == 0) return AS_PIN_CLASS_APP;
    if (as_pin_is_program_extension(path)) return AS_PIN_CLASS_APP;
    if (ext_in(ext, k_urls, ARRAYSIZE(k_urls))) return AS_PIN_CLASS_URL;
    return AS_PIN_CLASS_DOCUMENT;
}

BOOL as_pin_class_uses_files_zone(AsPinClass cls)
{
    return cls == AS_PIN_CLASS_DOCUMENT || cls == AS_PIN_CLASS_FOLDER || cls == AS_PIN_CLASS_URL;
}

BOOL as_pin_is_files_zone(const AsPinnedApp *pin)
{
    return pin && _wcsicmp(pin->zone, L"files") == 0;
}

void as_pin_set_zone(AsPinnedApp *pin, AsPinClass cls)
{
    if (!pin) return;
    lstrcpynW(pin->zone, as_pin_class_uses_files_zone(cls) ? L"files" : L"apps", ARRAYSIZE(pin->zone));
    if (as_pin_class_uses_files_zone(cls)) pin->show_in_launchpad = FALSE;
}

void as_pin_make_identity(const wchar_t *prefix, const wchar_t *value, wchar_t *out, size_t cap)
{
    if (!out || cap == 0) return;
    out[0] = 0;
    if (!prefix || !value || !value[0]) return;
    swprintf(out, cap, L"%ls:%ls", prefix, value);
    _wcslwr(out);
}

static BOOL is_scheme_char(wchar_t ch)
{
    return (ch >= L'a' && ch <= L'z') || (ch >= L'A' && ch <= L'Z') ||
        (ch >= L'0' && ch <= L'9') || ch == L'+' || ch == L'-' || ch == L'.';
}

/* Splits "scheme://host/rest" into its parts; mailto: style URLs have no host. */
static BOOL split_url(const wchar_t *url, const wchar_t **scheme_end, const wchar_t **host, const wchar_t **host_end)
{
    if (!url) return FALSE;
    const wchar_t *p = url;
    while (*p && is_scheme_char(*p)) p++;
    if (p == url || *p != L':') return FALSE;
    *scheme_end = p;
    if (p[1] == L'/' && p[2] == L'/') {
        *host = p + 3;
        const wchar_t *h = *host;
        while (*h && *h != L'/' && *h != L'?' && *h != L'#') h++;
        *host_end = h;
        return *host_end > *host;
    }
    if (_wcsnicmp(url, L"mailto:", 7) == 0 && url[7]) {
        *host = *host_end = p + 1;
        return TRUE;
    }
    return FALSE;
}

static void trim_copy(const wchar_t *src, wchar_t *dst, size_t cap)
{
    while (*src == L' ' || *src == L'\t' || *src == L'\r' || *src == L'\n') src++;
    lstrcpynW(dst, src, (int)cap);
    size_t n = wcslen(dst);
    while (n > 0 && (dst[n - 1] == L' ' || dst[n - 1] == L'\t' || dst[n - 1] == L'\r' || dst[n - 1] == L'\n')) {
        dst[--n] = 0;
    }
}

BOOL as_pin_normalize_url(const wchar_t *url, wchar_t *out, size_t cap)
{
    if (!out || cap < 8) return FALSE;
    out[0] = 0;
    if (!url) return FALSE;
    wchar_t buf[AS_PATH_CAP];
    trim_copy(url, buf, ARRAYSIZE(buf));
    const wchar_t *scheme_end, *host, *host_end;
    if (!split_url(buf, &scheme_end, &host, &host_end)) return FALSE;

    size_t scheme_len = (size_t)(scheme_end - buf);
    if (host == host_end) {
        swprintf(out, cap, L"%ls", buf);
        _wcslwr(out);
        return TRUE;
    }
    const wchar_t *h = host;
    const wchar_t *at = NULL;
    for (const wchar_t *q = host; q < host_end; q++) if (*q == L'@') at = q;
    if (at) h = at + 1;
    if (host_end - h > 4 && _wcsnicmp(h, L"www.", 4) == 0) h += 4;

    wchar_t rest[AS_PATH_CAP];
    lstrcpynW(rest, host_end, ARRAYSIZE(rest));
    wchar_t *hash = wcschr(rest, L'#');
    if (hash) *hash = 0;
    size_t rn = wcslen(rest);
    while (rn > 0 && rest[rn - 1] == L'/') rest[--rn] = 0;

    int written = swprintf(out, cap, L"%.*ls://%.*ls", (int)scheme_len, buf, (int)(host_end - h), h);
    if (written < 0) return FALSE;
    _wcslwr(out);
    if ((size_t)written + rn + 1 > cap) return FALSE;
    wcscat(out, rest);
    return TRUE;
}

BOOL as_pin_url_host(const wchar_t *url, wchar_t *out, size_t cap)
{
    if (!out || cap < 2) return FALSE;
    out[0] = 0;
    wchar_t buf[AS_PATH_CAP];
    if (!url) return FALSE;
    trim_copy(url, buf, ARRAYSIZE(buf));
    const wchar_t *scheme_end, *host, *host_end;
    if (!split_url(buf, &scheme_end, &host, &host_end) || host == host_end) return FALSE;
    const wchar_t *h = host;
    for (const wchar_t *q = host; q < host_end; q++) if (*q == L'@') h = q + 1;
    if (host_end - h > 4 && _wcsnicmp(h, L"www.", 4) == 0) h += 4;
    const wchar_t *colon = NULL;
    for (const wchar_t *q = h; q < host_end; q++) if (*q == L':') colon = q;
    const wchar_t *end = colon ? colon : host_end;
    if (end <= h) return FALSE;
    swprintf(out, cap, L"%.*ls", (int)(end - h), h);
    _wcslwr(out);
    return TRUE;
}

static BOOL is_web_address(const wchar_t *s)
{
    const wchar_t *scheme_end, *host, *host_end;
    return s && split_url(s, &scheme_end, &host, &host_end) && (scheme_end - s) > 1;
}

void as_pin_identity_for_pin(const AsPinnedApp *pin, wchar_t *out, size_t cap)
{
    if (!out || cap == 0) return;
    out[0] = 0;
    if (!pin) return;
    const wchar_t *kind = pin->kind;
    if (_wcsicmp(kind, L"internal") == 0) {
        as_pin_make_identity(L"internal", pin->target[0] ? pin->target : pin->id, out, cap);
        return;
    }
    if (pin->app_user_model_id[0]) {
        as_pin_make_identity(L"aumid", pin->app_user_model_id, out, cap);
        return;
    }
    if (_wcsicmp(kind, L"aumid") == 0 || _wcsicmp(kind, L"uwp") == 0) {
        const wchar_t *t = pin->target;
        if (_wcsnicmp(t, L"shell:AppsFolder\\", 17) == 0) t += 17;
        as_pin_make_identity(L"aumid", t, out, cap);
        return;
    }
    if (_wcsicmp(kind, L"url") == 0 && is_web_address(pin->target)) {
        wchar_t norm[AS_PATH_CAP];
        if (as_pin_normalize_url(pin->target, norm, ARRAYSIZE(norm))) {
            swprintf(out, cap, L"url:%ls", norm);
            return;
        }
    }
    if (_wcsicmp(kind, L"shellitem") == 0) {
        as_pin_make_identity(L"pidl", pin->target, out, cap);
        return;
    }
    if (_wcsicmp(kind, L"exe") == 0 || _wcsicmp(kind, L"shell") == 0 || _wcsicmp(kind, L"appref-ms") == 0) {
        as_pin_make_identity(L"exe", pin->target, out, cap);
        return;
    }
    as_pin_make_identity(L"file", pin->target, out, cap);
}

int as_pin_find_duplicate(const AsConfig *cfg, const AsPinCandidate *c)
{
    if (!cfg || !c) return -1;
    wchar_t own[AS_PIN_IDENTITY_CAP];
    as_pin_identity_for_pin(&c->pin, own, ARRAYSIZE(own));
    for (int i = 0; i < cfg->dock.pinned_count; i++) {
        const AsPinnedApp *p = &cfg->dock.pinned[i];
        if (c->pin.id[0] && _wcsicmp(p->id, c->pin.id) == 0) return i;
        wchar_t other[AS_PIN_IDENTITY_CAP];
        as_pin_identity_for_pin(p, other, ARRAYSIZE(other));
        if (!other[0]) continue;
        if ((c->identity[0] && wcscmp(other, c->identity) == 0) || (own[0] && wcscmp(other, own) == 0)) return i;
    }
    return -1;
}

int as_pins_zone_count(const AsConfig *cfg, BOOL files_zone)
{
    if (!cfg) return 0;
    int n = 0;
    for (int i = 0; i < cfg->dock.pinned_count; i++) {
        if (as_pin_is_files_zone(&cfg->dock.pinned[i]) == (files_zone ? TRUE : FALSE)) n++;
    }
    return n;
}

int as_pins_zone_insert_index(const AsConfig *cfg, BOOL files_zone, int zone_index)
{
    if (!cfg) return 0;
    BOOL want = files_zone ? TRUE : FALSE;
    int seen = 0, last = -1, first_other = -1;
    for (int i = 0; i < cfg->dock.pinned_count; i++) {
        if (as_pin_is_files_zone(&cfg->dock.pinned[i]) == want) {
            if (zone_index >= 0 && seen == zone_index) return i;
            seen++;
            last = i;
        } else if (first_other < 0) {
            first_other = i;
        }
    }
    if (last >= 0) return last + 1;
    if (!files_zone && first_other >= 0) return first_other;
    return cfg->dock.pinned_count;
}

BOOL as_pin_build_url_candidate(const wchar_t *url, const wchar_t *title, AsPinCandidate *out)
{
    if (!out) return FALSE;
    memset(out, 0, sizeof(*out));
    wchar_t clean[AS_PATH_CAP];
    if (!url) return FALSE;
    trim_copy(url, clean, ARRAYSIZE(clean));
    wchar_t norm[AS_PATH_CAP];
    if (!is_web_address(clean) || !as_pin_normalize_url(clean, norm, ARRAYSIZE(norm))) return FALSE;

    out->cls = AS_PIN_CLASS_URL;
    swprintf(out->identity, ARRAYSIZE(out->identity), L"url:%ls", norm);
    lstrcpynW(out->pin.id, out->identity, ARRAYSIZE(out->pin.id));
    lstrcpynW(out->pin.kind, L"url", ARRAYSIZE(out->pin.kind));
    lstrcpynW(out->pin.target, clean, ARRAYSIZE(out->pin.target));

    wchar_t name[128] = {0};
    if (title) trim_copy(title, name, ARRAYSIZE(name));
    size_t n = wcslen(name);
    if (n > 4 && _wcsicmp(name + n - 4, L".url") == 0) name[n - 4] = 0;
    if (!name[0] && !as_pin_url_host(clean, name, ARRAYSIZE(name))) {
        lstrcpynW(name, clean, ARRAYSIZE(name));
    }
    lstrcpynW(out->pin.name, name, ARRAYSIZE(out->pin.name));
    as_pin_set_zone(&out->pin, AS_PIN_CLASS_URL);
    return TRUE;
}

BOOL as_pin_candidate_can_open_with(const AsPinCandidate *c)
{
    if (!c) return FALSE;
    if (c->cls == AS_PIN_CLASS_URL) return c->pin.target[0] != 0;
    if (c->cls != AS_PIN_CLASS_DOCUMENT && c->cls != AS_PIN_CLASS_FOLDER) return FALSE;
    if (_wcsicmp(c->pin.kind, L"shellitem") == 0) return FALSE;
    const wchar_t *t = c->pin.target;
    return t[0] && (t[1] == L':' || (t[0] == L'\\' && t[1] == L'\\'));
}

const wchar_t *as_pin_candidate_filesystem_path(const AsPinCandidate *c)
{
    if (!c) return NULL;
    if (_wcsicmp(c->pin.kind, L"shellitem") == 0 ||
        _wcsicmp(c->pin.kind, L"aumid") == 0 ||
        _wcsicmp(c->pin.kind, L"uwp") == 0 ||
        _wcsicmp(c->pin.kind, L"internal") == 0) {
        return NULL;
    }
    const wchar_t *t = c->pin.target;
    if (!t[0]) return NULL;
    if ((t[1] == L':' && (t[2] == L'\\' || t[2] == L'/')) || (t[0] == L'\\' && t[1] == L'\\')) {
        return t;
    }
    return NULL;
}
