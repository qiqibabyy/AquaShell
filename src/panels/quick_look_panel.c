#include "quick_look_panel.h"
#include "quick_look_content.h"
#include "quick_look_host.h"
#include "quick_look_media.h"
#include "quick_look_syntax.h"
#include "../apps/dock_actions.h"
#include "../core/config.h"
#include "../render/render.h"

#include <dwmapi.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <windowsx.h>

enum {
    ql_result_message = WM_APP + 1,
    ql_open_result = WM_APP + 2,
    ql_media_update = WM_APP + 3,

    k_timer_anim = 1,
    k_timer_toast = 2,
    k_timer_shell_host = 3,

    k_max_nav_stack = 16,

    BTN_NONE = 0,
    BTN_CLOSE = 1,
    BTN_FULLSCREEN = 2,
    BTN_BACK = 3,
    BTN_OPEN = 4,
    BTN_REVEAL = 5,
    BTN_COPY = 6,
    BTN_ZOOM_OUT = 7,
    BTN_ZOOM_RESET = 8,
    BTN_ZOOM_IN = 9,
    BTN_ROTATE = 10,
    BTN_MD_TOGGLE = 11,
    BTN_PREV_PAGE = 12,
    BTN_NEXT_PAGE = 13,
    BTN_MEDIA_PLAY = 14,
    BTN_MEDIA_MUTE = 15,
    BTN_MEDIA_SEEK = 16,
    BTN_ANIM_PLAY = 17,
    BTN_HOST_TOGGLE = 18,
};

typedef struct {
    uint64_t serial;
    UINT width, height;
    int page;
    BOOL ok;
    BOOL zip_entry_mode;
    as_ql_content content;
    wchar_t zip_entry[MAX_PATH];
    wchar_t path[];
} PreviewJob;

typedef struct {
    RECT header;
    RECT close;
    RECT fullscreen;
    RECT back;
    RECT title;
    RECT subtitle;
    RECT open;
    RECT reveal;
    RECT copy;
    RECT md_toggle;
    RECT host_toggle;
    RECT rotate;
    RECT zoom_out;
    RECT zoom_reset;
    RECT zoom_in;
    RECT stage;
    RECT footer;
    RECT prev_page;
    RECT next_page;
    RECT page_pill;
    RECT media_bar;
    RECT media_play;
    RECT media_mute;
    RECT media_seek;
    RECT anim_pill;
} PreviewLayout;

typedef struct {
    AsColor frame, header, stage, media_stage, card, ink, secondary, faint;
    AsColor border, divider, hover, accent, accent_ink;
    AsColor checker_a, checker_b, gutter_bg, table_header, table_alt;
    AsColor tok_kw, tok_ty, tok_str, tok_num, tok_cmt, tok_pre, tok_key;
    BOOL dark, high_contrast;
} PreviewColors;

/* 面板状态（UI 线程独占） */
static HWND preview_window;
static PVOID volatile preview_source;
static LONG volatile preview_caps;
static AsCanvas *canvas;
static SIZE canvas_size;
static wchar_t *current_path;
static wchar_t current_zip_entry[MAX_PATH];
static wchar_t *nav_stack[k_max_nav_stack];
static int nav_depth;
static PreviewJob *displayed;
static BOOL loading;
static int requested_page;
static int hover_button;
static int hover_row = -1;
static int selected_row = -1;
static BOOL opening, open_failed;
static int wheel_remainder;

/* 文本 / 代码 / Markdown / 表格行缓存 */
static int *rows;
static BOOL *row_block_comment;
static BOOL *row_md_fence;
static int row_count, first_row, row_columns;
static AsQlTextViewKind text_view_kind;
static AsQlCodeLang text_code_lang;
static wchar_t text_delimiter = L',';
static BOOL markdown_raw_mode;

/* 图片缩放、旋转、平移与动图 */
static float view_zoom; /* 0 = 自动适应窗口 */
static float pan_x, pan_y;
static int rotation_quarter; /* 0..3 */
static BOOL panning;
static POINT pan_anchor;
static float pan_start_x, pan_start_y;
static BYTE *rotated_pixels;
static UINT rotated_w, rotated_h, rotated_stride;
static uint64_t rotated_key;
static UINT anim_frame_index;
static BOOL anim_paused;

/* 字体渲染缓存 */
static BYTE *font_cache_pixels;
static UINT font_cache_w, font_cache_h, font_cache_stride;
static BOOL font_cache_dark;
static uint64_t font_cache_serial;

/* 音视频播放器与帧缓存 */
static AsQlMediaPlayer *media_player;
static BYTE *video_frame_buf;
static size_t video_frame_cap;
static UINT video_frame_w, video_frame_h, video_frame_stride;
static uint64_t video_frame_seq;
static BOOL seeking_media;
static BOOL media_resized_once;

/* Windows Shell 原排版托管器（Office Word/Excel/PPT） */
static AsQlShellHost *shell_host;
static BOOL shell_host_user_plain;

/* 窗口形态：全屏与用户手动缩放 */
static BOOL fullscreen_mode;
static BOOL user_resized;
static RECT saved_normal_rect;
static wchar_t toast_text[64];

/* 后台解码任务协调（仅保留最新等待与最新结果） */
static SRWLOCK jobs_lock = SRWLOCK_INIT;
static HWND result_window;
static uint64_t latest_serial;
static PreviewJob *waiting_job, *finished_job;
static BOOL worker_running;

/* ---------- 工具辅助 ---------- */

static AsColor hex_color(unsigned rgb)
{
    return as_rgba((BYTE)(rgb >> 16), (BYTE)(rgb >> 8), (BYTE)rgb, 255);
}

static AsColor hex_alpha(unsigned rgb, BYTE a)
{
    return as_rgba((BYTE)(rgb >> 16), (BYTE)(rgb >> 8), (BYTE)rgb, a);
}

static AsColor sys_color(int index)
{
    COLORREF c = GetSysColor(index);
    return as_rgba(GetRValue(c), GetGValue(c), GetBValue(c), 255);
}

static BOOL dark_theme(void)
{
    return as_theme_is_dark(as_config_store_get()->general.theme);
}

static int dip(HWND hwnd, int logical)
{
    return as_dpi_scale(logical, hwnd ? GetDpiForWindow(hwnd) : 96);
}

static void show_toast(HWND hwnd, const wchar_t *msg)
{
    lstrcpynW(toast_text, msg ? msg : L"", ARRAYSIZE(toast_text));
    if (hwnd && toast_text[0]) SetTimer(hwnd, k_timer_toast, 1500, NULL);
    if (hwnd) InvalidateRect(hwnd, NULL, FALSE);
}

static const wchar_t *path_filename(const wchar_t *path)
{
    if (!path) return L"";
    const wchar_t *s1 = wcsrchr(path, L'\\');
    const wchar_t *s2 = wcsrchr(path, L'/');
    const wchar_t *p = path;
    if (s1 && s1 + 1 > p) p = s1 + 1;
    if (s2 && s2 + 1 > p) p = s2 + 1;
    return p;
}

static void format_file_size(wchar_t *out, size_t cap, uint64_t bytes)
{
    double value = (double)bytes;
    const wchar_t *const units[] = { L"B", L"KB", L"MB", L"GB", L"TB" };
    size_t unit = 0;
    while (value >= 1024.0 && unit + 1 < ARRAYSIZE(units)) {
        value /= 1024.0;
        ++unit;
    }
    swprintf(out, cap, unit ? L"%.1f %ls" : L"%.0f %ls", value, units[unit]);
}

static void format_duration(wchar_t *out, size_t cap, uint64_t ms)
{
    uint64_t sec = ms / 1000;
    uint64_t h = sec / 3600;
    uint64_t m = (sec % 3600) / 60;
    uint64_t s = sec % 60;
    if (h > 0) swprintf(out, cap, L"%llu:%02llu:%02llu", (unsigned long long)h, (unsigned long long)m, (unsigned long long)s);
    else swprintf(out, cap, L"%02llu:%02llu", (unsigned long long)m, (unsigned long long)s);
}

static void format_filetime(wchar_t *out, size_t cap, FILETIME ft)
{
    FILETIME local;
    SYSTEMTIME st;
    if (FileTimeToLocalFileTime(&ft, &local) && FileTimeToSystemTime(&local, &st)) {
        swprintf(out, cap, L"%04u-%02u-%02u %02u:%02u",
            (unsigned)st.wYear, (unsigned)st.wMonth, (unsigned)st.wDay,
            (unsigned)st.wHour, (unsigned)st.wMinute);
    } else if (cap) {
        out[0] = L'\0';
    }
}

static PreviewColors build_palette(void)
{
    HIGHCONTRASTW hc = { .cbSize = sizeof(hc) };
    if (SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(hc), &hc, 0) && (hc.dwFlags & HCF_HIGHCONTRASTON)) {
        AsColor ink = sys_color(COLOR_WINDOWTEXT), bg = sys_color(COLOR_WINDOW);
        AsColor hl = sys_color(COLOR_HIGHLIGHT), hlt = sys_color(COLOR_HIGHLIGHTTEXT);
        return (PreviewColors){
            .frame = bg, .header = bg, .stage = bg, .media_stage = bg, .card = bg,
            .ink = ink, .secondary = ink, .faint = ink,
            .border = ink, .divider = ink, .hover = sys_color(COLOR_BTNFACE),
            .accent = hl, .accent_ink = hlt,
            .checker_a = bg, .checker_b = sys_color(COLOR_BTNFACE),
            .gutter_bg = bg, .table_header = sys_color(COLOR_BTNFACE), .table_alt = bg,
            .tok_kw = ink, .tok_ty = ink, .tok_str = ink, .tok_num = ink,
            .tok_cmt = ink, .tok_pre = ink, .tok_key = ink,
            .dark = FALSE, .high_contrast = TRUE,
        };
    }
    AsColor acc = as_render_ui_accent(dark_theme());
    if (dark_theme()) {
        return (PreviewColors){
            .frame = hex_color(0x232327),
            .header = hex_color(0x28282D),
            .stage = hex_color(0x1B1B1F),
            .media_stage = hex_color(0x111114),
            .card = hex_color(0x2A2A30),
            .ink = hex_color(0xF5F5F7),
            .secondary = hex_color(0x9C9CA6),
            .faint = hex_color(0x6E6E78),
            .border = hex_alpha(0xFFFFFF, 28),
            .divider = hex_alpha(0xFFFFFF, 20),
            .hover = hex_alpha(0xFFFFFF, 22),
            .accent = acc,
            .accent_ink = hex_color(0xFFFFFF),
            .checker_a = hex_color(0x26262B),
            .checker_b = hex_color(0x303036),
            .gutter_bg = hex_color(0x1E1E22),
            .table_header = hex_color(0x29292F),
            .table_alt = hex_color(0x1F1F24),
            .tok_kw = hex_color(0xFF7AB2),
            .tok_ty = hex_color(0x6BDFFF),
            .tok_str = hex_color(0xFF8170),
            .tok_num = hex_color(0xD9C97C),
            .tok_cmt = hex_color(0x7F8C98),
            .tok_pre = hex_color(0xFFA14F),
            .tok_key = hex_color(0x79C0FF),
            .dark = TRUE, .high_contrast = FALSE,
        };
    }
    return (PreviewColors){
        .frame = hex_color(0xF4F4F6),
        .header = hex_color(0xF7F7F9),
        .stage = hex_color(0xFFFFFF),
        .media_stage = hex_color(0x141418),
        .card = hex_color(0xF7F7FA),
        .ink = hex_color(0x1D1D1F),
        .secondary = hex_color(0x6E6E73),
        .faint = hex_color(0xAEAEB4),
        .border = hex_alpha(0x000000, 22),
        .divider = hex_alpha(0x000000, 16),
        .hover = hex_alpha(0x000000, 14),
        .accent = acc,
        .accent_ink = hex_color(0xFFFFFF),
        .checker_a = hex_color(0xEBEBF0),
        .checker_b = hex_color(0xDCDCE3),
        .gutter_bg = hex_color(0xF8F8FA),
        .table_header = hex_color(0xF2F2F6),
        .table_alt = hex_color(0xFAFAFC),
        .tok_kw = hex_color(0xAD3DA4),
        .tok_ty = hex_color(0x4B21B0),
        .tok_str = hex_color(0xD12F1B),
        .tok_num = hex_color(0x272AD8),
        .tok_cmt = hex_color(0x5D6C79),
        .tok_pre = hex_color(0x78492A),
        .tok_key = hex_color(0x0451A5),
        .dark = FALSE, .high_contrast = FALSE,
    };
}

static const as_ql_content *visible_content(void)
{
    return displayed && displayed->ok ? &displayed->content : NULL;
}

static void free_job(PreviewJob *job)
{
    if (!job) return;
    as_ql_content_free(&job->content);
    free(job);
}

static void clear_nav_stack(void)
{
    for (int i = 0; i < nav_depth; ++i) {
        free(nav_stack[i]);
        nav_stack[i] = NULL;
    }
    nav_depth = 0;
}

static void clear_rotated_cache(void)
{
    free(rotated_pixels);
    rotated_pixels = NULL;
    rotated_w = rotated_h = rotated_stride = 0;
    rotated_key = 0;
}

static void clear_font_cache(void)
{
    free(font_cache_pixels);
    font_cache_pixels = NULL;
    font_cache_w = font_cache_h = font_cache_stride = 0;
    font_cache_serial = 0;
}

static void stop_media(void)
{
    if (media_player) {
        as_ql_media_destroy(media_player);
        media_player = NULL;
    }
    free(video_frame_buf);
    video_frame_buf = NULL;
    video_frame_cap = 0;
    video_frame_w = video_frame_h = video_frame_stride = 0;
    video_frame_seq = 0;
    seeking_media = FALSE;
    media_resized_once = FALSE;
}

static void stop_shell_host(HWND hwnd)
{
    if (hwnd) KillTimer(hwnd, k_timer_shell_host);
    if (shell_host) {
        as_ql_host_destroy(shell_host);
        shell_host = NULL;
    }
}

static void reset_text_rows(void)
{
    free(rows);
    free(row_block_comment);
    free(row_md_fence);
    rows = NULL;
    row_block_comment = NULL;
    row_md_fence = NULL;
    row_count = first_row = row_columns = wheel_remainder = 0;
}

static void reset_view_transform(void)
{
    view_zoom = 0.0f;
    pan_x = pan_y = 0.0f;
    rotation_quarter = 0;
    panning = FALSE;
    clear_rotated_cache();
}

static void stop_anim_timer(HWND hwnd)
{
    if (hwnd) KillTimer(hwnd, k_timer_anim);
    anim_frame_index = 0;
    anim_paused = FALSE;
}

static void arm_anim_timer(HWND hwnd)
{
    const as_ql_content *content = visible_content();
    if (!hwnd || !content || content->kind != AS_QL_IMAGE || content->frame_count <= 1 || anim_paused) {
        if (hwnd) KillTimer(hwnd, k_timer_anim);
        return;
    }
    UINT idx = anim_frame_index % content->frame_count;
    UINT delay = content->frames[idx].delay_ms;
    if (delay < 20) delay = 100;
    SetTimer(hwnd, k_timer_anim, delay, NULL);
}

/* ---------- 后台解码线程 ---------- */

static BOOL decode_cancelled(void *context)
{
    const PreviewJob *job = context;
    AcquireSRWLockShared(&jobs_lock);
    BOOL cancelled = !result_window || job->serial != latest_serial;
    ReleaseSRWLockShared(&jobs_lock);
    return cancelled;
}

static DWORD WINAPI decode_worker(void *arg)
{
    (void)arg;
    for (;;) {
        AcquireSRWLockExclusive(&jobs_lock);
        PreviewJob *job = waiting_job;
        waiting_job = NULL;
        if (!job) worker_running = FALSE;
        ReleaseSRWLockExclusive(&jobs_lock);
        if (!job) return 0;

        if (job->zip_entry_mode) {
            job->ok = as_ql_decode_zip_entry(job->path, job->zip_entry, job->width, job->height, &job->content);
        } else {
            job->ok = as_ql_decode_for_panel(job->path, job->width, job->height, job->page, &job->content,
                decode_cancelled, job);
        }

        AcquireSRWLockExclusive(&jobs_lock);
        if (result_window && job->serial == latest_serial &&
            PostMessageW(result_window, ql_result_message, 0, 0)) {
            free_job(finished_job);
            finished_job = job;
            job = NULL;
        }
        ReleaseSRWLockExclusive(&jobs_lock);
        free_job(job);
    }
}

/* ---------- 布局计算 ---------- */

static BOOL has_zoom_controls(const as_ql_content *c)
{
    return c && ((c->kind == AS_QL_IMAGE && c->pixels) || (c->kind == AS_QL_PDF && c->pixels));
}

static BOOL has_copy_button(const as_ql_content *c)
{
    return c && (c->kind == AS_QL_TEXT || (c->pixels && c->width && c->height));
}

static void build_open_button_label(const as_ql_content *c, wchar_t *out, size_t cap)
{
    if (opening) {
        lstrcpynW(out, L"打开中…", (int)cap);
        return;
    }
    if (c && c->default_app[0] && !c->directory && !current_zip_entry[0]) {
        wchar_t app[32];
        lstrcpynW(app, c->default_app, ARRAYSIZE(app));
        if (wcslen(c->default_app) >= ARRAYSIZE(app)) {
            app[ARRAYSIZE(app) - 2] = L'…';
            app[ARRAYSIZE(app) - 1] = L'\0';
        }
        swprintf(out, cap, L"用 %ls 打开", app);
        return;
    }
    lstrcpynW(out, L"打开", (int)cap);
}

static PreviewLayout compute_layout(HWND hwnd)
{
    RECT client = { 0 };
    GetClientRect(hwnd, &client);
    int w = client.right, h = client.bottom;
    int pad = dip(hwnd, 14);
    int header_h = dip(hwnd, 48);
    int footer_h = dip(hwnd, 36);
    int btn_h = dip(hwnd, 26);
    int btn_y = (header_h - btn_h) / 2;

    PreviewLayout box;
    memset(&box, 0, sizeof(box));
    box.header = (RECT){ 0, 0, w, header_h };
    box.stage = (RECT){ pad, header_h + dip(hwnd, 4), w - pad, h - footer_h };
    box.footer = (RECT){ pad, h - footer_h, w - pad, h };

    /* 左侧控制区：关闭圆钮 + 全屏圆钮 + 可选返回按钮 */
    int left_x = pad;
    int circle_sz = dip(hwnd, 22);
    int circle_y = (header_h - circle_sz) / 2;
    box.close = (RECT){ left_x, circle_y, left_x + circle_sz, circle_y + circle_sz };
    left_x += circle_sz + dip(hwnd, 8);
    box.fullscreen = (RECT){ left_x, circle_y, left_x + circle_sz, circle_y + circle_sz };
    left_x += circle_sz + dip(hwnd, 10);

    if (nav_depth > 0 || current_zip_entry[0]) {
        int back_w = dip(hwnd, 56);
        box.back = (RECT){ left_x, btn_y, left_x + back_w, btn_y + btn_h };
        left_x += back_w + dip(hwnd, 8);
    }

    /* 右侧胶囊工具区（从右向左排布） */
    const as_ql_content *content = visible_content();
    int right_x = w - pad;
    int gap = dip(hwnd, 6);

    wchar_t open_lbl[64];
    build_open_button_label(content, open_lbl, ARRAYSIZE(open_lbl));
    int open_w = dip(hwnd, (int)(wcslen(open_lbl) * 11 + 26));
    if (open_w < dip(hwnd, 64)) open_w = dip(hwnd, 64);
    if (open_w > dip(hwnd, 168)) open_w = dip(hwnd, 168);
    box.open = (RECT){ right_x - open_w, btn_y, right_x, btn_y + btn_h };
    right_x = box.open.left - gap;

    if (!current_zip_entry[0]) {
        int rev_w = dip(hwnd, 28);
        box.reveal = (RECT){ right_x - rev_w, btn_y, right_x, btn_y + btn_h };
        right_x = box.reveal.left - gap;
    }

    if (has_copy_button(content)) {
        int cp_w = dip(hwnd, 28);
        box.copy = (RECT){ right_x - cp_w, btn_y, right_x, btn_y + btn_h };
        right_x = box.copy.left - gap;
    }

    if (content && content->kind == AS_QL_TEXT && text_view_kind == AS_QL_TEXT_MARKDOWN) {
        int md_w = dip(hwnd, 52);
        box.md_toggle = (RECT){ right_x - md_w, btn_y, right_x, btn_y + btn_h };
        right_x = box.md_toggle.left - gap;
    } else if (content && content->prefer_shell_preview && current_path && !current_zip_entry[0] &&
               as_ql_host_supported(current_path)) {
        int ht_w = dip(hwnd, 62);
        box.host_toggle = (RECT){ right_x - ht_w, btn_y, right_x, btn_y + btn_h };
        right_x = box.host_toggle.left - gap;
    }

    if (has_zoom_controls(content) && right_x - left_x > dip(hwnd, 240)) {
        int z_w = dip(hwnd, 26);
        int zr_w = dip(hwnd, 44);
        box.zoom_in = (RECT){ right_x - z_w, btn_y, right_x, btn_y + btn_h };
        right_x = box.zoom_in.left - dip(hwnd, 3);
        box.zoom_reset = (RECT){ right_x - zr_w, btn_y, right_x, btn_y + btn_h };
        right_x = box.zoom_reset.left - dip(hwnd, 3);
        box.zoom_out = (RECT){ right_x - z_w, btn_y, right_x, btn_y + btn_h };
        right_x = box.zoom_out.left - gap;
        if (content->kind == AS_QL_IMAGE) {
            box.rotate = (RECT){ right_x - z_w, btn_y, right_x, btn_y + btn_h };
            right_x = box.rotate.left - gap;
        }
    }

    /* 中央标题与副标题 */
    int title_l = left_x + dip(hwnd, 6);
    int title_r = right_x - dip(hwnd, 6);
    if (title_r < title_l) title_r = title_l;
    box.title = (RECT){ title_l, dip(hwnd, 6), title_r, dip(hwnd, 27) };
    box.subtitle = (RECT){ title_l, dip(hwnd, 27), title_r, dip(hwnd, 44) };

    /* PDF 悬浮翻页胶囊 */
    if (content && content->page_count > 0) {
        int pill_w = dip(hwnd, 148), pill_h = dip(hwnd, 32);
        int px = (box.stage.left + box.stage.right - pill_w) / 2;
        int py = box.stage.bottom - pill_h - dip(hwnd, 14);
        box.page_pill = (RECT){ px, py, px + pill_w, py + pill_h };
        box.prev_page = (RECT){ px + dip(hwnd, 4), py + dip(hwnd, 3), px + dip(hwnd, 34), py + pill_h - dip(hwnd, 3) };
        box.next_page = (RECT){ px + pill_w - dip(hwnd, 34), py + dip(hwnd, 3), px + pill_w - dip(hwnd, 4), py + pill_h - dip(hwnd, 3) };
    }

    /* 音视频播控条 */
    if (content && (content->kind == AS_QL_VIDEO || content->kind == AS_QL_AUDIO)) {
        int bar_h = dip(hwnd, 42);
        int bar_w = box.stage.right - box.stage.left - dip(hwnd, 48);
        if (bar_w > dip(hwnd, 560)) bar_w = dip(hwnd, 560);
        if (bar_w < dip(hwnd, 260)) bar_w = box.stage.right - box.stage.left - dip(hwnd, 16);
        int bx = (box.stage.left + box.stage.right - bar_w) / 2;
        int by = box.stage.bottom - bar_h - dip(hwnd, 16);
        box.media_bar = (RECT){ bx, by, bx + bar_w, by + bar_h };
        int pb = dip(hwnd, 30);
        box.media_play = (RECT){ bx + dip(hwnd, 8), by + (bar_h - pb) / 2, bx + dip(hwnd, 8) + pb, by + (bar_h + pb) / 2 };
        box.media_mute = (RECT){ bx + bar_w - dip(hwnd, 8) - pb, by + (bar_h - pb) / 2, bx + bar_w - dip(hwnd, 8), by + (bar_h + pb) / 2 };
        box.media_seek = (RECT){ box.media_play.right + dip(hwnd, 50), by + dip(hwnd, 11),
            box.media_mute.left - dip(hwnd, 50), by + bar_h - dip(hwnd, 11) };
    }

    /* 动图控制胶囊 */
    if (content && content->kind == AS_QL_IMAGE && content->frame_count > 1) {
        int pw = dip(hwnd, 118), ph = dip(hwnd, 28);
        int px = (box.stage.left + box.stage.right - pw) / 2;
        int py = box.stage.bottom - ph - dip(hwnd, 12);
        box.anim_pill = (RECT){ px, py, px + pw, py + ph };
    }

    return box;
}

static BOOL request_decode(HWND hwnd, int page, const wchar_t *zip_entry)
{
    if (!current_path || !current_path[0]) return FALSE;
    size_t path_size = (wcslen(current_path) + 1) * sizeof(wchar_t);
    PreviewJob *job = calloc(1, sizeof(*job) + path_size);
    if (!job) return FALSE;
    PreviewLayout box = compute_layout(hwnd);
    int inset = dip(hwnd, 20);
    int sw = box.stage.right - box.stage.left - inset;
    int sh = box.stage.bottom - box.stage.top - inset;
    if (sw < 256) sw = 760;
    if (sh < 256) sh = 520;
    /* 高分辨率渲染以保证缩放清晰 */
    if (sw < 1280) sw = 1280;
    if (sh < 960) sh = 960;
    job->width = (UINT)sw;
    job->height = (UINT)sh;
    job->page = page;
    memcpy(job->path, current_path, path_size);
    if (zip_entry && zip_entry[0]) {
        job->zip_entry_mode = TRUE;
        lstrcpynW(job->zip_entry, zip_entry, ARRAYSIZE(job->zip_entry));
    }

    AcquireSRWLockExclusive(&jobs_lock);
    job->serial = ++latest_serial;
    result_window = hwnd;
    free_job(waiting_job);
    free_job(finished_job);
    finished_job = NULL;
    waiting_job = job;
    if (!worker_running) {
        HANDLE thread = CreateThread(NULL, 0, decode_worker, NULL, 0, NULL);
        if (thread) {
            worker_running = TRUE;
            CloseHandle(thread);
        } else {
            waiting_job = NULL;
            free_job(job);
        }
    }
    BOOL started = worker_running;
    ReleaseSRWLockExclusive(&jobs_lock);

    requested_page = page;
    loading = started;
    InvalidateRect(hwnd, NULL, FALSE);
    return started;
}

/* ---------- 自适应窗口尺寸与全屏切换 ---------- */

static void apply_adaptive_window_size(HWND hwnd, int kind, UINT media_w, UINT media_h)
{
    if (!hwnd || user_resized || fullscreen_mode) return;
    HMONITOR mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi = { .cbSize = sizeof(mi) };
    if (!GetMonitorInfoW(mon, &mi)) return;
    UINT dpi = GetDpiForWindow(hwnd);
    SIZE ideal = as_ql_compute_ideal_window_size(kind, media_w, media_h, mi.rcWork, dpi);

    RECT cur;
    if (!GetWindowRect(hwnd, &cur)) return;
    int cur_w = cur.right - cur.left, cur_h = cur.bottom - cur.top;
    if (abs(cur_w - ideal.cx) < 28 && abs(cur_h - ideal.cy) < 28) return;

    int cx = (cur.left + cur.right) / 2;
    int cy = (cur.top + cur.bottom) / 2;
    int nx = cx - ideal.cx / 2;
    int ny = cy - ideal.cy / 2;
    if (nx < mi.rcWork.left + 12) nx = mi.rcWork.left + 12;
    if (ny < mi.rcWork.top + 12) ny = mi.rcWork.top + 12;
    if (nx + ideal.cx > mi.rcWork.right - 12) nx = mi.rcWork.right - ideal.cx - 12;
    if (ny + ideal.cy > mi.rcWork.bottom - 12) ny = mi.rcWork.bottom - ideal.cy - 12;

    SetWindowPos(hwnd, NULL, nx, ny, ideal.cx, ideal.cy, SWP_NOZORDER | SWP_NOACTIVATE);
}

static void toggle_fullscreen(HWND hwnd)
{
    if (!hwnd) return;
    HMONITOR mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi = { .cbSize = sizeof(mi) };
    if (!GetMonitorInfoW(mon, &mi)) return;

    if (!fullscreen_mode) {
        GetWindowRect(hwnd, &saved_normal_rect);
        fullscreen_mode = TRUE;
        int margin = dip(hwnd, 24);
        RECT r = mi.rcWork;
        SetWindowPos(hwnd, HWND_TOPMOST, r.left + margin, r.top + margin,
            (r.right - r.left) - margin * 2, (r.bottom - r.top) - margin * 2,
            SWP_NOACTIVATE);
    } else {
        fullscreen_mode = FALSE;
        RECT r = saved_normal_rect;
        if (r.right - r.left < 300 || r.bottom - r.top < 200) {
            SIZE sz = as_ql_compute_ideal_window_size(AS_QL_TEXT, 0, 0, mi.rcWork, GetDpiForWindow(hwnd));
            r.left = mi.rcWork.left + (mi.rcWork.right - mi.rcWork.left - sz.cx) / 2;
            r.top = mi.rcWork.top + (mi.rcWork.bottom - mi.rcWork.top - sz.cy) / 2;
            r.right = r.left + sz.cx;
            r.bottom = r.top + sz.cy;
        }
        SetWindowPos(hwnd, HWND_TOPMOST, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOACTIVATE);
    }
    InvalidateRect(hwnd, NULL, FALSE);
}

/* ---------- 绘图原语 ---------- */

static void draw_label(RECT rc, const wchar_t *text, int size_dp, int weight, AsColor ink, AsTextAlign align)
{
    if (!text || !text[0] || rc.right <= rc.left || rc.bottom <= rc.top) return;
    AsTextStyle style = { L"Microsoft YaHei UI", (float)dip(preview_window, size_dp), weight, ink, align, TRUE };
    as_canvas_draw_text(canvas, (float)rc.left, (float)rc.top, (float)(rc.right - rc.left),
        (float)(rc.bottom - rc.top), text, style, FALSE);
}

static void draw_glyph(RECT rc, wchar_t glyph, int size_dp, AsColor ink)
{
    if (rc.right <= rc.left || rc.bottom <= rc.top) return;
    wchar_t buf[2] = { glyph, 0 };
    AsTextStyle style = { L"Segoe Fluent Icons", (float)dip(preview_window, size_dp), 400, ink, AS_TEXT_ALIGN_CENTER, FALSE };
    as_canvas_draw_text(canvas, (float)rc.left, (float)rc.top, (float)(rc.right - rc.left),
        (float)(rc.bottom - rc.top), buf, style, FALSE);
}

static void draw_capsule_button(RECT rc, int id, const wchar_t *text, const PreviewColors *colors, BOOL primary, BOOL enabled)
{
    if (rc.right <= rc.left || rc.bottom <= rc.top) return;
    BOOL hovered = enabled && hover_button == id;
    AsColor fill = primary ? colors->accent : (hovered ? colors->hover : (colors->dark ? hex_alpha(0xFFFFFF, 14) : hex_alpha(0x000000, 9)));
    if (primary && hovered) fill = hex_alpha(0x0A84FF, 235);
    AsColor border = primary ? as_rgba(0, 0, 0, 0) : colors->border;
    AsColor ink = primary ? colors->accent_ink : (enabled ? colors->ink : colors->faint);
    as_canvas_round_rect(canvas, (float)rc.left, (float)rc.top, (float)(rc.right - rc.left),
        (float)(rc.bottom - rc.top), (float)dip(preview_window, 7), fill, border, primary ? 0.0f : 1.0f);
    draw_label(rc, text, 12, primary ? 600 : 500, ink, AS_TEXT_ALIGN_CENTER);
}

static void draw_icon_button(RECT rc, int id, wchar_t glyph, const PreviewColors *colors, BOOL enabled)
{
    if (rc.right <= rc.left || rc.bottom <= rc.top) return;
    BOOL hovered = enabled && hover_button == id;
    AsColor fill = hovered ? colors->hover : (colors->dark ? hex_alpha(0xFFFFFF, 12) : hex_alpha(0x000000, 8));
    as_canvas_round_rect(canvas, (float)rc.left, (float)rc.top, (float)(rc.right - rc.left),
        (float)(rc.bottom - rc.top), (float)dip(preview_window, 7), fill, colors->border, 1.0f);
    draw_glyph(rc, glyph, 13, enabled ? colors->ink : colors->faint);
}

static void draw_mac_header_circles(const PreviewLayout *boxes, const PreviewColors *colors)
{
    float s = (float)GetDpiForWindow(preview_window) / 96.0f;
    /* 关闭圆钮（悬停 macOS 红 #FF5F57） */
    {
        float cx = (boxes->close.left + boxes->close.right) * 0.5f;
        float cy = (boxes->close.top + boxes->close.bottom) * 0.5f;
        float r = (boxes->close.right - boxes->close.left) * 0.44f;
        BOOL hov = hover_button == BTN_CLOSE;
        AsColor fill = hov ? hex_color(0xFF5F57) : (colors->dark ? hex_alpha(0xFFFFFF, 26) : hex_alpha(0x000000, 18));
        as_canvas_fill_ellipse(canvas, cx, cy, r, r, fill);
        AsColor mark = hov ? hex_color(0x5A0A06) : colors->secondary;
        float k = 3.2f * s;
        as_canvas_line(canvas, cx - k, cy - k, cx + k, cy + k, mark, 1.35f * s);
        as_canvas_line(canvas, cx - k, cy + k, cx + k, cy - k, mark, 1.35f * s);
    }
    /* 全屏聚焦圆钮（悬停 macOS 绿 #28C840） */
    {
        float cx = (boxes->fullscreen.left + boxes->fullscreen.right) * 0.5f;
        float cy = (boxes->fullscreen.top + boxes->fullscreen.bottom) * 0.5f;
        float r = (boxes->fullscreen.right - boxes->fullscreen.left) * 0.44f;
        BOOL hov = hover_button == BTN_FULLSCREEN;
        AsColor fill = hov ? hex_color(0x28C840) : (colors->dark ? hex_alpha(0xFFFFFF, 26) : hex_alpha(0x000000, 18));
        as_canvas_fill_ellipse(canvas, cx, cy, r, r, fill);
        AsColor mark = hov ? hex_color(0x094E10) : colors->secondary;
        float k = 3.2f * s;
        if (fullscreen_mode) {
            as_canvas_line(canvas, cx - k, cy, cx + k, cy, mark, 1.35f * s);
        } else {
            as_canvas_line(canvas, cx - k, cy + k, cx + k, cy - k, mark, 1.35f * s);
            as_canvas_line(canvas, cx + k - 2.6f * s, cy - k, cx + k, cy - k, mark, 1.35f * s);
            as_canvas_line(canvas, cx + k, cy - k, cx + k, cy - k + 2.6f * s, mark, 1.35f * s);
            as_canvas_line(canvas, cx - k, cy + k, cx - k + 2.6f * s, cy + k, mark, 1.35f * s);
            as_canvas_line(canvas, cx - k, cy + k - 2.6f * s, cx - k, cy + k, mark, 1.35f * s);
        }
    }
}

/* ---------- 图像旋转与绘制 ---------- */

static void ensure_rotated_pixels(const BYTE *src, UINT sw, UINT sh, UINT sstride, uint64_t key)
{
    if (rotation_quarter == 0) return;
    if (rotated_pixels && rotated_key == key) return;
    clear_rotated_cache();

    UINT dw = (rotation_quarter & 1) ? sh : sw;
    UINT dh = (rotation_quarter & 1) ? sw : sh;
    UINT dstride = dw * 4;
    BYTE *dst = malloc((size_t)dstride * dh);
    if (!dst) return;

    for (UINT y = 0; y < sh; ++y) {
        const uint32_t *srow = (const uint32_t *)(src + (size_t)y * sstride);
        for (UINT x = 0; x < sw; ++x) {
            UINT dx = 0, dy = 0;
            if (rotation_quarter == 1) { dx = sh - 1 - y; dy = x; }
            else if (rotation_quarter == 2) { dx = sw - 1 - x; dy = sh - 1 - y; }
            else { dx = y; dy = sw - 1 - x; }
            ((uint32_t *)(dst + (size_t)dy * dstride))[dx] = srow[x];
        }
    }
    rotated_pixels = dst;
    rotated_w = dw;
    rotated_h = dh;
    rotated_stride = dstride;
    rotated_key = key;
}

static void draw_checkerboard(float x, float y, float w, float h, const PreviewColors *colors)
{
    float cell = (float)dip(preview_window, 10);
    if (cell < 6.0f) cell = 6.0f;
    as_canvas_push_clip(canvas, x, y, w, h);
    as_canvas_fill_rect(canvas, x, y, w, h, colors->checker_a);
    int cols = (int)ceilf(w / cell);
    int rows_n = (int)ceilf(h / cell);
    if (cols > 180) cols = 180;
    if (rows_n > 180) rows_n = 180;
    for (int r = 0; r < rows_n; ++r) {
        for (int c = (r & 1); c < cols; c += 2) {
            as_canvas_fill_rect(canvas, x + c * cell, y + r * cell, cell, cell, colors->checker_b);
        }
    }
    as_canvas_pop_clip(canvas);
}

static void draw_image_stage(RECT stage, const as_ql_content *content, const PreviewColors *colors)
{
    const BYTE *src = content->pixels;
    UINT sw = content->width, sh = content->height, sstride = content->stride;
    UINT frame_idx = 0;
    if (content->kind == AS_QL_IMAGE && content->frame_count > 1 && content->frames) {
        frame_idx = anim_frame_index % content->frame_count;
        src = content->frames[frame_idx].pixels;
    }
    if (!src || !sw || !sh) return;

    if (content->kind == AS_QL_IMAGE && rotation_quarter != 0) {
        uint64_t key = (displayed ? displayed->serial : 0) * 1024ull +
            (uint64_t)frame_idx * 4ull + (uint64_t)rotation_quarter;
        ensure_rotated_pixels(src, sw, sh, sstride, key);
        if (rotated_pixels) {
            src = rotated_pixels;
            sw = rotated_w;
            sh = rotated_h;
            sstride = rotated_stride;
        }
    }

    float pad = (float)dip(preview_window, 18);
    float allowed_w = (float)(stage.right - stage.left) - pad * 2.0f;
    float allowed_h = (float)(stage.bottom - stage.top) - pad * 2.0f;
    if (allowed_w < 20.0f) allowed_w = 20.0f;
    if (allowed_h < 20.0f) allowed_h = 20.0f;

    float fit = allowed_w / (float)sw;
    if (fit * (float)sh > allowed_h) fit = allowed_h / (float)sh;
    if (content->kind == AS_QL_IMAGE && fit > 2.0f) fit = 2.0f;

    float scale = view_zoom > 0.01f ? view_zoom : fit;
    float w = scale * (float)sw;
    float h = scale * (float)sh;
    float x = ((float)stage.left + (float)stage.right - w) * 0.5f + pan_x;
    float y = ((float)stage.top + (float)stage.bottom - h) * 0.5f + pan_y;

    BOOL rclip = as_canvas_push_rounded_clip(canvas, (float)stage.left + 1.0f, (float)stage.top + 1.0f,
        (float)(stage.right - stage.left) - 2.0f, (float)(stage.bottom - stage.top) - 2.0f,
        (float)dip(preview_window, 10));

    if (content->kind == AS_QL_IMAGE && content->has_alpha) {
        draw_checkerboard(x, y, w, h, colors);
    } else if (content->kind == AS_QL_PDF) {
        /* PDF 纸张柔和边框 */
        as_canvas_round_rect(canvas, x - 2.0f, y - 2.0f, w + 4.0f, h + 4.0f, 4.0f,
            hex_color(0xFFFFFF), colors->border, 1.0f);
    }

    as_canvas_draw_pbgra(canvas, src, sw, sh, sstride, x, y, w, h);
    if (rclip) as_canvas_pop_opacity(canvas);
}

/* ---------- 文本 / 代码高亮 / Markdown / 表格 ---------- */

static int text_columns(RECT stage)
{
    int gutter = (text_view_kind == AS_QL_TEXT_CODE) ? dip(preview_window, 56) : dip(preview_window, 24);
    int n = (stage.right - stage.left - gutter - dip(preview_window, 36)) / dip(preview_window, 8);
    if (n < 16) return 16;
    return n > 240 ? 240 : n;
}

static void prepare_text_rows(RECT stage, const wchar_t *text)
{
    int columns = (text_view_kind == AS_QL_TEXT_TABLE ||
        (text_view_kind == AS_QL_TEXT_MARKDOWN && !markdown_raw_mode)) ? 4096 : text_columns(stage);
    if (row_columns == columns && rows) return;
    reset_text_rows();
    int length = (int)wcslen(text);
    rows = malloc(((size_t)length + 2) * sizeof(*rows));
    row_block_comment = calloc((size_t)length + 2, sizeof(BOOL));
    row_md_fence = calloc((size_t)length + 2, sizeof(BOOL));
    if (!rows || !row_block_comment || !row_md_fence) {
        reset_text_rows();
        return;
    }
    row_columns = columns;
    rows[row_count++] = 0;

    if (columns == 4096) {
        /* 表格和 Markdown 排版视图按逻辑换行切分 */
        for (int pos = 0; pos < length;) {
            if (text[pos] == L'\r' || text[pos] == L'\n') {
                pos += (text[pos] == L'\r' && text[pos + 1] == L'\n') ? 2 : 1;
                rows[row_count++] = pos;
                continue;
            }
            ++pos;
        }
    } else {
        for (int pos = 0, col = 0; pos < length;) {
            wchar_t ch = text[pos];
            if (ch == L'\r' || ch == L'\n') {
                pos += (ch == L'\r' && text[pos + 1] == L'\n') ? 2 : 1;
                col = 0;
                rows[row_count++] = pos;
                continue;
            }
            int width = ch == L'\t' ? 4 - col % 4 : (ch >= 0x2e80 ? 2 : 1);
            if (col && col + width > columns) {
                col = 0;
                rows[row_count++] = pos;
                continue;
            }
            col += width;
            pos += (ch >= 0xd800 && ch <= 0xdbff && text[pos + 1] >= 0xdc00 && text[pos + 1] <= 0xdfff) ? 2 : 1;
        }
    }

    /* 预扫描跨行块注释状态与 Markdown 围栏代码块状态 */
    BOOL in_cmt = FALSE;
    BOOL in_fence = FALSE;
    AsQlToken dummy[64];
    AsQlMdLine md_dummy;
    for (int r = 0; r < row_count; ++r) {
        row_block_comment[r] = in_cmt;
        row_md_fence[r] = in_fence;
        const wchar_t *start = text + rows[r];
        size_t len = (r + 1 < row_count) ? (size_t)(rows[r + 1] - rows[r]) : wcslen(start);
        while (len && (start[len - 1] == L'\r' || start[len - 1] == L'\n')) --len;
        if (text_view_kind == AS_QL_TEXT_CODE && text_code_lang != AS_QL_LANG_NONE) {
            as_ql_tokenize_line(start, len, text_code_lang, &in_cmt, dummy, ARRAYSIZE(dummy));
        } else if (text_view_kind == AS_QL_TEXT_MARKDOWN) {
            as_ql_parse_markdown_line(start, len, &in_fence, &md_dummy);
        }
    }
}

static int visible_text_rows(RECT stage)
{
    int line_h = (text_view_kind == AS_QL_TEXT_TABLE) ? dip(preview_window, 28) :
        (text_view_kind == AS_QL_TEXT_MARKDOWN && !markdown_raw_mode) ? dip(preview_window, 26) :
        dip(preview_window, 20);
    int pad = (text_view_kind == AS_QL_TEXT_TABLE) ? dip(preview_window, 36) : dip(preview_window, 24);
    int count = (stage.bottom - stage.top - pad) / line_h;
    return count > 0 ? count : 1;
}

static AsColor token_color(uint8_t kind, const PreviewColors *colors)
{
    switch (kind) {
    case AS_QL_TOK_KEYWORD: return colors->tok_kw;
    case AS_QL_TOK_TYPE: return colors->tok_ty;
    case AS_QL_TOK_STRING: return colors->tok_str;
    case AS_QL_TOK_NUMBER: return colors->tok_num;
    case AS_QL_TOK_COMMENT: return colors->tok_cmt;
    case AS_QL_TOK_PREPROC: return colors->tok_pre;
    case AS_QL_TOK_KEY: return colors->tok_key;
    default: return colors->ink;
    }
}

static void draw_scrollbar(RECT stage, int top_y, int total, int shown, const PreviewColors *colors)
{
    if (total <= shown) return;
    float track = (float)(stage.bottom - top_y - dip(preview_window, 10));
    if (track < 20.0f) return;
    float thumb = track * (float)shown / (float)total;
    if (thumb < (float)dip(preview_window, 20)) thumb = (float)dip(preview_window, 20);
    float y = (float)top_y + (track - thumb) * (float)first_row / (float)(total - shown);
    as_canvas_round_rect(canvas, (float)(stage.right - dip(preview_window, 9)), y,
        (float)dip(preview_window, 4), thumb, 2.0f, colors->faint, colors->faint, 0.0f);
}

static void draw_table_preview(RECT stage, const wchar_t *text, const PreviewColors *colors)
{
    prepare_text_rows(stage, text);
    if (!rows || !row_count) return;

    int row_h = dip(preview_window, 28);
    int left = stage.left + dip(preview_window, 10);
    int right = stage.right - dip(preview_window, 16);
    int top = stage.top + dip(preview_window, 8);
    int shown = (stage.bottom - top - dip(preview_window, 8)) / row_h;
    if (shown < 1) shown = 1;
    int max_row = row_count - shown;
    if (max_row < 0) max_row = 0;
    if (first_row > max_row) first_row = max_row;

    /* 采样前 24 行估算最大列数 */
    wchar_t scratch[2048];
    const wchar_t *cells[16];
    int max_cols = 1;
    for (int r = 0; r < row_count && r < 24; ++r) {
        const wchar_t *start = text + rows[r];
        size_t len = (r + 1 < row_count) ? (size_t)(rows[r + 1] - rows[r]) : wcslen(start);
        int c = as_ql_parse_table_row(start, len, text_delimiter, scratch, ARRAYSIZE(scratch), cells, 12);
        if (c > max_cols) max_cols = c;
    }
    int col_w = (right - left) / max_cols;
    if (col_w < dip(preview_window, 80)) col_w = dip(preview_window, 80);

    as_canvas_push_clip(canvas, (float)left, (float)top, (float)(right - left), (float)(stage.bottom - top - dip(preview_window, 6)));
    for (int i = 0; i < shown && first_row + i < row_count; ++i) {
        int r = first_row + i;
        int y = top + i * row_h;
        BOOL is_header = (r == 0);
        if (is_header) {
            as_canvas_fill_rect(canvas, (float)left, (float)y, (float)(right - left), (float)row_h, colors->table_header);
        } else if (i & 1) {
            as_canvas_fill_rect(canvas, (float)left, (float)y, (float)(right - left), (float)row_h, colors->table_alt);
        }
        as_canvas_line(canvas, (float)left, (float)(y + row_h), (float)right, (float)(y + row_h), colors->divider, 1.0f);

        const wchar_t *start = text + rows[r];
        size_t len = (r + 1 < row_count) ? (size_t)(rows[r + 1] - rows[r]) : wcslen(start);
        int c = as_ql_parse_table_row(start, len, text_delimiter, scratch, ARRAYSIZE(scratch), cells, 12);
        for (int col = 0; col < c && left + col * col_w < right; ++col) {
            int cx = left + col * col_w;
            if (col > 0) {
                as_canvas_line(canvas, (float)cx, (float)y, (float)cx, (float)(y + row_h), colors->divider, 1.0f);
            }
            RECT cell_rc = { cx + dip(preview_window, 8), y, cx + col_w - dip(preview_window, 6), y + row_h };
            draw_label(cell_rc, cells[col], 12, is_header ? 600 : 400, is_header ? colors->ink : colors->secondary, AS_TEXT_ALIGN_LEFT);
        }
    }
    as_canvas_pop_clip(canvas);
    draw_scrollbar(stage, top, row_count, shown, colors);
}

static void draw_markdown_preview(RECT stage, const wchar_t *text, const PreviewColors *colors)
{
    prepare_text_rows(stage, text);
    if (!rows || !row_count) return;

    int line_h = dip(preview_window, 26);
    int left = stage.left + dip(preview_window, 26);
    int right = stage.right - dip(preview_window, 26);
    int top = stage.top + dip(preview_window, 14);
    int shown = visible_text_rows(stage);
    int max_row = row_count - shown;
    if (max_row < 0) max_row = 0;
    if (first_row > max_row) first_row = max_row;

    as_canvas_push_clip(canvas, (float)stage.left + 4.0f, (float)stage.top + 4.0f,
        (float)(stage.right - stage.left - 8), (float)(stage.bottom - stage.top - 8));

    for (int i = 0; i < shown && first_row + i < row_count; ++i) {
        int r = first_row + i;
        int y = top + i * line_h;
        const wchar_t *start = text + rows[r];
        size_t len = (r + 1 < row_count) ? (size_t)(rows[r + 1] - rows[r]) : wcslen(start);
        BOOL fence = row_md_fence[r];
        AsQlMdLine md;
        as_ql_parse_markdown_line(start, len, &fence, &md);

        if (md.kind == AS_QL_MD_BLANK) continue;
        if (md.kind == AS_QL_MD_RULE) {
            float ry = (float)(y + line_h / 2);
            as_canvas_line(canvas, (float)left, ry, (float)right, ry, colors->border, 1.2f);
            continue;
        }
        if (md.kind == AS_QL_MD_CODE) {
            as_canvas_fill_rect(canvas, (float)(left - dip(preview_window, 8)), (float)y,
                (float)(right - left + dip(preview_window, 16)), (float)line_h, colors->gutter_bg);
            AsTextStyle cs = { L"Consolas", (float)dip(preview_window, 13), 400, colors->tok_key, AS_TEXT_ALIGN_LEFT, TRUE };
            as_canvas_draw_text(canvas, (float)left, (float)y, (float)(right - left), (float)line_h, md.text, cs, FALSE);
            continue;
        }
        if (md.kind == AS_QL_MD_QUOTE) {
            as_canvas_round_rect(canvas, (float)left, (float)(y + dip(preview_window, 3)),
                (float)dip(preview_window, 3), (float)(line_h - dip(preview_window, 6)), 1.5f,
                colors->accent, colors->accent, 0.0f);
            draw_label((RECT){ left + dip(preview_window, 12), y, right, y + line_h },
                md.text, 13, 400, colors->secondary, AS_TEXT_ALIGN_LEFT);
            continue;
        }
        if (md.kind == AS_QL_MD_H1 || md.kind == AS_QL_MD_H2 || md.kind == AS_QL_MD_H3) {
            int sz = md.kind == AS_QL_MD_H1 ? 18 : md.kind == AS_QL_MD_H2 ? 16 : 14;
            draw_label((RECT){ left, y, right, y + line_h }, md.text, sz, 700, colors->ink, AS_TEXT_ALIGN_LEFT);
            if (md.kind == AS_QL_MD_H1) {
                as_canvas_line(canvas, (float)left, (float)(y + line_h - 1), (float)right, (float)(y + line_h - 1),
                    colors->divider, 1.0f);
            }
            continue;
        }
        if (md.kind == AS_QL_MD_BULLET || md.kind == AS_QL_MD_ORDERED) {
            int ix = left + dip(preview_window, 10 + md.indent * 14);
            draw_label((RECT){ ix, y, ix + dip(preview_window, 24), y + line_h }, md.prefix, 13, 600, colors->accent, AS_TEXT_ALIGN_LEFT);
            draw_label((RECT){ ix + dip(preview_window, 22), y, right, y + line_h }, md.text, 13, 400, colors->ink, AS_TEXT_ALIGN_LEFT);
            continue;
        }
        draw_label((RECT){ left, y, right, y + line_h }, md.text, 13, 400, colors->ink, AS_TEXT_ALIGN_LEFT);
    }

    as_canvas_pop_clip(canvas);
    draw_scrollbar(stage, top, row_count, shown, colors);
}

static void draw_text_preview(RECT stage, const wchar_t *text, const PreviewColors *colors)
{
    if (!text || !text[0]) {
        draw_label(stage, L"空白文本", 14, 400, colors->secondary, AS_TEXT_ALIGN_CENTER);
        return;
    }
    if (text_view_kind == AS_QL_TEXT_TABLE) {
        draw_table_preview(stage, text, colors);
        return;
    }
    if (text_view_kind == AS_QL_TEXT_MARKDOWN && !markdown_raw_mode) {
        draw_markdown_preview(stage, text, colors);
        return;
    }

    prepare_text_rows(stage, text);
    if (!rows) return;
    int shown = visible_text_rows(stage);
    int max_row = row_count - shown;
    if (max_row < 0) max_row = 0;
    if (first_row > max_row) first_row = max_row;

    BOOL show_gutter = (text_view_kind == AS_QL_TEXT_CODE);
    int gutter_w = show_gutter ? dip(preview_window, 46) : 0;
    int text_left = stage.left + gutter_w + dip(preview_window, 14);
    int line_h = dip(preview_window, 20);
    int top_y = stage.top + dip(preview_window, 12);

    if (show_gutter) {
        BOOL gclip = as_canvas_push_rounded_clip(canvas, (float)stage.left + 1.0f, (float)stage.top + 1.0f,
            (float)(stage.right - stage.left) - 2.0f, (float)(stage.bottom - stage.top) - 2.0f,
            (float)dip(preview_window, 10));
        as_canvas_fill_rect(canvas, (float)stage.left, (float)stage.top,
            (float)gutter_w, (float)(stage.bottom - stage.top), colors->gutter_bg);
        as_canvas_line(canvas, (float)(stage.left + gutter_w), (float)stage.top,
            (float)(stage.left + gutter_w), (float)stage.bottom, colors->divider, 1.0f);
        if (gclip) as_canvas_pop_opacity(canvas);
    }

    AsTextStyle base_style = { L"Consolas", (float)dip(preview_window, 13), 400, colors->ink, AS_TEXT_ALIGN_LEFT, FALSE };
    AsTextStyle num_style = { L"Consolas", (float)dip(preview_window, 11), 400, colors->faint, AS_TEXT_ALIGN_RIGHT, FALSE };

    as_canvas_push_clip(canvas, (float)stage.left + 2.0f, (float)stage.top + 2.0f,
        (float)(stage.right - stage.left - dip(preview_window, 16)), (float)(stage.bottom - stage.top - 4));

    for (int i = 0; i < shown && first_row + i < row_count; ++i) {
        int row = first_row + i;
        int y = top_y + i * line_h;

        if (show_gutter) {
            wchar_t ln[16];
            swprintf(ln, ARRAYSIZE(ln), L"%d", row + 1);
            as_canvas_draw_text(canvas, (float)(stage.left + dip(preview_window, 4)), (float)y,
                (float)(gutter_w - dip(preview_window, 12)), (float)line_h, ln, num_style, FALSE);
        }

        const wchar_t *start = text + rows[row];
        size_t length = (row + 1 < row_count) ? (size_t)(rows[row + 1] - rows[row]) : wcslen(start);
        while (length && (start[length - 1] == L'\r' || start[length - 1] == L'\n')) --length;

        wchar_t line[280];
        size_t used = 0;
        for (size_t j = 0; j < length && used + 4 < ARRAYSIZE(line); ++j) {
            if (start[j] != L'\t') line[used++] = start[j];
            else {
                int spaces = 4 - ((int)used % 4);
                while (spaces-- > 0) line[used++] = L' ';
            }
        }
        line[used] = 0;
        if (!used) continue;

        if (text_view_kind == AS_QL_TEXT_CODE && text_code_lang != AS_QL_LANG_NONE) {
            AsQlToken tokens[96];
            BOOL in_cmt = row_block_comment[row];
            int tok_n = as_ql_tokenize_line(line, used, text_code_lang, &in_cmt, tokens, ARRAYSIZE(tokens));
            float x = (float)text_left;
            for (int t = 0; t < tok_n && x < (float)(stage.right - dip(preview_window, 14)); ++t) {
                wchar_t seg[280];
                size_t slen = tokens[t].len < ARRAYSIZE(seg) - 1 ? tokens[t].len : ARRAYSIZE(seg) - 1;
                wmemcpy(seg, line + tokens[t].start, slen);
                seg[slen] = L'\0';
                AsTextStyle st = base_style;
                st.color = token_color(tokens[t].kind, colors);
                SIZE measured = { 0, 0 };
                as_visual_measure_text(seg, st, 4000.0f, (float)line_h, &measured);
                float seg_w = measured.cx > 0 ? (float)measured.cx : (float)(slen * dip(preview_window, 8));
                as_canvas_draw_text(canvas, x, (float)y, seg_w + 4.0f, (float)line_h, seg, st, FALSE);
                x += seg_w;
            }
        } else {
            as_canvas_draw_text(canvas, (float)text_left, (float)y,
                (float)(stage.right - text_left - dip(preview_window, 14)), (float)line_h, line, base_style, FALSE);
        }
    }

    as_canvas_pop_clip(canvas);
    draw_scrollbar(stage, top_y, row_count, shown, colors);
}

/* ---------- 字体样张舞台 ---------- */

static void draw_font_preview(RECT stage, const as_ql_content *content, const PreviewColors *colors)
{
    UINT w = (UINT)(stage.right - stage.left - 4);
    UINT h = (UINT)(stage.bottom - stage.top - 4);
    if (w < 64 || h < 64) return;
    uint64_t serial = displayed ? displayed->serial : 0;
    if (!font_cache_pixels || font_cache_w != w || font_cache_h != h ||
        font_cache_dark != colors->dark || font_cache_serial != serial) {
        clear_font_cache();
        UINT stride = 0;
        BYTE *px = as_ql_render_font_specimen(content, w, h, colors->dark, GetDpiForWindow(preview_window), &stride);
        if (px) {
            font_cache_pixels = px;
            font_cache_w = w;
            font_cache_h = h;
            font_cache_stride = stride;
            font_cache_dark = colors->dark;
            font_cache_serial = serial;
        }
    }
    if (font_cache_pixels) {
        BOOL fclip = as_canvas_push_rounded_clip(canvas, (float)stage.left + 2.0f, (float)stage.top + 2.0f,
            (float)w, (float)h, (float)dip(preview_window, 8));
        as_canvas_draw_pbgra(canvas, font_cache_pixels, font_cache_w, font_cache_h, font_cache_stride,
            (float)stage.left + 2.0f, (float)stage.top + 2.0f, (float)w, (float)h);
        if (fclip) as_canvas_pop_opacity(canvas);
    }
}

/* ---------- 音视频舞台与悬浮播控条 ---------- */

static void draw_media_controls(const PreviewLayout *boxes, const AsQlMediaState *st, BOOL dark_bar, const PreviewColors *colors)
{
    RECT bar = boxes->media_bar;
    if (bar.right <= bar.left || bar.bottom <= bar.top) return;

    AsColor bg = dark_bar ? hex_alpha(0x18181C, 218) : (colors->dark ? hex_alpha(0x2D2D34, 232) : hex_alpha(0xFFFFFF, 236));
    AsColor fg = dark_bar ? hex_color(0xFFFFFF) : colors->ink;
    AsColor sub = dark_bar ? hex_alpha(0xFFFFFF, 175) : colors->secondary;
    AsColor track_bg = dark_bar ? hex_alpha(0xFFFFFF, 56) : (colors->dark ? hex_alpha(0xFFFFFF, 40) : hex_alpha(0x000000, 28));

    as_canvas_round_rect(canvas, (float)bar.left, (float)bar.top, (float)(bar.right - bar.left),
        (float)(bar.bottom - bar.top), (float)dip(preview_window, 14), bg, colors->border, 1.0f);

    /* 播放 / 暂停按钮 */
    if (hover_button == BTN_MEDIA_PLAY) {
        as_canvas_fill_ellipse(canvas, (boxes->media_play.left + boxes->media_play.right) * 0.5f,
            (boxes->media_play.top + boxes->media_play.bottom) * 0.5f,
            (boxes->media_play.right - boxes->media_play.left) * 0.5f,
            (boxes->media_play.bottom - boxes->media_play.top) * 0.5f, colors->hover);
    }
    draw_glyph(boxes->media_play, st->playing ? 0xE769 : 0xE768, 14, fg);

    /* 当前时间与总时间 */
    wchar_t cur_str[24], dur_str[24];
    format_duration(cur_str, ARRAYSIZE(cur_str), st->position_ms);
    format_duration(dur_str, ARRAYSIZE(dur_str), st->duration_ms);
    RECT t_left = { boxes->media_play.right + dip(preview_window, 4), bar.top, boxes->media_seek.left - dip(preview_window, 6), bar.bottom };
    RECT t_right = { boxes->media_seek.right + dip(preview_window, 6), bar.top, boxes->media_mute.left - dip(preview_window, 4), bar.bottom };
    draw_label(t_left, cur_str, 11, 500, sub, AS_TEXT_ALIGN_RIGHT);
    draw_label(t_right, dur_str, 11, 500, sub, AS_TEXT_ALIGN_LEFT);

    /* 进度条轨道与滑块 */
    float sx = (float)boxes->media_seek.left;
    float sw = (float)(boxes->media_seek.right - boxes->media_seek.left);
    float sy = (boxes->media_seek.top + boxes->media_seek.bottom) * 0.5f;
    float th = (float)dip(preview_window, 4);
    float ratio = (st->duration_ms > 0) ? (float)((double)st->position_ms / (double)st->duration_ms) : 0.0f;
    if (ratio < 0.0f) ratio = 0.0f;
    if (ratio > 1.0f) ratio = 1.0f;
    if (sw > 10.0f) {
        as_canvas_round_rect(canvas, sx, sy - th * 0.5f, sw, th, th * 0.5f, track_bg, track_bg, 0.0f);
        if (ratio > 0.001f) {
            as_canvas_round_rect(canvas, sx, sy - th * 0.5f, sw * ratio, th, th * 0.5f,
                colors->accent, colors->accent, 0.0f);
        }
        float knob_r = (hover_button == BTN_MEDIA_SEEK || seeking_media) ? (float)dip(preview_window, 6) : (float)dip(preview_window, 5);
        as_canvas_fill_ellipse(canvas, sx + sw * ratio, sy, knob_r, knob_r, fg);
    }

    /* 静音按钮 */
    if (hover_button == BTN_MEDIA_MUTE) {
        as_canvas_fill_ellipse(canvas, (boxes->media_mute.left + boxes->media_mute.right) * 0.5f,
            (boxes->media_mute.top + boxes->media_mute.bottom) * 0.5f,
            (boxes->media_mute.right - boxes->media_mute.left) * 0.5f,
            (boxes->media_mute.bottom - boxes->media_mute.top) * 0.5f, colors->hover);
    }
    draw_glyph(boxes->media_mute, st->muted ? 0xE74F : 0xE767, 14, fg);
}

static void draw_info_card(RECT stage, const as_ql_content *content, const wchar_t *override_msg, const PreviewColors *colors)
{
    int sw = stage.right - stage.left;
    int sh = stage.bottom - stage.top;
    int icon_sz = dip(preview_window, 124);
    int gap = dip(preview_window, 24);
    int info_w = dip(preview_window, 280);
    int total_w = icon_sz + gap + info_w;
    if (total_w > sw - dip(preview_window, 32)) {
        info_w = sw - dip(preview_window, 32) - icon_sz - gap;
        if (info_w < dip(preview_window, 140)) info_w = dip(preview_window, 140);
        total_w = icon_sz + gap + info_w;
    }

    int start_x = stage.left + (sw - total_w) / 2;
    int mid_y = stage.top + sh / 2;

    /* 左侧缩略图或大图标卡片 */
    RECT icon_box = { start_x, mid_y - icon_sz / 2, start_x + icon_sz, mid_y + icon_sz / 2 };
    as_canvas_round_rect(canvas, (float)icon_box.left, (float)icon_box.top, (float)icon_sz, (float)icon_sz,
        (float)dip(preview_window, 16), colors->card, colors->border, 1.0f);
    if (content && content->thumb_pixels && content->thumb_width && content->thumb_height) {
        float max_d = (float)(icon_sz - dip(preview_window, 20));
        float sc = max_d / (float)content->thumb_width;
        if (sc * (float)content->thumb_height > max_d) sc = max_d / (float)content->thumb_height;
        float dw = sc * (float)content->thumb_width, dh = sc * (float)content->thumb_height;
        as_canvas_draw_pbgra(canvas, content->thumb_pixels, content->thumb_width, content->thumb_height,
            content->thumb_stride,
            (float)icon_box.left + ((float)icon_sz - dw) * 0.5f,
            (float)icon_box.top + ((float)icon_sz - dh) * 0.5f, dw, dh);
    } else {
        draw_glyph(icon_box, content && content->directory ? 0xE8B7 : 0xE7C3, 44, colors->accent);
    }

    /* 右侧 macOS 文件属性详情 */
    int tx = icon_box.right + gap;
    int ty = mid_y - dip(preview_window, 62);
    const wchar_t *name = current_zip_entry[0] ? path_filename(current_zip_entry) : path_filename(current_path);
    draw_label((RECT){ tx, ty, tx + info_w, ty + dip(preview_window, 26) }, name, 16, 700, colors->ink, AS_TEXT_ALIGN_LEFT);
    ty += dip(preview_window, 28);

    if (content && content->type_name[0]) {
        draw_label((RECT){ tx, ty, tx + info_w, ty + dip(preview_window, 20) }, content->type_name, 12, 500, colors->secondary, AS_TEXT_ALIGN_LEFT);
        ty += dip(preview_window, 22);
    }

    if (content && !content->directory) {
        wchar_t sz[40], line[96];
        format_file_size(sz, ARRAYSIZE(sz), content->file_size);
        swprintf(line, ARRAYSIZE(line), L"大小：%ls  (%llu 字节)", sz, (unsigned long long)content->file_size);
        draw_label((RECT){ tx, ty, tx + info_w, ty + dip(preview_window, 20) }, line, 12, 400, colors->secondary, AS_TEXT_ALIGN_LEFT);
        ty += dip(preview_window, 20);
    }

    if (content) {
        wchar_t mt[32], line[64];
        format_filetime(mt, ARRAYSIZE(mt), content->modified);
        if (mt[0]) {
            swprintf(line, ARRAYSIZE(line), L"修改时间：%ls", mt);
            draw_label((RECT){ tx, ty, tx + info_w, ty + dip(preview_window, 20) }, line, 12, 400, colors->secondary, AS_TEXT_ALIGN_LEFT);
            ty += dip(preview_window, 20);
        }
    }

    const wchar_t *msg = override_msg ? override_msg : (content && content->message ? content->message : L"此格式可用默认应用打开");
    draw_label((RECT){ tx, ty + dip(preview_window, 6), tx + info_w, ty + dip(preview_window, 28) },
        msg, 12, 400, colors->faint, AS_TEXT_ALIGN_LEFT);
}

static void draw_audio_stage(const PreviewLayout *boxes, const as_ql_content *content, const PreviewColors *colors)
{
    AsQlMediaState st;
    as_ql_media_get_state(media_player, &st);
    if (st.failed) {
        draw_info_card(boxes->stage, content, L"系统不支持直接播放此音频编码，请用默认应用打开", colors);
        return;
    }

    RECT stage = boxes->stage;
    int art_sz = dip(preview_window, 132);
    int cx = (stage.left + stage.right) / 2;
    int art_y = stage.top + dip(preview_window, 24);
    RECT art_rc = { cx - art_sz / 2, art_y, cx + art_sz / 2, art_y + art_sz };

    /* 封面卡片 */
    AsColor grad[2] = { hex_color(0xFF375F), hex_color(0x5E5CE6) };
    as_canvas_gradient_round_rect(canvas, (float)art_rc.left, (float)art_rc.top, (float)art_sz, (float)art_sz,
        (float)dip(preview_window, 18), grad, NULL, 2, (float)art_rc.left, (float)art_rc.top,
        (float)art_rc.right, (float)art_rc.bottom);
    if (content->thumb_pixels && content->thumb_width && content->thumb_height) {
        BOOL aclip = as_canvas_push_rounded_clip(canvas, (float)art_rc.left, (float)art_rc.top, (float)art_sz, (float)art_sz,
            (float)dip(preview_window, 18));
        as_canvas_draw_pbgra(canvas, content->thumb_pixels, content->thumb_width, content->thumb_height,
            content->thumb_stride, (float)art_rc.left, (float)art_rc.top, (float)art_sz, (float)art_sz);
        if (aclip) as_canvas_pop_opacity(canvas);
    } else {
        draw_glyph(art_rc, 0xE8D6, 48, hex_color(0xFFFFFF));
    }

    /* 12 频段音频律动柱 */
    int eq_w = dip(preview_window, 144);
    int eq_h = dip(preview_window, 28);
    int eq_x = cx - eq_w / 2;
    int eq_y = art_rc.bottom + dip(preview_window, 16);
    int bar_step = eq_w / 12;
    int bar_w = bar_step - dip(preview_window, 4);
    if (bar_w < 3) bar_w = 3;
    for (int i = 0; i < 12; ++i) {
        float lv = st.playing ? st.levels[i] : 0.08f;
        if (lv < 0.08f) lv = 0.08f;
        float bh = (float)eq_h * lv;
        as_canvas_round_rect(canvas, (float)(eq_x + i * bar_step), (float)(eq_y + eq_h) - bh,
            (float)bar_w, bh, (float)bar_w * 0.5f, colors->accent, colors->accent, 0.0f);
    }

    /* 音频技术参数 */
    if (st.ready && st.sample_rate) {
        wchar_t spec[64];
        swprintf(spec, ARRAYSIZE(spec), L"%.1f kHz  ·  %ls",
            (double)st.sample_rate / 1000.0, st.channels >= 2 ? L"立体声" : L"单声道");
        draw_label((RECT){ stage.left, eq_y + eq_h + dip(preview_window, 6), stage.right, eq_y + eq_h + dip(preview_window, 26) },
            spec, 11, 400, colors->secondary, AS_TEXT_ALIGN_CENTER);
    }

    if (st.ready) draw_media_controls(boxes, &st, FALSE, colors);
    else draw_label((RECT){ stage.left, boxes->media_bar.top, stage.right, boxes->media_bar.bottom },
        L"正在准备音频播放…", 12, 400, colors->secondary, AS_TEXT_ALIGN_CENTER);
}

static void draw_video_stage(const PreviewLayout *boxes, const as_ql_content *content, const PreviewColors *colors)
{
    AsQlMediaState st;
    as_ql_media_get_state(media_player, &st);
    if (st.failed) {
        draw_info_card(boxes->stage, content, L"系统不支持直接播放此视频编码，请用默认应用打开", colors);
        return;
    }

    RECT stage = boxes->stage;
    as_canvas_round_rect(canvas, (float)stage.left, (float)stage.top, (float)(stage.right - stage.left),
        (float)(stage.bottom - stage.top), (float)dip(preview_window, 10), colors->media_stage, colors->border, 1.0f);

    if (media_player) {
        as_ql_media_copy_frame(media_player, &video_frame_buf, &video_frame_cap,
            &video_frame_w, &video_frame_h, &video_frame_stride, &video_frame_seq);
    }

    const BYTE *frame = video_frame_buf ? video_frame_buf : content->thumb_pixels;
    UINT fw = video_frame_buf ? video_frame_w : content->thumb_width;
    UINT fh = video_frame_buf ? video_frame_h : content->thumb_height;
    UINT fstride = video_frame_buf ? video_frame_stride : content->thumb_stride;

    if (frame && fw && fh) {
        float aw = (float)(stage.right - stage.left - 8);
        float ah = (float)(stage.bottom - stage.top - 8);
        float sc = aw / (float)fw;
        if (sc * (float)fh > ah) sc = ah / (float)fh;
        float w = sc * (float)fw, h = sc * (float)fh;
        float x = ((float)stage.left + (float)stage.right - w) * 0.5f;
        float y = ((float)stage.top + (float)stage.bottom - h) * 0.5f;
        BOOL vclip = as_canvas_push_rounded_clip(canvas, (float)stage.left + 1.0f, (float)stage.top + 1.0f,
            (float)(stage.right - stage.left) - 2.0f, (float)(stage.bottom - stage.top) - 2.0f,
            (float)dip(preview_window, 10));
        as_canvas_draw_pbgra(canvas, frame, fw, fh, fstride, x, y, w, h);
        if (vclip) as_canvas_pop_opacity(canvas);
    } else {
        draw_label(stage, L"正在载入视频画面…", 13, 400, hex_color(0xB0B0B8), AS_TEXT_ALIGN_CENTER);
    }

    if (st.ready) draw_media_controls(boxes, &st, TRUE, colors);
}

/* ---------- 文件夹与压缩包列表 ---------- */

static int directory_rows(RECT stage)
{
    int count = (stage.bottom - stage.top - dip(preview_window, 48)) / dip(preview_window, 36);
    return count > 0 ? count : 1;
}

static RECT directory_row_rect(RECT stage, int index)
{
    int height = dip(preview_window, 36);
    int y = stage.top + dip(preview_window, 38) + index * height;
    return (RECT){ stage.left + dip(preview_window, 12), y, stage.right - dip(preview_window, 18), y + height };
}

static AsColor file_badge_color(const wchar_t *name, const PreviewColors *colors)
{
    as_ql_kind k = as_ql_classify_path(name);
    switch (k) {
    case AS_QL_IMAGE: return hex_color(0x34C759);
    case AS_QL_PDF: return hex_color(0xFF3B30);
    case AS_QL_AUDIO:
    case AS_QL_VIDEO: return hex_color(0xAF52DE);
    case AS_QL_ARCHIVE: return hex_color(0xFF9500);
    case AS_QL_TEXT: return hex_color(0x0A84FF);
    case AS_QL_FONT: return hex_color(0x5AC8FA);
    default: return colors->secondary;
    }
}

static void draw_directory_icon(int x, int y, const as_ql_directory_item *item, const PreviewColors *colors)
{
    HWND hwnd = preview_window;
    float r = (float)dip(hwnd, 3);
    if (item->directory) {
        as_canvas_round_rect(canvas, (float)x, (float)(y - dip(hwnd, 2)), (float)dip(hwnd, 10),
            (float)dip(hwnd, 6), r * 0.7f, hex_color(0x3898EC), hex_color(0x3898EC), 0.0f);
        as_canvas_round_rect(canvas, (float)x, (float)y, (float)dip(hwnd, 21), (float)dip(hwnd, 14),
            r, hex_color(0x5AC8FA), hex_alpha(0x000000, 24), 0.8f);
    } else {
        AsColor badge = file_badge_color(item->name, colors);
        as_canvas_round_rect(canvas, (float)(x + dip(hwnd, 3)), (float)(y - dip(hwnd, 2)),
            (float)dip(hwnd, 15), (float)dip(hwnd, 18), r, colors->card, colors->border, 1.0f);
        as_canvas_round_rect(canvas, (float)(x + dip(hwnd, 6)), (float)(y + dip(hwnd, 9)),
            (float)dip(hwnd, 9), (float)dip(hwnd, 3), 1.5f, badge, badge, 0.0f);
    }
}

static void draw_directory(RECT stage, const as_ql_content *content, const PreviewColors *colors)
{
    if (!content->item_count) {
        draw_label(stage, content->kind == AS_QL_ARCHIVE ? L"此压缩包为空" : L"此文件夹为空",
            14, 400, colors->secondary, AS_TEXT_ALIGN_CENTER);
        return;
    }
    HWND hwnd = preview_window;
    int left = stage.left + dip(hwnd, 14), right = stage.right - dip(hwnd, 20);
    int header_y = stage.top + dip(hwnd, 8), row_top = stage.top + dip(hwnd, 38);
    int height = dip(hwnd, 36), shown = directory_rows(stage);
    int extra_col = right - dip(hwnd, 196);
    int size_col = right - dip(hwnd, 88);
    int name_col = left + dip(hwnd, 34);
    BOOL show_extra = (right - left) > dip(hwnd, 460);
    int name_right = (show_extra ? extra_col : size_col) - dip(hwnd, 8);

    draw_label((RECT){ name_col, header_y, name_right, row_top },
        content->kind == AS_QL_ARCHIVE ? L"压缩包内路径（双击可预览）" : L"名称（双击进入或预览）",
        11, 600, colors->secondary, AS_TEXT_ALIGN_LEFT);
    if (show_extra) {
        draw_label((RECT){ extra_col, header_y, size_col - dip(hwnd, 8), row_top },
            content->kind == AS_QL_ARCHIVE ? L"压缩后" : L"修改时间", 11, 600, colors->secondary, AS_TEXT_ALIGN_RIGHT);
    }
    draw_label((RECT){ size_col, header_y, right, row_top }, L"大小", 11, 600, colors->secondary, AS_TEXT_ALIGN_RIGHT);
    as_canvas_line(canvas, (float)left, (float)row_top, (float)right, (float)row_top, colors->divider, 1.0f);

    int max_row = (int)content->item_count - shown;
    if (max_row < 0) max_row = 0;
    if (first_row > max_row) first_row = max_row;

    for (int i = 0; i < shown && (UINT)(first_row + i) < content->item_count; ++i) {
        int idx = first_row + i;
        const as_ql_directory_item *item = &content->items[idx];
        RECT row = directory_row_rect(stage, i);
        int y = row.top;
        BOOL is_sel = (idx == selected_row);
        BOOL is_hov = (idx == hover_row);
        if (is_sel || is_hov) {
            AsColor bg = is_sel ? hex_alpha(0x0A84FF, colors->dark ? 78 : 34) : colors->hover;
            as_canvas_round_rect(canvas, (float)row.left, (float)(y + 2), (float)(row.right - row.left),
                (float)(height - 4), (float)dip(hwnd, 6), bg, bg, 0.0f);
        }
        draw_directory_icon(left + dip(hwnd, 4), y + dip(hwnd, 11), item, colors);
        draw_label((RECT){ name_col, y, name_right, y + height }, item->name, 13, 400, colors->ink, AS_TEXT_ALIGN_LEFT);

        if (show_extra) {
            wchar_t extra[40] = L"";
            if (content->kind == AS_QL_ARCHIVE) {
                if (!item->directory && item->compressed_size > 0) format_file_size(extra, ARRAYSIZE(extra), item->compressed_size);
                else if (item->can_preview) lstrcpynW(extra, L"可预览", ARRAYSIZE(extra));
            } else {
                format_filetime(extra, ARRAYSIZE(extra), item->modified);
            }
            draw_label((RECT){ extra_col, y, size_col - dip(hwnd, 8), y + height }, extra, 11, 400, colors->faint, AS_TEXT_ALIGN_RIGHT);
        }

        wchar_t sz[40] = L"文件夹";
        if (!item->directory) format_file_size(sz, ARRAYSIZE(sz), item->file_size);
        draw_label((RECT){ size_col, y, right, y + height }, sz, 12, 400, colors->secondary, AS_TEXT_ALIGN_RIGHT);
    }

    draw_scrollbar(stage, row_top + dip(hwnd, 4), (int)content->item_count, shown, colors);
}

/* ---------- 标题栏副标题与底部元数据 ---------- */

static void build_subtitle(wchar_t *out, size_t cap, const as_ql_content *content)
{
    out[0] = L'\0';
    if (!content) return;
    if (content->kind == AS_QL_IMAGE) {
        if (content->frame_count > 1) {
            swprintf(out, cap, L"动态图像  ·  %u × %u  ·  %u 帧", content->source_width, content->source_height, content->frame_count);
        } else if (content->source_width && content->source_height) {
            swprintf(out, cap, L"%ls  ·  %u × %u", content->type_name[0] ? content->type_name : L"图像",
                content->source_width, content->source_height);
        }
    } else if (content->kind == AS_QL_PDF && content->page_count > 0) {
        swprintf(out, cap, L"PDF 文档  ·  第 %d 页，共 %d 页", requested_page + 1, content->page_count);
    } else if (content->kind == AS_QL_TEXT) {
        const wchar_t *lang = as_ql_lang_display_name(text_code_lang, current_zip_entry[0] ? current_zip_entry : current_path);
        if (row_count > 0) swprintf(out, cap, L"%ls  ·  %d 行", lang, row_count);
        else lstrcpynW(out, lang, (int)cap);
    } else if (content->kind == AS_QL_FONT) {
        swprintf(out, cap, L"字体  ·  %ls", content->font_family[0] ? content->font_family : L"TrueType / OpenType");
    } else if (content->kind == AS_QL_AUDIO || content->kind == AS_QL_VIDEO) {
        AsQlMediaState st;
        as_ql_media_get_state(media_player, &st);
        wchar_t dur[24] = L"";
        if (st.ready && st.duration_ms) format_duration(dur, ARRAYSIZE(dur), st.duration_ms);
        if (content->kind == AS_QL_VIDEO && st.ready && st.video_width && st.video_height) {
            swprintf(out, cap, L"视频  ·  %u × %u%ls%ls", st.video_width, st.video_height,
                dur[0] ? L"  ·  " : L"", dur);
        } else {
            swprintf(out, cap, L"%ls%ls%ls", content->kind == AS_QL_AUDIO ? L"音频" : L"视频",
                dur[0] ? L"  ·  " : L"", dur);
        }
    } else if (content->kind == AS_QL_DIRECTORY) {
        swprintf(out, cap, L"文件夹  ·  %u 个文件夹，%u 个文件", content->dir_folder_count, content->dir_file_count);
    } else if (content->kind == AS_QL_ARCHIVE) {
        swprintf(out, cap, L"ZIP 压缩包  ·  共 %u 项%ls", content->item_count, content->truncated ? L"以上" : L"");
    } else if (content->type_name[0]) {
        lstrcpynW(out, content->type_name, (int)cap);
    }
}

static void build_footer_metadata(wchar_t *out, size_t cap, const as_ql_content *content)
{
    if (toast_text[0]) {
        lstrcpynW(out, toast_text, (int)cap);
        return;
    }
    if (open_failed) {
        lstrcpynW(out, L"无法打开所选项目", (int)cap);
        return;
    }
    if (!content) {
        out[0] = L'\0';
        return;
    }
    wchar_t size_buf[48] = L"";
    if (content->kind == AS_QL_DIRECTORY) {
        wchar_t total_sz[32];
        format_file_size(total_sz, ARRAYSIZE(total_sz), content->total_dir_bytes);
        swprintf(size_buf, ARRAYSIZE(size_buf), L"%u 项%ls  ·  本层文件 %ls",
            content->item_count, content->truncated ? L"以上" : L"", total_sz);
    } else {
        format_file_size(size_buf, ARRAYSIZE(size_buf), content->file_size);
    }

    const wchar_t *suffix = content->truncated ?
        (content->directory || content->kind == AS_QL_ARCHIVE ? L"  ·  部分内容" : L"  ·  仅显示前 128 KB") : L"";
    wchar_t mt[32];
    format_filetime(mt, ARRAYSIZE(mt), content->modified);
    if (mt[0]) swprintf(out, cap, L"%ls  ·  修改于 %ls%ls", size_buf, mt, suffix);
    else swprintf(out, cap, L"%ls%ls", size_buf, suffix);
}

/* ---------- 整窗绘制 ---------- */

static BOOL paint_preview(HWND hwnd)
{
    PreviewColors colors = build_palette();
    if (!as_canvas_begin(canvas, colors.frame)) return FALSE;
    PreviewLayout boxes = compute_layout(hwnd);
    const as_ql_content *content = visible_content();

    /* 顶栏背景与底部分隔线 */
    as_canvas_fill_rect(canvas, 0.0f, 0.0f, (float)boxes.header.right, (float)boxes.header.bottom, colors.header);
    as_canvas_line(canvas, 0.0f, (float)boxes.header.bottom, (float)boxes.header.right, (float)boxes.header.bottom, colors.divider, 1.0f);

    /* 左侧 macOS 圆形控制按钮 & 返回按钮 */
    draw_mac_header_circles(&boxes, &colors);
    if (boxes.back.right > boxes.back.left) {
        draw_capsule_button(boxes.back, BTN_BACK, L"‹ 返回", &colors, FALSE, TRUE);
    }

    /* 中央标题 + 副标题 */
    const wchar_t *title_text = current_zip_entry[0] ? path_filename(current_zip_entry) : path_filename(current_path);
    draw_label(boxes.title, title_text, 14, 600, colors.ink, AS_TEXT_ALIGN_CENTER);
    wchar_t sub[128];
    build_subtitle(sub, ARRAYSIZE(sub), content);
    draw_label(boxes.subtitle, sub, 11, 400, colors.secondary, AS_TEXT_ALIGN_CENTER);

    /* 右侧上下文工具胶囊 */
    if (boxes.rotate.right > boxes.rotate.left) draw_icon_button(boxes.rotate, BTN_ROTATE, 0xE7AD, &colors, TRUE);
    if (boxes.zoom_out.right > boxes.zoom_out.left) draw_capsule_button(boxes.zoom_out, BTN_ZOOM_OUT, L"−", &colors, FALSE, TRUE);
    if (boxes.zoom_reset.right > boxes.zoom_reset.left) {
        wchar_t zlbl[16];
        if (view_zoom > 0.01f) swprintf(zlbl, ARRAYSIZE(zlbl), L"%d%%", (int)(view_zoom * 100.0f + 0.5f));
        else lstrcpynW(zlbl, L"适配", ARRAYSIZE(zlbl));
        draw_capsule_button(boxes.zoom_reset, BTN_ZOOM_RESET, zlbl, &colors, FALSE, TRUE);
    }
    if (boxes.zoom_in.right > boxes.zoom_in.left) draw_capsule_button(boxes.zoom_in, BTN_ZOOM_IN, L"+", &colors, FALSE, TRUE);
    if (boxes.md_toggle.right > boxes.md_toggle.left) {
        draw_capsule_button(boxes.md_toggle, BTN_MD_TOGGLE, markdown_raw_mode ? L"排版" : L"源码", &colors, FALSE, TRUE);
    }
    if (boxes.host_toggle.right > boxes.host_toggle.left) {
        draw_capsule_button(boxes.host_toggle, BTN_HOST_TOGGLE, shell_host ? L"纯文本" : L"原排版", &colors, FALSE, TRUE);
    }
    if (boxes.copy.right > boxes.copy.left) draw_icon_button(boxes.copy, BTN_COPY, 0xE8C8, &colors, TRUE);
    if (boxes.reveal.right > boxes.reveal.left) draw_icon_button(boxes.reveal, BTN_REVEAL, 0xE838, &colors, TRUE);

    wchar_t open_lbl[64];
    build_open_button_label(content, open_lbl, ARRAYSIZE(open_lbl));
    draw_capsule_button(boxes.open, BTN_OPEN, open_lbl, &colors, TRUE, !opening && !current_zip_entry[0]);

    /* 舞台容器 */
    RECT stage = boxes.stage;
    as_canvas_round_rect(canvas, (float)stage.left, (float)stage.top, (float)(stage.right - stage.left),
        (float)(stage.bottom - stage.top), (float)dip(hwnd, 10), colors.stage, colors.border, 1.0f);

    if (loading) {
        draw_label(stage, L"正在加载预览…", 14, 400, colors.secondary, AS_TEXT_ALIGN_CENTER);
    } else if (!content) {
        draw_info_card(stage, NULL, L"无法读取此文件", &colors);
    } else if (content->kind == AS_QL_AUDIO) {
        draw_audio_stage(&boxes, content, &colors);
    } else if (content->kind == AS_QL_VIDEO) {
        draw_video_stage(&boxes, content, &colors);
    } else if (content->kind == AS_QL_FONT) {
        draw_font_preview(stage, content, &colors);
    } else if (content->pixels && content->width && content->height) {
        draw_image_stage(stage, content, &colors);
    } else if (content->kind == AS_QL_TEXT) {
        draw_text_preview(stage, content->text, &colors);
    } else if (content->kind == AS_QL_DIRECTORY || content->kind == AS_QL_ARCHIVE) {
        draw_directory(stage, content, &colors);
    } else {
        draw_info_card(stage, content, NULL, &colors);
    }

    /* PDF 底部悬浮胶囊翻页条 */
    if (content && content->page_count > 0 && boxes.page_pill.right > boxes.page_pill.left) {
        RECT p = boxes.page_pill;
        AsColor pbg = colors.dark ? hex_alpha(0x28282E, 232) : hex_alpha(0xFFFFFF, 238);
        as_canvas_round_rect(canvas, (float)p.left, (float)p.top, (float)(p.right - p.left),
            (float)(p.bottom - p.top), (float)dip(hwnd, 16), pbg, colors.border, 1.0f);
        draw_capsule_button(boxes.prev_page, BTN_PREV_PAGE, L"‹", &colors, FALSE, requested_page > 0);
        draw_capsule_button(boxes.next_page, BTN_NEXT_PAGE, L"›", &colors, FALSE, requested_page + 1 < content->page_count);
        RECT cnt_rc = { boxes.prev_page.right, p.top, boxes.next_page.left, p.bottom };
        wchar_t cnt[32];
        swprintf(cnt, ARRAYSIZE(cnt), L"%d / %d", requested_page + 1, content->page_count);
        draw_label(cnt_rc, cnt, 12, 600, colors.ink, AS_TEXT_ALIGN_CENTER);
    }

    /* 动图底部悬浮胶囊 */
    if (content && content->kind == AS_QL_IMAGE && content->frame_count > 1 && boxes.anim_pill.right > boxes.anim_pill.left) {
        RECT ap = boxes.anim_pill;
        AsColor pbg = colors.dark ? hex_alpha(0x222228, 224) : hex_alpha(0xFFFFFF, 234);
        as_canvas_round_rect(canvas, (float)ap.left, (float)ap.top, (float)(ap.right - ap.left),
            (float)(ap.bottom - ap.top), (float)dip(hwnd, 14), pbg, colors.border, 1.0f);
        wchar_t albl[32];
        swprintf(albl, ARRAYSIZE(albl), L"%ls  %u / %u", anim_paused ? L"▶" : L"❚❚",
            (anim_frame_index % content->frame_count) + 1, content->frame_count);
        draw_label(ap, albl, 11, 600, colors.ink, AS_TEXT_ALIGN_CENTER);
    }

    /* 底栏状态信息 + 快捷键提示 */
    wchar_t info[160];
    build_footer_metadata(info, ARRAYSIZE(info), content);
    RECT footer_l = boxes.footer;
    RECT footer_r = boxes.footer;
    int hint_w = dip(hwnd, 220);
    if (footer_l.right - footer_l.left > dip(hwnd, 480)) {
        footer_l.right -= hint_w;
        footer_r.left = footer_l.right;
        const wchar_t *hint = (content && (content->kind == AS_QL_AUDIO || content->kind == AS_QL_VIDEO)) ?
            L"P 播放/暂停  ·  F 全屏  ·  Esc 关闭" :
            (content && content->kind == AS_QL_IMAGE) ? L"R 旋转  ·  +/- 缩放  ·  F 全屏" :
            L"Enter 打开  ·  F 全屏  ·  Esc 关闭";
        draw_label(footer_r, hint, 11, 400, colors.faint, AS_TEXT_ALIGN_RIGHT);
    }
    draw_label(footer_l, info, 11, 400, toast_text[0] ? colors.accent : colors.secondary, AS_TEXT_ALIGN_LEFT);

    return as_canvas_end(canvas);
}

static BOOL present_preview(HWND hwnd, HDC destination)
{
    RECT client;
    if (!GetClientRect(hwnd, &client) || client.right <= 0 || client.bottom <= 0) return FALSE;
    if (!canvas || canvas_size.cx != client.right || canvas_size.cy != client.bottom) {
        as_canvas_destroy(canvas);
        canvas = as_canvas_create_offscreen(client.right, client.bottom);
        canvas_size = (SIZE){ client.right, client.bottom };
    }
    return canvas && paint_preview(hwnd) && as_canvas_blit(canvas, destination);
}

/* ---------- 交互动作 ---------- */

static int button_at(HWND hwnd, POINT pt)
{
    PreviewLayout b = compute_layout(hwnd);
    if (PtInRect(&b.close, pt)) return BTN_CLOSE;
    if (PtInRect(&b.fullscreen, pt)) return BTN_FULLSCREEN;
    if (b.back.right > b.back.left && PtInRect(&b.back, pt)) return BTN_BACK;
    if (PtInRect(&b.open, pt)) return BTN_OPEN;
    if (b.reveal.right > b.reveal.left && PtInRect(&b.reveal, pt)) return BTN_REVEAL;
    if (b.copy.right > b.copy.left && PtInRect(&b.copy, pt)) return BTN_COPY;
    if (b.md_toggle.right > b.md_toggle.left && PtInRect(&b.md_toggle, pt)) return BTN_MD_TOGGLE;
    if (b.host_toggle.right > b.host_toggle.left && PtInRect(&b.host_toggle, pt)) return BTN_HOST_TOGGLE;
    if (b.rotate.right > b.rotate.left && PtInRect(&b.rotate, pt)) return BTN_ROTATE;
    if (b.zoom_out.right > b.zoom_out.left && PtInRect(&b.zoom_out, pt)) return BTN_ZOOM_OUT;
    if (b.zoom_reset.right > b.zoom_reset.left && PtInRect(&b.zoom_reset, pt)) return BTN_ZOOM_RESET;
    if (b.zoom_in.right > b.zoom_in.left && PtInRect(&b.zoom_in, pt)) return BTN_ZOOM_IN;
    if (b.prev_page.right > b.prev_page.left && PtInRect(&b.prev_page, pt)) return BTN_PREV_PAGE;
    if (b.next_page.right > b.next_page.left && PtInRect(&b.next_page, pt)) return BTN_NEXT_PAGE;
    if (b.media_play.right > b.media_play.left && PtInRect(&b.media_play, pt)) return BTN_MEDIA_PLAY;
    if (b.media_mute.right > b.media_mute.left && PtInRect(&b.media_mute, pt)) return BTN_MEDIA_MUTE;
    if (b.media_seek.right > b.media_seek.left && PtInRect(&b.media_seek, pt)) return BTN_MEDIA_SEEK;
    if (b.anim_pill.right > b.anim_pill.left && PtInRect(&b.anim_pill, pt)) return BTN_ANIM_PLAY;
    return BTN_NONE;
}

static int directory_item_at(HWND hwnd, POINT pt)
{
    const as_ql_content *content = visible_content();
    if (!content || (content->kind != AS_QL_DIRECTORY && content->kind != AS_QL_ARCHIVE) || loading) return -1;
    RECT stage = compute_layout(hwnd).stage;
    for (int i = 0, count = directory_rows(stage); i < count && (UINT)(first_row + i) < content->item_count; ++i) {
        RECT row = directory_row_rect(stage, i);
        if (PtInRect(&row, pt)) return first_row + i;
    }
    return -1;
}

static void open_preview_path(const wchar_t *path)
{
    if (!path || opening || !preview_window) return;
    opening = as_launcher_open_file_async(preview_window, ql_open_result, path);
    open_failed = !opening;
    InvalidateRect(preview_window, NULL, FALSE);
}

static void copy_current_content(HWND hwnd)
{
    const as_ql_content *content = visible_content();
    if (!hwnd || !content) return;
    if (!OpenClipboard(hwnd)) return;
    EmptyClipboard();

    BOOL copied = FALSE;
    if (content->kind == AS_QL_TEXT && content->text) {
        size_t bytes = (wcslen(content->text) + 1) * sizeof(wchar_t);
        HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
        if (mem) {
            void *dst = GlobalLock(mem);
            if (dst) {
                memcpy(dst, content->text, bytes);
                GlobalUnlock(mem);
                copied = SetClipboardData(CF_UNICODETEXT, mem) != NULL;
            }
            if (!copied) GlobalFree(mem);
        }
    } else if (content->pixels && content->width && content->height) {
        UINT w = content->width, h = content->height, stride = content->stride;
        size_t img_bytes = (size_t)w * h * 4;
        HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, sizeof(BITMAPINFOHEADER) + img_bytes);
        if (mem) {
            BYTE *dst = GlobalLock(mem);
            if (dst) {
                BITMAPINFOHEADER *bih = (BITMAPINFOHEADER *)dst;
                memset(bih, 0, sizeof(*bih));
                bih->biSize = sizeof(*bih);
                bih->biWidth = (LONG)w;
                bih->biHeight = (LONG)h; /* bottom-up */
                bih->biPlanes = 1;
                bih->biBitCount = 32;
                bih->biCompression = BI_RGB;
                BYTE *bits = dst + sizeof(BITMAPINFOHEADER);
                for (UINT y = 0; y < h; ++y) {
                    memcpy(bits + (size_t)(h - 1 - y) * w * 4, content->pixels + (size_t)y * stride, w * 4);
                }
                GlobalUnlock(mem);
                copied = SetClipboardData(CF_DIB, mem) != NULL;
            }
            if (!copied) GlobalFree(mem);
        }
    } else if (current_path) {
        size_t bytes = (wcslen(current_path) + 1) * sizeof(wchar_t);
        HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
        if (mem) {
            void *dst = GlobalLock(mem);
            if (dst) {
                memcpy(dst, current_path, bytes);
                GlobalUnlock(mem);
                copied = SetClipboardData(CF_UNICODETEXT, mem) != NULL;
            }
            if (!copied) GlobalFree(mem);
        }
    }
    CloseClipboard();
    if (copied) show_toast(hwnd, L"已复制到剪贴板");
}

static void adjust_zoom(HWND hwnd, float factor)
{
    const as_ql_content *content = visible_content();
    if (!has_zoom_controls(content)) return;
    if (view_zoom <= 0.01f) {
        PreviewLayout b = compute_layout(hwnd);
        float aw = (float)(b.stage.right - b.stage.left - dip(hwnd, 36));
        float ah = (float)(b.stage.bottom - b.stage.top - dip(hwnd, 36));
        float fit = aw / (float)content->width;
        if (fit * (float)content->height > ah) fit = ah / (float)content->height;
        view_zoom = fit;
    }
    view_zoom *= factor;
    if (view_zoom < 0.25f) view_zoom = 0.25f;
    if (view_zoom > 8.0f) view_zoom = 8.0f;
    InvalidateRect(hwnd, NULL, FALSE);
}

static void reset_or_toggle_zoom(HWND hwnd)
{
    const as_ql_content *content = visible_content();
    if (!has_zoom_controls(content)) return;
    if (view_zoom > 0.01f) {
        view_zoom = 0.0f;
        pan_x = pan_y = 0.0f;
    } else {
        view_zoom = 1.0f;
        pan_x = pan_y = 0.0f;
    }
    InvalidateRect(hwnd, NULL, FALSE);
}

static void navigate_into_path(HWND hwnd, const wchar_t *next_path, const wchar_t *zip_entry)
{
    if (!hwnd || !next_path || !next_path[0]) return;
    if (zip_entry && zip_entry[0]) {
        lstrcpynW(current_zip_entry, zip_entry, ARRAYSIZE(current_zip_entry));
    } else {
        if (current_path && nav_depth < k_max_nav_stack) {
            size_t n = (wcslen(current_path) + 1) * sizeof(wchar_t);
            wchar_t *saved = malloc(n);
            if (saved) {
                memcpy(saved, current_path, n);
                nav_stack[nav_depth++] = saved;
            }
        }
        size_t n = (wcslen(next_path) + 1) * sizeof(wchar_t);
        wchar_t *copy = malloc(n);
        if (!copy) return;
        memcpy(copy, next_path, n);
        free(current_path);
        current_path = copy;
        current_zip_entry[0] = L'\0';
    }

    stop_media();
    stop_shell_host(hwnd);
    stop_anim_timer(hwnd);
    clear_font_cache();
    reset_view_transform();
    reset_text_rows();
    hover_row = selected_row = -1;
    open_failed = FALSE;
    free_job(displayed);
    displayed = NULL;
    request_decode(hwnd, 0, current_zip_entry[0] ? current_zip_entry : NULL);
}

static BOOL navigate_back(HWND hwnd)
{
    if (!hwnd) return FALSE;
    if (current_zip_entry[0]) {
        current_zip_entry[0] = L'\0';
        stop_media();
        stop_anim_timer(hwnd);
        clear_font_cache();
        reset_view_transform();
        reset_text_rows();
        hover_row = selected_row = -1;
        free_job(displayed);
        displayed = NULL;
        request_decode(hwnd, 0, NULL);
        return TRUE;
    }
    if (nav_depth <= 0) return FALSE;
    wchar_t *prev = nav_stack[--nav_depth];
    nav_stack[nav_depth] = NULL;
    free(current_path);
    current_path = prev;
    stop_media();
    stop_shell_host(hwnd);
    stop_anim_timer(hwnd);
    clear_font_cache();
    reset_view_transform();
    reset_text_rows();
    hover_row = selected_row = -1;
    free_job(displayed);
    displayed = NULL;
    request_decode(hwnd, 0, NULL);
    return TRUE;
}

static void activate_directory_item(HWND hwnd, int index)
{
    const as_ql_content *content = visible_content();
    if (index < 0 || !content || (UINT)index >= content->item_count || !current_path) return;
    const as_ql_directory_item *item = &content->items[index];

    if (content->kind == AS_QL_ARCHIVE) {
        if (item->can_preview) {
            navigate_into_path(hwnd, current_path, item->name);
        } else {
            show_toast(hwnd, L"此压缩包条目暂不支持直接预览");
        }
        return;
    }

    if (wcspbrk(item->name, L"\\/")) return;
    size_t parent = wcslen(current_path), child = wcslen(item->name);
    wchar_t *child_path = malloc((parent + child + 2) * sizeof(wchar_t));
    if (!child_path) return;
    wmemcpy(child_path, current_path, parent);
    if (child_path[parent - 1] != L'\\' && child_path[parent - 1] != L'/') child_path[parent++] = L'\\';
    wmemcpy(child_path + parent, item->name, child + 1);
    navigate_into_path(hwnd, child_path, NULL);
    free(child_path);
}

static void turn_page(HWND hwnd, int step)
{
    const as_ql_content *content = visible_content();
    if (!content || content->page_count <= 0) return;
    int page = requested_page + step;
    if (page >= 0 && page < content->page_count) request_decode(hwnd, page, NULL);
}

static void seek_media_at_x(HWND hwnd, int x)
{
    if (!media_player) return;
    AsQlMediaState st;
    as_ql_media_get_state(media_player, &st);
    if (!st.ready || !st.duration_ms) return;
    RECT s = compute_layout(hwnd).media_seek;
    if (s.right <= s.left) return;
    float t = (float)(x - s.left) / (float)(s.right - s.left);
    if (t < 0.0f) t = 0.0f;
    if (t > 1.0f) t = 1.0f;
    as_ql_media_seek(media_player, (uint64_t)((double)st.duration_ms * (double)t));
}

static void scroll_stage(HWND hwnd, short delta, BOOL ctrl_down)
{
    const as_ql_content *content = visible_content();
    if (!content) return;
    if (ctrl_down && has_zoom_controls(content)) {
        adjust_zoom(hwnd, delta > 0 ? 1.18f : (1.0f / 1.18f));
        return;
    }
    wheel_remainder += delta;
    int ticks = wheel_remainder / WHEEL_DELTA;
    wheel_remainder %= WHEEL_DELTA;
    if (!ticks) return;

    if (content->kind == AS_QL_PDF) {
        turn_page(hwnd, ticks < 0 ? 1 : -1);
    } else if (content->kind == AS_QL_IMAGE) {
        adjust_zoom(hwnd, ticks > 0 ? 1.15f : (1.0f / 1.15f));
    } else if (content->kind == AS_QL_TEXT || content->kind == AS_QL_DIRECTORY || content->kind == AS_QL_ARCHIVE) {
        RECT stage = compute_layout(hwnd).stage;
        int end = (content->kind != AS_QL_TEXT) ?
            (int)content->item_count - directory_rows(stage) :
            row_count - visible_text_rows(stage);
        int row = first_row - ticks * 3;
        if (row < 0 || end <= 0) row = 0;
        else if (row > end) row = end;
        if (row != first_row) {
            first_row = row;
            hover_row = -1;
            InvalidateRect(hwnd, NULL, FALSE);
        }
    }
}

/* ---------- 窗口生命周期与消息处理 ---------- */

static void sync_active_caps(void)
{
    LONG caps = 0;
    const as_ql_content *c = visible_content();
    if (has_zoom_controls(c)) caps |= AS_QL_CAP_ZOOM;
    if (c && c->kind == AS_QL_IMAGE && c->pixels) caps |= AS_QL_CAP_ROTATE;
    if (media_player || (c && c->kind == AS_QL_IMAGE && c->frame_count > 1)) caps |= AS_QL_CAP_PLAY;
    if (nav_depth > 0 || current_zip_entry[0]) caps |= AS_QL_CAP_BACK;
    InterlockedExchange(&preview_caps, caps);
}

static void destroy_preview(void)
{
    InterlockedExchangePointer(&preview_source, NULL);
    InterlockedExchange(&preview_caps, 0);
    HWND old_hwnd = preview_window;
    preview_window = NULL;

    AcquireSRWLockExclusive(&jobs_lock);
    result_window = NULL;
    ++latest_serial;
    free_job(waiting_job);
    free_job(finished_job);
    waiting_job = finished_job = NULL;
    ReleaseSRWLockExclusive(&jobs_lock);

    stop_media();
    stop_shell_host(old_hwnd);
    stop_anim_timer(old_hwnd);
    if (old_hwnd) KillTimer(old_hwnd, k_timer_toast);
    clear_nav_stack();
    clear_rotated_cache();
    clear_font_cache();
    as_canvas_destroy(canvas);
    canvas = NULL;
    free_job(displayed);
    displayed = NULL;
    free(current_path);
    current_path = NULL;
    current_zip_entry[0] = L'\0';
    reset_text_rows();
    loading = FALSE;
    hover_button = BTN_NONE;
    hover_row = selected_row = -1;
    opening = open_failed = FALSE;
    fullscreen_mode = user_resized = FALSE;
    markdown_raw_mode = FALSE;
    toast_text[0] = L'\0';
}

static LRESULT hit_test_frame(HWND hwnd, LPARAM lp)
{
    POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
    ScreenToClient(hwnd, &pt);
    RECT rc;
    GetClientRect(hwnd, &rc);

    if (!fullscreen_mode) {
        int b = dip(hwnd, 6);
        BOOL l = pt.x < b, r = pt.x >= rc.right - b;
        BOOL t = pt.y < b, bt = pt.y >= rc.bottom - b;
        if (t && l) return HTTOPLEFT;
        if (t && r) return HTTOPRIGHT;
        if (bt && l) return HTBOTTOMLEFT;
        if (bt && r) return HTBOTTOMRIGHT;
        if (l) return HTLEFT;
        if (r) return HTRIGHT;
        if (t) return HTTOP;
        if (bt) return HTBOTTOM;
    }

    if (pt.y < dip(hwnd, 48) && button_at(hwnd, pt) == BTN_NONE) return HTCAPTION;
    return HTCLIENT;
}

static LRESULT CALLBACK preview_proc(HWND hwnd, UINT message, WPARAM wp, LPARAM lp)
{
    switch (message) {
    case WM_NCCALCSIZE:
        return 0;
    case WM_GETMINMAXINFO: {
        MINMAXINFO *mmi = (MINMAXINFO *)lp;
        mmi->ptMinTrackSize.x = dip(hwnd, 440);
        mmi->ptMinTrackSize.y = dip(hwnd, 300);
        return 0;
    }
    case WM_NCHITTEST:
        return hit_test_frame(hwnd, lp);
    case WM_NCLBUTTONDBLCLK:
        if (wp == HTCAPTION) {
            toggle_fullscreen(hwnd);
            return 0;
        }
        break;
    case WM_EXITSIZEMOVE:
        if (!fullscreen_mode) user_resized = TRUE;
        return 0;
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        if (hwnd == preview_window && !present_preview(hwnd, dc)) {
            RECT client;
            GetClientRect(hwnd, &client);
            FillRect(dc, &client, GetSysColorBrush(COLOR_WINDOW));
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_PRINTCLIENT:
        if (hwnd == preview_window) present_preview(hwnd, (HDC)wp);
        return 0;
    case WM_SIZE:
        if (shell_host) as_ql_host_resize(shell_host, compute_layout(hwnd).stage);
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    case WM_DPICHANGED: {
        const RECT *suggested = (const RECT *)lp;
        SetWindowPos(hwnd, NULL, suggested->left, suggested->top, suggested->right - suggested->left,
            suggested->bottom - suggested->top, SWP_NOZORDER | SWP_NOACTIVATE);
        clear_font_cache();
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    }
    case WM_TIMER:
        if (wp == k_timer_anim) {
            const as_ql_content *c = visible_content();
            if (c && c->kind == AS_QL_IMAGE && c->frame_count > 1 && !anim_paused) {
                anim_frame_index = (anim_frame_index + 1) % c->frame_count;
                clear_rotated_cache();
                arm_anim_timer(hwnd);
                InvalidateRect(hwnd, NULL, FALSE);
            } else {
                KillTimer(hwnd, k_timer_anim);
            }
            return 0;
        }
        if (wp == k_timer_toast) {
            KillTimer(hwnd, k_timer_toast);
            toast_text[0] = L'\0';
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }
        if (wp == k_timer_shell_host) {
            KillTimer(hwnd, k_timer_shell_host);
            const as_ql_content *c = visible_content();
            if (!shell_host && !shell_host_user_plain && c && c->prefer_shell_preview &&
                current_path && !current_zip_entry[0] && IsWindowVisible(hwnd)) {
                shell_host = as_ql_host_create(hwnd, compute_layout(hwnd).stage, current_path, as_quick_look_source());
                InvalidateRect(hwnd, NULL, FALSE);
            }
            return 0;
        }
        break;
    case WM_MOUSEMOVE: {
        TRACKMOUSEEVENT tracker = { sizeof(tracker), TME_LEAVE, hwnd, 0 };
        TrackMouseEvent(&tracker);
        POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        if (seeking_media) {
            seek_media_at_x(hwnd, pt.x);
            return 0;
        }
        if (panning) {
            pan_x = pan_start_x + (float)(pt.x - pan_anchor.x);
            pan_y = pan_start_y + (float)(pt.y - pan_anchor.y);
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }
        int hit = button_at(hwnd, pt);
        int row = directory_item_at(hwnd, pt);
        if (hover_button != hit || hover_row != row) {
            hover_button = hit;
            hover_row = row;
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
    case WM_NCMOUSELEAVE:
        if (hover_button != BTN_NONE || hover_row >= 0) {
            hover_button = BTN_NONE;
            hover_row = -1;
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;
    case WM_LBUTTONDOWN: {
        POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        int hit = button_at(hwnd, pt);
        if (hit == BTN_MEDIA_SEEK) {
            seeking_media = TRUE;
            SetCapture(hwnd);
            seek_media_at_x(hwnd, pt.x);
            return 0;
        }
        const as_ql_content *content = visible_content();
        RECT stage = compute_layout(hwnd).stage;
        if (hit == BTN_NONE && has_zoom_controls(content) && view_zoom > 0.01f && PtInRect(&stage, pt)) {
            panning = TRUE;
            pan_anchor = pt;
            pan_start_x = pan_x;
            pan_start_y = pan_y;
            SetCapture(hwnd);
            return 0;
        }
        return 0;
    }
    case WM_LBUTTONUP: {
        POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        if (seeking_media) {
            seeking_media = FALSE;
            ReleaseCapture();
            return 0;
        }
        if (panning) {
            panning = FALSE;
            ReleaseCapture();
            return 0;
        }
        int hit = button_at(hwnd, pt);
        switch (hit) {
        case BTN_CLOSE: as_quick_look_close(); return 0;
        case BTN_FULLSCREEN: toggle_fullscreen(hwnd); return 0;
        case BTN_BACK: navigate_back(hwnd); return 0;
        case BTN_OPEN: if (!current_zip_entry[0]) as_quick_look_open_file(); return 0;
        case BTN_REVEAL:
            if (current_path && !current_zip_entry[0]) as_launcher_reveal_in_explorer(current_path);
            return 0;
        case BTN_COPY: copy_current_content(hwnd); return 0;
        case BTN_MD_TOGGLE:
            markdown_raw_mode = !markdown_raw_mode;
            reset_text_rows();
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        case BTN_HOST_TOGGLE:
            if (shell_host) {
                shell_host_user_plain = TRUE;
                stop_shell_host(hwnd);
            } else if (current_path && !current_zip_entry[0]) {
                shell_host_user_plain = FALSE;
                shell_host = as_ql_host_create(hwnd, compute_layout(hwnd).stage, current_path, as_quick_look_source());
                if (!shell_host) show_toast(hwnd, L"系统原排版暂不可用，已保持原生预览");
            }
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        case BTN_ROTATE:
            rotation_quarter = (rotation_quarter + 1) & 3;
            clear_rotated_cache();
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        case BTN_ZOOM_OUT: adjust_zoom(hwnd, 1.0f / 1.25f); return 0;
        case BTN_ZOOM_RESET: reset_or_toggle_zoom(hwnd); return 0;
        case BTN_ZOOM_IN: adjust_zoom(hwnd, 1.25f); return 0;
        case BTN_PREV_PAGE: turn_page(hwnd, -1); return 0;
        case BTN_NEXT_PAGE: turn_page(hwnd, 1); return 0;
        case BTN_MEDIA_PLAY:
            if (media_player) as_ql_media_toggle_play(media_player);
            return 0;
        case BTN_MEDIA_MUTE:
            if (media_player) {
                AsQlMediaState st;
                as_ql_media_get_state(media_player, &st);
                as_ql_media_set_muted(media_player, !st.muted);
                InvalidateRect(hwnd, NULL, FALSE);
            }
            return 0;
        case BTN_ANIM_PLAY:
            anim_paused = !anim_paused;
            arm_anim_timer(hwnd);
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        default: {
            const as_ql_content *content = visible_content();
            if (content && content->kind == AS_QL_VIDEO && media_player) {
                RECT stage = compute_layout(hwnd).stage;
                if (PtInRect(&stage, pt)) {
                    as_ql_media_toggle_play(media_player);
                    return 0;
                }
            }
            int row = directory_item_at(hwnd, pt);
            if (row >= 0) {
                selected_row = row;
                InvalidateRect(hwnd, NULL, FALSE);
            }
            return 0;
        }
        }
    }
    case WM_LBUTTONDBLCLK: {
        POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        if (button_at(hwnd, pt) != BTN_NONE) return 0;
        int row = directory_item_at(hwnd, pt);
        if (row >= 0) {
            activate_directory_item(hwnd, row);
            return 0;
        }
        const as_ql_content *content = visible_content();
        RECT stage = compute_layout(hwnd).stage;
        if (has_zoom_controls(content) && PtInRect(&stage, pt)) {
            reset_or_toggle_zoom(hwnd);
            return 0;
        }
        return 0;
    }
    case ql_open_result:
        if (opening) {
            opening = FALSE;
            if (wp) as_quick_look_close();
            else {
                open_failed = TRUE;
                InvalidateRect(hwnd, NULL, FALSE);
            }
        }
        return 0;
    case ql_media_update:
        if (media_player) {
            AsQlMediaState st;
            as_ql_media_get_state(media_player, &st);
            if (st.ready && st.has_video && !media_resized_once && st.video_width && st.video_height) {
                media_resized_once = TRUE;
                apply_adaptive_window_size(hwnd, AS_QL_VIDEO, st.video_width, st.video_height);
            }
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;
    case WM_MOUSEWHEEL:
        scroll_stage(hwnd, GET_WHEEL_DELTA_WPARAM(wp), (GET_KEYSTATE_WPARAM(wp) & MK_CONTROL) != 0);
        return 0;
    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT) {
            if (panning) {
                SetCursor(LoadCursorW(NULL, IDC_SIZEALL));
                return TRUE;
            }
            if (hover_button != BTN_NONE || hover_row >= 0) {
                SetCursor(LoadCursorW(NULL, IDC_HAND));
                return TRUE;
            }
        }
        break;
    case WM_SETTINGCHANGE:
    case WM_THEMECHANGED:
        as_canvas_set_dark_frame(hwnd, dark_theme());
        clear_font_cache();
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    case ql_result_message: {
        AcquireSRWLockExclusive(&jobs_lock);
        PreviewJob *job = finished_job;
        finished_job = NULL;
        ReleaseSRWLockExclusive(&jobs_lock);
        if (job) {
            stop_media();
            stop_anim_timer(hwnd);
            clear_font_cache();
            reset_view_transform();
            free_job(displayed);
            displayed = job;
            reset_text_rows();
            loading = FALSE;

            if (job->ok) {
                const as_ql_content *c = &job->content;
                if (c->page_count > 0) requested_page = c->page_index;
                if (c->kind == AS_QL_TEXT) {
                    const wchar_t *hint = job->zip_entry_mode ? job->zip_entry : job->path;
                    text_view_kind = as_ql_detect_text_view(hint, &text_code_lang, &text_delimiter);
                    if (c->is_table) {
                        text_view_kind = AS_QL_TEXT_TABLE;
                        text_delimiter = c->table_delimiter ? c->table_delimiter : L'\t';
                    }
                    markdown_raw_mode = FALSE;
                }
                if (c->kind == AS_QL_IMAGE && c->frame_count > 1) {
                    anim_frame_index = 0;
                    anim_paused = FALSE;
                    arm_anim_timer(hwnd);
                }
                if ((c->kind == AS_QL_AUDIO || c->kind == AS_QL_VIDEO) && !job->zip_entry_mode) {
                    /* 自检阶段窗口不可见时不自动发出声音 */
                    BOOL autoplay = IsWindowVisible(hwnd) != FALSE;
                    media_player = as_ql_media_create(job->path, hwnd, ql_media_update, autoplay);
                }
                int sizing_kind = c->prefer_shell_preview ? AS_QL_PDF : c->kind;
                apply_adaptive_window_size(hwnd, sizing_kind, c->source_width, c->source_height);
                if (c->prefer_shell_preview && !job->zip_entry_mode && IsWindowVisible(hwnd) &&
                    !shell_host_user_plain && as_ql_host_supported(job->path)) {
                    SetTimer(hwnd, k_timer_shell_host, 120, NULL);
                }
            }
            sync_active_caps();
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;
    }
    case WM_DESTROY:
        if (hwnd == preview_window) destroy_preview();
        return 0;
    }
    return DefWindowProcW(hwnd, message, wp, lp);
}

static HWND create_preview(HWND source)
{
    HINSTANCE instance = GetModuleHandleW(NULL);
    WNDCLASSEXW cls = {
        .cbSize = sizeof(cls),
        .style = CS_DBLCLKS,
        .lpfnWndProc = preview_proc,
        .hInstance = instance,
        .hCursor = LoadCursorW(NULL, IDC_ARROW),
        .lpszClassName = AS_QUICK_LOOK_PANEL_CLASS,
    };
    if (!RegisterClassExW(&cls) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return NULL;

    HMONITOR monitor = MonitorFromWindow(source, MONITOR_DEFAULTTONEAREST);
    MONITORINFO info = { .cbSize = sizeof(info) };
    if (!GetMonitorInfoW(monitor, &info)) return NULL;
    RECT work = info.rcWork;
    UINT dpi = GetDpiForWindow(source);
    SIZE initial = as_ql_compute_ideal_window_size(AS_QL_TEXT, 0, 0, work, dpi);

    HWND hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE,
        AS_QUICK_LOOK_PANEL_CLASS, L"AquaShell 快速查看",
        WS_POPUP | WS_THICKFRAME | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN,
        work.left + (work.right - work.left - initial.cx) / 2,
        work.top + (work.bottom - work.top - initial.cy) / 2,
        initial.cx, initial.cy, NULL, NULL, instance, NULL);
    if (!hwnd) return NULL;
    DWORD corner = DWMWCP_ROUND;
    DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof(corner));
    as_canvas_set_dark_frame(hwnd, dark_theme());
    return hwnd;
}

static void show_preview(HWND source, const wchar_t *path, BOOL visible)
{
    if (!source || !path || !path[0]) return;
    if (preview_window && as_quick_look_source() != source) as_quick_look_close();
    if (current_path && !current_zip_entry[0] && wcscmp(current_path, path) == 0) return;

    size_t bytes = (wcslen(path) + 1) * sizeof(wchar_t);
    wchar_t *copy = malloc(bytes);
    if (!copy) return;
    memcpy(copy, path, bytes);
    if (!preview_window) preview_window = create_preview(source);
    if (!preview_window) {
        free(copy);
        return;
    }

    stop_media();
    stop_shell_host(preview_window);
    stop_anim_timer(preview_window);
    clear_nav_stack();
    clear_font_cache();
    reset_view_transform();
    shell_host_user_plain = FALSE;
    free(current_path);
    current_path = copy;
    current_zip_entry[0] = L'\0';
    open_failed = FALSE;
    hover_row = selected_row = -1;
    toast_text[0] = L'\0';
    free_job(displayed);
    displayed = NULL;
    reset_text_rows();
    InterlockedExchangePointer(&preview_source, source);
    request_decode(preview_window, 0, NULL);
    if (visible) ShowWindow(preview_window, SW_SHOWNOACTIVATE);
}

/* ---------- 公开 API ---------- */

void as_quick_look_show(HWND source, const wchar_t *path)
{
    show_preview(source, path, TRUE);
}

void as_quick_look_close(void)
{
    if (preview_window) DestroyWindow(preview_window);
}

void as_quick_look_open_file(void)
{
    open_preview_path(current_path);
}

void as_quick_look_open_path(const wchar_t *path)
{
    open_preview_path(path);
}

BOOL as_quick_look_navigation_key(UINT key)
{
    return as_quick_look_command_key(key, FALSE);
}

BOOL as_quick_look_command_key(UINT key, BOOL ctrl_down)
{
    const as_ql_content *content = visible_content();
    if (!preview_window) return FALSE;

    if (ctrl_down && key == 'C') {
        copy_current_content(preview_window);
        return TRUE;
    }
    if (key == 'F') {
        toggle_fullscreen(preview_window);
        return TRUE;
    }
    if (key == VK_BACK) {
        return navigate_back(preview_window);
    }
    if (key == 'P') {
        if (media_player) {
            as_ql_media_toggle_play(media_player);
            return TRUE;
        }
        if (content && content->kind == AS_QL_IMAGE && content->frame_count > 1) {
            anim_paused = !anim_paused;
            arm_anim_timer(preview_window);
            InvalidateRect(preview_window, NULL, FALSE);
            return TRUE;
        }
        return FALSE;
    }
    if (key == 'R' && content && content->kind == AS_QL_IMAGE && content->pixels) {
        rotation_quarter = (rotation_quarter + 1) & 3;
        clear_rotated_cache();
        InvalidateRect(preview_window, NULL, FALSE);
        return TRUE;
    }
    if (key == VK_OEM_PLUS || key == VK_ADD) {
        if (has_zoom_controls(content)) { adjust_zoom(preview_window, 1.25f); return TRUE; }
        return FALSE;
    }
    if (key == VK_OEM_MINUS || key == VK_SUBTRACT) {
        if (has_zoom_controls(content)) { adjust_zoom(preview_window, 1.0f / 1.25f); return TRUE; }
        return FALSE;
    }
    if (key == '0' || key == VK_NUMPAD0) {
        if (has_zoom_controls(content)) { reset_or_toggle_zoom(preview_window); return TRUE; }
        return FALSE;
    }

    if (!content) return FALSE;
    if (key != VK_PRIOR && key != VK_NEXT && key != VK_HOME && key != VK_END) return FALSE;

    if (content->kind == AS_QL_PDF && content->page_count) {
        int page = key == VK_HOME ? 0 : key == VK_END ? content->page_count - 1 :
            requested_page + (key == VK_PRIOR ? -1 : 1);
        if (page >= 0 && page < content->page_count && page != requested_page) request_decode(preview_window, page, NULL);
        return TRUE;
    }
    RECT stage = compute_layout(preview_window).stage;
    BOOL list = content->kind == AS_QL_DIRECTORY || content->kind == AS_QL_ARCHIVE;
    if (!list && content->kind != AS_QL_TEXT) return FALSE;
    int visible = list ? directory_rows(stage) : visible_text_rows(stage);
    int end = (list ? (int)content->item_count : row_count) - visible;
    if (end < 0) end = 0;
    int row = key == VK_HOME ? 0 : key == VK_END ? end : first_row + (key == VK_PRIOR ? -visible : visible);
    first_row = row < 0 ? 0 : row > end ? end : row;
    hover_row = -1;
    InvalidateRect(preview_window, NULL, FALSE);
    return TRUE;
}

HWND as_quick_look_source(void)
{
    return (HWND)InterlockedCompareExchangePointer(&preview_source, NULL, NULL);
}

LONG as_quick_look_active_caps(void)
{
    return InterlockedCompareExchange(&preview_caps, 0, 0);
}

/* ---------- 面板自检 ---------- */

static BOOL write_preview_fixture(const wchar_t *path, const char *bytes, DWORD length)
{
    HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_TEMPORARY, NULL);
    if (file == INVALID_HANDLE_VALUE) return FALSE;
    DWORD written = 0;
    BOOL ok = WriteFile(file, bytes, length, &written, NULL) && written == length;
    CloseHandle(file);
    if (!ok) DeleteFileW(path);
    return ok;
}

static const as_ql_content *await_preview_fixture(void)
{
    for (ULONGLONG deadline = GetTickCount64() + 3000; preview_window && loading;) {
        ULONGLONG now = GetTickCount64();
        if (now >= deadline) break;
        MSG msg;
        if (PeekMessageW(&msg, preview_window, ql_result_message, ql_result_message, PM_REMOVE)) {
            DispatchMessageW(&msg);
        } else {
            MsgWaitForMultipleObjects(0, NULL, FALSE, (DWORD)(deadline - now), QS_POSTMESSAGE);
        }
    }
    return visible_content();
}

static BOOL preview_has_pixels(HWND hwnd, BOOL pdf)
{
    RECT rc;
    if (!GetClientRect(hwnd, &rc) || rc.right < 1 || rc.bottom < 1) return FALSE;
    BITMAPINFO info = { .bmiHeader = { .biSize = sizeof(BITMAPINFOHEADER), .biWidth = rc.right,
        .biHeight = -rc.bottom, .biPlanes = 1, .biBitCount = 32, .biCompression = BI_RGB } };
    HDC dc = CreateCompatibleDC(NULL);
    if (!dc) return FALSE;
    void *bits = NULL;
    HBITMAP target = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, NULL, 0);
    BOOL ok = FALSE;
    if (target && bits) {
        HGDIOBJ previous = SelectObject(dc, target);
        if (previous && previous != HGDI_ERROR) {
            SendMessageW(hwnd, WM_PRINTCLIENT, (WPARAM)dc, PRF_CLIENT);
            GdiFlush();
            const uint32_t *pixels = bits;
            RECT stage = compute_layout(hwnd).stage;
            uint32_t background = pixels[(size_t)(stage.top + 4) * rc.right + stage.left + dip(hwnd, 26)] & 0xffffff;
            for (int y = stage.top + dip(hwnd, 14); y < stage.bottom - dip(hwnd, 14) && !ok; ++y) {
                for (int x = stage.left + dip(hwnd, 14); x < stage.right - dip(hwnd, 14); ++x) {
                    uint32_t pixel = pixels[(size_t)y * rc.right + x] & 0xffffff;
                    if ((pdf && pixel == 0x3366cc) || (!pdf && pixel && pixel != background)) {
                        ok = TRUE;
                        break;
                    }
                }
            }
            SelectObject(dc, previous);
        }
    }
    if (target) DeleteObject(target);
    DeleteDC(dc);
    return ok;
}

BOOL as_quick_look_panel_selftest(HWND source)
{
    wchar_t temp_dir[MAX_PATH], temp_file[MAX_PATH], code_file[MAX_PATH + 8], md_file[MAX_PATH + 8];
    wchar_t csv_file[MAX_PATH + 8], pdf_file[MAX_PATH + 8], folder[MAX_PATH + 12];
    wchar_t child[MAX_PATH + 32], entry[MAX_PATH + 32];
    DWORD length = GetTempPathW(ARRAYSIZE(temp_dir), temp_dir);
    if (!length || length >= ARRAYSIZE(temp_dir) || !GetTempFileNameW(temp_dir, L"aql", 0, temp_file)) return FALSE;

    swprintf(code_file, ARRAYSIZE(code_file), L"%ls.c", temp_file);
    swprintf(md_file, ARRAYSIZE(md_file), L"%ls.md", temp_file);
    swprintf(csv_file, ARRAYSIZE(csv_file), L"%ls.csv", temp_file);
    swprintf(pdf_file, ARRAYSIZE(pdf_file), L"%ls.pdf", temp_file);
    swprintf(folder, ARRAYSIZE(folder), L"%ls.folder", temp_file);
    swprintf(child, ARRAYSIZE(child), L"%ls\\子目录", folder);
    swprintf(entry, ARRAYSIZE(entry), L"%ls\\样本.txt", folder);

    static const char code_sample[] = "#include <stdio.h>\r\nint main(void) { return 0; }";
    static const char md_sample[] = "# AquaShell\r\n> Quick Look 预览\r\n- 项目一";
    static const char csv_sample[] = "名称,类型,大小\r\nAquaShell,原生,4MB";
    static const char txt_sample[] = "AquaShell preview\r\nTest row";
    static const char pdf[] =
        "%PDF-1.4\n"
        "1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\nendobj\n"
        "2 0 obj\n<< /Type /Pages /Kids [3 0 R 4 0 R] /Count 2 >>\nendobj\n"
        "3 0 obj\n<< /Type /Page /Parent 2 0 R /MediaBox [0 0 90 60] /Contents 5 0 R >>\nendobj\n"
        "4 0 obj\n<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 95] /Contents 5 0 R >>\nendobj\n"
        "5 0 obj\n<< /Length 32 >>\nstream\n0.2 0.4 0.8 rg\n10 15 70 35 re f\nendstream\nendobj\n"
        "xref\n0 6\n0000000000 65535 f \n0000000009 00000 n \n0000000058 00000 n \n"
        "0000000121 00000 n \n0000000206 00000 n \n0000000292 00000 n \n"
        "trailer\n<< /Size 6 /Root 1 0 R >>\nstartxref\n373\n%%EOF\n";

    BOOL have_code = write_preview_fixture(code_file, code_sample, sizeof(code_sample) - 1);
    BOOL have_md = write_preview_fixture(md_file, md_sample, sizeof(md_sample) - 1);
    BOOL have_csv = write_preview_fixture(csv_file, csv_sample, sizeof(csv_sample) - 1);
    BOOL have_pdf = write_preview_fixture(pdf_file, pdf, sizeof(pdf) - 1);
    BOOL have_folder = CreateDirectoryW(folder, NULL);
    BOOL have_child = have_folder && CreateDirectoryW(child, NULL);
    BOOL have_entry = have_folder && write_preview_fixture(entry, txt_sample, sizeof(txt_sample) - 1);
    BOOL ok = have_code && have_md && have_csv && have_pdf && have_child && have_entry;

    if (ok) {
        /* 1. 代码高亮 */
        show_preview(source, code_file, FALSE);
        as_quick_look_close();
        show_preview(source, code_file, FALSE);
        const as_ql_content *content = await_preview_fixture();
        ok = preview_window && as_quick_look_source() == source && content && content->kind == AS_QL_TEXT &&
            text_view_kind == AS_QL_TEXT_CODE && text_code_lang == AS_QL_LANG_C &&
            preview_has_pixels(preview_window, FALSE);

        /* 2. Markdown 排版视图 */
        if (ok) {
            show_preview(source, md_file, FALSE);
            content = await_preview_fixture();
            ok = content && content->kind == AS_QL_TEXT && text_view_kind == AS_QL_TEXT_MARKDOWN &&
                preview_has_pixels(preview_window, FALSE);
        }

        /* 3. CSV 表格视图 */
        if (ok) {
            show_preview(source, csv_file, FALSE);
            content = await_preview_fixture();
            ok = content && content->kind == AS_QL_TEXT && text_view_kind == AS_QL_TEXT_TABLE &&
                preview_has_pixels(preview_window, FALSE);
        }

        /* 4. 双页 PDF 与翻页 */
        if (ok) {
            show_preview(source, pdf_file, FALSE);
            content = await_preview_fixture();
            ok = content && content->kind == AS_QL_PDF && content->page_count == 2 && content->page_index == 0 && content->pixels;
            if (ok) {
                turn_page(preview_window, 1);
                content = await_preview_fixture();
                ok = content && content->kind == AS_QL_PDF && content->page_index == 1 && content->pixels &&
                    preview_has_pixels(preview_window, TRUE);
            }
        }

        /* 5. 目录浏览、钻取进入子目录并返回 */
        if (ok) {
            show_preview(source, folder, FALSE);
            content = await_preview_fixture();
            ok = content && content->kind == AS_QL_DIRECTORY && content->item_count == 2 &&
                content->items[0].directory && wcscmp(content->items[0].name, L"子目录") == 0 &&
                !content->items[1].directory && wcscmp(content->items[1].name, L"样本.txt") == 0 &&
                preview_has_pixels(preview_window, FALSE);
            if (ok) {
                activate_directory_item(preview_window, 0);
                content = await_preview_fixture();
                ok = content && content->kind == AS_QL_DIRECTORY && !content->item_count && nav_depth == 1;
            }
            if (ok) {
                ok = navigate_back(preview_window);
                content = await_preview_fixture();
                ok = ok && content && content->kind == AS_QL_DIRECTORY && content->item_count == 2 && nav_depth == 0;
            }
        }

        /* 6. 可选截图导出（仅在设置 AQUASHELL_QL_SNAPSHOT_DIR 时触发，供文档配图） */
        wchar_t snap_dir[MAX_PATH] = {0};
        DWORD snap_len = GetEnvironmentVariableW(L"AQUASHELL_QL_SNAPSHOT_DIR", snap_dir, ARRAYSIZE(snap_dir));
        if (ok && snap_len > 0 && snap_len < ARRAYSIZE(snap_dir)) {
            wchar_t demo_c[MAX_PATH], demo_md[MAX_PATH], out_png[MAX_PATH];
            swprintf(demo_c, ARRAYSIZE(demo_c), L"%ls\\quick_look_demo.c", temp_dir);
            swprintf(demo_md, ARRAYSIZE(demo_md), L"%ls\\AquaShell-Overview.md", temp_dir);
            static const char rich_c[] =
                "/* AquaShell — Native macOS-style Desktop Shell for Windows */\r\n"
                "#include <windows.h>\r\n"
                "#include \"render/canvas.h\"\r\n"
                "\r\n"
                "typedef struct {\r\n"
                "    float radius;\r\n"
                "    float opacity;\r\n"
                "    BOOL  liquid_glass;\r\n"
                "} AsDockStyle;\r\n"
                "\r\n"
                "BOOL as_dock_render_pill(AsCanvas *canvas, const AsDockStyle *style, float w, float h)\r\n"
                "{\r\n"
                "    if (!canvas || !style || w <= 0.0f || h <= 0.0f) return FALSE;\r\n"
                "    AsColor fill = as_rgba(248, 250, 255, (uint8_t)(style->opacity * 255.0f));\r\n"
                "    AsColor rim  = as_rgba(255, 255, 255, style->liquid_glass ? 190 : 96);\r\n"
                "    as_canvas_round_rect(canvas, 0.0f, 0.0f, w, h, style->radius, fill, rim, 1.0f);\r\n"
                "    return TRUE;\r\n"
                "}\r\n";
            static const char rich_md[] =
                "# AquaShell Quick Look\r\n"
                "\r\n"
                "> Press **Space** on Desktop or in File Explorer to preview files instantly without stealing focus.\r\n"
                "\r\n"
                "## Supported Formats\r\n"
                "- **Images & GIF**: EXIF orientation, zoom (25%-800%), pan, 90 deg rotate, copy\r\n"
                "- **Audio & Video**: Native Media Foundation playback for MP3, FLAC, MP4, MKV, MOV\r\n"
                "- **Office & PDF**: Native `.doc` / `.docx` / `.xlsx` / `.pptx` + Office `IPreviewHandler` & crisp PDF pagination\r\n"
                "- **Code, Markdown & CSV**: Multi-language syntax highlighting, rich Markdown, and native table grid\r\n"
                "- **Folders, ZIP & Fonts**: Drill-down navigation, in-memory ZIP preview, and `.ttf`/`.otf` specimen\r\n";
            if (write_preview_fixture(demo_c, rich_c, sizeof(rich_c) - 1)) {
                show_preview(source, demo_c, FALSE);
                if (await_preview_fixture() && preview_has_pixels(preview_window, FALSE) && canvas) {
                    swprintf(out_png, ARRAYSIZE(out_png), L"%ls\\quick-look-code.png", snap_dir);
                    as_canvas_save_png(canvas, out_png);
                }
                DeleteFileW(demo_c);
            }
            if (write_preview_fixture(demo_md, rich_md, sizeof(rich_md) - 1)) {
                show_preview(source, demo_md, FALSE);
                if (await_preview_fixture() && preview_has_pixels(preview_window, FALSE) && canvas) {
                    swprintf(out_png, ARRAYSIZE(out_png), L"%ls\\quick-look-markdown.png", snap_dir);
                    as_canvas_save_png(canvas, out_png);
                }
                DeleteFileW(demo_md);
            }
        }

        as_quick_look_close();
        ok = ok && !as_quick_look_source();
    }

    if (have_entry) DeleteFileW(entry);
    if (have_child) RemoveDirectoryW(child);
    if (have_folder) RemoveDirectoryW(folder);
    if (have_pdf) DeleteFileW(pdf_file);
    if (have_csv) DeleteFileW(csv_file);
    if (have_md) DeleteFileW(md_file);
    if (have_code) DeleteFileW(code_file);
    DeleteFileW(temp_file);
    return ok;
}
