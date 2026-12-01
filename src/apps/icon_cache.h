#ifndef AQUASHELL_APPS_ICON_CACHE_H
#define AQUASHELL_APPS_ICON_CACHE_H

#include "../native/win32_common.h"
#include "../render/render.h"

enum { AS_ICON_CACHE_MAX_FILES = 512 };

/* Unit-testable disk cache filename generator: <icon-cache>\<24-hex-SHA1>.png */
BOOL as_icon_cache_build_path(const wchar_t *source, int size_px, wchar_t *out_path, size_t cap);

/* Loads from 7-day PNG cache, or extracts via WIC/IShellItemImageFactory and writes PNG to cache */
AsBitmap *as_icon_cache_load(const wchar_t *source, const wchar_t *fallback_icon_file, int icon_index, int size_px);

/* Thread-safe STA worker variant (creates thread-local WIC factory; safe on background STA threads) */
AsBitmap *as_icon_cache_load_sta(const wchar_t *source, const wchar_t *fallback_icon_file, int icon_index, int size_px);

/* Enforces the <= 512 PNG files cap in %LOCALAPPDATA%\AquaShell\icon-cache */
void as_icon_cache_prune(void);

#endif
