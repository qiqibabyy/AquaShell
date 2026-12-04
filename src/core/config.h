#ifndef AQUASHELL_CORE_CONFIG_H
#define AQUASHELL_CORE_CONFIG_H

#include "../native/win32_common.h"
#include "../ui/surface_style.h"
#include "../ui/dock_metrics.h"

#define AS_DOCK_NOTES_PIN_ID L"app.notes"
#define AS_DOCK_NOTES_TARGET L"notes"

enum {
    AS_CONFIG_SCHEMA_VERSION = 1,
    AS_MAX_PINNED_APPS = 48,
    AS_MAX_MENUBAR_ITEMS = 12,
    AS_MENUBAR_ITEMS_REVISION = 2,
    AS_MAX_CC_MODULES = 8,
    AS_MAX_TRAY_LAYOUT = 128,
    AS_MAX_TRAY_ATTENTION_IGNORE = 32,
    AS_MAX_BADGE_TITLE_APPS = 16,
    AS_MAX_BADGE_ALIASES = 16,
    AS_MAX_SPOTLIGHT_PATHS = 16,
    AS_MAX_RECENT_APPS = 20,
    AS_MAX_USER_PRESETS = 12,
    AS_CONFIG_EXTRA_JSON_CAP = 8192
};

typedef enum {
    AS_THEME_SYSTEM = 0,
    AS_THEME_LIGHT = 1,
    AS_THEME_DARK = 2
} AsThemeMode;

typedef enum {
    AS_MONITOR_PRIMARY = 0,
    AS_MONITOR_CURSOR = 1
} AsMonitorMode;

typedef enum {
    AS_TRAY_ATTENTION_DOT = 0,
    AS_TRAY_ATTENTION_PASSTHROUGH,
    AS_TRAY_ATTENTION_BOTH,
    AS_TRAY_ATTENTION_OFF
} AsTrayAttentionStyle;

typedef enum {
    AS_BADGE_AUTO = 0,
    AS_BADGE_DOT_ONLY
} AsBadgeStyle;

typedef enum {
    AS_BADGE_BOUNCE_ONCE = 0,
    AS_BADGE_BOUNCE_UNTIL_ACTIVE,
    AS_BADGE_BOUNCE_OFF
} AsBadgeBounce;

typedef enum {
    AS_JUMP_LIST_AUTO = 0,
    AS_JUMP_LIST_COM,
    AS_JUMP_LIST_FILES
} AsJumpListMethod;

typedef enum {
    AS_DOCK_WINDOW_ANIMATION_SCALE = 0,
    AS_DOCK_WINDOW_ANIMATION_GENIE,
    AS_DOCK_WINDOW_ANIMATION_FADE,
    AS_DOCK_WINDOW_ANIMATION_OFF
} AsDockWindowAnimation;

typedef struct {
    wchar_t id[260];
    wchar_t name[128];
    wchar_t kind[24];
    wchar_t target[AS_PATH_CAP];
    wchar_t args[256];
    wchar_t working_directory[AS_PATH_CAP];
    wchar_t app_user_model_id[160];
    wchar_t icon_cache_key[320];
    wchar_t zone[8];      /* "apps" (default) | "files" */
    BOOL show_in_launchpad;
    wchar_t folder_display[12]; /* "" / "stack" (default) | "folder" */
    wchar_t folder_sort[12];    /* "" / "modified" (default) | "name" | "created" | "kind" */
    wchar_t folder_color[16];   /* "" / "auto" (default) | "blue" | "teal" | "green" | "yellow" | "orange" | "red" | "purple" | "gray" | "system" */
    wchar_t folder_click[12];   /* "" / "popup" (default) | "open" */
} AsPinnedApp;

typedef struct {
    char language[16];
    AsThemeMode theme;
    BOOL start_on_boot;
    BOOL hide_system_taskbar;
    BOOL restore_taskbar_on_exit;
    BOOL disable_animations;
    BOOL quick_look;
    BOOL first_run_completed;
} AsGeneralConfig;

typedef struct {
    int icon_size;
    BOOL magnification_enabled;
    double magnification_max_scale;
    int magnification_range;
    AsDockPadding padding;
    BOOL auto_hide;
    char position[16];
    BOOL avoid_desktop_icons;
    BOOL auto_arrange_new_icons_right;
    AsMonitorMode monitor;
    BOOL show_running_indicator;
    BOOL show_recycle_bin;
    BOOL show_unpinned_running_apps;
    BOOL click_minimizes_if_frontmost;
    AsDockWindowAnimation window_animation;
    BOOL jump_lists;
    AsJumpListMethod jump_list_method;
    int jump_list_max_per_category;
    AsPinnedApp pinned[AS_MAX_PINNED_APPS];
    int pinned_count;
    BOOL notes_pin_migrated;
    BOOL badges;
    AsBadgeStyle badge_style;
    AsBadgeBounce badge_bounce;
    /* New-message attention signals (dock.badgeSources), shared by tray and Dock */
    BOOL badge_source_tray;
    BOOL badge_source_flash;
    BOOL badge_source_overlay;
    BOOL badge_source_title;
    wchar_t badge_title_apps[AS_MAX_BADGE_TITLE_APPS][64]; /* exe basenames */
    int badge_title_app_count;
    wchar_t badge_alias_from[AS_MAX_BADGE_ALIASES][64];    /* helper exe basename */
    wchar_t badge_alias_to[AS_MAX_BADGE_ALIASES][64];      /* main exe basename */
    int badge_alias_count;
} AsDockConfig;

typedef struct {
    wchar_t key[160];
    wchar_t name[96];
    wchar_t path[260];
    BOOL hidden;
    char last_seen[12]; /* "YYYY-MM-DD" */
} AsTrayLayoutItem;

typedef struct {
    BOOL enabled;
    int height;
    BOOL floating;
    AsMonitorMode monitor;
    wchar_t clock_format[64];
    BOOL show_seconds;
    BOOL tray_icons;      /* host Windows notification-area icons in the menu bar */
    AsTrayLayoutItem tray_layout[AS_MAX_TRAY_LAYOUT];
    int tray_layout_count;
    char tray_new_icon_placement[16]; /* "visibleLeft" | "hidden" */
    AsTrayAttentionStyle tray_attention_style;
    wchar_t tray_attention_ignore[AS_MAX_TRAY_ATTENTION_IGNORE][160]; /* tray keys */
    int tray_attention_ignore_count;
    char items[AS_MAX_MENUBAR_ITEMS][24]; /* status items, left to right */
    int item_count;
    int items_revision;       /* AS_MENUBAR_ITEMS_REVISION once new built-in items were offered */
    BOOL items_revision_seen; /* parse-time only */
    char cc_modules[AS_MAX_CC_MODULES][24]; /* Control Center modules, top to bottom */
    int cc_module_count;
} AsMenuBarConfig;

typedef struct {
    int columns;
    int rows;
    char open_with[32];
    char hotkey[32];
    char click_to_open[16];
    BOOL show_all_shortcuts;
    wchar_t storage_dir[AS_PATH_CAP]; /* where desktop items moved into Launchpad live; empty = default */
} AsLaunchpadConfig;

typedef struct {
    char hotkey[32];
    BOOL search_files;
    int search_depth;
    int max_index_entries;
    wchar_t paths[AS_MAX_SPOTLIGHT_PATHS][AS_PATH_CAP];
    int path_count;
    BOOL enable_calculator;
    BOOL disable_in_fullscreen;
} AsSpotlightConfig;

typedef struct {
    char hotkey[32];
} AsNotesConfig;

typedef struct {
    wchar_t app_ids[AS_MAX_RECENT_APPS][320];
    int count;
} AsRecentConfig;

typedef struct {
    char id[24];
    wchar_t name[48];
    AsSurfaceStyle menu_bar;
    AsSurfaceStyle dock;
    int dock_icon_size;
    double dock_magnification_max_scale;
    char dock_padding[12];   /* "compact" | "standard" | "roomy" */
    int menu_bar_height;
} AsAppearancePreset;

typedef struct {
    BOOL linked;             /* Settings edits menu bar and Dock together */
    AsSurfaceStyle menu_bar;
    AsSurfaceStyle dock;
    char preset[32];         /* built-in or user preset id, "custom" when edited */
    AsAppearancePreset user_presets[AS_MAX_USER_PRESETS];
    int user_preset_count;
    char accent_color[16];   /* "system" | "#RRGGBB" */
    char recent_colors[8][24]; /* colour picker history, "#RRGGBB", newest first */
    int recent_color_count;
} AsAppearanceConfig;

typedef struct {
    int schema_version;
    AsGeneralConfig general;
    AsAppearanceConfig appearance;
    AsDockConfig dock;
    AsMenuBarConfig menu_bar;
    AsLaunchpadConfig launchpad;
    AsSpotlightConfig spotlight;
    AsNotesConfig notes;
    AsRecentConfig recent;
    /* Raw comma-free JSON entries ("key": <raw_value>) for unknown top-level fields */
    char extra_root_fields[AS_CONFIG_EXTRA_JSON_CAP];
} AsConfig;

BOOL as_aquatheme_parse(const char *json, size_t len, AsAppearancePreset *out);
size_t as_aquatheme_serialize(const AsAppearancePreset *preset, char *out, size_t cap);
BOOL as_aquatheme_load(const wchar_t *path, AsAppearancePreset *out);
BOOL as_aquatheme_save(const wchar_t *path, const AsAppearancePreset *preset);

void as_config_init_defaults(AsConfig *cfg);
void as_config_init_notes_pin(AsPinnedApp *pin);
BOOL as_config_is_notes_pin(const AsPinnedApp *pin);
BOOL as_config_upgrade_dock_notes(AsConfig *cfg);
void as_config_normalize(AsConfig *cfg);

BOOL as_config_parse_json(const char *json_utf8, size_t len, AsConfig *out_cfg);
size_t as_config_serialize_json(const AsConfig *cfg, char *out_utf8, size_t out_cap);

BOOL as_config_save_to_path(const wchar_t *path, const AsConfig *cfg);
BOOL as_config_load_from_path(const wchar_t *path, AsConfig *out_cfg,
    BOOL *out_created_fresh, wchar_t *out_corrupt_backup, size_t backup_cap);

BOOL as_config_recent_push(AsConfig *cfg, const wchar_t *app_id);

/* Singleton runtime store with debounced disk writes and external change detection */
BOOL as_config_store_init(BOOL read_only_mode);
void as_config_store_shutdown(void);
const AsConfig *as_config_store_get(void);
AsConfig *as_config_store_begin_edit(void);
BOOL as_config_store_commit_edit(BOOL immediate_flush);
BOOL as_config_store_was_created_fresh(void);
const wchar_t *as_config_store_corrupt_backup(void);
void as_config_store_record_recent(const wchar_t *app_id);
BOOL as_config_store_is_dirty(void);
BOOL as_config_store_flush(void);
BOOL as_config_store_reload_if_changed(void);

BOOL as_config_load(const wchar_t *path_or_null, AsConfig *out_cfg);
BOOL as_config_save(const wchar_t *path_or_null, const AsConfig *cfg);
BOOL as_theme_is_dark(AsThemeMode mode);

#endif
