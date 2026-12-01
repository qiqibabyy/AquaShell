#include "calculator.h"
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <wctype.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
#ifndef M_E
#define M_E 2.71828182845904523536
#endif

typedef struct {
    const wchar_t *s;
    size_t len;
    size_t pos;
    BOOL had_operator;
    BOOL error;
    int depth;
} CalcParser;

static size_t normalize_expr(const wchar_t *input, wchar_t *out, size_t cap)
{
    if (!input || !out || cap < 2) return 0;
    size_t in_len = wcslen(input);
    if (in_len == 0 || in_len > 200) return 0;

    size_t w = 0;
    for (size_t i = 0; i < in_len && w + 1 < cap; i++) {
        wchar_t c = input[i];
        if (c == L'*' && i + 1 < in_len && input[i + 1] == L'*') {
            out[w++] = L'^';
            i++;
            continue;
        }
        switch (c) {
        case 0xFF08: c = L'('; break; /* （ */
        case 0xFF09: c = L')'; break; /* ） */
        case 0xFF0B: c = L'+'; break; /* ＋ */
        case 0xFF0D: c = L'-'; break; /* － */
        case 0xFF0A: c = L'*'; break; /* ＊ */
        case 0x00D7: c = L'*'; break; /* × */
        case 0x00F7: c = L'/'; break; /* ÷ */
        case 0xFF0F: c = L'/'; break; /* ／ */
        case 0xFF05: c = L'%'; break; /* ％ */
        case 0xFF3E: c = L'^'; break; /* ＾ */
        case 0xFF1D: c = L'='; break; /* ＝ */
        case 0xFF0C: c = L','; break; /* ， */
        case 0x3002: c = L'.'; break; /* 。 */
        default: break;
        }
        out[w++] = c;
    }
    out[w] = 0;

    /* Trim leading/trailing whitespace, then trailing '=', then whitespace again */
    size_t start = 0;
    while (start < w && iswspace(out[start])) start++;
    size_t end = w;
    while (end > start && iswspace(out[end - 1])) end--;
    while (end > start && out[end - 1] == L'=') end--;
    while (end > start && iswspace(out[end - 1])) end--;

    size_t out_len = end - start;
    if (start > 0 && out_len > 0) {
        memmove(out, out + start, out_len * sizeof(wchar_t));
    }
    out[out_len] = 0;
    return out_len;
}

static void skip_spaces(CalcParser *p)
{
    while (p->pos < p->len && iswspace(p->s[p->pos])) p->pos++;
}

static BOOL eat_char(CalcParser *p, wchar_t c)
{
    skip_spaces(p);
    if (p->pos < p->len && p->s[p->pos] == c) {
        p->pos++;
        return TRUE;
    }
    return FALSE;
}

static BOOL eat_word(CalcParser *p, const wchar_t *word)
{
    skip_spaces(p);
    size_t wlen = wcslen(word);
    if (p->pos + wlen > p->len) return FALSE;
    for (size_t i = 0; i < wlen; i++) {
        if (towlower(p->s[p->pos + i]) != towlower(word[i])) return FALSE;
    }
    if (p->pos + wlen < p->len && iswalpha(p->s[p->pos + wlen])) return FALSE;
    p->pos += wlen;
    return TRUE;
}

static double parse_expr(CalcParser *p);
static double parse_unary(CalcParser *p);

static double parse_number(CalcParser *p)
{
    char buf[128];
    size_t w = 0;
    BOOL saw_digit = FALSE;
    BOOL saw_dot = FALSE;

    while (p->pos < p->len) {
        wchar_t c = p->s[p->pos];
        if (c >= L'0' && c <= L'9') {
            saw_digit = TRUE;
            if (w + 1 < sizeof(buf)) buf[w++] = (char)c;
            p->pos++;
        } else if (c == L'.') {
            if (saw_dot) { p->error = TRUE; return 0.0; }
            saw_dot = TRUE;
            if (w + 1 < sizeof(buf)) buf[w++] = '.';
            p->pos++;
        } else if (c == L'_') {
            p->pos++;
        } else {
            break;
        }
    }

    if (!saw_digit) {
        p->error = TRUE;
        return 0.0;
    }

    if (p->pos + 1 < p->len && (p->s[p->pos] == L'e' || p->s[p->pos] == L'E')) {
        wchar_t next = p->s[p->pos + 1];
        if ((next >= L'0' && next <= L'9') || next == L'+' || next == L'-') {
            if (w + 1 < sizeof(buf)) buf[w++] = 'e';
            p->pos++;
            if (next == L'+' || next == L'-') {
                if (w + 1 < sizeof(buf)) buf[w++] = (char)next;
                p->pos++;
            }
            BOOL exp_digit = FALSE;
            while (p->pos < p->len && p->s[p->pos] >= L'0' && p->s[p->pos] <= L'9') {
                exp_digit = TRUE;
                if (w + 1 < sizeof(buf)) buf[w++] = (char)p->s[p->pos];
                p->pos++;
            }
            if (!exp_digit) {
                p->error = TRUE;
                return 0.0;
            }
        }
    }

    buf[w] = 0;
    char *endp = NULL;
    double val = strtod(buf, &endp);
    if (!endp || *endp != 0 || isnan(val) || isinf(val)) {
        p->error = TRUE;
        return 0.0;
    }
    return val;
}

static double parse_primary(CalcParser *p)
{
    if (p->error) return 0.0;
    if (++p->depth > 64) {
        p->error = TRUE;
        return 0.0;
    }

    skip_spaces(p);
    double result = 0.0;

    if (eat_char(p, L'(')) {
        result = parse_expr(p);
        if (!eat_char(p, L')')) p->error = TRUE;
    } else if (p->pos < p->len && ((p->s[p->pos] >= L'0' && p->s[p->pos] <= L'9') || p->s[p->pos] == L'.')) {
        result = parse_number(p);
    } else if (p->pos < p->len && p->s[p->pos] == 0x03C0) { /* π */
        p->pos++;
        result = M_PI;
    } else if (p->pos < p->len && iswalpha(p->s[p->pos])) {
        wchar_t ident[32];
        size_t iw = 0;
        while (p->pos < p->len && iswalnum(p->s[p->pos])) {
            if (iw + 1 < ARRAYSIZE(ident)) {
                ident[iw++] = (wchar_t)towlower(p->s[p->pos]);
            }
            p->pos++;
        }
        ident[iw] = 0;

        if (wcscmp(ident, L"pi") == 0) {
            result = M_PI;
        } else if (wcscmp(ident, L"e") == 0) {
            result = M_E;
        } else {
            if (!eat_char(p, L'(')) {
                p->error = TRUE;
            } else {
                double a = parse_expr(p);
                if (!eat_char(p, L')')) {
                    p->error = TRUE;
                } else if (!p->error) {
                    p->had_operator = TRUE;
                    if (wcscmp(ident, L"sqrt") == 0) {
                        if (a < 0.0) p->error = TRUE;
                        else result = sqrt(a);
                    } else if (wcscmp(ident, L"abs") == 0) {
                        result = fabs(a);
                    } else if (wcscmp(ident, L"sin") == 0) {
                        result = sin(a);
                    } else if (wcscmp(ident, L"cos") == 0) {
                        result = cos(a);
                    } else if (wcscmp(ident, L"tan") == 0) {
                        result = tan(a);
                    } else if (wcscmp(ident, L"asin") == 0) {
                        if (a < -1.0 || a > 1.0) p->error = TRUE;
                        else result = asin(a);
                    } else if (wcscmp(ident, L"acos") == 0) {
                        if (a < -1.0 || a > 1.0) p->error = TRUE;
                        else result = acos(a);
                    } else if (wcscmp(ident, L"atan") == 0) {
                        result = atan(a);
                    } else if (wcscmp(ident, L"ln") == 0) {
                        if (a <= 0.0) p->error = TRUE;
                        else result = log(a);
                    } else if (wcscmp(ident, L"log") == 0) {
                        if (a <= 0.0) p->error = TRUE;
                        else result = log10(a);
                    } else if (wcscmp(ident, L"log2") == 0) {
                        if (a <= 0.0) p->error = TRUE;
                        else result = log2(a);
                    } else if (wcscmp(ident, L"exp") == 0) {
                        result = exp(a);
                    } else if (wcscmp(ident, L"floor") == 0) {
                        result = floor(a);
                    } else if (wcscmp(ident, L"ceil") == 0) {
                        result = ceil(a);
                    } else if (wcscmp(ident, L"round") == 0) {
                        result = round(a);
                    } else {
                        p->error = TRUE;
                    }
                }
            }
        }
    } else {
        p->error = TRUE;
    }

    p->depth--;
    return result;
}

static double parse_postfix(CalcParser *p)
{
    double v = parse_primary(p);
    while (!p->error) {
        skip_spaces(p);
        if (p->pos < p->len && p->s[p->pos] == L'%') {
            p->pos++;
            p->had_operator = TRUE;
            v /= 100.0;
        } else if (p->pos < p->len && p->s[p->pos] == L'!') {
            p->pos++;
            p->had_operator = TRUE;
            if (v < 0.0 || v > 170.0 || v != floor(v)) {
                p->error = TRUE;
                return 0.0;
            }
            double f = 1.0;
            int n = (int)v;
            for (int k = 2; k <= n; k++) f *= (double)k;
            v = f;
        } else {
            break;
        }
    }
    return v;
}

static double parse_power(CalcParser *p)
{
    double b = parse_postfix(p);
    if (!p->error && eat_char(p, L'^')) {
        p->had_operator = TRUE;
        double e = parse_unary(p); /* right-associative: 2^3^2 = 512 */
        if (!p->error) b = pow(b, e);
    }
    return b;
}

static double parse_unary(CalcParser *p)
{
    if (p->error) return 0.0;
    if (++p->depth > 64) {
        p->error = TRUE;
        return 0.0;
    }
    double r;
    if (eat_char(p, L'-')) {
        r = -parse_unary(p);
    } else if (eat_char(p, L'+')) {
        r = parse_unary(p);
    } else {
        r = parse_power(p);
    }
    p->depth--;
    return r;
}

static double parse_term(CalcParser *p)
{
    double v = parse_unary(p);
    while (!p->error) {
        if (eat_char(p, L'*')) {
            p->had_operator = TRUE;
            v *= parse_unary(p);
        } else if (eat_char(p, L'/')) {
            p->had_operator = TRUE;
            double d = parse_unary(p);
            if (d == 0.0) {
                p->error = TRUE;
                return 0.0;
            }
            v /= d;
        } else if (eat_word(p, L"mod")) {
            p->had_operator = TRUE;
            double d = parse_unary(p);
            if (d == 0.0) {
                p->error = TRUE;
                return 0.0;
            }
            v = fmod(v, d);
        } else {
            break;
        }
    }
    return v;
}

static double parse_expr(CalcParser *p)
{
    double v = parse_term(p);
    while (!p->error) {
        if (eat_char(p, L'+')) {
            p->had_operator = TRUE;
            v += parse_term(p);
        } else if (eat_char(p, L'-')) {
            p->had_operator = TRUE;
            v -= parse_term(p);
        } else {
            break;
        }
    }
    return v;
}

BOOL as_calc_try_evaluate(const wchar_t *input, double *out_value)
{
    if (out_value) *out_value = 0.0;
    if (!input || !input[0]) return FALSE;

    wchar_t norm[256];
    size_t len = normalize_expr(input, norm, ARRAYSIZE(norm));
    if (len == 0) return FALSE;

    CalcParser p = { norm, len, 0, FALSE, FALSE, 0 };
    double val = parse_expr(&p);
    skip_spaces(&p);

    if (p.error || p.pos != p.len || !p.had_operator) return FALSE;
    if (isnan(val) || isinf(val)) return FALSE;

    if (out_value) *out_value = val;
    return TRUE;
}

void as_calc_format(double v, wchar_t *out, size_t cap)
{
    if (!out || cap == 0) return;
    out[0] = 0;

    if (fabs(v) < 1e15 && fabs(v - round(v)) < 1e-9) {
        double r = round(v);
        if (r == 0.0) r = 0.0; /* eliminate -0 */
        swprintf(out, cap, L"%.0f", r);
        return;
    }

    char tmp[64];
    snprintf(tmp, sizeof(tmp), "%.12G", v);
    if (!strchr(tmp, 'E') && !strchr(tmp, 'e') && strchr(tmp, '.')) {
        size_t n = strlen(tmp);
        while (n > 0 && tmp[n - 1] == '0') tmp[--n] = 0;
        if (n > 0 && tmp[n - 1] == '.') tmp[--n] = 0;
    }
    MultiByteToWideChar(CP_UTF8, 0, tmp, -1, out, (int)cap);
}
