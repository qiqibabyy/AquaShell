#include "launchpad_panel.h"
#include "launchpad_store.h"
#include "../apps/app_catalog.h"
#include "../apps/dock_actions.h"
#include "../apps/icon_cache.h"
#include "../core/config.h"
#include "../core/log.h"
#include "../render/render.h"
#include "../search/pinyin.h"
#include "../ui/popup_menu.h"
#include <commdlg.h>
#include <imm.h>
#include <shellapi.h>
#include <shlobj.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

enum {
    k_lp_max_slots = 48,
    k_lp_max_dots = 20,
    k_lp_max_results = 280,
    k_lp_icon_queue_cap = 128,

    k_lp_timer_caret = 1,

    WM_LP_ICON_READY = WM_APP + 51,

    LP_HIT_NONE = 0,
    LP_HIT_HEADER_DRAG = 1,
    LP_HIT_SEARCH = 2,
    LP_HIT_ADD_BTN = 3,
    LP_HIT_CLOSE_BTN = 4,
    LP_HIT_LEFT_ZONE = 5,
    LP_HIT_RIGHT_ZONE = 6,
    LP_HIT_ADD_TILE = 7,
    LP_HIT_DOT_BASE = 100,
    LP_HIT_SLOT_BASE = 1000,

    LP_CMD_OPEN = 1,
    LP_CMD_MOVE_PREV = 2,
    LP_CMD_MOVE_NEXT = 3,
    LP_CMD_REMOVE = 4,
    LP_CMD_ADD = 5,
    LP_CMD_DOCK_ADD,
    LP_CMD_DOCK_REMOVE,
    LP_CMD_TO_DESKTOP
};

static const KNOWNFOLDERID k_lp_folder_desktop = {
    0xB4BFCC3A, 0xDB2C, 0x424C, {0xB0, 0x29, 0x7F, 0xE9, 0x9A, 0x87, 0xC6, 0x41}
};

typedef struct {
    int generation;
    int app_index;
    wchar_t source[AS_PATH_CAP];
    wchar_t fallback[AS_PATH_CAP];
} IconJob;

typedef struct {
    int generation;
    int app_index;
    AsBitmap *bmp;
} IconResultMsg;

typedef struct {
    AsVisual *vis;
    BOOL active;
    BOOL is_add_tile;
    int app_index;      /* index in st->items (-1 for add tile) */
    int grid_pos;       /* index in current page or search_results */
    int hl_start;
    int hl_len;
    int x;
    int y;
    int w;
    int h;
    BOOL hovered;
    BOOL remove_hovered;
    BOOL selected;
} TileSlot;

typedef struct {
    HINSTANCE instance;
    HWND hwnd;
    HWND prev_foreground;
    AsWindow *win;
    UINT dpi;
    RECT monitor_rc;
    RECT panel_screen_rc;
    int win_w;
    int win_h;

    AsConfig cfg;
    wchar_t store_path[AS_PATH_CAP];
    wchar_t desktop_dir[AS_PATH_CAP];
    BOOL selftest_mode;
    BOOL modal_open;
    BOOL dirty_commit;

    /* Floating panel layout metrics (physical px, relative to panel client 0,0) */
    int cols;
    int rows;
    int cell_w;
    int cell_h;
    int icon_px;
    int header_h;
    int vp_y;
    int vp_h;
    int grid_x;
    int grid_y;
    RECT title_rc;
    RECT search_rc;
    RECT clear_rc;
    RECT add_btn_rc;
    RECT close_btn_rc;
    int caret_x_in_search;

    /* User-curated items */
    AsLaunchpadItem *items;
    AsAppEntry *match_entries;
    AsPinyinKey *pinyin_keys;
    AsBitmap **icons;
    BOOL *icon_requested;
    int app_count;
    int catalog_gen;

    /* Search & IME */
    wchar_t search_text[128];
    wchar_t ime_comp[128];
    int caret_pos;
    BOOL search_all_selected;
    BOOL caret_visible;
    BOOL clear_hovered;
    BOOL add_btn_hovered;
    BOOL close_btn_hovered;

    AsAppMatch search_results[k_lp_max_results];
    int search_count;
    int search_scroll_row;

    /* Paging & hover */
    int page;
    int page_count;
    int hovered_slot;
    BOOL hovered_remove;
    BOOL mouse_tracked;
    int selected_grid_idx;
    ULONGLONG last_wheel_ms;

    /* Swipe tracking */
    BOOL pointer_down;
    int pointer_down_hit;
    BOOL dragging_app;
    BOOL dock_drag_preview;
    POINT pointer_down_pt;
    BOOL swiped;

    /* Context menu target */
    int ctx_app_index;

    /* Close / deferred launch */
    BOOL close_restore_focus;
    BOOL closing;
    BOOL has_pending_launch;
    AsLaunchpadItem pending_launch;

    /* Retained visuals (compact floating rounded dark glass panel) */
    AsVisual *v_backdrop;
    AsVisual *v_title;
    AsVisual *v_search;
    AsVisual *v_add_btn;
    AsVisual *v_close_btn;
    AsVisual *v_left_zone;
    AsVisual *v_right_zone;
    AsVisual *v_empty;
    TileSlot slots[k_lp_max_slots];
    AsVisual *dot_vis[k_lp_max_dots];
    int dot_count;

    /* Background STA icon worker */
    CRITICAL_SECTION icon_cs;
    HANDLE icon_wake_event;
    HANDLE icon_thread;
    volatile LONG icon_stop;
    IconJob icon_queue[k_lp_icon_queue_cap];
    int icon_q_head;
    int icon_q_tail;
    int icon_q_count;
} LpState;

static LpState *g_lp = NULL;

static int lp_px(const LpState *st, int logical)
{
    return as_dpi_scale(logical, st->dpi);
}

static BOOL lp_is_searching(const LpState *st)
{
    return st && (st->search_text[0] != 0 || st->ime_comp[0] != 0);
}

static void lp_rebuild_visible_tiles(LpState *st);
static void lp_update_search_visual(LpState *st);
static void lp_update_add_btn_visual(LpState *st);
static void lp_update_close_btn_visual(LpState *st);
static void lp_apply_search(LpState *st);
static void lp_close_now(LpState *st, BOOL restore_focus);
static void lp_launch_app(LpState *st, int app_index);
static void lp_open_add_dialog(LpState *st);

/* --- Background STA Icon Loader --- */

static DWORD WINAPI lp_icon_worker_proc(LPVOID param)
{
    LpState *st = (LpState *)param;
    HRESULT com_hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);

    for (;;) {
        if (InterlockedCompareExchange(&st->icon_stop, 0, 0) != 0) break;

        IconJob job;
        BOOL has_job = FALSE;

        EnterCriticalSection(&st->icon_cs);
        if (st->icon_q_count > 0) {
            job = st->icon_queue[st->icon_q_head];
            st->icon_q_head = (st->icon_q_head + 1) % k_lp_icon_queue_cap;
            st->icon_q_count--;
            has_job = TRUE;
        }
        LeaveCriticalSection(&st->icon_cs);

        if (!has_job) {
            WaitForSingleObject(st->icon_wake_event, 200);
            continue;
        }
        if (InterlockedCompareExchange(&st->icon_stop, 0, 0) != 0) break;

        AsBitmap *bmp = as_icon_cache_load_sta(job.source, job.fallback, 0, 128);
        if (bmp) {
            IconResultMsg *res = (IconResultMsg *)calloc(1, sizeof(IconResultMsg));
            if (res && st->hwnd && IsWindow(st->hwnd)) {
                res->generation = job.generation;
                res->app_index = job.app_index;
                res->bmp = bmp;
                if (!PostMessageW(st->hwnd, WM_LP_ICON_READY, 0, (LPARAM)res)) {
                    as_bitmap_destroy(bmp);
                    free(res);
                }
            } else {
                as_bitmap_destroy(bmp);
                free(res);
            }
        }
    }

    if (SUCCEEDED(com_hr)) CoUninitialize();
    return 0;
}

static void lp_queue_icon_load(LpState *st, int app_index)
{
    if (!st || st->selftest_mode || app_index < 0 || app_index >= st->app_count) return;
    if (st->icons[app_index] || st->icon_requested[app_index]) return;
    st->icon_requested[app_index] = TRUE;

    EnterCriticalSection(&st->icon_cs);
    if (st->icon_q_count < k_lp_icon_queue_cap) {
        IconJob *j = &st->icon_queue[st->icon_q_tail];
        j->generation = st->catalog_gen;
        j->app_index = app_index;
        lstrcpynW(j->source, st->items[app_index].icon_source, ARRAYSIZE(j->source));
        lstrcpynW(j->fallback, st->items[app_index].target, ARRAYSIZE(j->fallback));
        st->icon_q_tail = (st->icon_q_tail + 1) % k_lp_icon_queue_cap;
        st->icon_q_count++;
    }
    LeaveCriticalSection(&st->icon_cs);
    if (st->icon_wake_event) SetEvent(st->icon_wake_event);
}

static void lp_clear_icon_queue(LpState *st)
{
    EnterCriticalSection(&st->icon_cs);
    st->icon_q_head = 0;
    st->icon_q_tail = 0;
    st->icon_q_count = 0;
    LeaveCriticalSection(&st->icon_cs);
}

/* --- Item Storage Management --- */

static void lp_free_items(LpState *st)
{
    if (!st) return;
    if (st->icons) {
        for (int i = 0; i < st->app_count; i++) {
            if (st->icons[i]) as_bitmap_destroy(st->icons[i]);
        }
        free(st->icons);
        st->icons = NULL;
    }
    free(st->icon_requested);
    st->icon_requested = NULL;
    free(st->pinyin_keys);
    st->pinyin_keys = NULL;
    free(st->match_entries);
    st->match_entries = NULL;
    free(st->items);
    st->items = NULL;
    st->app_count = 0;
}

static void lp_install_items(LpState *st, AsLaunchpadItem *items, int count)
{
    lp_clear_icon_queue(st);

    AsLaunchpadItem *old_items = st->items;
    AsBitmap **old_icons = st->icons;
    int old_count = st->app_count;

    AsBitmap **new_icons = (count > 0) ? (AsBitmap **)calloc((size_t)count, sizeof(AsBitmap *)) : NULL;
    BOOL *new_req = (count > 0) ? (BOOL *)calloc((size_t)count, sizeof(BOOL)) : NULL;
    AsPinyinKey *new_keys = (count > 0) ? (AsPinyinKey *)calloc((size_t)count, sizeof(AsPinyinKey)) : NULL;
    AsAppEntry *new_match = (count > 0) ? (AsAppEntry *)calloc((size_t)count, sizeof(AsAppEntry)) : NULL;

    for (int i = 0; i < count; i++) {
        if (new_keys) as_pinyin_build_key(items[i].name, &new_keys[i]);
        if (new_match) {
            lstrcpynW(new_match[i].id, items[i].target, ARRAYSIZE(new_match[i].id));
            lstrcpynW(new_match[i].name, items[i].name, ARRAYSIZE(new_match[i].name));
            lstrcpynW(new_match[i].launch_target, items[i].target, ARRAYSIZE(new_match[i].launch_target));
            lstrcpynW(new_match[i].args, items[i].args, ARRAYSIZE(new_match[i].args));
            lstrcpynW(new_match[i].working_dir, items[i].working_dir, ARRAYSIZE(new_match[i].working_dir));
            lstrcpynW(new_match[i].icon_source, items[i].icon_source, ARRAYSIZE(new_match[i].icon_source));
        }
        if (new_icons && old_items && old_icons) {
            for (int j = 0; j < old_count; j++) {
                if (old_icons[j] && _wcsicmp(old_items[j].icon_source, items[i].icon_source) == 0) {
                    new_icons[i] = old_icons[j];
                    old_icons[j] = NULL;
                    break;
                }
            }
        }
    }

    if (old_icons) {
        for (int j = 0; j < old_count; j++) {
            if (old_icons[j]) as_bitmap_destroy(old_icons[j]);
        }
        free(old_icons);
    }
    free(old_items);
    free(st->icon_requested);
    free(st->pinyin_keys);
    free(st->match_entries);

    st->items = items;
    st->icons = new_icons;
    st->icon_requested = new_req;
    st->pinyin_keys = new_keys;
    st->match_entries = new_match;
    st->app_count = count;
    st->catalog_gen++;

    int total_browse_slots = st->app_count + 1;
    st->page_count = as_launchpad_page_count(total_browse_slots, st->cols, st->rows);
    if (st->page >= st->page_count) st->page = st->page_count - 1;
    if (st->page < 0) st->page = 0;
}

static void lp_persist_items(const LpState *st)
{
    if (!st || st->selftest_mode || !st->store_path[0]) return;
    as_launchpad_store_save(st->store_path, st->items, st->app_count);
}

static BOOL lp_add_paths_and_refresh(LpState *st, const wchar_t *const *paths, int path_count,
    BOOL desktop_drop)
{
    if (!st || !paths || path_count <= 0) return FALSE;

    AsLaunchpadItem *copy = NULL;
    if (st->app_count > 0) {
        copy = (AsLaunchpadItem *)malloc((size_t)st->app_count * sizeof(AsLaunchpadItem));
        if (!copy) return FALSE;
        memcpy(copy, st->items, (size_t)st->app_count * sizeof(AsLaunchpadItem));
    }
    int n = st->app_count;
    int added = 0;
    BOOL moved = FALSE;
    BOOL move_failed = FALSE;

    for (int i = 0; i < path_count; i++) {
        if (desktop_drop && as_launchpad_is_desktop_shortcut(st->desktop_dir, paths[i])) {
            if (as_launchpad_store_import_desktop_shortcut(st->store_path,
                    st->cfg.launchpad.storage_dir, st->desktop_dir, paths[i], &copy, &n)) {
                added++;
                moved = TRUE;
            } else {
                move_failed = TRUE;
            }
            continue;
        }
        AsLaunchpadItem resolved;
        if (as_launchpad_store_resolve_path(paths[i], &resolved)) {
            if (as_launchpad_store_add_unique(&copy, &n, &resolved)) {
                added++;
            }
        }
    }

    if (move_failed) MessageBeep(MB_ICONWARNING);
    if (added == 0 || (!moved && !st->selftest_mode && !as_launchpad_store_save(st->store_path, copy, n))) {
        free(copy);
        return FALSE;
    }
    if (moved) as_launchpad_store_save(st->store_path, copy, n);
    lp_install_items(st, copy, n);

    if (!lp_is_searching(st)) {
        st->page = st->page_count - 1;
        if (st->page < 0) st->page = 0;
    } else {
        lp_apply_search(st);
    }
    lp_rebuild_visible_tiles(st);
    return TRUE;
}

static void lp_move_item_to_desktop(LpState *st, int index)
{
    if (!st || index < 0 || index >= st->app_count) return;

    int n = st->app_count;
    AsLaunchpadItem *copy = (AsLaunchpadItem *)malloc((size_t)n * sizeof(*copy));
    if (!copy) return;
    memcpy(copy, st->items, (size_t)n * sizeof(*copy));
    if (!as_launchpad_store_export_to_desktop(st->store_path, st->desktop_dir, copy, &n, index)) {
        free(copy);
        MessageBeep(MB_ICONWARNING);
        return;
    }

    lp_install_items(st, copy, n);
    if (lp_is_searching(st)) lp_apply_search(st);
    else lp_rebuild_visible_tiles(st);
}

static void lp_remove_item_at(LpState *st, int app_index)
{
    if (!st || app_index < 0 || app_index >= st->app_count) return;
    const wchar_t *owned = st->items[app_index].desktop_shortcut;
    DWORD attrs = owned[0] ? GetFileAttributesW(owned) : INVALID_FILE_ATTRIBUTES;
    /* A moved-in folder holds user data, so removing it hands it back to the desktop. */
    if (!st->selftest_mode && attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY)) {
        lp_move_item_to_desktop(st, app_index);
        return;
    }

    int n = st->app_count;
    AsLaunchpadItem *copy = (AsLaunchpadItem *)malloc((size_t)n * sizeof(AsLaunchpadItem));
    if (!copy) return;
    memcpy(copy, st->items, (size_t)n * sizeof(AsLaunchpadItem));
    const AsLaunchpadItem removed = st->items[app_index];
    if (!as_launchpad_store_remove_at(copy, &n, app_index)) {
        free(copy);
        return;
    }
    if (n == 0) {
        free(copy);
        copy = NULL;
    }

    lp_install_items(st, copy, n);
    lp_persist_items(st);
    if (!st->selftest_mode) as_launchpad_store_discard_owned(&removed);
    if (lp_is_searching(st)) {
        lp_apply_search(st);
    }
    lp_rebuild_visible_tiles(st);
}

static void lp_move_item(LpState *st, int from_idx, int to_idx)
{
    if (!st || from_idx < 0 || from_idx >= st->app_count || to_idx < 0 || to_idx >= st->app_count) return;
    if (from_idx == to_idx) return;

    int n = st->app_count;
    AsLaunchpadItem *copy = (AsLaunchpadItem *)malloc((size_t)n * sizeof(AsLaunchpadItem));
    if (!copy) return;
    memcpy(copy, st->items, (size_t)n * sizeof(AsLaunchpadItem));
    if (!as_launchpad_store_move(copy, n, from_idx, to_idx)) {
        free(copy);
        return;
    }

    lp_install_items(st, copy, n);
    lp_persist_items(st);
    if (lp_is_searching(st)) {
        lp_apply_search(st);
    }
    lp_rebuild_visible_tiles(st);
}

/* --- Floating Panel Layout & Rendering --- */

static void lp_compute_layout(LpState *st)
{
    int mon_w = st->monitor_rc.right - st->monitor_rc.left;
    int mon_h = st->monitor_rc.bottom - st->monitor_rc.top;
    int top_bar_reserve = lp_px(st, 36);
    int dock_reserve = lp_px(st, st->cfg.dock.icon_size + 56);
    AsDockPosition dock_pos = as_dock_position_from_name(st->cfg.dock.position);
    BOOL dock_vert = as_dock_position_is_vertical(dock_pos) != 0;

    int max_w = mon_w - (dock_vert ? dock_reserve + lp_px(st, 48) : lp_px(st, 80));
    int max_h = mon_h - top_bar_reserve - (dock_vert ? lp_px(st, 48) : dock_reserve + lp_px(st, 36));
    if (max_w < lp_px(st, 480)) max_w = mon_w - lp_px(st, 24);
    if (max_h < lp_px(st, 320)) max_h = mon_h - lp_px(st, 48);

    st->win_w = lp_px(st, 740);
    st->win_h = lp_px(st, 496);
    if (st->win_w > max_w) st->win_w = max_w;
    if (st->win_h > max_h) st->win_h = max_h;

    int avail_left = st->monitor_rc.left + (dock_pos == AS_DOCK_POS_LEFT ? dock_reserve : 0);
    int avail_right = st->monitor_rc.right - (dock_pos == AS_DOCK_POS_RIGHT ? dock_reserve : 0);
    int px = avail_left + ((avail_right - avail_left) - st->win_w) / 2;
    if (px < avail_left + lp_px(st, 8)) px = avail_left + lp_px(st, 8);
    int avail_top = st->monitor_rc.top + top_bar_reserve;
    int avail_bot = st->monitor_rc.bottom - (dock_vert ? lp_px(st, 16) : dock_reserve);
    int py = avail_top + ((avail_bot - avail_top) - st->win_h) / 2;
    if (py < avail_top + lp_px(st, 8)) py = avail_top + lp_px(st, 8);
    st->panel_screen_rc = (RECT){ px, py, px + st->win_w, py + st->win_h };

    /* Top header bar inside the floating card */
    st->header_h = lp_px(st, 58);
    int pad_x = lp_px(st, 20);
    int ctrl_h = lp_px(st, 34);
    int ctrl_y = (st->header_h - ctrl_h) / 2 + lp_px(st, 2);

    int title_w = lp_px(st, 68);
    st->title_rc = (RECT){ pad_x, ctrl_y, pad_x + title_w, ctrl_y + ctrl_h };

    int close_sz = lp_px(st, 30);
    int close_y = ctrl_y + (ctrl_h - close_sz) / 2;
    st->close_btn_rc = (RECT){
        st->win_w - pad_x - close_sz, close_y,
        st->win_w - pad_x, close_y + close_sz
    };

    int add_w = lp_px(st, 104);
    int gap = lp_px(st, 10);
    st->add_btn_rc = (RECT){
        st->close_btn_rc.left - gap - add_w, ctrl_y,
        st->close_btn_rc.left - gap, ctrl_y + ctrl_h
    };

    int search_left = st->title_rc.right + lp_px(st, 12);
    int search_right = st->add_btn_rc.left - lp_px(st, 12);
    int max_search_w = lp_px(st, 300);
    int search_w = search_right - search_left;
    if (search_w > max_search_w) {
        int extra = search_w - max_search_w;
        search_left += extra / 2;
        search_w = max_search_w;
    }
    if (search_w < lp_px(st, 140)) search_w = lp_px(st, 140);

    st->search_rc = (RECT){ search_left, ctrl_y, search_left + search_w, ctrl_y + ctrl_h };
    st->clear_rc = (RECT){ st->search_rc.right - lp_px(st, 32), ctrl_y, st->search_rc.right, ctrl_y + ctrl_h };

    /* Grid viewport inside the floating card (compact 5x3 default -> 15 apps/page) */
    int side_pad = lp_px(st, 24);
    int bottom_pad = lp_px(st, 34);
    st->vp_y = st->header_h + lp_px(st, 8);
    st->vp_h = st->win_h - st->vp_y - bottom_pad;
    if (st->vp_h < lp_px(st, 180)) st->vp_h = lp_px(st, 180);

    int vp_w = st->win_w - 2 * side_pad;
    int desired_cols = 5;
    int desired_rows = 3;
    if (vp_w < lp_px(st, 520)) desired_cols = 4;
    if (st->vp_h < lp_px(st, 290)) desired_rows = 2;

    st->cols = desired_cols;
    st->rows = desired_rows;
    st->cell_w = vp_w / st->cols;
    st->cell_h = st->vp_h / st->rows;
    st->icon_px = lp_px(st, 58);
    if (st->icon_px > st->cell_w - lp_px(st, 32)) st->icon_px = st->cell_w - lp_px(st, 32);
    if (st->icon_px > st->cell_h - lp_px(st, 48)) st->icon_px = st->cell_h - lp_px(st, 48);
    if (st->icon_px < lp_px(st, 40)) st->icon_px = lp_px(st, 40);

    st->grid_x = (st->win_w - st->cols * st->cell_w) / 2;
    st->grid_y = st->vp_y + (st->vp_h - st->rows * st->cell_h) / 2;

    int total_browse_slots = st->app_count + 1;
    st->page_count = as_launchpad_page_count(total_browse_slots, st->cols, st->rows);
    if (st->page >= st->page_count) st->page = st->page_count - 1;
    if (st->page < 0) st->page = 0;
}

static RECT lp_slot_remove_rect(const LpState *st, const TileSlot *sl)
{
    int sz = lp_px(st, 24);
    int margin = lp_px(st, 4);
    RECT r;
    r.right = sl->x + sl->w - margin;
    r.top = sl->y + margin;
    r.left = r.right - sz;
    r.bottom = r.top + sz;
    return r;
}

static void lp_update_ime_candidate_pos(LpState *st)
{
    if (!st || !st->hwnd || st->selftest_mode) return;
    HIMC himc = ImmGetContext(st->hwnd);
    if (!himc) return;

    int cx = st->search_rc.left + st->caret_x_in_search;
    int cy = st->search_rc.bottom + lp_px(st, 4);

    COMPOSITIONFORM cf = {0};
    cf.dwStyle = CFS_POINT;
    cf.ptCurrentPos.x = cx;
    cf.ptCurrentPos.y = cy;
    ImmSetCompositionWindow(himc, &cf);

    CANDIDATEFORM cand = {0};
    cand.dwIndex = 0;
    cand.dwStyle = CFS_CANDIDATEPOS;
    cand.ptCurrentPos.x = cx;
    cand.ptCurrentPos.y = cy;
    ImmSetCandidateWindow(himc, &cand);

    ImmReleaseContext(st->hwnd, himc);
}

static void lp_update_title_visual(LpState *st)
{
    if (!st || !st->v_title) return;
    int tw = st->title_rc.right - st->title_rc.left;
    int th = st->title_rc.bottom - st->title_rc.top;
    AsTextStyle ts = {
        L"Microsoft YaHei UI", (float)lp_px(st, 15), 600,
        as_rgba(255, 255, 255, 235), AS_TEXT_ALIGN_LEFT, FALSE
    };
    as_visual_render_text(st->v_title, tw, th, L"\x542F\x52A8\x53F0", ts); /* 启动台 */
    as_visual_set_transform(st->v_title, (float)st->title_rc.left, (float)st->title_rc.top, 1.0f, 1.0f);
    as_visual_set_hit_box(st->v_title, LP_HIT_HEADER_DRAG,
        (RECT){ 0, 0, st->win_w, st->header_h });
    st->dirty_commit = TRUE;
}

static void lp_update_search_visual(LpState *st)
{
    if (!st || !st->v_search) return;
    int sw = st->search_rc.right - st->search_rc.left;
    int sh = st->search_rc.bottom - st->search_rc.top;
    int caret_x = 0;
    as_visual_render_search_box(
        st->v_search, sw, sh,
        st->search_text, st->ime_comp, st->caret_pos,
        L"\x641C\x7D22\x5DF2\x6DFB\x52A0\x7684\x5E94\x7528", /* 搜索已添加的应用 */
        st->caret_visible, st->clear_hovered, st->dpi, &caret_x);
    st->caret_x_in_search = caret_x;
    as_visual_set_transform(st->v_search, (float)st->search_rc.left, (float)st->search_rc.top, 1.0f, 1.0f);
    as_visual_set_hit_box(st->v_search, LP_HIT_SEARCH, st->search_rc);
    lp_update_ime_candidate_pos(st);
    st->dirty_commit = TRUE;
}

static void lp_update_add_btn_visual(LpState *st)
{
    if (!st || !st->v_add_btn) return;
    int bw = st->add_btn_rc.right - st->add_btn_rc.left;
    int bh = st->add_btn_rc.bottom - st->add_btn_rc.top;
    AsTextStyle ts = {
        L"Microsoft YaHei UI", (float)lp_px(st, 12), 500,
        as_rgba(255, 255, 255, st->add_btn_hovered ? 255 : 235),
        AS_TEXT_ALIGN_CENTER, FALSE
    };
    AsColor fill = st->add_btn_hovered ? as_rgba(255, 255, 255, 56) : as_rgba(255, 255, 255, 28);
    AsColor border = st->add_btn_hovered ? as_rgba(255, 255, 255, 130) : as_rgba(255, 255, 255, 62);
    as_visual_render_round_button(st->v_add_btn, bw, bh,
        L"+ \x6DFB\x52A0\x5E94\x7528", /* + 添加应用 */
        ts, (float)bh * 0.5f, fill, border);
    as_visual_set_transform(st->v_add_btn, (float)st->add_btn_rc.left, (float)st->add_btn_rc.top, 1.0f, 1.0f);
    as_visual_set_hit_box(st->v_add_btn, LP_HIT_ADD_BTN, st->add_btn_rc);
    st->dirty_commit = TRUE;
}

static void lp_update_close_btn_visual(LpState *st)
{
    if (!st || !st->v_close_btn) return;
    int bw = st->close_btn_rc.right - st->close_btn_rc.left;
    int bh = st->close_btn_rc.bottom - st->close_btn_rc.top;
    AsTextStyle ts = {
        L"Segoe UI", (float)lp_px(st, 14), 500,
        as_rgba(255, 255, 255, st->close_btn_hovered ? 255 : 210),
        AS_TEXT_ALIGN_CENTER, FALSE
    };
    AsColor fill = st->close_btn_hovered ? as_rgba(232, 68, 68, 225) : as_rgba(255, 255, 255, 22);
    AsColor border = st->close_btn_hovered ? as_rgba(255, 255, 255, 130) : as_rgba(255, 255, 255, 48);
    as_visual_render_round_button(st->v_close_btn, bw, bh, L"\x00D7", ts, (float)bh * 0.5f, fill, border);
    as_visual_set_transform(st->v_close_btn, (float)st->close_btn_rc.left, (float)st->close_btn_rc.top, 1.0f, 1.0f);
    as_visual_set_hit_box(st->v_close_btn, LP_HIT_CLOSE_BTN, st->close_btn_rc);
    st->dirty_commit = TRUE;
}

static void lp_render_single_slot(LpState *st, int slot_idx)
{
    if (!st || slot_idx < 0 || slot_idx >= k_lp_max_slots) return;
    TileSlot *sl = &st->slots[slot_idx];
    if (!sl->active || !sl->vis) return;

    if (sl->is_add_tile) {
        as_visual_render_launchpad_add_tile(
            sl->vis, sl->w, sl->h, st->icon_px,
            L"\x6DFB\x52A0\x5E94\x7528", /* 添加应用 */
            sl->hovered || sl->selected, st->dpi);
        as_visual_set_transform(sl->vis, (float)sl->x, (float)sl->y, 1.0f, 1.0f);
        as_visual_set_hit_box(sl->vis, LP_HIT_ADD_TILE,
            (RECT){ sl->x, sl->y, sl->x + sl->w, sl->y + sl->h });
    } else {
        if (sl->app_index < 0 || sl->app_index >= st->app_count) return;
        const AsLaunchpadItem *it = &st->items[sl->app_index];
        const AsBitmap *icon = st->icons ? st->icons[sl->app_index] : NULL;
        as_visual_render_launchpad_tile(
            sl->vis, sl->w, sl->h,
            icon, st->icon_px, it->name,
            sl->hl_start, sl->hl_len,
            sl->hovered, sl->selected,
            sl->hovered, sl->remove_hovered,
            st->dpi);
        as_visual_set_transform(sl->vis, (float)sl->x, (float)sl->y, 1.0f, 1.0f);
        as_visual_set_hit_box(sl->vis, LP_HIT_SLOT_BASE + slot_idx,
            (RECT){ sl->x, sl->y, sl->x + sl->w, sl->y + sl->h });
    }
    st->dirty_commit = TRUE;
}

static void lp_update_dots(LpState *st)
{
    if (!st || !st->win) return;
    int n = (!lp_is_searching(st) && st->page_count > 1) ? st->page_count : 0;
    if (n > k_lp_max_dots) n = k_lp_max_dots;

    int dot_d = lp_px(st, 7);
    int dot_gap = lp_px(st, 9);
    int dot_step = dot_d + dot_gap;
    int total_w = (n > 0) ? (n * dot_d + (n - 1) * dot_gap) : 0;
    int start_x = (st->win_w - total_w) / 2;
    int dot_y = st->win_h - lp_px(st, 20);

    for (int i = 0; i < k_lp_max_dots; i++) {
        if (i < n) {
            if (!st->dot_vis[i]) st->dot_vis[i] = as_visual_create(st->win);
            if (st->dot_vis[i]) {
                AsColor c = (i == st->page) ? as_rgba(255, 255, 255, 240) : as_rgba(255, 255, 255, 90);
                as_visual_render_circle(st->dot_vis[i], dot_d, c);
                int dx = start_x + i * dot_step;
                as_visual_set_transform(st->dot_vis[i], (float)dx, (float)dot_y, 1.0f, 1.0f);
                as_visual_set_visible(st->dot_vis[i], TRUE);
                RECT hr = { dx - lp_px(st, 5), dot_y - lp_px(st, 6),
                            dx + dot_d + lp_px(st, 5), dot_y + dot_d + lp_px(st, 6) };
                as_visual_set_hit_box(st->dot_vis[i], LP_HIT_DOT_BASE + i, hr);
            }
        } else if (st->dot_vis[i]) {
            as_visual_set_visible(st->dot_vis[i], FALSE);
            as_visual_set_hit_box(st->dot_vis[i], LP_HIT_NONE, (RECT){0});
        }
    }
    st->dot_count = n;
    st->dirty_commit = TRUE;
}

static void lp_update_edge_zones(LpState *st)
{
    if (!st || !st->v_left_zone || !st->v_right_zone) return;
    BOOL allow = !lp_is_searching(st) && st->page_count > 1;
    int zw = lp_px(st, 22);
    if (allow && st->page > 0) {
        as_visual_set_visible(st->v_left_zone, TRUE);
        as_visual_set_hit_box(st->v_left_zone, LP_HIT_LEFT_ZONE,
            (RECT){ 0, st->vp_y, zw, st->vp_y + st->vp_h });
    } else {
        as_visual_set_visible(st->v_left_zone, FALSE);
        as_visual_set_hit_box(st->v_left_zone, LP_HIT_NONE, (RECT){0});
    }

    if (allow && st->page < st->page_count - 1) {
        as_visual_set_visible(st->v_right_zone, TRUE);
        as_visual_set_hit_box(st->v_right_zone, LP_HIT_RIGHT_ZONE,
            (RECT){ st->win_w - zw, st->vp_y, st->win_w, st->vp_y + st->vp_h });
    } else {
        as_visual_set_visible(st->v_right_zone, FALSE);
        as_visual_set_hit_box(st->v_right_zone, LP_HIT_NONE, (RECT){0});
    }
}

static void lp_show_hint_message(LpState *st, const wchar_t *msg, int y_pos)
{
    if (!st || !st->v_empty) return;
    if (!msg || !msg[0]) {
        as_visual_set_visible(st->v_empty, FALSE);
        return;
    }
    int ew = st->win_w - lp_px(st, 48);
    if (ew < lp_px(st, 200)) ew = lp_px(st, 200);
    int eh = lp_px(st, 30);
    AsTextStyle ts = { L"Microsoft YaHei UI", (float)lp_px(st, 13), 400,
        as_rgba(255, 255, 255, 160), AS_TEXT_ALIGN_CENTER, FALSE };
    as_visual_render_text(st->v_empty, ew, eh, msg, ts);
    as_visual_set_transform(st->v_empty, (float)((st->win_w - ew) / 2), (float)y_pos, 1.0f, 1.0f);
    as_visual_set_visible(st->v_empty, TRUE);
}

static void lp_rebuild_visible_tiles(LpState *st)
{
    if (!st || !st->win) return;

    st->hovered_slot = -1;
    st->hovered_remove = FALSE;
    int slot_cursor = 0;

    int pad_m = lp_px(st, 4);
    int tile_w = st->cell_w - 2 * pad_m;
    int tile_h = st->cell_h - 2 * pad_m;

    if (lp_is_searching(st)) {
        if (st->search_count == 0) {
            lp_show_hint_message(st,
                L"\x6CA1\x6709\x627E\x5230\x5339\x914D\x7684\x5DF2\x6DFB\x52A0\x5E94\x7528", /* 没有找到匹配的已添加应用 */
                st->vp_y + (st->vp_h - lp_px(st, 30)) / 2);
        } else {
            lp_show_hint_message(st, NULL, 0);
            int start_idx = st->search_scroll_row * st->cols;
            int max_vis = st->cols * st->rows;
            if (start_idx < 0) start_idx = 0;
            if (start_idx >= st->search_count) {
                st->search_scroll_row = 0;
                start_idx = 0;
            }
            int end_idx = start_idx + max_vis;
            if (end_idx > st->search_count) end_idx = st->search_count;

            for (int i = start_idx; i < end_idx && slot_cursor < k_lp_max_slots; i++) {
                int local = i - start_idx;
                int r = local / st->cols;
                int c = local % st->cols;
                int si = slot_cursor++;
                TileSlot *sl = &st->slots[si];
                if (!sl->vis) sl->vis = as_visual_create(st->win);
                if (!sl->vis) continue;

                sl->active = TRUE;
                sl->is_add_tile = FALSE;
                sl->app_index = st->search_results[i].app_index;
                sl->grid_pos = i;
                sl->hl_start = st->search_results[i].match.highlight_start;
                sl->hl_len = st->search_results[i].match.highlight_length;
                sl->x = st->grid_x + c * st->cell_w + pad_m;
                sl->y = st->grid_y + r * st->cell_h + pad_m;
                sl->w = tile_w;
                sl->h = tile_h;
                sl->hovered = FALSE;
                sl->remove_hovered = FALSE;
                sl->selected = (i == st->selected_grid_idx);

                as_visual_set_visible(sl->vis, TRUE);
                lp_render_single_slot(st, si);
                lp_queue_icon_load(st, sl->app_index);
            }
        }
    } else if (st->app_count == 0) {
        int si = slot_cursor++;
        TileSlot *sl = &st->slots[si];
        if (!sl->vis) sl->vis = as_visual_create(st->win);
        if (sl->vis) {
            sl->active = TRUE;
            sl->is_add_tile = TRUE;
            sl->app_index = -1;
            sl->grid_pos = 0;
            sl->hl_start = -1;
            sl->hl_len = 0;
            sl->w = tile_w;
            sl->h = tile_h;
            sl->x = (st->win_w - tile_w) / 2;
            sl->y = st->vp_y + (st->vp_h - tile_h) / 2 - lp_px(st, 22);
            sl->hovered = FALSE;
            sl->remove_hovered = FALSE;
            sl->selected = FALSE;

            as_visual_set_visible(sl->vis, TRUE);
            lp_render_single_slot(st, si);
        }
        lp_show_hint_message(st,
            L"\x76F4\x63A5\x628A\x684C\x9762\x7684\x5FEB\x6377\x65B9\x5F0F\x6216\x6587\x4EF6\x5939\x62D6\x8FDB\x6765\xFF0C\x6216\x70B9\x51FB\x300C+ \x6DFB\x52A0\x5E94\x7528\x300D",
            st->vp_y + (st->vp_h + tile_h) / 2 + lp_px(st, 2));
    } else {
        lp_show_hint_message(st, NULL, 0);
        int total_browse = st->app_count + 1;
        int per_page = st->cols * st->rows;
        int start = st->page * per_page;
        int end = start + per_page;
        if (end > total_browse) end = total_browse;

        for (int idx = start; idx < end && slot_cursor < k_lp_max_slots; idx++) {
            int local = idx - start;
            int r = local / st->cols;
            int c = local % st->cols;
            int si = slot_cursor++;
            TileSlot *sl = &st->slots[si];
            if (!sl->vis) sl->vis = as_visual_create(st->win);
            if (!sl->vis) continue;

            BOOL is_add = (idx == st->app_count);
            sl->active = TRUE;
            sl->is_add_tile = is_add;
            sl->app_index = is_add ? -1 : idx;
            sl->grid_pos = local;
            sl->hl_start = -1;
            sl->hl_len = 0;
            sl->x = st->grid_x + c * st->cell_w + pad_m;
            sl->y = st->grid_y + r * st->cell_h + pad_m;
            sl->w = tile_w;
            sl->h = tile_h;
            sl->hovered = FALSE;
            sl->remove_hovered = FALSE;
            sl->selected = (!is_add && local == st->selected_grid_idx);

            as_visual_set_visible(sl->vis, TRUE);
            lp_render_single_slot(st, si);
            if (!is_add) lp_queue_icon_load(st, idx);
        }
    }

    for (int i = slot_cursor; i < k_lp_max_slots; i++) {
        st->slots[i].active = FALSE;
        if (st->slots[i].vis) {
            as_visual_set_visible(st->slots[i].vis, FALSE);
            as_visual_set_hit_box(st->slots[i].vis, LP_HIT_NONE, (RECT){0});
        }
    }

    lp_update_dots(st);
    lp_update_edge_zones(st);
    st->dirty_commit = TRUE;
}

/* --- Paging & Search --- */

static void lp_go_to_page(LpState *st, int target_page)
{
    if (!st || lp_is_searching(st) || st->page_count <= 1) return;
    if (target_page < 0) target_page = 0;
    if (target_page >= st->page_count) target_page = st->page_count - 1;
    if (target_page == st->page) return;

    st->page = target_page;
    st->selected_grid_idx = -1;
    lp_rebuild_visible_tiles(st);
}

static void lp_apply_search(LpState *st)
{
    if (!st) return;
    wchar_t query[256] = {0};
    int pos = st->caret_pos;
    int tlen = (int)wcslen(st->search_text);
    if (pos < 0) pos = 0;
    if (pos > tlen) pos = tlen;
    wcsncpy(query, st->search_text, (size_t)pos);
    query[pos] = 0;
    if (st->ime_comp[0]) wcsncat(query, st->ime_comp, ARRAYSIZE(query) - wcslen(query) - 1);
    if (pos < tlen) wcsncat(query, st->search_text + pos, ARRAYSIZE(query) - wcslen(query) - 1);

    st->search_scroll_row = 0;
    if (!query[0]) {
        st->search_count = 0;
        st->selected_grid_idx = -1;
    } else {
        st->search_count = as_search_match_apps(
            st->match_entries, st->pinyin_keys, st->app_count,
            query, &st->cfg.recent, st->search_results, k_lp_max_results);
        st->selected_grid_idx = (st->search_count > 0) ? 0 : -1;
    }
    lp_update_search_visual(st);
    lp_rebuild_visible_tiles(st);
}

static void lp_search_insert(LpState *st, const wchar_t *ins, size_t ins_len)
{
    if (!st || !ins || ins_len == 0) return;
    if (st->search_all_selected) {
        st->search_text[0] = 0;
        st->caret_pos = 0;
        st->search_all_selected = FALSE;
    }
    size_t cur = wcslen(st->search_text);
    int pos = st->caret_pos;
    if (pos < 0) pos = 0;
    if ((size_t)pos > cur) pos = (int)cur;
    size_t cap = ARRAYSIZE(st->search_text) - 1;
    if (cur >= cap) return;
    if (cur + ins_len > cap) ins_len = cap - cur;

    memmove(st->search_text + pos + ins_len, st->search_text + pos, (cur - (size_t)pos + 1) * sizeof(wchar_t));
    memcpy(st->search_text + pos, ins, ins_len * sizeof(wchar_t));
    st->caret_pos = pos + (int)ins_len;
    st->caret_visible = TRUE;
    lp_apply_search(st);
}

static void lp_search_backspace(LpState *st)
{
    if (!st) return;
    if (st->search_all_selected) {
        st->search_text[0] = 0;
        st->caret_pos = 0;
        st->search_all_selected = FALSE;
        lp_apply_search(st);
        return;
    }
    size_t cur = wcslen(st->search_text);
    if (st->caret_pos <= 0 || cur == 0) return;
    int pos = st->caret_pos;
    if ((size_t)pos > cur) pos = (int)cur;
    memmove(st->search_text + pos - 1, st->search_text + pos, (cur - (size_t)pos + 1) * sizeof(wchar_t));
    st->caret_pos = pos - 1;
    st->caret_visible = TRUE;
    lp_apply_search(st);
}

static void lp_search_delete(LpState *st)
{
    if (!st) return;
    if (st->search_all_selected) {
        st->search_text[0] = 0;
        st->caret_pos = 0;
        st->search_all_selected = FALSE;
        lp_apply_search(st);
        return;
    }
    size_t cur = wcslen(st->search_text);
    if (st->caret_pos < 0 || (size_t)st->caret_pos >= cur) return;
    memmove(st->search_text + st->caret_pos, st->search_text + st->caret_pos + 1,
        (cur - (size_t)st->caret_pos) * sizeof(wchar_t));
    st->caret_visible = TRUE;
    lp_apply_search(st);
}

static void lp_search_clear(LpState *st)
{
    if (!st) return;
    if (st->ime_comp[0] && st->hwnd) {
        HIMC himc = ImmGetContext(st->hwnd);
        if (himc) {
            ImmNotifyIME(himc, NI_COMPOSITIONSTR, CPS_CANCEL, 0);
            ImmReleaseContext(st->hwnd, himc);
        }
    }
    st->search_text[0] = 0;
    st->ime_comp[0] = 0;
    st->caret_pos = 0;
    st->search_all_selected = FALSE;
    st->caret_visible = TRUE;
    lp_apply_search(st);
}

/* --- File Picker Dialog ("+ 添加应用") --- */

static void lp_open_add_dialog(LpState *st)
{
    if (!st || st->selftest_mode || st->modal_open) return;
    st->modal_open = TRUE;

    SetWindowPos(st->hwnd, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);

    const size_t buf_chars = 32768;
    wchar_t *file_buf = (wchar_t *)calloc(buf_chars, sizeof(wchar_t));
    if (file_buf) {
        OPENFILENAMEW ofn = {0};
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = st->hwnd;
        ofn.lpstrFilter =
            L"\x5E94\x7528\x7A0B\x5E8F\x4E0E\x5FEB\x6377\x65B9\x5F0F (*.exe;*.lnk;*.url;*.bat;*.cmd)\0"
            L"*.exe;*.lnk;*.url;*.bat;*.cmd\0"
            L"\x6240\x6709\x6587\x4EF6 (*.*)\0*.*\0\0";
        ofn.lpstrFile = file_buf;
        ofn.nMaxFile = (DWORD)buf_chars;
        ofn.lpstrInitialDir = st->desktop_dir[0] ? st->desktop_dir : NULL;
        ofn.lpstrTitle = L"\x9009\x62E9\x8981\x6DFB\x52A0\x5230\x542F\x52A8\x53F0\x7684\x5E94\x7528\xFF08\x53EF\x591A\x9009\xFF09";
        ofn.Flags = OFN_EXPLORER | OFN_ALLOWMULTISELECT | OFN_FILEMUSTEXIST |
                    OFN_PATHMUSTEXIST | OFN_NODEREFERENCELINKS | OFN_NOCHANGEDIR;

        if (GetOpenFileNameW(&ofn)) {
            const wchar_t *p = file_buf;
            size_t first_len = wcslen(p);
            const wchar_t *next = p + first_len + 1;
            if (*next == 0) {
                const wchar_t *single[1] = { p };
                lp_add_paths_and_refresh(st, single, 1, FALSE);
            } else {
                wchar_t **joined = NULL;
                int count = 0;
                int cap = 0;
                while (*next) {
                    wchar_t *full = (wchar_t *)calloc(AS_PATH_CAP, sizeof(wchar_t));
                    if (full) {
                        BOOL has_slash = (first_len > 0 && p[first_len - 1] == L'\\');
                        swprintf(full, AS_PATH_CAP, has_slash ? L"%ls%ls" : L"%ls\\%ls", p, next);
                        if (count >= cap) {
                            int ncap = cap ? cap * 2 : 16;
                            wchar_t **g = (wchar_t **)realloc(joined, (size_t)ncap * sizeof(wchar_t *));
                            if (!g) { free(full); break; }
                            joined = g;
                            cap = ncap;
                        }
                        joined[count++] = full;
                    }
                    next += wcslen(next) + 1;
                }
                if (count > 0) {
                    lp_add_paths_and_refresh(st, (const wchar_t *const *)joined, count, FALSE);
                }
                for (int i = 0; i < count; i++) free(joined[i]);
                free(joined);
            }
        }
        free(file_buf);
    }

    SetWindowPos(st->hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
    as_window_activate(st->hwnd);
    SetFocus(st->hwnd);
    if (st->dirty_commit && st->win) {
        as_window_commit(st->win);
        st->dirty_commit = FALSE;
    }
    st->modal_open = FALSE;
}

/* --- Context Menu --- */

static LRESULT lp_send_dock_request(LpState *st, AsLaunchpadDockAction action, int index, POINT pt)
{
    if (st->selftest_mode) return AS_LP_DOCK_FAILED;
    HWND core = FindWindowW(L"AquaShell.MenuBar", NULL);
    if (!core) return AS_LP_DOCK_FAILED;
    AsLaunchpadDockRequest request = {0};
    request.action = action;
    request.screen = pt;
    if (index >= 0 && index < st->app_count) request.item = st->items[index];
    COPYDATASTRUCT packet = { AS_LP_DOCK_COPYDATA, sizeof(request), &request };
    DWORD_PTR response = 0;
    if (!SendMessageTimeoutW(core, WM_COPYDATA, (WPARAM)st->hwnd, (LPARAM)&packet,
            SMTO_ABORTIFHUNG | SMTO_BLOCK, action == AS_LP_DOCK_PREVIEW ? 60 : 450, &response)) {
        return AS_LP_DOCK_FAILED;
    }
    return (LRESULT)response;
}

static int lp_pressed_app(const LpState *st)
{
    int i = st->pointer_down_hit - LP_HIT_SLOT_BASE;
    if (i < 0 || i >= k_lp_max_slots || !st->slots[i].active || st->slots[i].is_add_tile) return -1;
    RECT remove = lp_slot_remove_rect(st, &st->slots[i]);
    if (PtInRect(&remove, st->pointer_down_pt)) return -1;
    return st->slots[i].app_index;
}

static BOOL lp_point_on_desktop(POINT pt)
{
    HWND shell = GetShellWindow();
    HWND root = GetAncestor(WindowFromPoint(pt), GA_ROOT);
    if (!shell || !root) return FALSE;
    if (root == shell) return TRUE;

    wchar_t cls[32];
    if (!GetClassNameW(root, cls, ARRAYSIZE(cls)) || wcscmp(cls, L"WorkerW") != 0) return FALSE;
    DWORD shell_pid = 0, hit_pid = 0;
    GetWindowThreadProcessId(shell, &shell_pid);
    GetWindowThreadProcessId(root, &hit_pid);
    return shell_pid != 0 && shell_pid == hit_pid;
}

static void lp_cancel_app_drag(LpState *st)
{
    st->pointer_down = FALSE;
    st->dragging_app = FALSE;
    if (st->dock_drag_preview) {
        st->dock_drag_preview = FALSE;
        lp_send_dock_request(st, AS_LP_DOCK_CANCEL, -1, (POINT){0});
    }
    if (GetCapture() == st->hwnd) ReleaseCapture();
}

static void lp_on_menu_select(int cmd_id, void *ctx)
{
    LpState *st = (LpState *)ctx;
    if (!st) return;
    st->modal_open = FALSE;
    switch (cmd_id) {
    case LP_CMD_OPEN:
        if (st->ctx_app_index >= 0 && st->ctx_app_index < st->app_count) {
            lp_launch_app(st, st->ctx_app_index);
        }
        break;
    case LP_CMD_MOVE_PREV:
        if (st->ctx_app_index > 0) lp_move_item(st, st->ctx_app_index, st->ctx_app_index - 1);
        break;
    case LP_CMD_MOVE_NEXT:
        if (st->ctx_app_index >= 0 && st->ctx_app_index + 1 < st->app_count) {
            lp_move_item(st, st->ctx_app_index, st->ctx_app_index + 1);
        }
        break;
    case LP_CMD_REMOVE:
        if (st->ctx_app_index >= 0 && st->ctx_app_index < st->app_count) {
            lp_remove_item_at(st, st->ctx_app_index);
        }
        break;
    case LP_CMD_TO_DESKTOP:
        lp_move_item_to_desktop(st, st->ctx_app_index);
        break;
    case LP_CMD_ADD:
        lp_open_add_dialog(st);
        break;
    case LP_CMD_DOCK_ADD:
    case LP_CMD_DOCK_REMOVE:
        lp_send_dock_request(st, cmd_id == LP_CMD_DOCK_ADD ? AS_LP_DOCK_ADD : AS_LP_DOCK_REMOVE,
            st->ctx_app_index, (POINT){0});
        break;
    default:
        break;
    }
}

static void lp_on_menu_dismiss(void *ctx)
{
    LpState *st = (LpState *)ctx;
    if (!st) return;
    st->modal_open = FALSE;
    if (st->hwnd && IsWindow(st->hwnd)) {
        SetFocus(st->hwnd);
    }
}

static void lp_show_context_menu(LpState *st, POINT client_pt)
{
    if (!st || st->selftest_mode || st->modal_open) return;
    int hit = as_window_hit_test(st->win, client_pt, NULL);

    AsMenuEntry entries[8];
    memset(entries, 0, sizeof(entries));
    int n = 0;

    if (hit >= LP_HIT_SLOT_BASE && hit < LP_HIT_SLOT_BASE + k_lp_max_slots) {
        int si = hit - LP_HIT_SLOT_BASE;
        if (!st->slots[si].active || st->slots[si].is_add_tile) return;
        int idx = st->slots[si].app_index;
        if (idx < 0 || idx >= st->app_count) return;
        st->ctx_app_index = idx;

        lstrcpynW(entries[n].text, L"\x6253\x5F00", ARRAYSIZE(entries[n].text)); /* 打开 */
        entries[n].command_id = LP_CMD_OPEN;
        entries[n].enabled = TRUE;
        entries[n].bold = TRUE;
        n++;

        LRESULT pin_status = lp_send_dock_request(st, AS_LP_DOCK_QUERY, idx, (POINT){0});
        if (pin_status != AS_LP_DOCK_FAILED) {
            BOOL pinned = pin_status == AS_LP_DOCK_PINNED;
            lstrcpynW(entries[n].text, pinned ? L"\u4ECE Dock \u4E2D\u79FB\u9664"
                : L"\u6DFB\u52A0\u5230 Dock", ARRAYSIZE(entries[n].text));
            entries[n].command_id = pinned ? LP_CMD_DOCK_REMOVE : LP_CMD_DOCK_ADD;
            entries[n].enabled = TRUE;
            n++;
        }

        if (!lp_is_searching(st) && st->app_count > 1) {
            lstrcpynW(entries[n].text, L"\x524D\x79FB\x4E00\x4F4D", ARRAYSIZE(entries[n].text)); /* 前移一位 */
            entries[n].command_id = LP_CMD_MOVE_PREV;
            entries[n].enabled = (idx > 0);
            n++;

            lstrcpynW(entries[n].text, L"\x540E\x79FB\x4E00\x4F4D", ARRAYSIZE(entries[n].text)); /* 后移一位 */
            entries[n].command_id = LP_CMD_MOVE_NEXT;
            entries[n].enabled = (idx + 1 < st->app_count);
            n++;
        }

        lstrcpynW(entries[n].text, L"\u79FB\u5230\u684C\u9762", ARRAYSIZE(entries[n].text));
        entries[n].command_id = LP_CMD_TO_DESKTOP;
        entries[n].enabled = st->desktop_dir[0] != 0;
        n++;

        entries[n].separator = TRUE;
        n++;

        lstrcpynW(entries[n].text, L"\x4ECE\x542F\x52A8\x53F0\x79FB\x9664", ARRAYSIZE(entries[n].text)); /* 从启动台移除 */
        entries[n].command_id = LP_CMD_REMOVE;
        entries[n].enabled = TRUE;
        entries[n].danger = TRUE;
        n++;
    } else {
        st->ctx_app_index = -1;
        lstrcpynW(entries[n].text, L"\x6DFB\x52A0\x5E94\x7528\x2026", ARRAYSIZE(entries[n].text)); /* 添加应用… */
        entries[n].command_id = LP_CMD_ADD;
        entries[n].enabled = TRUE;
        n++;
    }

    POINT screen_pt = client_pt;
    ClientToScreen(st->hwnd, &screen_pt);
    st->modal_open = TRUE;
    if (!as_popup_menu_show(st->instance, st->hwnd, entries, n, screen_pt, FALSE, FALSE,
            st->dpi, TRUE, lp_on_menu_select, lp_on_menu_dismiss, st)) {
        st->modal_open = FALSE;
    }
}

/* --- Close & Launch --- */

static void lp_record_recent_app(const wchar_t *app_id)
{
    if (!app_id || !app_id[0]) return;
    AsConfig *cfg = (AsConfig *)calloc(1, sizeof(AsConfig));
    if (!cfg) return;
    if (as_config_load(NULL, cfg)) {
        if (as_config_recent_push(cfg, app_id)) {
            as_config_save(NULL, cfg);
        }
    }
    free(cfg);
}

static void lp_execute_pending_launch(const AsLaunchpadItem *it)
{
    if (!it || !it->target[0]) return;
    SHELLEXECUTEINFOW sei = {0};
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOASYNC;
    sei.lpVerb = L"open";
    BOOL owned = it->desktop_shortcut[0] != 0;
    sei.lpFile = owned ? it->desktop_shortcut : it->target;
    sei.lpParameters = !owned && it->args[0] ? it->args : NULL;
    sei.lpDirectory = !owned && it->working_dir[0] ? it->working_dir : NULL;
    sei.nShow = SW_SHOWNORMAL;
    HRESULT com_hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    BOOL ok = ShellExecuteExW(&sei);
    DWORD err = ok ? 0 : GetLastError();
    char file8[300];
    WideCharToMultiByte(CP_UTF8, 0, sei.lpFile, -1, file8, (int)sizeof(file8), NULL, NULL);
    file8[sizeof(file8) - 1] = 0;
    if (ok) as_log_info("Launchpad launch ok: %s (hinst=%p)", file8, (void *)sei.hInstApp);
    else as_log_warn("Launchpad launch failed: %s (err=%lu hinst=%p)", file8, err, (void *)sei.hInstApp);
    if (SUCCEEDED(com_hr)) CoUninitialize();
}

static void lp_close_now(LpState *st, BOOL restore_focus)
{
    if (!st || st->closing) return;
    lp_cancel_app_drag(st);
    st->closing = TRUE;
    st->close_restore_focus = restore_focus;
    if (st->hwnd) {
        ShowWindow(st->hwnd, SW_HIDE);
        PostQuitMessage(0);
    }
}

static void lp_launch_app(LpState *st, int app_index)
{
    if (!st || app_index < 0 || app_index >= st->app_count) return;
    st->pending_launch = st->items[app_index];
    st->has_pending_launch = TRUE;
    as_log_info("Launchpad: launch requested for item %d", app_index);
    /* This process exits as soon as the panel closes, so let the long-lived
       shell host start the app; launch here only if the host cannot. */
    HWND core = FindWindowW(L"AquaShell.MenuBar", NULL);
    DWORD core_pid = 0;
    if (core) GetWindowThreadProcessId(core, &core_pid);
    if (core_pid) AllowSetForegroundWindow(core_pid);
    POINT none = { 0, 0 };
    if (lp_send_dock_request(st, AS_LP_DOCK_LAUNCH, app_index, none) != 0) {
        st->has_pending_launch = FALSE;
    }
    lp_record_recent_app(st->items[app_index].target);
    lp_close_now(st, FALSE);
}

static BOOL lp_single_click_mode(const LpState *st)
{
    return _stricmp(st->cfg.launchpad.click_to_open, "double") != 0;
}

static void lp_move_selection(LpState *st, int delta)
{
    if (!st) return;
    if (lp_is_searching(st)) {
        if (st->search_count <= 0) return;
        int next = (st->selected_grid_idx < 0) ? 0 : (st->selected_grid_idx + delta);
        if (next < 0) next = 0;
        if (next >= st->search_count) next = st->search_count - 1;
        if (next == st->selected_grid_idx) return;
        st->selected_grid_idx = next;

        int sel_row = next / st->cols;
        if (sel_row < st->search_scroll_row) st->search_scroll_row = sel_row;
        else if (sel_row >= st->search_scroll_row + st->rows) {
            st->search_scroll_row = sel_row - st->rows + 1;
        }
        lp_rebuild_visible_tiles(st);
        return;
    }

    int per_page = st->cols * st->rows;
    int start = st->page * per_page;
    int on_page = st->app_count - start;
    if (on_page > per_page) on_page = per_page;
    if (on_page <= 0) return;

    int prev = st->selected_grid_idx;
    int next = (prev < 0) ? 0 : (prev + delta);
    if (next < 0) {
        if (st->page > 0) {
            lp_go_to_page(st, st->page - 1);
            int p_on = st->app_count - st->page * per_page;
            if (p_on > per_page) p_on = per_page;
            st->selected_grid_idx = (p_on > 0) ? (p_on - 1) : -1;
            lp_rebuild_visible_tiles(st);
        }
        return;
    }
    if (next >= on_page) {
        if (st->page + 1 < st->page_count) {
            lp_go_to_page(st, st->page + 1);
            st->selected_grid_idx = 0;
            lp_rebuild_visible_tiles(st);
        }
        return;
    }

    st->selected_grid_idx = next;
    for (int i = 0; i < k_lp_max_slots; i++) {
        TileSlot *sl = &st->slots[i];
        if (!sl->active || sl->is_add_tile) continue;
        BOOL want = (sl->grid_pos == next);
        if (sl->selected != want) {
            sl->selected = want;
            lp_render_single_slot(st, i);
        }
    }
}

static void lp_activate_selected(LpState *st)
{
    if (!st) return;
    if (lp_is_searching(st)) {
        if (st->search_count <= 0) return;
        int idx = (st->selected_grid_idx >= 0 && st->selected_grid_idx < st->search_count)
            ? st->selected_grid_idx : 0;
        lp_launch_app(st, st->search_results[idx].app_index);
    } else if (st->selected_grid_idx >= 0) {
        int app_idx = st->page * (st->cols * st->rows) + st->selected_grid_idx;
        if (app_idx >= 0 && app_idx < st->app_count) {
            lp_launch_app(st, app_idx);
        }
    }
}

/* --- Hover & Pointer Handling --- */

static void lp_update_hover(LpState *st, POINT pt)
{
    if (!st || !st->win) return;
    int hit = as_window_hit_test(st->win, pt, NULL);

    BOOL clear_hov = (st->search_text[0] != 0 || st->ime_comp[0] != 0) && PtInRect(&st->clear_rc, pt);
    if (clear_hov != st->clear_hovered) {
        st->clear_hovered = clear_hov;
        lp_update_search_visual(st);
    }

    BOOL add_hov = (hit == LP_HIT_ADD_BTN);
    if (add_hov != st->add_btn_hovered) {
        st->add_btn_hovered = add_hov;
        lp_update_add_btn_visual(st);
    }

    BOOL close_hov = (hit == LP_HIT_CLOSE_BTN);
    if (close_hov != st->close_btn_hovered) {
        st->close_btn_hovered = close_hov;
        lp_update_close_btn_visual(st);
    }

    int new_slot = -1;
    BOOL new_rem = FALSE;
    if (hit == LP_HIT_ADD_TILE) {
        for (int i = 0; i < k_lp_max_slots; i++) {
            if (st->slots[i].active && st->slots[i].is_add_tile) {
                new_slot = i;
                break;
            }
        }
    } else if (hit >= LP_HIT_SLOT_BASE && hit < LP_HIT_SLOT_BASE + k_lp_max_slots) {
        int si = hit - LP_HIT_SLOT_BASE;
        if (st->slots[si].active) {
            new_slot = si;
            if (!st->slots[si].is_add_tile) {
                RECT rr = lp_slot_remove_rect(st, &st->slots[si]);
                new_rem = PtInRect(&rr, pt);
            }
        }
    }

    if (new_slot != st->hovered_slot || new_rem != st->hovered_remove) {
        int prev = st->hovered_slot;
        st->hovered_slot = new_slot;
        st->hovered_remove = new_rem;
        if (prev >= 0 && prev < k_lp_max_slots && st->slots[prev].active && prev != new_slot) {
            st->slots[prev].hovered = FALSE;
            st->slots[prev].remove_hovered = FALSE;
            lp_render_single_slot(st, prev);
        }
        if (new_slot >= 0 && new_slot < k_lp_max_slots && st->slots[new_slot].active) {
            st->slots[new_slot].hovered = TRUE;
            st->slots[new_slot].remove_hovered = new_rem;
            lp_render_single_slot(st, new_slot);
        }
    }
}

static void lp_handle_ime_composition(LpState *st, LPARAM lparam)
{
    HIMC himc = ImmGetContext(st->hwnd);
    if (!himc) return;

    if (lparam & GCS_RESULTSTR) {
        LONG bytes = ImmGetCompositionStringW(himc, GCS_RESULTSTR, NULL, 0);
        if (bytes > 0) {
            size_t chars = (size_t)bytes / sizeof(wchar_t);
            wchar_t *buf = (wchar_t *)calloc(chars + 1, sizeof(wchar_t));
            if (buf) {
                ImmGetCompositionStringW(himc, GCS_RESULTSTR, buf, (DWORD)bytes);
                buf[chars] = 0;
                st->ime_comp[0] = 0;
                lp_search_insert(st, buf, chars);
                free(buf);
            }
        } else {
            st->ime_comp[0] = 0;
            lp_apply_search(st);
        }
    }

    if (lparam & GCS_COMPSTR) {
        LONG bytes = ImmGetCompositionStringW(himc, GCS_COMPSTR, NULL, 0);
        if (bytes > 0) {
            size_t chars = (size_t)bytes / sizeof(wchar_t);
            if (chars >= ARRAYSIZE(st->ime_comp)) chars = ARRAYSIZE(st->ime_comp) - 1;
            ImmGetCompositionStringW(himc, GCS_COMPSTR, st->ime_comp, (DWORD)(chars * sizeof(wchar_t)));
            st->ime_comp[chars] = 0;
        } else {
            st->ime_comp[0] = 0;
        }
        lp_apply_search(st);
    }

    ImmReleaseContext(st->hwnd, himc);
}

static LRESULT CALLBACK lp_wnd_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    LpState *st = g_lp;
    if (!st) return DefWindowProcW(hwnd, msg, wparam, lparam);

    switch (msg) {
    case AS_MSG_LP_CLOSE_RESTORE:
        lp_close_now(st, TRUE);
        return 0;

    case AS_MSG_LP_CLOSE_SILENT:
        lp_close_now(st, FALSE);
        return 0;

    case AS_MSG_LP_RELOAD_CATALOG:
        return 0;

    case WM_LP_ICON_READY: {
        IconResultMsg *res = (IconResultMsg *)lparam;
        if (res) {
            if (res->generation == st->catalog_gen &&
                res->app_index >= 0 && res->app_index < st->app_count &&
                st->icons) {
                if (st->icons[res->app_index]) as_bitmap_destroy(st->icons[res->app_index]);
                st->icons[res->app_index] = res->bmp;
                for (int i = 0; i < k_lp_max_slots; i++) {
                    if (st->slots[i].active && !st->slots[i].is_add_tile &&
                        st->slots[i].app_index == res->app_index) {
                        lp_render_single_slot(st, i);
                    }
                }
            } else if (res->bmp) {
                as_bitmap_destroy(res->bmp);
            }
            free(res);
        }
        return 0;
    }

    case WM_DROPFILES: {
        HDROP drop = (HDROP)wparam;
        UINT count = DragQueryFileW(drop, 0xFFFFFFFFu, NULL, 0);
        if (count > 0 && count <= 128) {
            wchar_t **paths = (wchar_t **)calloc(count, sizeof(wchar_t *));
            int valid = 0;
            if (paths) {
                for (UINT i = 0; i < count; i++) {
                    wchar_t *p = (wchar_t *)calloc(AS_PATH_CAP, sizeof(wchar_t));
                    UINT len = DragQueryFileW(drop, i, NULL, 0);
                    if (p && len > 0 && len < AS_PATH_CAP && DragQueryFileW(drop, i, p, AS_PATH_CAP) == len) {
                        paths[valid++] = p;
                    } else {
                        free(p);
                    }
                }
                if (valid > 0) {
                    lp_add_paths_and_refresh(st, (const wchar_t *const *)paths, valid, TRUE);
                }
                for (int i = 0; i < valid; i++) free(paths[i]);
                free(paths);
            }
        }
        DragFinish(drop);
        return 0;
    }

    case WM_TIMER:
        if (wparam == k_lp_timer_caret) {
            st->caret_visible = !st->caret_visible;
            lp_update_search_visual(st);
        }
        return 0;

    case WM_SETCURSOR:
        if (st->dragging_app) {
            SetCursor(LoadCursorW(NULL, IDC_SIZEALL));
            return TRUE;
        }
        if (LOWORD(lparam) == HTCLIENT) {
            POINT pt;
            GetCursorPos(&pt);
            ScreenToClient(hwnd, &pt);
            int hit = as_window_hit_test(st->win, pt, NULL);
            BOOL hand = (hit >= LP_HIT_SLOT_BASE) || (hit == LP_HIT_ADD_TILE) ||
                        (hit == LP_HIT_ADD_BTN) || (hit == LP_HIT_CLOSE_BTN) ||
                        (hit == LP_HIT_LEFT_ZONE) || (hit == LP_HIT_RIGHT_ZONE) ||
                        (hit >= LP_HIT_DOT_BASE && hit < LP_HIT_DOT_BASE + k_lp_max_dots) ||
                        ((st->search_text[0] || st->ime_comp[0]) && PtInRect(&st->clear_rc, pt));
            BOOL ibeam = (hit == LP_HIT_SEARCH) && !hand;
            SetCursor(LoadCursorW(NULL, hand ? IDC_HAND : (ibeam ? IDC_IBEAM : IDC_ARROW)));
            return TRUE;
        }
        break;

    case WM_MOUSEMOVE: {
        POINT pt = { (short)LOWORD(lparam), (short)HIWORD(lparam) };
        if (!st->mouse_tracked) {
            TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, hwnd, 0 };
            TrackMouseEvent(&tme);
            st->mouse_tracked = TRUE;
        }
        if (st->pointer_down && !st->swiped) {
            int dy = pt.y - st->pointer_down_pt.y;
            int dx = pt.x - st->pointer_down_pt.x;
            int threshold = lp_px(st, 8);
            if (!st->dragging_app && lp_pressed_app(st) >= 0 &&
                (abs(dy) >= threshold || abs(dx) >= threshold)) {
                st->dragging_app = TRUE;
                SetCursor(LoadCursorW(NULL, IDC_SIZEALL));
            }
            if (st->dragging_app) {
                if (pt.y >= st->win_h || (dy >= threshold && dy >= abs(dx))) {
                    ClientToScreen(hwnd, &pt);
                    st->dock_drag_preview = TRUE;
                    lp_send_dock_request(st, AS_LP_DOCK_PREVIEW, -1, pt);
                }
                return 0;
            }
        }
        if (st->pointer_down && !lp_is_searching(st) && st->page_count > 1 && !st->swiped) {
            int dx = pt.x - st->pointer_down_pt.x;
            int dy = pt.y - st->pointer_down_pt.y;
            int thresh = lp_px(st, 80);
            if (abs(dx) > thresh && abs(dx) > abs(dy)) {
                st->swiped = TRUE;
                lp_go_to_page(st, st->page + (dx < 0 ? 1 : -1));
            }
        }
        if (!st->pointer_down) {
            lp_update_hover(st, pt);
        }
        return 0;
    }

    case WM_MOUSELEAVE: {
        st->mouse_tracked = FALSE;
        POINT off = { -9999, -9999 };
        lp_update_hover(st, off);
        return 0;
    }

    case WM_LBUTTONDOWN: {
        POINT pt = { (short)LOWORD(lparam), (short)HIWORD(lparam) };
        SetFocus(hwnd);
        int hit = as_window_hit_test(st->win, pt, NULL);
        if (hit == LP_HIT_SEARCH && (st->search_text[0] || st->ime_comp[0]) && PtInRect(&st->clear_rc, pt)) {
            lp_search_clear(st);
            return 0;
        }
        if (hit == LP_HIT_SEARCH) {
            st->caret_pos = (int)wcslen(st->search_text);
            st->search_all_selected = FALSE;
            st->caret_visible = TRUE;
            lp_update_search_visual(st);
            return 0;
        }
        /* Drag floating Launchpad panel by its top header bar so user can uncover any desktop icon */
        if (hit == LP_HIT_HEADER_DRAG) {
            ReleaseCapture();
            SendMessageW(hwnd, WM_NCLBUTTONDOWN, HTCAPTION, 0);
            return 0;
        }
        st->pointer_down = TRUE;
        st->pointer_down_hit = hit;
        st->pointer_down_pt = pt;
        st->swiped = FALSE;
        st->dragging_app = FALSE;
        st->dock_drag_preview = FALSE;
        SetCapture(hwnd);
        return 0;
    }

    case WM_LBUTTONUP: {
        POINT pt = { (short)LOWORD(lparam), (short)HIWORD(lparam) };
        BOOL was_down = st->pointer_down;
        BOOL was_swiped = st->swiped;
        int dragged_app = st->dragging_app ? lp_pressed_app(st) : -1;
        lp_cancel_app_drag(st);
        st->swiped = FALSE;
        if (dragged_app >= 0) {
            RECT client = { 0, 0, st->win_w, st->win_h };
            if (!PtInRect(&client, pt)) {
                ClientToScreen(hwnd, &pt);
                LRESULT dock = lp_send_dock_request(st, AS_LP_DOCK_DROP, dragged_app, pt);
                if (dock == AS_LP_DOCK_FAILED && lp_point_on_desktop(pt)) {
                    lp_move_item_to_desktop(st, dragged_app);
                }
            } else if (!lp_is_searching(st)) {
                int dx = pt.x - st->pointer_down_pt.x;
                int dy = pt.y - st->pointer_down_pt.y;
                if (abs(dx) > lp_px(st, 80) && abs(dx) > abs(dy)) {
                    lp_go_to_page(st, st->page + (dx < 0 ? 1 : -1));
                }
            }
            return 0;
        }
        if (!was_down || was_swiped) return 0;

        int hit = as_window_hit_test(st->win, pt, NULL);
        if (hit == LP_HIT_CLOSE_BTN) {
            lp_close_now(st, TRUE);
        } else if (hit == LP_HIT_ADD_BTN || hit == LP_HIT_ADD_TILE) {
            lp_open_add_dialog(st);
        } else if (hit == LP_HIT_LEFT_ZONE) {
            lp_go_to_page(st, st->page - 1);
        } else if (hit == LP_HIT_RIGHT_ZONE) {
            lp_go_to_page(st, st->page + 1);
        } else if (hit >= LP_HIT_DOT_BASE && hit < LP_HIT_DOT_BASE + k_lp_max_dots) {
            lp_go_to_page(st, hit - LP_HIT_DOT_BASE);
        } else if (hit >= LP_HIT_SLOT_BASE && hit < LP_HIT_SLOT_BASE + k_lp_max_slots) {
            int si = hit - LP_HIT_SLOT_BASE;
            if (st->slots[si].active && !st->slots[si].is_add_tile) {
                RECT rr = lp_slot_remove_rect(st, &st->slots[si]);
                if (PtInRect(&rr, pt)) {
                    lp_remove_item_at(st, st->slots[si].app_index);
                } else if (lp_single_click_mode(st)) {
                    lp_launch_app(st, st->slots[si].app_index);
                } else {
                    st->selected_grid_idx = st->slots[si].grid_pos;
                    lp_rebuild_visible_tiles(st);
                }
            }
        }
        return 0;
    }

    case WM_LBUTTONDBLCLK: {
        POINT pt = { (short)LOWORD(lparam), (short)HIWORD(lparam) };
        int hit = as_window_hit_test(st->win, pt, NULL);
        if (hit >= LP_HIT_SLOT_BASE && hit < LP_HIT_SLOT_BASE + k_lp_max_slots) {
            int si = hit - LP_HIT_SLOT_BASE;
            if (st->slots[si].active && !st->slots[si].is_add_tile) {
                RECT rr = lp_slot_remove_rect(st, &st->slots[si]);
                if (!PtInRect(&rr, pt)) {
                    lp_launch_app(st, st->slots[si].app_index);
                }
            }
        }
        return 0;
    }

    case WM_RBUTTONUP: {
        POINT pt = { (short)LOWORD(lparam), (short)HIWORD(lparam) };
        lp_show_context_menu(st, pt);
        return 0;
    }

    case WM_CANCELMODE:
        lp_cancel_app_drag(st);
        return 0;
    case WM_CAPTURECHANGED:
        if ((HWND)lparam != hwnd && st->pointer_down) lp_cancel_app_drag(st);
        return 0;

    case WM_MOUSEWHEEL: {
        short delta = GET_WHEEL_DELTA_WPARAM(wparam);
        if (lp_is_searching(st)) {
            int max_rows = (st->search_count + st->cols - 1) / st->cols;
            int max_scroll = max_rows - st->rows;
            if (max_scroll < 0) max_scroll = 0;
            int ns = st->search_scroll_row + (delta < 0 ? 1 : -1);
            if (ns < 0) ns = 0;
            if (ns > max_scroll) ns = max_scroll;
            if (ns != st->search_scroll_row) {
                st->search_scroll_row = ns;
                lp_rebuild_visible_tiles(st);
            }
        } else if (st->page_count > 1) {
            ULONGLONG now = GetTickCount64();
            if (now - st->last_wheel_ms >= 220) {
                st->last_wheel_ms = now;
                lp_go_to_page(st, st->page + (delta < 0 ? 1 : -1));
            }
        }
        return 0;
    }

    case WM_MOUSEHWHEEL: {
        if (!lp_is_searching(st) && st->page_count > 1) {
            short delta = GET_WHEEL_DELTA_WPARAM(wparam);
            ULONGLONG now = GetTickCount64();
            if (now - st->last_wheel_ms >= 220) {
                st->last_wheel_ms = now;
                lp_go_to_page(st, st->page + (delta > 0 ? 1 : -1));
            }
        }
        return 0;
    }

    case WM_IME_STARTCOMPOSITION:
        lp_update_ime_candidate_pos(st);
        return 0;

    case WM_IME_COMPOSITION:
        lp_handle_ime_composition(st, lparam);
        return 0;

    case WM_IME_ENDCOMPOSITION:
        if (st->ime_comp[0]) {
            st->ime_comp[0] = 0;
            lp_apply_search(st);
        }
        return 0;

    case WM_CHAR: {
        wchar_t ch = (wchar_t)wparam;
        if (ch == 0x1B || ch == L'\r' || ch == L'\n' || ch == L'\t' || ch == L'\b') return 0;
        if (ch < 0x20) return 0;
        lp_search_insert(st, &ch, 1);
        return 0;
    }

    case WM_KEYDOWN: {
        BOOL ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        switch (wparam) {
        case VK_ESCAPE:
            if (st->pointer_down) lp_cancel_app_drag(st);
            else if (lp_is_searching(st)) lp_search_clear(st);
            else lp_close_now(st, TRUE);
            return 0;
        case VK_RETURN:
            lp_activate_selected(st);
            return 0;
        case VK_BACK:
            lp_search_backspace(st);
            return 0;
        case VK_DELETE:
            lp_search_delete(st);
            return 0;
        case 'A':
            if (ctrl && st->search_text[0]) {
                st->search_all_selected = TRUE;
                st->caret_pos = (int)wcslen(st->search_text);
                lp_update_search_visual(st);
                return 0;
            }
            break;
        case VK_LEFT:
            if (st->ime_comp[0]) break;
            if (lp_is_searching(st)) lp_move_selection(st, -1);
            else if (st->selected_grid_idx >= 0) lp_move_selection(st, -1);
            else lp_go_to_page(st, st->page - 1);
            return 0;
        case VK_RIGHT:
            if (st->ime_comp[0]) break;
            if (lp_is_searching(st)) lp_move_selection(st, +1);
            else if (st->selected_grid_idx >= 0) lp_move_selection(st, +1);
            else lp_go_to_page(st, st->page + 1);
            return 0;
        case VK_UP:
            if (!st->ime_comp[0]) lp_move_selection(st, -st->cols);
            return 0;
        case VK_DOWN:
            if (!st->ime_comp[0]) lp_move_selection(st, +st->cols);
            return 0;
        case VK_PRIOR:
            lp_go_to_page(st, st->page - 1);
            return 0;
        case VK_NEXT:
            lp_go_to_page(st, st->page + 1);
            return 0;
        case VK_HOME:
            if (st->search_text[0]) {
                st->caret_pos = 0;
                st->search_all_selected = FALSE;
                lp_update_search_visual(st);
            } else {
                lp_go_to_page(st, 0);
            }
            return 0;
        case VK_END:
            if (st->search_text[0]) {
                st->caret_pos = (int)wcslen(st->search_text);
                st->search_all_selected = FALSE;
                lp_update_search_visual(st);
            } else {
                lp_go_to_page(st, st->page_count - 1);
            }
            return 0;
        default:
            break;
        }
        return 0;
    }

    case WM_DESTROY:
        KillTimer(hwnd, k_lp_timer_caret);
        if (!st->selftest_mode) {
            PostQuitMessage(0);
        }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

static void lp_render_backdrop(LpState *st)
{
    if (!st || !st->v_backdrop) return;
    float rad = (float)lp_px(st, 20);
    float bpx = (float)lp_px(st, 1);
    if (bpx < 1.0f) bpx = 1.0f;
    as_visual_render_round_rect_in_canvas(
        st->v_backdrop, st->win_w, st->win_h,
        bpx, bpx, (float)st->win_w - 2.0f * bpx, (float)st->win_h - 2.0f * bpx,
        rad,
        as_rgba(22, 24, 32, 238),
        as_rgba(255, 255, 255, 44),
        bpx);
    as_visual_set_transform(st->v_backdrop, 0.0f, 0.0f, 1.0f, 1.0f);
    st->dirty_commit = TRUE;
}

static BOOL lp_create_window(LpState *st, HINSTANCE instance)
{
    WNDCLASSW wc = {0};
    wc.style = CS_DBLCLKS;
    wc.hInstance = instance;
    wc.lpszClassName = AS_LAUNCHPAD_PANEL_CLASS;
    wc.lpfnWndProc = lp_wnd_proc;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return FALSE;
    }

    lp_compute_layout(st);

    st->hwnd = CreateWindowExW(
        WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOREDIRECTIONBITMAP,
        AS_LAUNCHPAD_PANEL_CLASS,
        L"AquaShell Launchpad",
        WS_POPUP,
        st->panel_screen_rc.left, st->panel_screen_rc.top, st->win_w, st->win_h,
        NULL, NULL, instance, NULL);
    if (!st->hwnd) return FALSE;

    if (!st->selftest_mode) DragAcceptFiles(st->hwnd, TRUE);

    st->win = as_window_attach(st->hwnd);
    if (!st->win) {
        DestroyWindow(st->hwnd);
        st->hwnd = NULL;
        return FALSE;
    }

    st->v_backdrop = as_visual_create(st->win);
    st->v_title = as_visual_create(st->win);
    st->v_left_zone = as_visual_create(st->win);
    st->v_right_zone = as_visual_create(st->win);
    st->v_empty = as_visual_create(st->win);
    st->v_search = as_visual_create(st->win);
    st->v_add_btn = as_visual_create(st->win);
    st->v_close_btn = as_visual_create(st->win);
    if (!st->v_backdrop || !st->v_title || !st->v_search || !st->v_add_btn || !st->v_close_btn || !st->v_empty) {
        as_window_destroy(st->win);
        st->win = NULL;
        DestroyWindow(st->hwnd);
        st->hwnd = NULL;
        return FALSE;
    }

    lp_render_backdrop(st);
    lp_update_title_visual(st);
    lp_update_search_visual(st);
    lp_update_add_btn_visual(st);
    lp_update_close_btn_visual(st);
    lp_rebuild_visible_tiles(st);
    as_window_commit(st->win);
    st->dirty_commit = FALSE;
    return TRUE;
}

static void lp_stop_workers_and_cleanup(LpState *st)
{
    if (!st) return;

    as_popup_menu_close();

    InterlockedExchange(&st->icon_stop, 1);
    if (st->icon_wake_event) SetEvent(st->icon_wake_event);
    if (st->icon_thread) {
        WaitForSingleObject(st->icon_thread, 4000);
        CloseHandle(st->icon_thread);
        st->icon_thread = NULL;
    }

    MSG msg;
    while (PeekMessageW(&msg, NULL, WM_LP_ICON_READY, WM_LP_ICON_READY, PM_REMOVE)) {
        IconResultMsg *res = (IconResultMsg *)msg.lParam;
        if (res) {
            if (res->bmp) as_bitmap_destroy(res->bmp);
            free(res);
        }
    }

    if (st->win) {
        as_window_destroy(st->win);
        st->win = NULL;
    }
    if (st->hwnd && IsWindow(st->hwnd)) {
        DestroyWindow(st->hwnd);
    }
    st->hwnd = NULL;

    lp_free_items(st);

    if (st->icon_wake_event) {
        CloseHandle(st->icon_wake_event);
        st->icon_wake_event = NULL;
    }
    DeleteCriticalSection(&st->icon_cs);
}

int as_panel_launchpad_run(HINSTANCE instance, POINT cursor_phys, HWND prev_foreground)
{
    HWND existing = FindWindowW(AS_LAUNCHPAD_PANEL_CLASS, NULL);
    if (existing) {
        PostMessageW(existing, AS_MSG_LP_CLOSE_RESTORE, 0, 0);
        return 0;
    }

    if (!as_render_init()) return 1;
    as_pinyin_init_default();

    LpState *st = (LpState *)calloc(1, sizeof(LpState));
    if (!st) {
        as_pinyin_shutdown();
        as_render_shutdown();
        return 1;
    }

    st->instance = instance;
    as_config_load(NULL, &st->cfg);
    as_launchpad_store_default_path(st->store_path, ARRAYSIZE(st->store_path));
    PWSTR desktop = NULL;
    if (SUCCEEDED(SHGetKnownFolderPath(&k_lp_folder_desktop, KF_FLAG_DEFAULT, NULL, &desktop)) && desktop) {
        if (wcslen(desktop) < ARRAYSIZE(st->desktop_dir)) {
            lstrcpynW(st->desktop_dir, desktop, ARRAYSIZE(st->desktop_dir));
        }
        CoTaskMemFree(desktop);
    }

    st->prev_foreground = (prev_foreground && IsWindow(prev_foreground))
        ? prev_foreground : GetForegroundWindow();
    st->hovered_slot = -1;
    st->selected_grid_idx = -1;
    st->ctx_app_index = -1;
    st->caret_visible = TRUE;

    POINT pt = cursor_phys;
    if (pt.x == 0 && pt.y == 0) GetCursorPos(&pt);
    HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi = {0};
    mi.cbSize = sizeof(mi);
    if (mon && GetMonitorInfoW(mon, &mi)) {
        st->monitor_rc = mi.rcMonitor;
    } else {
        st->monitor_rc = (RECT){ 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
    }

    st->dpi = GetDpiForSystem();
    if (!st->dpi) st->dpi = USER_DEFAULT_SCREEN_DPI;

    InitializeCriticalSection(&st->icon_cs);
    st->icon_wake_event = CreateEventW(NULL, FALSE, FALSE, NULL);
    st->icon_thread = CreateThread(NULL, 0, lp_icon_worker_proc, st, 0, NULL);

    AsLaunchpadItem *loaded_items = NULL;
    int loaded_count = 0;
    wchar_t storage_root[AS_PATH_CAP];
    if (as_launchpad_storage_root(st->store_path, st->cfg.launchpad.storage_dir, storage_root)) {
        as_launchpad_store_relocate(st->store_path, storage_root, TRUE, NULL, NULL);
    }
    as_launchpad_store_load(st->store_path, &loaded_items, &loaded_count);
    lp_install_items(st, loaded_items, loaded_count);

    g_lp = st;
    if (!lp_create_window(st, instance)) {
        lp_stop_workers_and_cleanup(st);
        free(st);
        g_lp = NULL;
        as_pinyin_shutdown();
        as_render_shutdown();
        return 1;
    }

    UINT win_dpi = GetDpiForWindow(st->hwnd);
    if (win_dpi && win_dpi != st->dpi) {
        st->dpi = win_dpi;
        lp_compute_layout(st);
        SetWindowPos(st->hwnd, HWND_TOPMOST,
            st->panel_screen_rc.left, st->panel_screen_rc.top, st->win_w, st->win_h,
            SWP_NOACTIVATE);
        lp_render_backdrop(st);
        lp_update_title_visual(st);
        lp_update_search_visual(st);
        lp_update_add_btn_visual(st);
        lp_update_close_btn_visual(st);
        lp_rebuild_visible_tiles(st);
        as_window_commit(st->win);
        st->dirty_commit = FALSE;
    }

    ShowWindow(st->hwnd, SW_SHOW);
    as_window_activate(st->hwnd);
    SetFocus(st->hwnd);
    SetTimer(st->hwnd, k_lp_timer_caret, 530, NULL);

    BOOL running = TRUE;
    while (running) {
        DWORD wr = MsgWaitForMultipleObjects(0, NULL, FALSE, INFINITE, QS_ALLINPUT);
        (void)wr;

        MSG msg;
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                running = FALSE;
                break;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }

        if (running && st->dirty_commit && st->win) {
            as_window_commit(st->win);
            st->dirty_commit = FALSE;
        }
    }

    BOOL do_launch = st->has_pending_launch;
    AsLaunchpadItem to_launch = st->pending_launch;
    BOOL do_restore = st->close_restore_focus && !do_launch;
    HWND restore_hwnd = st->prev_foreground;

    lp_stop_workers_and_cleanup(st);
    free(st);
    g_lp = NULL;
    as_pinyin_shutdown();
    as_render_shutdown();

    if (do_launch) {
        lp_execute_pending_launch(&to_launch);
    } else if (do_restore && restore_hwnd && IsWindow(restore_hwnd)) {
        as_window_activate(restore_hwnd);
    }

    return 0;
}

BOOL as_panel_launchpad_selftest(HINSTANCE instance, UINT dpi, BOOL dark)
{
    (void)dark;
    AsRenderStats before = as_render_get_stats();
    as_pinyin_init_default();

    LpState *st = (LpState *)calloc(1, sizeof(LpState));
    if (!st) return FALSE;

    st->instance = instance;
    as_config_init_defaults(&st->cfg);
    st->dpi = dpi ? dpi : USER_DEFAULT_SCREEN_DPI;
    st->monitor_rc = (RECT){ 0, 0, as_dpi_scale(1440, st->dpi), as_dpi_scale(900, st->dpi) };
    st->hovered_slot = -1;
    st->selected_grid_idx = -1;
    st->ctx_app_index = -1;
    st->caret_visible = TRUE;
    st->selftest_mode = TRUE;
    InitializeCriticalSection(&st->icon_cs);

    g_lp = st;
    BOOL ok = lp_create_window(st, instance);
    if (ok) {
        /* Verify floating panel is strictly smaller than full monitor so desktop remains exposed for drag-and-drop */
        if (st->win_w >= (st->monitor_rc.right - st->monitor_rc.left) ||
            st->win_h >= (st->monitor_rc.bottom - st->monitor_rc.top)) {
            ok = FALSE;
        }

        const int synth_n = 20; /* spans 2 pages on 5x3 floating grid */
        AsLaunchpadItem *items = (AsLaunchpadItem *)calloc((size_t)synth_n, sizeof(AsLaunchpadItem));
        if (!items) {
            ok = FALSE;
        } else {
            for (int i = 0; i < synth_n; i++) {
                if (i == 17) {
                    lstrcpynW(items[i].name, L"\x8BB0\x4E8B\x672C", ARRAYSIZE(items[i].name)); /* 记事本 */
                } else {
                    swprintf(items[i].name, ARRAYSIZE(items[i].name), L"User App %02d", i + 1);
                }
                swprintf(items[i].target, ARRAYSIZE(items[i].target), L"C:\\Apps\\app_%02d.exe", i + 1);
                lstrcpynW(items[i].icon_source, items[i].target, ARRAYSIZE(items[i].icon_source));
            }
            lp_install_items(st, items, synth_n);
            lp_rebuild_visible_tiles(st);
            if (st->win) as_window_commit(st->win);

            if (st->page_count < 2) ok = FALSE;
            if (ok) {
                lp_go_to_page(st, 1);
                if (st->page != 1) ok = FALSE;
                lp_go_to_page(st, 0);
                if (st->page != 0) ok = FALSE;
            }

            if (ok && as_pinyin_is_loaded()) {
                lp_search_insert(st, L"jsb", 3);
                if (st->search_count < 1 || st->search_results[0].app_index != 17 ||
                    st->search_results[0].match.highlight_start != 0 ||
                    st->search_results[0].match.highlight_length != 3) {
                    ok = FALSE;
                }
                lp_search_clear(st);
            }

            if (ok) {
                lp_move_item(st, 0, 1);
                if (wcscmp(st->items[1].name, L"User App 01") != 0) ok = FALSE;
                lp_remove_item_at(st, 0);
                if (st->app_count != synth_n - 1) ok = FALSE;
            }
        }
    }

    lp_stop_workers_and_cleanup(st);
    free(st);
    g_lp = NULL;
    as_pinyin_shutdown();

    AsRenderStats after = as_render_get_stats();
    return ok && after.live_windows == before.live_windows &&
           after.live_visuals == before.live_visuals &&
           after.live_bitmaps == before.live_bitmaps;
}
