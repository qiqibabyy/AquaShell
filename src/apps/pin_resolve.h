#ifndef AQUASHELL_APPS_PIN_RESOLVE_H
#define AQUASHELL_APPS_PIN_RESOLVE_H

#include "../native/win32_common.h"
#include "../core/config.h"

enum {
    AS_PIN_IDENTITY_CAP = AS_PATH_CAP + 8,
    AS_PIN_MAX_DROP_ITEMS = 16
};

typedef enum {
    AS_PIN_CLASS_APP = 0,      /* programs, Store apps, shortcuts to programs */
    AS_PIN_CLASS_DOCUMENT,     /* plain files, shortcuts to files */
    AS_PIN_CLASS_FOLDER,       /* folders, libraries, virtual folders such as This PC */
    AS_PIN_CLASS_URL,          /* .url / .website files and web addresses */
    AS_PIN_CLASS_UNSUPPORTED
} AsPinClass;

typedef struct {
    AsPinClass cls;
    AsPinnedApp pin;
    /* Dedup key: aumid:<id> | exe:<path> | file:<path> | url:<normalized> | pidl:<parsing name> (lowercase) */
    wchar_t identity[AS_PIN_IDENTITY_CAP];
    BOOL target_missing;
} AsPinCandidate;

/* Pure helpers (unit-tested) */
BOOL as_pin_is_program_extension(const wchar_t *path);
AsPinClass as_pin_class_for_path(const wchar_t *path, BOOL is_directory);
BOOL as_pin_class_uses_files_zone(AsPinClass cls);
BOOL as_pin_is_files_zone(const AsPinnedApp *pin);
void as_pin_set_zone(AsPinnedApp *pin, AsPinClass cls);
void as_pin_make_identity(const wchar_t *prefix, const wchar_t *value, wchar_t *out, size_t cap);
BOOL as_pin_normalize_url(const wchar_t *url, wchar_t *out, size_t cap);
BOOL as_pin_url_host(const wchar_t *url, wchar_t *out, size_t cap);
void as_pin_identity_for_pin(const AsPinnedApp *pin, wchar_t *out, size_t cap);
int  as_pin_find_duplicate(const AsConfig *cfg, const AsPinCandidate *c);
int  as_pins_zone_count(const AsConfig *cfg, BOOL files_zone);
int  as_pins_zone_insert_index(const AsConfig *cfg, BOOL files_zone, int zone_index);
BOOL as_pin_build_url_candidate(const wchar_t *url, const wchar_t *title, AsPinCandidate *out);
BOOL as_pin_candidate_can_open_with(const AsPinCandidate *c);
/* Real local/UNC filesystem path of a dragged item (documents, folders, shortcuts, executables), or NULL */
const wchar_t *as_pin_candidate_filesystem_path(const AsPinCandidate *c);

/* Snapshot only shortcut files. Other targets and existing snapshots are left as-is. */
BOOL as_pin_prepare_shortcut(AsPinnedApp *pin, BOOL *copied);

/* Shell-backed resolution; call on an STA thread */
BOOL as_pin_resolve_parsing_name(const wchar_t *parsing_name, AsPinCandidate *out);
BOOL as_pin_resolve_url(const wchar_t *url, const wchar_t *title, AsPinCandidate *out);

#endif
