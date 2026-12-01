#ifndef AQUASHELL_SEARCH_CALCULATOR_H
#define AQUASHELL_SEARCH_CALCULATOR_H

#include "../native/win32_common.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Controlled recursive-descent expression parser (PRD D3 / D5; no eval, no subprocesses).
   Supports + - * / × ÷ ^ (or **) mod % (postfix) ! (factorial), parentheses, unary +/-,
   functions sqrt abs sin cos tan asin acos atan ln log log2 exp floor ceil round, constants pi e.
   Plain numbers without operators/functions return FALSE. */
BOOL as_calc_try_evaluate(const wchar_t *input, double *out_value);

/* Formats a finite double matching reference Calculator.Format (clean integers, G12 without trailing 0s). */
void as_calc_format(double v, wchar_t *out, size_t cap);

#ifdef __cplusplus
}
#endif

#endif
