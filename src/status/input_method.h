#ifndef AQUASHELL_STATUS_INPUT_METHOD_H
#define AQUASHELL_STATUS_INPUT_METHOD_H

#include "../native/win32_common.h"

#ifdef __cplusplus
extern "C" {
#endif

#define AS_INPUT_MAX_LAYOUTS 16

typedef struct {
    HKL hkl;
    LANGID lang;
    BOOL has_ime;      /* conversion state was readable from the target's IME window */
    BOOL native;       /* Chinese/Japanese/Korean IME is in native-character mode */
    wchar_t label[8];  /* menu bar text: "中", "英", "EN", ... */
} AsInputState;

typedef struct {
    HKL hkl;
    wchar_t name[96];
} AsInputLayout;

/* Pure: short indicator for a language and IME mode. */
void as_input_label(LANGID lang, BOOL has_ime, BOOL native, wchar_t *out, size_t cap);
/* Display name such as "中文(简体，中国)". */
void as_input_language_name(LANGID lang, wchar_t *out, size_t cap);

/* FALSE when target belongs to this process (keep the previous state then). */
BOOL as_input_query(HWND target, AsInputState *out);
int as_input_list_layouts(AsInputLayout *out, int cap);
void as_input_activate(HWND target, HKL hkl);
void as_input_set_native(HWND target, BOOL native);
/* TRUE when the language has a native/alphanumeric IME mode worth offering in the menu. */
BOOL as_input_lang_has_modes(LANGID lang);

#ifdef __cplusplus
}
#endif

#endif
