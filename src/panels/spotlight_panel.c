#include "spotlight_panel.h"
#include "notes_panel.h"
#include "../apps/app_catalog.h"
#include "../apps/dock_actions.h"
#include "../apps/icon_cache.h"
#include "../core/config.h"
#include "../core/log.h"
#include "../core/paths.h"
#include "../render/anim.h"
#include "../render/render.h"
#include "../render/tsf_input.h"
#include "../search/calculator.h"
#include "../search/file_index.h"
#include "../search/pinyin.h"
#include "../search/spotlight_search.h"
#include "../status/menu_status.h"
#include <imm.h>
#include <objbase.h>
#include <shellapi.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#ifndef WS_EX_NOREDIRECTIONBITMAP
#define WS_EX_NOREDIRECTIONBITMAP 0x00200000L
#endif

enum {
    k_sp_max_results = 10,
    k_sp_max_headers = 5,
    k_sp_icon_queue_cap = 64,
    k_sp_max_notes = 5,

    k_sp_timer_caret = 1,
    k_sp_timer_debounce = 2,

    WM_SP_APPS_READY  = WM_APP + 70,
    WM_SP_FILES_READY = WM_APP + 71,
    WM_SP_ICON_READY  = WM_APP + 72,
    WM_SP_NOTES_READY = WM_APP + 73,

    SP_HIT_NONE = 0,
    SP_HIT_SEARCH = 1,
    SP_HIT_ROW_BASE = 100
};

typedef struct {
    int query_gen;
    int row_index;
    wchar_t source[AS_PATH_CAP];
} SpIconJob;

typedef struct {
    int query_gen;
    int row_index;
    AsBitmap *bmp;
} SpIconResult;

typedef struct {
    AsAppEntry *entries;
    int count;
} SpAppsMsg;

/* Notes may refer to an external file. Keep its I/O off the UI thread, including on close. */
typedef struct {
    SRWLOCK lock;
    HANDLE wake;
    HWND recipient;
    LONG refs;
    UINT query_gen, result_gen;
    wchar_t query[256];
    AsNoteSearchHit hits[k_sp_max_notes];
    int count;
} SpNotesWorker;

typedef enum {
    SP_EXEC_NONE = 0,
    SP_EXEC_COPY_TEXT = 1,
    SP_EXEC_LAUNCH_APP = 2,
    SP_EXEC_COMMAND = 3,
    SP_EXEC_OPEN_FILE = 4,
    SP_EXEC_REVEAL_FILE = 5
} SpExecKind;

typedef struct {
    SpExecKind kind;
    wchar_t text[AS_PATH_CAP];
    wchar_t args[256];
    wchar_t working_dir[AS_PATH_CAP];
    wchar_t app_id[AS_PATH_CAP + 8];
    AsSpotlightCommandId cmd_id;
} SpPendingExec;

typedef struct {
    HINSTANCE instance;
    HWND hwnd;
    HWND prev_foreground;
    AsWindow *win;
    AsTsfInput *tsf;
    UINT dpi;
    BOOL dark;
    BOOL selftest_mode;
    BOOL dirty_commit;

    AsConfig cfg;
    RECT monitor_rc;
    int win_x;
    int win_y;
    int win_w;
    int win_h;

    /* Search box state */
    wchar_t query[128];
    wchar_t ime_comp[128];
    int sel_start;
    int sel_end;
    int comp_start;
    int comp_end;
    BOOL caret_visible;
    BOOL clear_hovered;
    BOOL query_pending;
    int caret_x_in_search;
    RECT search_rc;
    RECT clear_rc;

    /* Data sources */
    AsAppEntry *apps;
    AsPinyinKey *app_keys;
    int app_count;
    AsFileIndex files;
    BOOL files_loaded;
    SpNotesWorker *notes_worker;
    UINT notes_query_gen;

    /* Results */
    AsSpotlightResult results[k_sp_max_results];
    AsBitmap *row_icons[k_sp_max_results];
    int result_count;
    int selected_row;
    int query_gen;
    BOOL mouse_tracked;

    /* Entrance animation */
    BOOL anim_active;
    double anim_start_sec;
    double anim_duration_sec;

    /* Close & deferred action */
    BOOL ever_activated;
    ULONGLONG shown_tick;
    BOOL closing;
    BOOL close_restore_focus;
    SpPendingExec pending_exec;

    /* Retained visuals */
    AsVisual *v_bg;
    AsVisual *v_search;
    AsVisual *v_divider;
    AsVisual *v_headers[k_sp_max_headers];
    AsVisual *v_rows[k_sp_max_results];
    AsVisual *v_footer;
    RECT row_rects[k_sp_max_results];

    /* Background icon STA worker */
    CRITICAL_SECTION icon_cs;
    HANDLE icon_wake_event;
    HANDLE icon_thread;
    volatile LONG icon_stop;
    SpIconJob icon_queue[k_sp_icon_queue_cap];
    int icon_q_head;
    int icon_q_tail;
    int icon_q_count;
} SpState;

static SpState *g_sp = NULL;

static int sp_px(const SpState *st, int logical)
{
    return as_dpi_scale(logical, st->dpi);
}

static void sp_update_search_visual(SpState *st);
static void sp_run_query_now(SpState *st);
static void sp_close_now(SpState *st, BOOL restore_focus);
static void sp_execute_row(SpState *st, int index, BOOL reveal_in_explorer);

static void sp_notes_release(SpNotesWorker *worker)
{
    if (InterlockedDecrement(&worker->refs) == 0) {
        CloseHandle(worker->wake);
        free(worker);
    }
}

static DWORD WINAPI sp_notes_worker_proc(LPVOID param)
{
    SpNotesWorker *worker = param;
    while (WaitForSingleObject(worker->wake, INFINITE) == WAIT_OBJECT_0) {
        wchar_t query[256];
        AcquireSRWLockShared(&worker->lock);
        BOOL running = worker->recipient != NULL;
        UINT generation = worker->query_gen;
        wcscpy(query, worker->query);
        ReleaseSRWLockShared(&worker->lock);
        if (!running) break;
        if (!query[0]) continue;

        AsNoteSearchHit hits[k_sp_max_notes];
        int count = as_notes_search_disk(NULL, query, hits, ARRAYSIZE(hits));
        AcquireSRWLockExclusive(&worker->lock);
        if (worker->recipient && generation == worker->query_gen && count > 0) {
            worker->count = count;
            worker->result_gen = generation;
            memcpy(worker->hits, hits, (size_t)count * sizeof(*hits));
            PostMessageW(worker->recipient, WM_SP_NOTES_READY, generation, 0);
        }
        ReleaseSRWLockExclusive(&worker->lock);
    }
    sp_notes_release(worker);
    return 0;
}

static void sp_queue_notes(SpState *st, const wchar_t *query)
{
    UINT generation = ++st->notes_query_gen;
    SpNotesWorker *worker = st->notes_worker;
    if (!worker && query[0] && st->hwnd && !st->selftest_mode) {
        worker = calloc(1, sizeof(*worker));
        if (!worker) return;
        InitializeSRWLock(&worker->lock);
        worker->wake = CreateEventW(NULL, FALSE, FALSE, NULL);
        if (!worker->wake) { free(worker); return; }
        worker->refs = 2;
        worker->recipient = st->hwnd;
        HANDLE thread = CreateThread(NULL, 0, sp_notes_worker_proc, worker, 0, NULL);
        if (!thread) { CloseHandle(worker->wake); free(worker); return; }
        CloseHandle(thread);
        st->notes_worker = worker;
    }
    if (!worker) return;
    AcquireSRWLockExclusive(&worker->lock);
    worker->query_gen = generation;
    lstrcpynW(worker->query, query, ARRAYSIZE(worker->query));
    ReleaseSRWLockExclusive(&worker->lock);
    SetEvent(worker->wake);
}

/* --- Clipboard Helper --- */

static BOOL sp_copy_text_to_clipboard(const wchar_t *text)
{
    if (!text || !text[0]) return FALSE;
    size_t chars = wcslen(text) + 1;
    HGLOBAL hmem = GlobalAlloc(GMEM_MOVEABLE, chars * sizeof(wchar_t));
    if (!hmem) return FALSE;
    wchar_t *dst = (wchar_t *)GlobalLock(hmem);
    if (!dst) {
        GlobalFree(hmem);
        return FALSE;
    }
    memcpy(dst, text, chars * sizeof(wchar_t));
    GlobalUnlock(hmem);

    if (!OpenClipboard(NULL)) {
        GlobalFree(hmem);
        return FALSE;
    }
    EmptyClipboard();
    if (!SetClipboardData(CF_UNICODETEXT, hmem)) {
        CloseClipboard();
        GlobalFree(hmem);
        return FALSE;
    }
    CloseClipboard();
    return TRUE;
}

/* --- Background Workers (File Index, App Fallback, Icon STA) --- */

static DWORD WINAPI sp_file_loader_proc(LPVOID param)
{
    HWND hwnd = (HWND)param;
    HRESULT hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);

    AsConfig *cfg = (AsConfig *)calloc(1, sizeof(AsConfig));
    AsFileIndex *idx = (AsFileIndex *)calloc(1, sizeof(AsFileIndex));
    if (cfg && idx) {
        as_config_load(NULL, cfg);
        as_file_index_init(idx);
        if (cfg->spotlight.search_files) {
            wchar_t cache_path[AS_PATH_CAP];
            BOOL loaded = FALSE;
            if (as_paths_file_index_cache(cache_path, ARRAYSIZE(cache_path), TRUE)) {
                loaded = as_file_index_load_cache(idx, cache_path);
            }
            if (!loaded) {
                as_file_index_build(idx, &cfg->spotlight);
                if (cache_path[0]) as_file_index_save_cache(idx, cache_path);
            }
        }
        if (hwnd && IsWindow(hwnd)) {
            if (!PostMessageW(hwnd, WM_SP_FILES_READY, 0, (LPARAM)idx)) {
                as_file_index_free(idx);
                free(idx);
            }
        } else {
            as_file_index_free(idx);
            free(idx);
        }
    } else {
        if (idx) { as_file_index_free(idx); free(idx); }
    }
    free(cfg);
    if (SUCCEEDED(hr)) CoUninitialize();
    return 0;
}

typedef struct {
    HWND hwnd;
    BOOL show_all;
} SpAppsJob;

static DWORD WINAPI sp_apps_loader_proc(LPVOID param)
{
    SpAppsJob *job = (SpAppsJob *)param;
    HRESULT hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);

    AsAppEntry *entries = NULL;
    int count = 0;
    as_catalog_scan_snapshot(job->show_all, &entries, &count);

    wchar_t cache_path[AS_PATH_CAP];
    if (entries && count > 0 && as_paths_app_catalog_cache(cache_path, ARRAYSIZE(cache_path), TRUE)) {
        as_catalog_save_cache(cache_path, entries, count, job->show_all);
    }

    if (job->hwnd && IsWindow(job->hwnd)) {
        SpAppsMsg *msg = (SpAppsMsg *)calloc(1, sizeof(SpAppsMsg));
        if (msg) {
            msg->entries = entries;
            msg->count = count;
            if (!PostMessageW(job->hwnd, WM_SP_APPS_READY, 0, (LPARAM)msg)) {
                free(entries);
                free(msg);
            }
        } else {
            free(entries);
        }
    } else {
        free(entries);
    }

    free(job);
    if (SUCCEEDED(hr)) CoUninitialize();
    return 0;
}

static DWORD WINAPI sp_icon_worker_proc(LPVOID param)
{
    SpState *st = (SpState *)param;
    HRESULT hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);

    for (;;) {
        if (InterlockedCompareExchange(&st->icon_stop, 0, 0) != 0) break;

        SpIconJob job;
        BOOL has_job = FALSE;
        EnterCriticalSection(&st->icon_cs);
        if (st->icon_q_count > 0) {
            job = st->icon_queue[st->icon_q_head];
            st->icon_q_head = (st->icon_q_head + 1) % k_sp_icon_queue_cap;
            st->icon_q_count--;
            has_job = TRUE;
        }
        LeaveCriticalSection(&st->icon_cs);

        if (!has_job) {
            WaitForSingleObject(st->icon_wake_event, 200);
            continue;
        }
        if (InterlockedCompareExchange(&st->icon_stop, 0, 0) != 0) break;

        AsBitmap *bmp = as_icon_cache_load_sta(job.source, NULL, 0, 64);
        if (bmp) {
            SpIconResult *res = (SpIconResult *)calloc(1, sizeof(SpIconResult));
            if (res && st->hwnd && IsWindow(st->hwnd)) {
                res->query_gen = job.query_gen;
                res->row_index = job.row_index;
                res->bmp = bmp;
                if (!PostMessageW(st->hwnd, WM_SP_ICON_READY, 0, (LPARAM)res)) {
                    as_bitmap_destroy(bmp);
                    free(res);
                }
            } else {
                as_bitmap_destroy(bmp);
                free(res);
            }
        }
    }

    if (SUCCEEDED(hr)) CoUninitialize();
    return 0;
}

static void sp_queue_icon(SpState *st, int row_index, const wchar_t *source)
{
    if (!st || !source || !source[0] || st->selftest_mode) return;
    EnterCriticalSection(&st->icon_cs);
    if (st->icon_q_count < k_sp_icon_queue_cap) {
        SpIconJob *j = &st->icon_queue[st->icon_q_tail];
        j->query_gen = st->query_gen;
        j->row_index = row_index;
        lstrcpynW(j->source, source, ARRAYSIZE(j->source));
        st->icon_q_tail = (st->icon_q_tail + 1) % k_sp_icon_queue_cap;
        st->icon_q_count++;
    }
    LeaveCriticalSection(&st->icon_cs);
    if (st->icon_wake_event) SetEvent(st->icon_wake_event);
}

static void sp_clear_icon_queue(SpState *st)
{
    if (!st || st->selftest_mode) return;
    EnterCriticalSection(&st->icon_cs);
    st->icon_q_head = 0;
    st->icon_q_tail = 0;
    st->icon_q_count = 0;
    LeaveCriticalSection(&st->icon_cs);
}

static void sp_install_apps(SpState *st, AsAppEntry *entries, int count)
{
    free(st->apps);
    free(st->app_keys);
    st->apps = entries;
    st->app_count = count;
    st->app_keys = NULL;

    if (entries && count > 0) {
        st->app_keys = (AsPinyinKey *)calloc((size_t)count, sizeof(AsPinyinKey));
        if (st->app_keys) {
            for (int i = 0; i < count; i++) {
                as_pinyin_build_key(entries[i].name, &st->app_keys[i]);
            }
        }
    }
}

/* --- IME / TSF Caret & Rect Sync --- */

static void sp_get_tsf_rects(void *ctx, RECT *out_caret_screen, RECT *out_box_screen)
{
    SpState *st = (SpState *)ctx;
    if (!st || !st->hwnd) return;

    RECT box = st->search_rc;
    POINT tl = { box.left, box.top };
    POINT br = { box.right, box.bottom };
    ClientToScreen(st->hwnd, &tl);
    ClientToScreen(st->hwnd, &br);

    if (out_box_screen) {
        *out_box_screen = (RECT){ tl.x, tl.y, br.x, br.y };
    }
    if (out_caret_screen) {
        int cx = st->search_rc.left + st->caret_x_in_search;
        POINT c_tl = { cx, st->search_rc.top + sp_px(st, 10) };
        POINT c_br = { cx + sp_px(st, 2), st->search_rc.bottom - sp_px(st, 6) };
        ClientToScreen(st->hwnd, &c_tl);
        ClientToScreen(st->hwnd, &c_br);
        *out_caret_screen = (RECT){ c_tl.x, c_tl.y, c_br.x, c_br.y };
    }
}

static void sp_sync_imm_position(SpState *st)
{
    if (!st || !st->hwnd) return;
    HIMC himc = ImmGetContext(st->hwnd);
    if (!himc) return;

    int cx = st->search_rc.left + st->caret_x_in_search;
    int cy = st->search_rc.bottom - sp_px(st, 4);

    COMPOSITIONFORM cf = {0};
    cf.dwStyle = CFS_POINT;
    cf.ptCurrentPos.x = cx;
    cf.ptCurrentPos.y = st->search_rc.top + sp_px(st, 14);
    ImmSetCompositionWindow(himc, &cf);

    CANDIDATEFORM cand = {0};
    cand.dwIndex = 0;
    cand.dwStyle = CFS_EXCLUDE;
    cand.ptCurrentPos.x = cx;
    cand.ptCurrentPos.y = cy;
    cand.rcArea = st->search_rc;
    ImmSetCandidateWindow(himc, &cand);

    ImmReleaseContext(st->hwnd, himc);
}

static void sp_schedule_query(SpState *st)
{
    if (!st) return;
    st->query_pending = TRUE;
    if (st->hwnd && !st->selftest_mode) {
        SetTimer(st->hwnd, k_sp_timer_debounce, 50, NULL);
    } else {
        sp_run_query_now(st);
    }
}

static void sp_on_tsf_changed(void *ctx)
{
    SpState *st = (SpState *)ctx;
    if (!st) return;
    as_tsf_get_selection(st->tsf, &st->sel_start, &st->sel_end);
    as_tsf_get_composition(st->tsf, &st->comp_start, &st->comp_end);
    st->ime_comp[0] = 0;
    st->caret_visible = TRUE;
    sp_update_search_visual(st);
    sp_schedule_query(st);
}

/* --- Visual Rendering & Dynamic Layout --- */

static void sp_render_backdrop(SpState *st)
{
    if (!st || !st->v_bg || st->win_w <= 0 || st->win_h <= 0) return;

    AsColor bg_fill = as_window_has_acrylic(st->win)
        ? as_rgba(0, 0, 0, 0)
        : (st->dark ? as_rgba(30, 30, 34, 246) : as_rgba(246, 246, 249, 248));
    AsColor border = st->dark ? as_rgba(255, 255, 255, 42) : as_rgba(0, 0, 0, 28);

    as_visual_render_round_rect_in_canvas(
        st->v_bg, st->win_w, st->win_h,
        0.0f, 0.0f, (float)st->win_w, (float)st->win_h,
        (float)sp_px(st, 14), bg_fill, border, 1.0f);
    as_visual_set_transform(st->v_bg, 0.0f, 0.0f, 1.0f, 1.0f);
    st->dirty_commit = TRUE;
}

static void sp_update_search_visual(SpState *st)
{
    if (!st || !st->v_search) return;
    int sw = st->search_rc.right - st->search_rc.left;
    int sh = st->search_rc.bottom - st->search_rc.top;
    if (sw <= 0 || sh <= 0) return;

    int caret_x = 0;
    as_visual_render_spotlight_search(
        st->v_search, sw, sh,
        st->query, st->ime_comp,
        st->sel_start, st->sel_end,
        st->comp_start, st->comp_end,
        L"Spotlight \x641C\x7D22",
        st->caret_visible, st->clear_hovered,
        st->dark, st->dpi, &caret_x);
    st->caret_x_in_search = caret_x;
    as_visual_set_transform(st->v_search, (float)st->search_rc.left, (float)st->search_rc.top, 1.0f, 1.0f);
    as_visual_set_hit_box(st->v_search, SP_HIT_SEARCH, st->search_rc);

    sp_sync_imm_position(st);
    if (st->tsf) as_tsf_notify_layout_changed(st->tsf);
    st->dirty_commit = TRUE;
}

static void sp_render_row_visual(SpState *st, int index)
{
    if (!st || index < 0 || index >= st->result_count || !st->v_rows[index]) return;
    const AsSpotlightResult *r = &st->results[index];
    RECT rc = st->row_rects[index];
    int rw = rc.right - rc.left;
    int rh = rc.bottom - rc.top;
    if (rw <= 0 || rh <= 0) return;

    as_visual_render_spotlight_row(
        st->v_rows[index], rw, rh,
        st->row_icons[index], r->glyph,
        r->title, r->subtitle,
        r->highlight_start, r->highlight_length,
        r->kind == AS_SR_CALCULATOR,
        index == st->selected_row,
        st->dark, st->dpi);
    as_visual_set_transform(st->v_rows[index], (float)rc.left, (float)rc.top, 1.0f, 1.0f);
    as_visual_set_visible(st->v_rows[index], TRUE);
    as_visual_set_hit_box(st->v_rows[index], SP_HIT_ROW_BASE + index, rc);
    st->dirty_commit = TRUE;
}

static void sp_render_footer(SpState *st, int footer_y, int pad_x)
{
    if (!st || !st->v_footer) return;
    if (st->result_count <= 0) {
        as_visual_set_visible(st->v_footer, FALSE);
        return;
    }

    const wchar_t *hint = L"\x21B5 \x6253\x5F00  \x00B7  Esc \x5173\x95ED"; /* ↵ 打开 · Esc 关闭 */
    if (st->selected_row >= 0 && st->selected_row < st->result_count) {
        AsSearchResultKind k = st->results[st->selected_row].kind;
        if (k == AS_SR_CALCULATOR) {
            hint = L"\x21B5 \x590D\x5236\x8BA1\x7B97\x7ED3\x679C  \x00B7  Esc \x5173\x95ED";
        } else if (k == AS_SR_FILE) {
            hint = L"\x21B5 \x6253\x5F00  \x00B7  Ctrl+\x21B5 \x5728\x8D44\x6E90\x7BA1\x7406\x5668\x4E2D\x663E\x793A  \x00B7  Esc \x5173\x95ED";
        }
    }

    int fw = st->win_w - 2 * pad_x;
    int fh = sp_px(st, 22);
    AsTextStyle fs = {
        L"Microsoft YaHei UI", (float)sp_px(st, 11), 400,
        st->dark ? as_rgba(195, 195, 206, 140) : as_rgba(78, 78, 88, 150),
        AS_TEXT_ALIGN_RIGHT, TRUE
    };
    as_visual_render_text(st->v_footer, fw, fh, hint, fs);
    as_visual_set_transform(st->v_footer, (float)pad_x, (float)footer_y, 1.0f, 1.0f);
    as_visual_set_visible(st->v_footer, TRUE);
    st->dirty_commit = TRUE;
}

static void sp_layout_and_render_results(SpState *st)
{
    if (!st || !st->win) return;

    int pad_x = sp_px(st, 8);
    int search_h = sp_px(st, 56);
    int top_pad = sp_px(st, 4);
    st->search_rc = (RECT){ 0, top_pad, st->win_w, top_pad + search_h };
    int clear_w = sp_px(st, 40);
    st->clear_rc = (RECT){ st->win_w - clear_w - sp_px(st, 6), st->search_rc.top, st->win_w - sp_px(st, 4), st->search_rc.bottom };

    int y = top_pad + search_h + sp_px(st, 4);
    int header_used = 0;

    if (st->result_count > 0) {
        /* 1 px hairline divider */
        AsColor div_col = st->dark ? as_rgba(255, 255, 255, 28) : as_rgba(0, 0, 0, 20);
        as_visual_render_solid_bar(st->v_divider, st->win_w - 2 * pad_x, 1, div_col, as_rgba(0, 0, 0, 0));
        as_visual_set_transform(st->v_divider, (float)pad_x, (float)y, 1.0f, 1.0f);
        as_visual_set_visible(st->v_divider, TRUE);
        y += sp_px(st, 6);

        int hdr_h = sp_px(st, 22);
        int row_h = sp_px(st, 42);
        int row_gap = sp_px(st, 2);
        int row_w = st->win_w - 2 * pad_x;
        int last_kind = -1;

        AsTextStyle hstyle = {
            L"Microsoft YaHei UI", (float)sp_px(st, 11), 600,
            st->dark ? as_rgba(195, 195, 206, 175) : as_rgba(86, 86, 96, 185),
            AS_TEXT_ALIGN_LEFT, TRUE
        };

        for (int i = 0; i < st->result_count; i++) {
            int k = (int)st->results[i].kind;
            if (k != last_kind && header_used < k_sp_max_headers) {
                if (last_kind != -1) y += sp_px(st, 4);
                last_kind = k;
                AsVisual *hv = st->v_headers[header_used++];
                const wchar_t *label = as_spotlight_kind_label(st->results[i].kind);
                as_visual_render_text(hv, row_w - sp_px(st, 12), hdr_h, label, hstyle);
                as_visual_set_transform(hv, (float)(pad_x + sp_px(st, 10)), (float)y, 1.0f, 1.0f);
                as_visual_set_visible(hv, TRUE);
                y += hdr_h;
            }

            st->row_rects[i] = (RECT){ pad_x, y, pad_x + row_w, y + row_h };
            sp_render_row_visual(st, i);
            y += row_h + row_gap;
        }

        y += sp_px(st, 2);
        sp_render_footer(st, y, pad_x + sp_px(st, 4));
        y += sp_px(st, 26);
    } else {
        as_visual_set_visible(st->v_divider, FALSE);
        as_visual_set_visible(st->v_footer, FALSE);
    }

    for (int i = header_used; i < k_sp_max_headers; i++) {
        if (st->v_headers[i]) as_visual_set_visible(st->v_headers[i], FALSE);
    }
    for (int i = st->result_count; i < k_sp_max_results; i++) {
        if (st->v_rows[i]) {
            as_visual_set_visible(st->v_rows[i], FALSE);
            as_visual_set_hit_box(st->v_rows[i], 0, (RECT){0, 0, 0, 0});
        }
    }

    int max_h = (st->monitor_rc.bottom - st->win_y) - sp_px(st, 24);
    if (max_h < sp_px(st, 64)) max_h = sp_px(st, 64);
    int new_h = y;
    if (new_h > max_h) new_h = max_h;

    if (new_h != st->win_h) {
        st->win_h = new_h;
        if (st->hwnd && !st->anim_active) {
            SetWindowPos(st->hwnd, HWND_TOPMOST, st->win_x, st->win_y, st->win_w, st->win_h,
                SWP_NOACTIVATE | SWP_NOZORDER);
        }
        sp_render_backdrop(st);
    }
    st->dirty_commit = TRUE;
}

static void sp_select_row(SpState *st, int next)
{
    if (!st || st->result_count <= 0) return;
    if (next < 0) next = 0;
    if (next >= st->result_count) next = st->result_count - 1;
    if (next == st->selected_row) return;

    int prev = st->selected_row;
    st->selected_row = next;
    if (prev >= 0 && prev < st->result_count) sp_render_row_visual(st, prev);
    sp_render_row_visual(st, next);

    /* Update footer hint (e.g. show Ctrl+Enter when switching to a File row) */
    int footer_y = st->row_rects[st->result_count - 1].bottom + sp_px(st, 4);
    sp_render_footer(st, footer_y, sp_px(st, 12));
}

static void sp_build_effective_query(const SpState *st, wchar_t *out, size_t cap)
{
    if (!out || cap == 0) return;
    out[0] = 0;
    if (!st) return;

    if (st->ime_comp[0]) {
        size_t tlen = wcslen(st->query);
        int pos = st->sel_end;
        if (pos < 0) pos = 0;
        if ((size_t)pos > tlen) pos = (int)tlen;
        size_t w = 0;
        for (int i = 0; i < pos && w + 1 < cap; i++) out[w++] = st->query[i];
        for (size_t i = 0; st->ime_comp[i] && w + 1 < cap; i++) out[w++] = st->ime_comp[i];
        for (size_t i = (size_t)pos; i < tlen && w + 1 < cap; i++) out[w++] = st->query[i];
        out[w] = 0;
    } else {
        lstrcpynW(out, st->query, (int)cap);
    }
}

static void sp_render_query(SpState *st, const wchar_t *eff, const AsNoteSearchHit *notes, int note_count,
    const AsSpotlightResult *previous)
{
    st->query_gen++;
    sp_clear_icon_queue(st);
    for (int i = 0; i < k_sp_max_results; i++) {
        if (st->row_icons[i]) {
            as_bitmap_destroy(st->row_icons[i]);
            st->row_icons[i] = NULL;
        }
    }

    st->result_count = as_spotlight_search_with_notes(
        eff,
        st->cfg.spotlight.enable_calculator,
        st->apps, st->app_keys, st->app_count,
        &st->cfg.recent,
        st->files_loaded ? &st->files : NULL,
        notes, note_count,
        st->results,
        k_sp_max_results);

    st->selected_row = (st->result_count > 0) ? 0 : -1;
    for (int i = 0; previous && i < st->result_count; i++) {
        const AsSpotlightResult *result = &st->results[i];
        if (result->kind == previous->kind && result->app_index == previous->app_index &&
            result->command_id == previous->command_id && wcscmp(result->title, previous->title) == 0 &&
            wcscmp(result->file_path, previous->file_path) == 0 && strcmp(result->note_id, previous->note_id) == 0) {
            st->selected_row = i;
            break;
        }
    }
    sp_layout_and_render_results(st);

    /* Request async icons for App & File rows */
    for (int i = 0; i < st->result_count; i++) {
        if ((st->results[i].kind == AS_SR_APP || st->results[i].kind == AS_SR_FILE) &&
            st->results[i].icon_source[0]) {
            sp_queue_icon(st, i, st->results[i].icon_source);
        }
    }
}

static void sp_run_query_now(SpState *st)
{
    if (!st) return;
    st->query_pending = FALSE;
    if (st->hwnd) KillTimer(st->hwnd, k_sp_timer_debounce);
    wchar_t query[256];
    sp_build_effective_query(st, query, ARRAYSIZE(query));
    sp_render_query(st, query, NULL, 0, NULL);
    sp_queue_notes(st, query);
}

/* --- Direct Text Editing (keeps TSF in sync) --- */

static void sp_replace_range(SpState *st, int start, int end, const wchar_t *ins, size_t ins_len)
{
    if (!st) return;
    int len = (int)wcslen(st->query);
    if (start < 0) start = 0;
    if (end < 0) end = 0;
    if (start > len) start = len;
    if (end > len) end = len;
    if (start > end) { int t = start; start = end; end = t; }

    int tail = len - end;
    int max_ins = (int)(ARRAYSIZE(st->query) - 1) - start - tail;
    if (max_ins < 0) max_ins = 0;
    if ((int)ins_len > max_ins) ins_len = (size_t)max_ins;

    memmove(st->query + start + ins_len, st->query + end, (size_t)(tail + 1) * sizeof(wchar_t));
    if (ins_len > 0 && ins) {
        memcpy(st->query + start, ins, ins_len * sizeof(wchar_t));
    }
    st->query[ARRAYSIZE(st->query) - 1] = 0;

    int new_end = start + (int)ins_len;
    st->sel_start = new_end;
    st->sel_end = new_end;
    st->comp_start = 0;
    st->comp_end = 0;
    st->ime_comp[0] = 0;
    st->caret_visible = TRUE;

    if (st->tsf) as_tsf_notify_app_edit(st->tsf, start, end, new_end, new_end, new_end);
    sp_update_search_visual(st);
    sp_schedule_query(st);
}

static void sp_clear_query(SpState *st)
{
    if (!st) return;
    int old_len = (int)wcslen(st->query);
    st->query[0] = 0;
    st->ime_comp[0] = 0;
    st->sel_start = 0;
    st->sel_end = 0;
    st->comp_start = 0;
    st->comp_end = 0;
    st->caret_visible = TRUE;
    if (st->tsf) as_tsf_notify_app_edit(st->tsf, 0, old_len, 0, 0, 0);
    sp_update_search_visual(st);
    sp_run_query_now(st);
}

static void sp_paste_clipboard(SpState *st)
{
    if (!st || !OpenClipboard(st->hwnd)) return;
    HANDLE h = GetClipboardData(CF_UNICODETEXT);
    if (h) {
        const wchar_t *src = (const wchar_t *)GlobalLock(h);
        if (src) {
            wchar_t clean[128];
            size_t w = 0;
            for (size_t i = 0; src[i] && w + 1 < ARRAYSIZE(clean); i++) {
                if (src[i] == L'\r' || src[i] == L'\n') break;
                if (src[i] >= 0x20) clean[w++] = src[i];
            }
            clean[w] = 0;
            GlobalUnlock(h);
            CloseClipboard();
            if (w > 0) sp_replace_range(st, st->sel_start, st->sel_end, clean, w);
            return;
        }
    }
    CloseClipboard();
}

static void sp_copy_selection(SpState *st)
{
    if (!st || !st->query[0]) return;
    int s = st->sel_start, e = st->sel_end;
    if (s == e) { s = 0; e = (int)wcslen(st->query); }
    if (e <= s) return;
    wchar_t sub[128];
    int n = e - s;
    if (n >= (int)ARRAYSIZE(sub)) n = (int)ARRAYSIZE(sub) - 1;
    memcpy(sub, st->query + s, (size_t)n * sizeof(wchar_t));
    sub[n] = 0;
    sp_copy_text_to_clipboard(sub);
}

/* --- Execution & Closing --- */

static void sp_close_now(SpState *st, BOOL restore_focus)
{
    if (!st || st->closing) return;
    st->closing = TRUE;
    st->close_restore_focus = restore_focus;
    if (st->hwnd) {
        ShowWindow(st->hwnd, SW_HIDE);
        PostQuitMessage(0);
    }
}

static void sp_record_recent_app(const wchar_t *app_id)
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

static HWND sp_allow_notes_host(void)
{
    HWND core = FindWindowW(L"AquaShell.MenuBar", NULL);
    DWORD pid = 0;
    if (core) GetWindowThreadProcessId(core, &pid);
    if (pid) AllowSetForegroundWindow(pid);
    return core;
}

static void sp_execute_row(SpState *st, int index, BOOL reveal_in_explorer)
{
    if (!st || index < 0 || index >= st->result_count) return;
    const AsSpotlightResult *r = &st->results[index];
    memset(&st->pending_exec, 0, sizeof(st->pending_exec));

    switch (r->kind) {
    case AS_SR_CALCULATOR:
        st->pending_exec.kind = SP_EXEC_COPY_TEXT;
        lstrcpynW(st->pending_exec.text, r->calc_value, ARRAYSIZE(st->pending_exec.text));
        sp_close_now(st, TRUE);
        break;
    case AS_SR_APP:
        if (r->app_index >= 0 && r->app_index < st->app_count) {
            const AsAppEntry *a = &st->apps[r->app_index];
            st->pending_exec.kind = SP_EXEC_LAUNCH_APP;
            lstrcpynW(st->pending_exec.text, a->launch_target, ARRAYSIZE(st->pending_exec.text));
            lstrcpynW(st->pending_exec.args, a->args, ARRAYSIZE(st->pending_exec.args));
            lstrcpynW(st->pending_exec.working_dir, a->working_dir, ARRAYSIZE(st->pending_exec.working_dir));
            lstrcpynW(st->pending_exec.app_id, a->id, ARRAYSIZE(st->pending_exec.app_id));
        }
        sp_close_now(st, FALSE);
        break;
    case AS_SR_COMMAND:
        if (r->command_id == AS_SP_CMD_NOTES) sp_allow_notes_host();
        st->pending_exec.kind = SP_EXEC_COMMAND;
        st->pending_exec.cmd_id = r->command_id;
        sp_close_now(st, FALSE);
        break;
    case AS_SR_FILE:
        st->pending_exec.kind = reveal_in_explorer ? SP_EXEC_REVEAL_FILE : SP_EXEC_OPEN_FILE;
        lstrcpynW(st->pending_exec.text, r->file_path, ARRAYSIZE(st->pending_exec.text));
        sp_close_now(st, FALSE);
        break;
    case AS_SR_NOTE: {
        HWND core = sp_allow_notes_host();
        COPYDATASTRUCT data = { AS_NOTES_OPEN_COPYDATA, (DWORD)strlen(r->note_id) + 1, (void *)r->note_id };
        DWORD_PTR opened = 0;
        if (core && SendMessageTimeoutW(core, WM_COPYDATA, (WPARAM)st->hwnd,
                (LPARAM)&data, SMTO_ABORTIFHUNG | SMTO_BLOCK, 1000, &opened) && opened) {
            sp_close_now(st, FALSE);
        }
        break;
    }
    default:
        break;
    }
}

static void sp_run_pending_exec(const SpPendingExec *ex)
{
    if (!ex || ex->kind == SP_EXEC_NONE) return;

    switch (ex->kind) {
    case SP_EXEC_COPY_TEXT:
        sp_copy_text_to_clipboard(ex->text);
        break;
    case SP_EXEC_LAUNCH_APP: {
        if (ex->app_id[0]) sp_record_recent_app(ex->app_id);
        SHELLEXECUTEINFOW sei = {0};
        sei.cbSize = sizeof(sei);
        sei.fMask = SEE_MASK_NOASYNC;
        sei.lpVerb = L"open";
        sei.lpFile = ex->text;
        sei.lpParameters = ex->args[0] ? ex->args : NULL;
        sei.lpDirectory = ex->working_dir[0] ? ex->working_dir : NULL;
        sei.nShow = SW_SHOWNORMAL;
        ShellExecuteExW(&sei);
        break;
    }
    case SP_EXEC_COMMAND: {
        HWND core = FindWindowW(L"AquaShell.MenuBar", NULL);
        if (core) {
            PostMessageW(core, AS_MSG_SHELL_EXEC_CMD, (WPARAM)ex->cmd_id, 0);
        } else if (ex->cmd_id == AS_SP_CMD_LOCK) {
            as_power_lock();
        } else if (ex->cmd_id == AS_SP_CMD_SYS_SETTINGS) {
            ShellExecuteW(NULL, L"open", L"ms-settings:", NULL, NULL, SW_SHOWNORMAL);
        }
        break;
    }
    case SP_EXEC_OPEN_FILE: {
        SHELLEXECUTEINFOW sei = {0};
        sei.cbSize = sizeof(sei);
        sei.fMask = SEE_MASK_NOASYNC;
        sei.lpVerb = L"open";
        sei.lpFile = ex->text;
        sei.nShow = SW_SHOWNORMAL;
        ShellExecuteExW(&sei);
        break;
    }
    case SP_EXEC_REVEAL_FILE:
        as_launcher_reveal_in_explorer(ex->text);
        break;
    default:
        break;
    }
}

/* --- IMM32 Fallback Composition Handler --- */

static void sp_handle_imm_composition(SpState *st, LPARAM lparam)
{
    if (!st || as_tsf_is_composing(st->tsf)) return;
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
                sp_replace_range(st, st->sel_start, st->sel_end, buf, chars);
                free(buf);
            }
        } else {
            st->ime_comp[0] = 0;
            sp_update_search_visual(st);
            sp_schedule_query(st);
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
        sp_update_search_visual(st);
        sp_schedule_query(st);
    }

    ImmReleaseContext(st->hwnd, himc);
}

/* --- Window Procedure --- */

static LRESULT CALLBACK sp_wnd_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    SpState *st = g_sp;
    if (!st) return DefWindowProcW(hwnd, msg, wparam, lparam);

    switch (msg) {
    case AS_MSG_SP_CLOSE_RESTORE:
        sp_close_now(st, TRUE);
        return 0;

    case AS_MSG_SP_CLOSE_SILENT:
        sp_close_now(st, FALSE);
        return 0;

    case WM_SP_APPS_READY: {
        SpAppsMsg *m = (SpAppsMsg *)lparam;
        if (m) {
            sp_install_apps(st, m->entries, m->count);
            free(m);
            if (st->query[0] || st->ime_comp[0]) sp_run_query_now(st);
        }
        return 0;
    }

    case WM_SP_FILES_READY: {
        AsFileIndex *idx = (AsFileIndex *)lparam;
        if (idx) {
            as_file_index_free(&st->files);
            st->files = *idx;
            st->files_loaded = TRUE;
            free(idx);
            if (st->query[0] || st->ime_comp[0]) sp_run_query_now(st);
        }
        return 0;
    }

    case WM_SP_NOTES_READY: {
        SpNotesWorker *worker = st->notes_worker;
        if (!worker || st->closing || st->query_pending || (UINT)wparam != st->notes_query_gen) return 0;
        AsNoteSearchHit hits[k_sp_max_notes];
        wchar_t query[256];
        int count = 0;
        AcquireSRWLockShared(&worker->lock);
        if (worker->result_gen == st->notes_query_gen) {
            count = worker->count;
            memcpy(hits, worker->hits, (size_t)count * sizeof(*hits));
            wcscpy(query, worker->query);
        }
        ReleaseSRWLockShared(&worker->lock);
        if (count) {
            AsSpotlightResult previous;
            BOOL selected = st->selected_row > 0 && st->selected_row < st->result_count;
            if (selected) previous = st->results[st->selected_row];
            sp_render_query(st, query, hits, count, selected ? &previous : NULL);
        }
        return 0;
    }

    case WM_SP_ICON_READY: {
        SpIconResult *res = (SpIconResult *)lparam;
        if (res) {
            if (res->query_gen == st->query_gen &&
                res->row_index >= 0 && res->row_index < st->result_count) {
                if (st->row_icons[res->row_index]) as_bitmap_destroy(st->row_icons[res->row_index]);
                st->row_icons[res->row_index] = res->bmp;
                sp_render_row_visual(st, res->row_index);
            } else if (res->bmp) {
                as_bitmap_destroy(res->bmp);
            }
            free(res);
        }
        return 0;
    }

    case WM_SETFOCUS:
        if (st->tsf) as_tsf_on_focus(st->tsf, TRUE);
        st->caret_visible = TRUE;
        sp_update_search_visual(st);
        return 0;

    case WM_KILLFOCUS:
        if (st->tsf) as_tsf_on_focus(st->tsf, FALSE);
        return 0;

    case WM_ACTIVATE: {
        WORD state = LOWORD(wparam);
        if (state == WA_ACTIVE || state == WA_CLICKACTIVE) {
            st->ever_activated = TRUE;
        } else if (state == WA_INACTIVE && !st->selftest_mode && !st->closing) {
            ULONGLONG age = GetTickCount64() - st->shown_tick;
            if (st->ever_activated && age >= 180) {
                sp_close_now(st, FALSE);
            }
        }
        return 0;
    }

    case WM_CLOSE:
        sp_close_now(st, TRUE);
        return 0;

    case WM_TIMER:
        if (wparam == k_sp_timer_caret) {
            st->caret_visible = !st->caret_visible;
            sp_update_search_visual(st);
        } else if (wparam == k_sp_timer_debounce) {
            KillTimer(hwnd, k_sp_timer_debounce);
            sp_run_query_now(st);
        }
        return 0;

    case WM_IME_STARTCOMPOSITION:
        sp_sync_imm_position(st);
        return 0;

    case WM_IME_COMPOSITION:
        sp_handle_imm_composition(st, lparam);
        return 0;

    case WM_IME_ENDCOMPOSITION:
        if (st->ime_comp[0]) {
            st->ime_comp[0] = 0;
            sp_update_search_visual(st);
            sp_schedule_query(st);
        }
        return 0;

    case WM_CHAR: {
        wchar_t ch = (wchar_t)wparam;
        if (ch < 0x20 || ch == 0x7F) return 0;
        sp_replace_range(st, st->sel_start, st->sel_end, &ch, 1);
        return 0;
    }

    case WM_KEYDOWN: {
        BOOL ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        BOOL shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        int len = (int)wcslen(st->query);

        switch (wparam) {
        case VK_ESCAPE:
            sp_close_now(st, TRUE);
            return 0;
        case VK_DOWN:
            if (st->result_count > 0) sp_select_row(st, (st->selected_row + 1) % st->result_count);
            return 0;
        case VK_UP:
            if (st->result_count > 0) sp_select_row(st, (st->selected_row <= 0) ? (st->result_count - 1) : (st->selected_row - 1));
            return 0;
        case VK_TAB:
            if (st->result_count > 0) {
                int next = shift
                    ? ((st->selected_row <= 0) ? (st->result_count - 1) : (st->selected_row - 1))
                    : ((st->selected_row + 1) % st->result_count);
                sp_select_row(st, next);
            }
            return 0;
        case VK_RETURN:
            if (st->query_pending) sp_run_query_now(st);
            if (st->selected_row >= 0 && st->selected_row < st->result_count) {
                BOOL reveal = ctrl && (st->results[st->selected_row].kind == AS_SR_FILE);
                sp_execute_row(st, st->selected_row, reveal);
            }
            return 0;
        case VK_BACK:
            if (st->sel_end > st->sel_start) {
                sp_replace_range(st, st->sel_start, st->sel_end, L"", 0);
            } else if (st->sel_start > 0) {
                sp_replace_range(st, st->sel_start - 1, st->sel_start, L"", 0);
            }
            return 0;
        case VK_DELETE:
            if (st->sel_end > st->sel_start) {
                sp_replace_range(st, st->sel_start, st->sel_end, L"", 0);
            } else if (st->sel_start < len) {
                sp_replace_range(st, st->sel_start, st->sel_start + 1, L"", 0);
            }
            return 0;
        case VK_LEFT:
            if (st->sel_start != st->sel_end) {
                st->sel_end = st->sel_start;
            } else if (st->sel_start > 0) {
                st->sel_start--;
                st->sel_end = st->sel_start;
            }
            st->caret_visible = TRUE;
            if (st->tsf) as_tsf_notify_selection(st->tsf, st->sel_start, st->sel_end);
            sp_update_search_visual(st);
            return 0;
        case VK_RIGHT:
            if (st->sel_start != st->sel_end) {
                st->sel_start = st->sel_end;
            } else if (st->sel_end < len) {
                st->sel_end++;
                st->sel_start = st->sel_end;
            }
            st->caret_visible = TRUE;
            if (st->tsf) as_tsf_notify_selection(st->tsf, st->sel_start, st->sel_end);
            sp_update_search_visual(st);
            return 0;
        case VK_HOME:
            st->sel_start = 0;
            st->sel_end = 0;
            st->caret_visible = TRUE;
            if (st->tsf) as_tsf_notify_selection(st->tsf, 0, 0);
            sp_update_search_visual(st);
            return 0;
        case VK_END:
            st->sel_start = len;
            st->sel_end = len;
            st->caret_visible = TRUE;
            if (st->tsf) as_tsf_notify_selection(st->tsf, len, len);
            sp_update_search_visual(st);
            return 0;
        case 'A':
            if (ctrl) {
                st->sel_start = 0;
                st->sel_end = len;
                st->caret_visible = TRUE;
                if (st->tsf) as_tsf_notify_selection(st->tsf, 0, len);
                sp_update_search_visual(st);
                return 0;
            }
            break;
        case 'C':
            if (ctrl) { sp_copy_selection(st); return 0; }
            break;
        case 'X':
            if (ctrl) {
                sp_copy_selection(st);
                if (st->sel_end > st->sel_start) sp_replace_range(st, st->sel_start, st->sel_end, L"", 0);
                else sp_clear_query(st);
                return 0;
            }
            break;
        case 'V':
            if (ctrl) { sp_paste_clipboard(st); return 0; }
            break;
        default:
            break;
        }
        return 0;
    }

    case WM_SETCURSOR:
        if (LOWORD(lparam) == HTCLIENT) {
            POINT pt;
            GetCursorPos(&pt);
            ScreenToClient(hwnd, &pt);
            int hit = as_window_hit_test(st->win, pt, NULL);
            BOOL over_clear = (st->query[0] || st->ime_comp[0]) && PtInRect(&st->clear_rc, pt);
            BOOL hand = (hit >= SP_HIT_ROW_BASE) || over_clear;
            BOOL ibeam = (hit == SP_HIT_SEARCH) && !over_clear;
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
        BOOL chov = (st->query[0] || st->ime_comp[0]) && PtInRect(&st->clear_rc, pt);
        if (chov != st->clear_hovered) {
            st->clear_hovered = chov;
            sp_update_search_visual(st);
        }
        int hit = as_window_hit_test(st->win, pt, NULL);
        if (hit >= SP_HIT_ROW_BASE && hit < SP_HIT_ROW_BASE + st->result_count) {
            sp_select_row(st, hit - SP_HIT_ROW_BASE);
        }
        return 0;
    }

    case WM_MOUSELEAVE:
        st->mouse_tracked = FALSE;
        if (st->clear_hovered) {
            st->clear_hovered = FALSE;
            sp_update_search_visual(st);
        }
        return 0;

    case WM_LBUTTONUP: {
        POINT pt = { (short)LOWORD(lparam), (short)HIWORD(lparam) };
        if ((st->query[0] || st->ime_comp[0]) && PtInRect(&st->clear_rc, pt)) {
            sp_clear_query(st);
            return 0;
        }
        int hit = as_window_hit_test(st->win, pt, NULL);
        if (hit >= SP_HIT_ROW_BASE && hit < SP_HIT_ROW_BASE + st->result_count) {
            BOOL ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            int idx = hit - SP_HIT_ROW_BASE;
            sp_execute_row(st, idx, ctrl && st->results[idx].kind == AS_SR_FILE);
        }
        return 0;
    }

    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(hwnd, &ps);
        EndPaint(hwnd, &ps);
        return 0;
    }
    default:
        break;
    }

    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

/* --- Window Creation & Cleanup --- */

static BOOL sp_create_window(SpState *st, HINSTANCE instance)
{
    WNDCLASSW wc = {0};
    wc.hInstance = instance;
    wc.lpszClassName = AS_SPOTLIGHT_PANEL_CLASS;
    wc.lpfnWndProc = sp_wnd_proc;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return FALSE;
    }

    st->win_w = sp_px(st, 680);
    st->win_h = sp_px(st, 64);
    int mon_w = st->monitor_rc.right - st->monitor_rc.left;
    int mon_h = st->monitor_rc.bottom - st->monitor_rc.top;
    st->win_x = st->monitor_rc.left + (mon_w - st->win_w) / 2;
    st->win_y = st->monitor_rc.top + (mon_h * 22) / 100;

    DWORD ex_style = WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOREDIRECTIONBITMAP;
    st->hwnd = CreateWindowExW(ex_style, AS_SPOTLIGHT_PANEL_CLASS, L"AquaShell Spotlight", WS_POPUP,
        st->win_x, st->win_y, st->win_w, st->win_h, NULL, NULL, instance, NULL);
    if (!st->hwnd) return FALSE;

    UINT wd = GetDpiForWindow(st->hwnd);
    if (wd && wd != st->dpi) {
        st->dpi = wd;
        st->win_w = sp_px(st, 680);
        st->win_h = sp_px(st, 64);
        st->win_x = st->monitor_rc.left + (mon_w - st->win_w) / 2;
        SetWindowPos(st->hwnd, HWND_TOPMOST, st->win_x, st->win_y, st->win_w, st->win_h, SWP_NOACTIVATE);
    }

    st->win = as_window_attach(st->hwnd);
    if (!st->win) {
        DestroyWindow(st->hwnd);
        st->hwnd = NULL;
        return FALSE;
    }

    AsColor tint = st->dark ? as_rgba(30, 30, 34, 214) : as_rgba(246, 246, 249, 224);
    as_window_set_acrylic(st->win, tint, st->dark, AS_CORNER_ROUND);

    st->v_bg = as_visual_create(st->win);
    st->v_search = as_visual_create(st->win);
    st->v_divider = as_visual_create(st->win);
    st->v_footer = as_visual_create(st->win);
    if (!st->v_bg || !st->v_search || !st->v_divider || !st->v_footer) return FALSE;

    for (int i = 0; i < k_sp_max_headers; i++) {
        st->v_headers[i] = as_visual_create(st->win);
        if (!st->v_headers[i]) return FALSE;
        as_visual_set_visible(st->v_headers[i], FALSE);
    }
    for (int i = 0; i < k_sp_max_results; i++) {
        st->v_rows[i] = as_visual_create(st->win);
        if (!st->v_rows[i]) return FALSE;
        as_visual_set_visible(st->v_rows[i], FALSE);
    }

    st->tsf = as_tsf_create(st->hwnd, st->query, ARRAYSIZE(st->query),
        sp_on_tsf_changed, sp_get_tsf_rects, st);

    sp_render_backdrop(st);
    sp_layout_and_render_results(st);
    sp_update_search_visual(st);
    as_window_commit(st->win);
    st->dirty_commit = FALSE;
    return TRUE;
}

static void sp_cleanup(SpState *st)
{
    if (!st) return;

    if (st->notes_worker) {
        SpNotesWorker *worker = st->notes_worker;
        AcquireSRWLockExclusive(&worker->lock);
        worker->recipient = NULL;
        ReleaseSRWLockExclusive(&worker->lock);
        SetEvent(worker->wake);
        sp_notes_release(worker);
        st->notes_worker = NULL;
    }

    if (!st->selftest_mode) {
        InterlockedExchange(&st->icon_stop, 1);
        if (st->icon_wake_event) SetEvent(st->icon_wake_event);
        if (st->icon_thread) {
            WaitForSingleObject(st->icon_thread, 1500);
            CloseHandle(st->icon_thread);
            st->icon_thread = NULL;
        }
        if (st->icon_wake_event) {
            CloseHandle(st->icon_wake_event);
            st->icon_wake_event = NULL;
        }
        DeleteCriticalSection(&st->icon_cs);
    }

    if (st->tsf) {
        as_tsf_destroy(st->tsf);
        st->tsf = NULL;
    }

    for (int i = 0; i < k_sp_max_results; i++) {
        if (st->row_icons[i]) {
            as_bitmap_destroy(st->row_icons[i]);
            st->row_icons[i] = NULL;
        }
    }

    if (st->win) {
        as_window_destroy(st->win);
        st->win = NULL;
    }
    if (st->hwnd && IsWindow(st->hwnd)) {
        DestroyWindow(st->hwnd);
        st->hwnd = NULL;
    }

    free(st->apps);
    free(st->app_keys);
    st->apps = NULL;
    st->app_keys = NULL;
    as_file_index_free(&st->files);
}

/* --- Entry Point (--panel-spotlight) --- */

int as_panel_spotlight_run(HINSTANCE instance, POINT cursor_phys, HWND prev_foreground)
{
    HWND existing = FindWindowW(AS_SPOTLIGHT_PANEL_CLASS, NULL);
    if (existing) {
        PostMessageW(existing, AS_MSG_SP_CLOSE_RESTORE, 0, 0);
        return 0;
    }

    if (!as_render_init()) return 1;
    as_pinyin_init_default();

    SpState *st = (SpState *)calloc(1, sizeof(SpState));
    if (!st) {
        as_pinyin_shutdown();
        as_render_shutdown();
        return 1;
    }

    st->instance = instance;
    as_config_load(NULL, &st->cfg);
    st->dark = as_theme_is_dark(st->cfg.general.theme);
    st->prev_foreground = (prev_foreground && IsWindow(prev_foreground))
        ? prev_foreground : GetForegroundWindow();
    st->selected_row = -1;
    st->caret_visible = TRUE;
    as_file_index_init(&st->files);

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

    /* Fast <1 ms app catalog load from Core's snapshot cache */
    wchar_t cat_cache[AS_PATH_CAP];
    BOOL apps_loaded = FALSE;
    if (as_paths_app_catalog_cache(cat_cache, ARRAYSIZE(cat_cache), FALSE)) {
        AsAppEntry *entries = NULL;
        int count = 0;
        if (as_catalog_load_cache(cat_cache, st->cfg.launchpad.show_all_shortcuts, &entries, &count)) {
            sp_install_apps(st, entries, count);
            apps_loaded = TRUE;
        }
    }

    InitializeCriticalSection(&st->icon_cs);
    st->icon_wake_event = CreateEventW(NULL, FALSE, FALSE, NULL);
    st->icon_thread = CreateThread(NULL, 0, sp_icon_worker_proc, st, 0, NULL);

    g_sp = st;
    if (!sp_create_window(st, instance)) {
        sp_cleanup(st);
        free(st);
        g_sp = NULL;
        as_pinyin_shutdown();
        as_render_shutdown();
        return 1;
    }

    /* Spawn background loaders for file index (and app scan only if cache was missing) */
    if (!apps_loaded) {
        SpAppsJob *aj = (SpAppsJob *)calloc(1, sizeof(SpAppsJob));
        if (aj) {
            aj->hwnd = st->hwnd;
            aj->show_all = st->cfg.launchpad.show_all_shortcuts;
            HANDLE th = CreateThread(NULL, 0, sp_apps_loader_proc, aj, 0, NULL);
            if (th) CloseHandle(th);
            else free(aj);
        }
    }
    if (st->cfg.spotlight.search_files) {
        HANDLE fth = CreateThread(NULL, 0, sp_file_loader_proc, st->hwnd, 0, NULL);
        if (fth) CloseHandle(fth);
    }

    BOOL sys_anim = TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &sys_anim, 0);
    BOOL animate = !st->cfg.general.disable_animations && sys_anim;

    st->shown_tick = GetTickCount64();
    if (animate) {
        st->anim_active = TRUE;
        st->anim_start_sec = as_render_qpc_seconds();
        st->anim_duration_sec = 0.12;
        as_window_set_root_transform(st->win, 0.0f, 0.985f, (float)st->win_w * 0.5f, 0.0f);
        as_window_commit(st->win);
        SetWindowPos(st->hwnd, HWND_TOPMOST, st->win_x, st->win_y - sp_px(st, 8), st->win_w, st->win_h, SWP_SHOWWINDOW);
    } else {
        ShowWindow(st->hwnd, SW_SHOW);
    }

    as_window_activate(st->hwnd);
    SetFocus(st->hwnd);
    if (GetForegroundWindow() == st->hwnd) {
        st->ever_activated = TRUE;
    }
    SetTimer(st->hwnd, k_sp_timer_caret, 530, NULL);

    BOOL running = TRUE;
    while (running) {
        if (st->anim_active) {
            as_render_wait_frame(16);
        } else {
            MsgWaitForMultipleObjects(0, NULL, FALSE, INFINITE, QS_ALLINPUT);
        }

        MSG msg;
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                running = FALSE;
                break;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }

        if (running && st->anim_active && st->win) {
            double t = (as_render_qpc_seconds() - st->anim_start_sec) / st->anim_duration_sec;
            if (t >= 1.0) {
                t = 1.0;
                st->anim_active = FALSE;
            }
            float e = as_anim_shell_ease((float)t);
            int cur_y = st->win_y - (int)((1.0f - e) * (float)sp_px(st, 8));
            float sc = 0.985f + 0.015f * e;
            as_window_set_root_transform(st->win, e, sc, (float)st->win_w * 0.5f, 0.0f);
            SetWindowPos(st->hwnd, HWND_TOPMOST, st->win_x, cur_y, st->win_w, st->win_h, SWP_NOACTIVATE | SWP_NOZORDER);
            st->dirty_commit = TRUE;
        }

        if (running && st->dirty_commit && st->win) {
            as_window_commit(st->win);
            st->dirty_commit = FALSE;
        }
    }

    SpPendingExec exec = st->pending_exec;
    BOOL do_restore = st->close_restore_focus;
    HWND restore_hwnd = st->prev_foreground;

    sp_cleanup(st);
    free(st);
    g_sp = NULL;
    as_pinyin_shutdown();
    as_render_shutdown();

    sp_run_pending_exec(&exec);
    if (do_restore && restore_hwnd && IsWindow(restore_hwnd)) {
        as_window_activate(restore_hwnd);
    }
    return 0;
}

/* --- Headless DComp Self-Test (PRD D-AC2..D-AC5 & R-AC6 zero leak) --- */

BOOL as_panel_spotlight_selftest(HINSTANCE instance, UINT dpi, BOOL dark)
{
    AsRenderStats before = as_render_get_stats();
    as_pinyin_init_default();

    SpState *st = (SpState *)calloc(1, sizeof(SpState));
    if (!st) return FALSE;

    st->instance = instance;
    st->dpi = dpi ? dpi : USER_DEFAULT_SCREEN_DPI;
    st->dark = dark;
    st->selftest_mode = TRUE;
    as_config_init_defaults(&st->cfg);
    st->monitor_rc = (RECT){ 0, 0, 1920, 1080 };
    st->selected_row = -1;
    st->caret_visible = TRUE;
    as_file_index_init(&st->files);

    /* Populate synthetic apps for deterministic offline test */
    AsAppEntry *apps = (AsAppEntry *)calloc(2, sizeof(AsAppEntry));
    if (!apps) { free(st); return FALSE; }
    lstrcpynW(apps[0].id, L"exe:notepad", ARRAYSIZE(apps[0].id));
    lstrcpynW(apps[0].name, L"\x8BB0\x4E8B\x672C", ARRAYSIZE(apps[0].name)); /* 记事本 */
    lstrcpynW(apps[0].launch_target, L"C:\\Windows\\System32\\notepad.exe", ARRAYSIZE(apps[0].launch_target));
    lstrcpynW(apps[1].id, L"exe:edge", ARRAYSIZE(apps[1].id));
    lstrcpynW(apps[1].name, L"Microsoft Edge", ARRAYSIZE(apps[1].name));
    lstrcpynW(apps[1].launch_target, L"C:\\Program Files (x86)\\Microsoft\\Edge\\Application\\msedge.exe", ARRAYSIZE(apps[1].launch_target));
    sp_install_apps(st, apps, 2);

    g_sp = st;
    BOOL ok = sp_create_window(st, instance);

    if (ok) {
        /* 1. Pinyin query "jsb" hits 记事本 */
        lstrcpynW(st->query, L"jsb", ARRAYSIZE(st->query));
        sp_run_query_now(st);
        if (st->result_count < 1 || st->results[0].kind != AS_SR_APP ||
            wcscmp(st->results[0].title, L"\x8BB0\x4E8B\x672C") != 0) {
            ok = FALSE;
        }
    }

    if (ok) {
        /* 2. Calculator query "12*8+3" produces "= 99" first */
        lstrcpynW(st->query, L"12*8+3", ARRAYSIZE(st->query));
        sp_run_query_now(st);
        if (st->result_count < 1 || st->results[0].kind != AS_SR_CALCULATOR ||
            wcscmp(st->results[0].calc_value, L"99") != 0) {
            ok = FALSE;
        }
    }

    if (ok) {
        /* 3. Command query "sleep" hits 睡眠 */
        lstrcpynW(st->query, L"sleep", ARRAYSIZE(st->query));
        sp_run_query_now(st);
        if (st->result_count < 1 || st->results[0].kind != AS_SR_COMMAND ||
            st->results[0].command_id != AS_SP_CMD_SLEEP) {
            ok = FALSE;
        }
    }

    if (ok && st->win) {
        as_window_commit(st->win);
    }

    sp_cleanup(st);
    free(st);
    g_sp = NULL;
    as_pinyin_shutdown();

    AsRenderStats after = as_render_get_stats();
    return ok &&
           after.live_windows == before.live_windows &&
           after.live_visuals == before.live_visuals &&
           after.live_bitmaps == before.live_bitmaps;
}
