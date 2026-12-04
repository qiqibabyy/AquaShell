#ifndef AQUASHELL_PANELS_SP_INTERNAL_H
#define AQUASHELL_PANELS_SP_INTERNAL_H

/* Shared state of the Settings process (settings_panel.c frame, sp_widgets.c controls, sp_pages_*.c pages). */

#include "settings_panel.h"
#include "sp_anim.h"
#include "../render/render.h"
#include "../render/tsf_input.h"
#include "../ui/surface_style.h"
#include "../ui/confirm_dialog.h"
#include <stdint.h>

#define SP_FONT L"Segoe UI Variable Text"
#define SP_DISPLAY_FONT L"Segoe UI Variable Display"
#define SP_ICON_FONT L"Segoe Fluent Icons"
#ifdef AS_VERSION_WIDE
#define SP_VERSION AS_VERSION_WIDE
#else
#define SP_VERSION L"0.1.0"
#endif

enum {
    k_sp_w = 960,
    k_sp_h = 680,
    k_sp_min_w = 760,
    k_sp_min_h = 520,
    k_sp_sidebar_w = 232,
    k_sp_header_h = 52,
    k_sp_content_max_w = 680,
    k_sp_margin = 28,
    k_sp_max_groups = 48,
    k_sp_max_marks = 192,
    k_sp_max_lists = 8,
    k_sp_max_reveals = 16,
    k_sp_timer_poll = 1,
    k_sp_timer_notice = 2,
    k_sp_timer_anim = 3,
    k_sp_timer_trim = 4,
    k_sp_timer_preview_send = 5,
    k_sp_timer_preview_commit = 6,
    k_sp_timer_search_flash = 7,
    k_sp_msg_icons_ready = WM_APP + 82,
    k_sp_msg_update_state = WM_APP + 83,
    k_sp_test_hotkey_id = 0x7F31
};

typedef enum { UI_MEASURE = 0, UI_PAINT, UI_CLICK, UI_DRAG, UI_RELEASE, UI_KEY } UiMode;

typedef enum {
    SP_HOTKEY_NONE, SP_HOTKEY_SPOTLIGHT, SP_HOTKEY_LAUNCHPAD, SP_HOTKEY_NOTES
} SpHotkey;

typedef struct {
    AsColor bg;          /* opaque window colour when Mica is unavailable */
    AsColor sidebar;     /* sidebar tint over the backdrop */
    AsColor card, border, separator, text, sub, accent, accent_text, accent_soft, danger, warn, ok,
        hover, press, track, knob, btn, btn_hover, field, popover, shadow;
} SpPalette;

typedef struct {
    int id;          /* widget being dragged */
    int kind;        /* 1 slider, 2 list row */
    int list_key;
    int index;       /* list row being dragged */
    int target;      /* drop slot */
    int lo, hi;      /* rows the drag may land on */
    float start_y;
    float grab_dy;   /* pointer offset from the row top */
    double value0;   /* slider value at mouse-down */
    BOOL moved;
} SpDrag;

typedef struct {
    BOOL open;
    int owner;        /* caller key */
    int prev_sel;     /* selection code of the owner when opened, restored on cancel */
    AsColor original;
    AsColor color;
    float hue, sat, val;
    int drag;         /* 0 none, 1 saturation/value square, 2 hue bar */
    wchar_t hex[16];
    BOOL hex_focus;
    BOOL hex_fresh;   /* first keystroke after focusing replaces the text */
    BOOL hex_invalid;
    int result;       /* 0 none, 1 live, 2 confirmed, 3 cancelled; consumed by the owner */
    float ax, ay;     /* anchor point (client px) */
    float x, y, w, h; /* popover rect */
} SpPicker;

typedef struct {
    BOOL open;
    int owner;        /* widget id of the popup button */
    int count;
    wchar_t items[12][48];
    int current;
    int hover;
    int result;       /* chosen index, -1 none; consumed by the owner */
    float x, y, w, item_h;
} SpDropdown;

typedef struct {
    const wchar_t *label;
    int id;
    float x, y, w, h;
} SpMark;

typedef struct SpState {
    HINSTANCE instance;
    HWND hwnd;
    AsCanvas *canvas;
    UINT dpi;
    BOOL dark;
    BOOL mica;
    SpPalette pal;
    AsConfig cfg;
    FILETIME cfg_mtime;
    FILETIME rt_mtime;
    AsRuntimeStatus rt;
    BOOL rt_ok;
    BOOL pin_ok[AS_MAX_PINNED_APPS];
    wchar_t third_party[64];
    AsSettingsPage page;
    int client_w, client_h;
    float scroll;
    float content_h;
    float view_top;              /* header bottom: content above it is hidden */
    POINT mouse;
    BOOL mouse_inside;
    BOOL tracking;
    UiMode mode;
    POINT click_pt;
    BOOL click_consumed;
    int widget_seq;
    int last_id;
    int hover_id;
    int new_hover_id;
    BOOL in_content;             /* widgets are inside the scrolling content area */
    float clip_top, clip_bottom; /* rows outside this band ignore the pointer */
    /* keyboard */
    int focus_id;
    int focus_count;
    BOOL focus_visible;
    BOOL focus_in_content;
    float focus_rc[5];           /* x, y, w, h, radius of the focused widget */
    BOOL focus_rc_valid;
    UINT key_vk;
    BOOL key_shift, key_alt, key_ctrl;
    BOOL key_consumed;
    /* layout */
    float group_h[k_sp_max_groups];
    int group_idx;
    int row_in_group;
    float group_top;
    float x0, w, y;
    const wchar_t *page_title;
    /* hotkey capture */
    SpHotkey capture;
    wchar_t capture_hint[128];
    wchar_t notice[200];
    BOOL update_auto_checked;
    AsBitmap *logo;
    BOOL selftest;
    unsigned preview_flags;
    ULONGLONG preview_sent;
    int appearance_target;
    AsSurfaceEnv preview_env;
    BOOL paint_ok;
    ULONGLONG start_tick;
    BOOL first_paint;
    AsBitmap *wallpaper;
    AsBitmap *wallpaper_blur;
    AsBitmap *wallpaper_acrylic;
    BOOL wallpaper_load_attempted;
    RECT pin_drop_rect;
    BOOL pin_drag_hover;
    AsTsfInput *settings_search_tsf;
    wchar_t settings_query[64];
    BOOL search_focused, search_select_all, search_jump;
    RECT search_rect;
    const wchar_t *search_mark;
    ULONGLONG search_flash_until;
    struct SpPinIcons *pin_icons;
    /* controls */
    SpAnimTable anim;
    BOOL animations;
    SpDrag drag;
    SpPicker picker;
    SpDropdown dropdown;
    int list_sel[k_sp_max_lists];
    float hscroll[k_sp_max_lists];
    float hscroll_max[k_sp_max_lists];
    float hscroll_rc[k_sp_max_lists][4];
    float reveal_h[k_sp_max_reveals];
    int caption_hover;           /* HTMINBUTTON / HTMAXBUTTON / HTCLOSE */
    int caption_press;
    SpMark marks[k_sp_max_marks];
    int mark_count;
    struct {
        double size, opacity;
        int swatch;
        AsColor custom;
        int material, preset, popup, seg;
        BOOL toggle, reveal;
        int order[6];
        int order_count;
    } demo;
} SpState;

/* settings_panel.c */
void sp_invalidate(SpState *st);
void sp_notice(SpState *st, const wchar_t *text);
BOOL sp_commit(SpState *st);
void sp_preview_change(SpState *st, unsigned flags, BOOL final);
void sp_preview_cancel(SpState *st);
void sp_set_page(SpState *st, AsSettingsPage page);
BOOL sp_preview_wallpaper_load(SpState *st);
void sp_preview_wallpaper_close(SpState *st);
void sp_settings_search_init(SpState *st);
void sp_settings_search_focus(SpState *st, BOOL focused);
BOOL sp_settings_search_sidebar(SpState *st);
BOOL sp_settings_search_key(SpState *st, UINT vk, BOOL ctrl);
BOOL sp_settings_search_char(SpState *st, wchar_t ch);
void sp_settings_search_apply_jump(SpState *st);
void sp_settings_search_paint_flash(SpState *st);
void sp_icons_request(SpState *st);
void sp_icons_close(SpState *st);
const AsBitmap *sp_list_icon(const SpState *st, int row);
BOOL sp_pin_is_available(const SpState *st, int row);
void sp_register_pin_drop(SpState *st);
void sp_revoke_pin_drop(SpState *st);
void sp_add_pins_menu(SpState *st);
void sp_relink_pin(SpState *st, int index);
void sp_draw_material_preview(SpState *st, const AsSurfaceStyle *style, BOOL dock,
    float x, float y, float w, float h);
void sp_draw_desktop_preview(SpState *st, float x, float y, float w, float h,
    const AsSurfaceStyle *menu, const AsSurfaceStyle *dock, int menu_height, int icon_size);
void sp_apply_theme(SpState *st);
HWND sp_core_hwnd(void);
BOOL sp_post_core(SpState *st, UINT msg, WPARAM wp);
void sp_confirm(SpState *st, const wchar_t *title, const wchar_t *msg, const wchar_t *ok, BOOL danger, AsConfirmCallback cb);
BOOL sp_prompt_fields(SpState *st, const wchar_t *title,
    const wchar_t *first_label, wchar_t *first, size_t first_cap,
    const wchar_t *second_label, wchar_t *second, size_t second_cap);
void sp_open_folder(const wchar_t *path);
BOOL sp_pick_folder(HWND owner, const wchar_t *title, wchar_t *out, size_t cap);
int  sp_pick_app_files(HWND owner, wchar_t *buf, size_t cap);
void ui_hotkey(SpState *st, const wchar_t *label, SpHotkey which);

/* sp_pages_*.c */
void page_general(SpState *st);
void page_dock(SpState *st);
void page_appearance(SpState *st);
void page_menubar(SpState *st);
void page_launchpad(SpState *st);
void page_search(SpState *st);
void page_about(SpState *st);
void page_widgets(SpState *st);

#endif
