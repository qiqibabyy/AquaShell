#include "quick_look_panel.h"
#include "quick_look_content.h"
#include "../apps/dock_actions.h"
#include "../core/config.h"
#include "../render/render.h"
#include <dwmapi.h>
#include <stdlib.h>
#include <wchar.h>
#include <windowsx.h>

enum { ql_result_message = WM_APP + 1, ql_open_result = WM_APP + 2 };

typedef struct {
    uint64_t serial;
    UINT width, height;
    int page;
    BOOL ok;
    as_ql_content content;
    wchar_t path[];
} PreviewJob;

typedef struct {
    RECT title, close, open, stage, footer, previous, next;
} PreviewLayout;

typedef struct {
    AsColor frame, stage, ink, secondary, border, hover;
} PreviewColors;

static HWND preview_window;
static PVOID volatile preview_source;
static AsCanvas *canvas;
static SIZE canvas_size;
static wchar_t *current_path;
static PreviewJob *displayed;
static BOOL loading;
static int requested_page;
static int hover_button;
static int hover_row = -1;
static BOOL opening, open_failed;
static int wheel_remainder;
static int *rows;
static int row_count, first_row, row_columns;

/* Only the latest waiting job and result are kept. Decoding never holds the lock. */
static SRWLOCK jobs_lock = SRWLOCK_INIT;
static HWND result_window;
static uint64_t latest_serial;
static PreviewJob *waiting_job, *finished_job;
static BOOL worker_running;

static void free_job(PreviewJob *job)
{
    if (!job) return;
    as_ql_content_free(&job->content);
    free(job);
}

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

        job->ok = as_ql_decode_for_panel(job->path, job->width, job->height, job->page, &job->content,
            decode_cancelled, job);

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

static int dip(HWND hwnd, int logical)
{
    return as_dpi_scale(logical, GetDpiForWindow(hwnd));
}

static PreviewLayout layout(HWND hwnd)
{
    RECT client;
    GetClientRect(hwnd, &client);
    int w = client.right, h = client.bottom;
    int pad = dip(hwnd, 14), header = dip(hwnd, 53), footer = dip(hwnd, 43);
    int page_w = dip(hwnd, 32), page_y = h - footer + dip(hwnd, 6);
    return (PreviewLayout){
        .title = {0, 0, w, header},
        .close = {pad, dip(hwnd, 12), pad + dip(hwnd, 30), dip(hwnd, 42)},
        .open = {w - pad - dip(hwnd, 77), dip(hwnd, 12), w - pad, dip(hwnd, 42)},
        .stage = {pad, header, w - pad, h - footer},
        .footer = {pad, h - footer, w - pad, h},
        .previous = {w - pad - dip(hwnd, 113), page_y, w - pad - dip(hwnd, 113) + page_w, page_y + dip(hwnd, 31)},
        .next = {w - pad - page_w, page_y, w - pad, page_y + dip(hwnd, 31)},
    };
}

static BOOL request_page(HWND hwnd, int page)
{
    size_t path_size = (wcslen(current_path) + 1) * sizeof(wchar_t);
    PreviewJob *job = calloc(1, sizeof(*job) + path_size);
    if (!job) return FALSE;
    PreviewLayout box = layout(hwnd);
    int inset = dip(hwnd, 20);
    job->width = (UINT)(box.stage.right - box.stage.left - inset);
    job->height = (UINT)(box.stage.bottom - box.stage.top - inset);
    job->page = page;
    memcpy(job->path, current_path, path_size);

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

static AsColor color(unsigned rgb)
{
    return as_rgba((BYTE)(rgb >> 16), (BYTE)(rgb >> 8), (BYTE)rgb, 255);
}

static AsColor system_color(int index)
{
    COLORREF c = GetSysColor(index);
    return as_rgba(GetRValue(c), GetGValue(c), GetBValue(c), 255);
}

static BOOL dark_theme(void)
{
    return as_theme_is_dark(as_config_store_get()->general.theme);
}

static PreviewColors palette(void)
{
    HIGHCONTRASTW hc = { .cbSize = sizeof(hc) };
    if (SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(hc), &hc, 0) && (hc.dwFlags & HCF_HIGHCONTRASTON)) {
        AsColor ink = system_color(COLOR_WINDOWTEXT), bg = system_color(COLOR_WINDOW);
        return (PreviewColors){bg, bg, ink, ink, ink, system_color(COLOR_BTNFACE)};
    }
    if (dark_theme()) {
        return (PreviewColors){color(0x242427), color(0x19191C), color(0xF5F5F7),
            color(0xABAAB0), color(0x46464C), color(0x38383F)};
    }
    return (PreviewColors){color(0xF7F7F9), color(0xEEEEF2), color(0x25252A),
        color(0x62626C), color(0xD8D8DF), color(0xE8E8EE)};
}

static void label(RECT rc, const wchar_t *text, int size, int weight, AsColor ink, AsTextAlign align)
{
    AsTextStyle style = {L"Segoe UI", (float)dip(preview_window, size), weight, ink, align, TRUE};
    as_canvas_draw_text(canvas, (float)rc.left, (float)rc.top, (float)(rc.right - rc.left),
        (float)(rc.bottom - rc.top), text, style, FALSE);
}

static void button(RECT rc, int id, const wchar_t *text, const PreviewColors *colors, BOOL enabled)
{
    AsColor fill = enabled && hover_button == id ? colors->hover : colors->frame;
    as_canvas_round_rect(canvas, (float)rc.left, (float)rc.top, (float)(rc.right - rc.left),
        (float)(rc.bottom - rc.top), (float)dip(preview_window, 8), fill, colors->border, 1.0f);
    label(rc, text, 13, 500, enabled ? colors->ink : colors->secondary, AS_TEXT_ALIGN_CENTER);
}

static void reset_text_rows(void)
{
    free(rows);
    rows = NULL;
    row_count = first_row = row_columns = wheel_remainder = 0;
}

static int text_columns(RECT stage)
{
    int n = (stage.right - stage.left - dip(preview_window, 54)) / dip(preview_window, 9);
    if (n < 12) return 12;
    return n > 240 ? 240 : n;
}

static void prepare_text_rows(RECT stage, const wchar_t *text)
{
    int columns = text_columns(stage);
    if (row_columns == columns && rows) return;
    reset_text_rows();
    int length = (int)wcslen(text);
    rows = malloc(((size_t)length + 1) * sizeof(*rows));
    if (!rows) return;
    row_columns = columns;
    rows[row_count++] = 0;
    for (int pos = 0, col = 0; pos < length;) {
        wchar_t ch = text[pos];
        if (ch == L'\r' || ch == L'\n') {
            pos += ch == L'\r' && text[pos + 1] == L'\n' ? 2 : 1;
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
        pos += ch >= 0xd800 && ch <= 0xdbff && text[pos + 1] >= 0xdc00 && text[pos + 1] <= 0xdfff ? 2 : 1;
    }
}

static int visible_rows(RECT stage)
{
    int count = (stage.bottom - stage.top - dip(preview_window, 28)) / dip(preview_window, 20);
    return count > 0 ? count : 1;
}

static void draw_text_preview(RECT stage, const wchar_t *text, const PreviewColors *colors)
{
    if (!text || !text[0]) {
        label(stage, L"空白文本", 14, 400, colors->secondary, AS_TEXT_ALIGN_CENTER);
        return;
    }
    prepare_text_rows(stage, text);
    if (!rows) return;
    int shown = visible_rows(stage);
    int text_left = stage.left + dip(preview_window, 18);
    int line_h = dip(preview_window, 20);
    AsTextStyle style = {L"Consolas", (float)dip(preview_window, 14), 400, colors->ink, AS_TEXT_ALIGN_LEFT, FALSE};
    as_canvas_push_clip(canvas, (float)text_left, (float)stage.top,
        (float)(stage.right - text_left - dip(preview_window, 18)), (float)(stage.bottom - stage.top));
    for (int i = 0; i < shown && first_row + i < row_count; ++i) {
        int row = first_row + i;
        const wchar_t *start = text + rows[row];
        size_t length = row + 1 < row_count ? (size_t)(rows[row + 1] - rows[row]) : wcslen(start);
        while (length && (start[length - 1] == L'\r' || start[length - 1] == L'\n')) --length;
        wchar_t line[256];
        size_t used = 0;
        for (size_t j = 0; j < length && used + 4 < ARRAYSIZE(line); ++j) {
            if (start[j] != L'\t') line[used++] = start[j];
            else {
                int spaces = 4 - ((int)used % 4);
                while (spaces-- > 0) line[used++] = L' ';
            }
        }
        line[used] = 0;
        as_canvas_draw_text(canvas, (float)text_left, (float)(stage.top + dip(preview_window, 14) + i * line_h),
            (float)(stage.right - text_left - dip(preview_window, 18)), (float)line_h, line, style, FALSE);
    }
    as_canvas_pop_clip(canvas);
    if (row_count > shown) {
        float track = (float)(stage.bottom - stage.top - dip(preview_window, 20));
        float thumb = track * (float)shown / (float)row_count;
        if (thumb < (float)dip(preview_window, 16)) thumb = (float)dip(preview_window, 16);
        float y = (float)(stage.top + dip(preview_window, 10)) + (track - thumb) * (float)first_row / (float)(row_count - shown);
        as_canvas_round_rect(canvas, (float)(stage.right - dip(preview_window, 10)), y,
            (float)dip(preview_window, 4), thumb, 2, colors->secondary, colors->secondary, 0);
    }
}

static int directory_rows(RECT stage)
{
    int count = (stage.bottom - stage.top - dip(preview_window, 49)) / dip(preview_window, 35);
    return count > 0 ? count : 1;
}

static RECT directory_row(RECT stage, int index)
{
    HWND hwnd = preview_window;
    int height = dip(hwnd, 35);
    int y = stage.top + dip(hwnd, 38) + index * height;
    return (RECT){stage.left + dip(hwnd, 16), y, stage.right - dip(hwnd, 20), y + height};
}

static void format_file_size(wchar_t *out, size_t cap, uint64_t bytes)
{
    double value = (double)bytes;
    const wchar_t *const units[] = {L"B", L"KB", L"MB", L"GB", L"TB"};
    size_t unit = 0;
    while (value >= 1024.0 && unit + 1 < ARRAYSIZE(units)) { value /= 1024.0; ++unit; }
    swprintf(out, cap, unit ? L"%.1f %ls" : L"%.0f %ls", value, units[unit]);
}

static void draw_directory_icon(int x, int y, BOOL folder, const PreviewColors *colors)
{
    HWND hwnd = preview_window;
    float r = (float)dip(hwnd, 2);
    if (folder) {
        as_canvas_round_rect(canvas, (float)x, (float)(y - dip(hwnd, 2)), (float)dip(hwnd, 10),
            (float)dip(hwnd, 6), r, colors->secondary, colors->secondary, 0);
        as_canvas_round_rect(canvas, (float)x, (float)y, (float)dip(hwnd, 20), (float)dip(hwnd, 13), r,
            as_render_ui_accent(dark_theme()), colors->border, 0);
    } else {
        as_canvas_round_rect(canvas, (float)(x + dip(hwnd, 3)), (float)(y - dip(hwnd, 2)), (float)dip(hwnd, 14),
            (float)dip(hwnd, 17), r, colors->frame, colors->secondary, 1);
    }
}

static void draw_directory(RECT stage, const as_ql_content *content, const PreviewColors *colors)
{
    if (!content->item_count) {
        label(stage, content->kind == AS_QL_ARCHIVE ? L"此压缩包为空" : L"此文件夹为空",
            14, 400, colors->secondary, AS_TEXT_ALIGN_CENTER);
        return;
    }
    HWND hwnd = preview_window;
    int left = stage.left + dip(hwnd, 16), right = stage.right - dip(hwnd, 20);
    int header = stage.top + dip(hwnd, 9), row_top = stage.top + dip(hwnd, 38);
    int height = dip(hwnd, 35), displayed_rows = directory_rows(stage);
    int size_column = right - dip(hwnd, 92), name_column = left + dip(hwnd, 34);
    label((RECT){ name_column, header, size_column, row_top }, content->kind == AS_QL_ARCHIVE ? L"压缩包内路径" : L"名称",
        12, 600, colors->secondary, AS_TEXT_ALIGN_LEFT);
    label((RECT){ size_column, header, right, row_top }, L"大小", 12, 600, colors->secondary, AS_TEXT_ALIGN_RIGHT);
    int max_row = (int)content->item_count - displayed_rows;
    if (max_row < 0) max_row = 0;
    if (first_row > max_row) first_row = max_row;
    for (int i = 0; i < displayed_rows && (UINT)(first_row + i) < content->item_count; ++i) {
        const as_ql_directory_item *item = &content->items[first_row + i];
        RECT row = directory_row(stage, i);
        int y = row.top;
        if (first_row + i == hover_row) {
            as_canvas_round_rect(canvas, (float)row.left, (float)y, (float)(row.right - row.left),
                (float)height, (float)dip(hwnd, 5), colors->hover, colors->hover, 0);
        }
        as_canvas_line(canvas, (float)left, (float)y, (float)right, (float)y, colors->border, 1.0f);
        draw_directory_icon(left + dip(hwnd, 3), y + dip(hwnd, 11), item->directory, colors);
        label((RECT){ name_column, y, size_column - dip(hwnd, 8), y + height },
            item->name, 14, 400, colors->ink, AS_TEXT_ALIGN_LEFT);
        wchar_t size[40] = L"文件夹";
        if (!item->directory) format_file_size(size, ARRAYSIZE(size), item->file_size);
        label((RECT){ size_column, y, right, y + height }, size, 12, 400, colors->secondary, AS_TEXT_ALIGN_RIGHT);
    }
    if (max_row > 0) {
        float track = (float)(stage.bottom - row_top - dip(hwnd, 10));
        float thumb = track * (float)displayed_rows / (float)content->item_count;
        if (thumb < (float)dip(hwnd, 16)) thumb = (float)dip(hwnd, 16);
        float y = (float)row_top + (track - thumb) * (float)first_row / (float)max_row;
        as_canvas_round_rect(canvas, (float)(stage.right - dip(hwnd, 9)), y, (float)dip(hwnd, 4), thumb,
            2, colors->secondary, colors->secondary, 0);
    }
}

static void draw_image(RECT stage, const as_ql_content *content)
{
    float allowed_w = (float)(stage.right - stage.left - dip(preview_window, 20));
    float allowed_h = (float)(stage.bottom - stage.top - dip(preview_window, 20));
    float scale = allowed_w / (float)content->width;
    if (scale * (float)content->height > allowed_h) scale = allowed_h / (float)content->height;
    if (scale > 2.0f) scale = 2.0f;
    float w = scale * (float)content->width, h = scale * (float)content->height;
    as_canvas_draw_pbgra(canvas, content->pixels, content->width, content->height, content->stride,
        ((float)stage.left + (float)stage.right - w) / 2.0f, ((float)stage.top + (float)stage.bottom - h) / 2.0f, w, h);
}

static void metadata(wchar_t *out, size_t cap, const as_ql_content *content)
{
    wchar_t size[40] = L"文件夹";
    if (!content->directory) {
        format_file_size(size, ARRAYSIZE(size), content->file_size);
    } else if (content->kind == AS_QL_DIRECTORY) {
        swprintf(size, ARRAYSIZE(size), L"%u 项%ls", content->item_count, content->truncated ? L"以上" : L"");
    }
    const wchar_t *suffix = content->truncated ?
        (content->directory || content->kind == AS_QL_ARCHIVE ? L"   ·   部分内容" : L"   ·   仅显示开头") : L"";
    FILETIME local;
    SYSTEMTIME time;
    if (FileTimeToLocalFileTime(&content->modified, &local) && FileTimeToSystemTime(&local, &time)) {
        swprintf(out, cap, L"%ls   ·   %04u-%02u-%02u %02u:%02u%ls", size,
            (unsigned)time.wYear, (unsigned)time.wMonth, (unsigned)time.wDay, (unsigned)time.wHour,
            (unsigned)time.wMinute, suffix);
    } else {
        swprintf(out, cap, L"%ls%ls", size, suffix);
    }
}

static const as_ql_content *visible_content(void)
{
    return displayed && displayed->ok ? &displayed->content : NULL;
}

static BOOL paint_preview(HWND hwnd)
{
    PreviewColors colors = palette();
    if (!as_canvas_begin(canvas, colors.frame)) return FALSE;
    PreviewLayout boxes = layout(hwnd);
    RECT name_box = boxes.title;
    name_box.left = boxes.close.right + dip(hwnd, 13);
    name_box.right = boxes.open.left - dip(hwnd, 13);
    const wchar_t *name = current_path ? wcsrchr(current_path, L'\\') : NULL;
    label(name_box, name && name[1] ? name + 1 : current_path, 15, 600, colors.ink, AS_TEXT_ALIGN_LEFT);
    button(boxes.close, 1, L"×", &colors, TRUE);
    button(boxes.open, 2, opening ? L"打开中…" : L"打开", &colors, !opening);
    RECT stage = boxes.stage;
    as_canvas_round_rect(canvas, (float)stage.left, (float)stage.top, (float)(stage.right - stage.left),
        (float)(stage.bottom - stage.top), (float)dip(hwnd, 10), colors.stage, colors.border, 1.0f);

    const as_ql_content *content = visible_content();
    if (loading) {
        label(stage, L"正在预览…", 14, 400, colors.secondary, AS_TEXT_ALIGN_CENTER);
    } else if (!content) {
        label(stage, L"无法读取此文件", 14, 400, colors.secondary, AS_TEXT_ALIGN_CENTER);
    } else if (content->pixels && content->width && content->height) {
        draw_image(stage, content);
    } else if (content->kind == AS_QL_TEXT) {
        draw_text_preview(stage, content->text, &colors);
    } else if (content->kind == AS_QL_DIRECTORY || content->kind == AS_QL_ARCHIVE) {
        draw_directory(stage, content, &colors);
    } else {
        const wchar_t *message = content->message ? content->message :
            (content->directory ? L"文件夹" : L"此格式可用默认应用打开");
        label(stage, message, 14, 400, colors.secondary, AS_TEXT_ALIGN_CENTER);
    }

    if (content) {
        RECT details = boxes.footer;
        if (content->page_count > 0) details.right = boxes.previous.left - dip(hwnd, 10);
        wchar_t info[116];
        metadata(info, ARRAYSIZE(info), content);
        label(details, open_failed ? L"无法打开所选项目" : info, 12, 400, colors.secondary, AS_TEXT_ALIGN_LEFT);
        if (content->page_count > 0) {
            button(boxes.previous, 3, L"‹", &colors, requested_page > 0);
            button(boxes.next, 4, L"›", &colors, requested_page + 1 < content->page_count);
            RECT page = {boxes.previous.right, boxes.footer.top, boxes.next.left, boxes.footer.bottom};
            wchar_t counter[36];
            swprintf(counter, ARRAYSIZE(counter), L"%d / %d", requested_page + 1, content->page_count);
            label(page, counter, 12, 400, colors.secondary, AS_TEXT_ALIGN_CENTER);
        }
    }
    return as_canvas_end(canvas);
}

static BOOL present_preview(HWND hwnd, HDC destination)
{
    RECT client;
    if (!GetClientRect(hwnd, &client) || client.right <= 0 || client.bottom <= 0) return FALSE;
    if (!canvas || canvas_size.cx != client.right || canvas_size.cy != client.bottom) {
        as_canvas_destroy(canvas);
        canvas = as_canvas_create_offscreen(client.right, client.bottom);
        canvas_size = (SIZE){client.right, client.bottom};
    }
    return canvas && paint_preview(hwnd) && as_canvas_blit(canvas, destination);
}

static int button_at(HWND hwnd, POINT pt)
{
    PreviewLayout boxes = layout(hwnd);
    if (PtInRect(&boxes.close, pt)) return 1;
    if (PtInRect(&boxes.open, pt)) return 2;
    const as_ql_content *content = visible_content();
    if (!content || !content->page_count) return 0;
    if (requested_page > 0 && PtInRect(&boxes.previous, pt)) return 3;
    if (requested_page + 1 < content->page_count && PtInRect(&boxes.next, pt)) return 4;
    return 0;
}

static int directory_item_at(HWND hwnd, POINT point)
{
    const as_ql_content *content = visible_content();
    if (!content || content->kind != AS_QL_DIRECTORY || loading) return -1;
    RECT stage = layout(hwnd).stage;
    for (int i = 0, count = directory_rows(stage); i < count && (UINT)(first_row + i) < content->item_count; i++) {
        RECT row = directory_row(stage, i);
        if (PtInRect(&row, point)) return first_row + i;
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

static void open_directory_item(int index)
{
    const as_ql_content *content = visible_content();
    if (index < 0 || !content || (UINT)index >= content->item_count || !current_path || opening) return;
    const wchar_t *name = content->items[index].name;
    size_t parent = wcslen(current_path), child = wcslen(name);
    if (!parent || !child || wcspbrk(name, L"\\/")) return;
    wchar_t *path = malloc((parent + child + 2) * sizeof(*path));
    if (!path) return;
    wmemcpy(path, current_path, parent);
    if (path[parent - 1] != L'\\' && path[parent - 1] != L'/') path[parent++] = L'\\';
    wmemcpy(path + parent, name, child + 1);
    open_preview_path(path);
    free(path);
}

static void turn_page(HWND hwnd, int step)
{
    const as_ql_content *content = visible_content();
    if (!content) return;
    int page = requested_page + step;
    if (page >= 0 && page < content->page_count) request_page(hwnd, page);
}

static void scroll(HWND hwnd, short delta)
{
    const as_ql_content *content = visible_content();
    if (!content) return;
    wheel_remainder += delta;
    int ticks = wheel_remainder / WHEEL_DELTA;
    wheel_remainder %= WHEEL_DELTA;
    if (!ticks) return;
    if (content->kind == AS_QL_PDF) {
        turn_page(hwnd, ticks < 0 ? 1 : -1);
    } else if (content->kind == AS_QL_TEXT || content->kind == AS_QL_DIRECTORY || content->kind == AS_QL_ARCHIVE) {
        PreviewLayout boxes = layout(hwnd);
        int end = content->kind != AS_QL_TEXT ? (int)content->item_count - directory_rows(boxes.stage) :
            row_count - visible_rows(boxes.stage);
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

static void destroy_preview(void)
{
    InterlockedExchangePointer(&preview_source, NULL);
    preview_window = NULL;
    AcquireSRWLockExclusive(&jobs_lock);
    result_window = NULL;
    ++latest_serial;
    free_job(waiting_job);
    free_job(finished_job);
    waiting_job = finished_job = NULL;
    ReleaseSRWLockExclusive(&jobs_lock);
    as_canvas_destroy(canvas);
    canvas = NULL;
    free_job(displayed);
    displayed = NULL;
    free(current_path);
    current_path = NULL;
    reset_text_rows();
    loading = FALSE;
    hover_button = 0;
    hover_row = -1;
    opening = open_failed = FALSE;
}

static LRESULT CALLBACK preview_proc(HWND hwnd, UINT message, WPARAM wp, LPARAM lp)
{
    switch (message) {
    case WM_NCCALCSIZE:
        return 0;
    case WM_NCHITTEST: {
        POINT at = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ScreenToClient(hwnd, &at);
        return at.y < dip(hwnd, 53) && !button_at(hwnd, at) ? HTCAPTION : HTCLIENT;
    }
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
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, GetSysColor(COLOR_WINDOWTEXT));
            DrawTextW(dc, L"无法绘制预览", -1, &client, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_PRINTCLIENT:
        if (hwnd == preview_window) present_preview(hwnd, (HDC)wp);
        return 0;
    case WM_SIZE:
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    case WM_DPICHANGED: {
        const RECT *suggested = (const RECT *)lp;
        SetWindowPos(hwnd, NULL, suggested->left, suggested->top, suggested->right - suggested->left,
            suggested->bottom - suggested->top, SWP_NOZORDER | SWP_NOACTIVATE);
        if (current_path) request_page(hwnd, requested_page);
        return 0;
    }
    case WM_MOUSEMOVE: {
        TRACKMOUSEEVENT tracker = {sizeof(tracker), TME_LEAVE, hwnd, 0};
        TrackMouseEvent(&tracker);
        POINT point = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        int hit = button_at(hwnd, point);
        int row = directory_item_at(hwnd, point);
        if (hover_button != hit || hover_row != row) {
            hover_button = hit;
            hover_row = row;
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
    case WM_NCMOUSELEAVE:
        if (hover_button || hover_row >= 0) {
            hover_button = 0;
            hover_row = -1;
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;
    case WM_LBUTTONUP: {
        POINT point = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        switch (button_at(hwnd, point)) {
        case 1: as_quick_look_close(); break;
        case 2: as_quick_look_open_file(); break;
        case 3: turn_page(hwnd, -1); break;
        case 4: turn_page(hwnd, 1); break;
        default: open_directory_item(directory_item_at(hwnd, point)); break;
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
    case WM_MOUSEWHEEL:
        scroll(hwnd, GET_WHEEL_DELTA_WPARAM(wp));
        return 0;
    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT && hover_row >= 0) {
            SetCursor(LoadCursorW(NULL, IDC_HAND));
            return TRUE;
        }
        break;
    case WM_SETTINGCHANGE:
    case WM_THEMECHANGED:
        as_canvas_set_dark_frame(hwnd, dark_theme());
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    case ql_result_message: {
        AcquireSRWLockExclusive(&jobs_lock);
        PreviewJob *job = finished_job;
        finished_job = NULL;
        ReleaseSRWLockExclusive(&jobs_lock);
        if (job) {
            free_job(displayed);
            displayed = job;
            if (job->ok && job->content.page_count > 0) requested_page = job->content.page_index;
            reset_text_rows();
            loading = FALSE;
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
    WNDCLASSEXW cls = { .cbSize = sizeof(cls), .lpfnWndProc = preview_proc, .hInstance = instance,
        .hCursor = LoadCursorW(NULL, IDC_ARROW), .lpszClassName = AS_QUICK_LOOK_PANEL_CLASS };
    if (!RegisterClassExW(&cls) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return NULL;

    HMONITOR monitor = MonitorFromWindow(source, MONITOR_DEFAULTTONEAREST);
    MONITORINFO info = { .cbSize = sizeof(info) };
    if (!GetMonitorInfoW(monitor, &info)) return NULL;
    RECT work = info.rcWork;
    UINT dpi = GetDpiForWindow(source);
    int width = as_dpi_scale(790, dpi), height = as_dpi_scale(548, dpi);
    int max_width = (work.right - work.left) * 9 / 10, max_height = (work.bottom - work.top) * 9 / 10;
    if (width > max_width) width = max_width;
    if (height > max_height) height = max_height;
    HWND hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE,
        AS_QUICK_LOOK_PANEL_CLASS, L"AquaShell 空格预览", WS_POPUP | WS_CAPTION | WS_SYSMENU,
        work.left + (work.right - work.left - width) / 2, work.top + (work.bottom - work.top - height) / 2,
        width, height, NULL, NULL, instance, NULL);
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
    if (current_path && wcscmp(current_path, path) == 0) return;

    size_t bytes = (wcslen(path) + 1) * sizeof(wchar_t);
    wchar_t *copy = malloc(bytes);
    if (!copy) return;
    memcpy(copy, path, bytes);
    if (!preview_window) preview_window = create_preview(source);
    if (!preview_window) {
        free(copy);
        return;
    }
    free(current_path);
    current_path = copy;
    open_failed = FALSE;
    hover_row = -1;
    free_job(displayed);
    displayed = NULL;
    reset_text_rows();
    InterlockedExchangePointer(&preview_source, source);
    request_page(preview_window, 0);
    if (visible) ShowWindow(preview_window, SW_SHOWNOACTIVATE);
}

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
    const as_ql_content *content = visible_content();
    if (!preview_window || !content) return FALSE;
    if (key != VK_PRIOR && key != VK_NEXT && key != VK_HOME && key != VK_END) return FALSE;
    if (content->kind == AS_QL_PDF && content->page_count) {
        int page = key == VK_HOME ? 0 : key == VK_END ? content->page_count - 1 :
            requested_page + (key == VK_PRIOR ? -1 : 1);
        if (page >= 0 && page < content->page_count && page != requested_page) request_page(preview_window, page);
        return TRUE;
    }
    RECT stage = layout(preview_window).stage;
    BOOL list = content->kind == AS_QL_DIRECTORY || content->kind == AS_QL_ARCHIVE;
    if (!list && content->kind != AS_QL_TEXT) return FALSE;
    int visible = list ? directory_rows(stage) : visible_rows(stage);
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
            RECT stage = layout(hwnd).stage;
            uint32_t background = pixels[(size_t)(stage.top + 4) * rc.right + stage.left + dip(hwnd, 26)] & 0xffffff;
            for (int y = stage.top + dip(hwnd, 17); y < stage.bottom - dip(hwnd, 17) && !ok; y++) {
                for (int x = stage.left + dip(hwnd, 16); x < stage.right - dip(hwnd, 16); x++) {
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
    wchar_t temp_dir[MAX_PATH], temp_file[MAX_PATH], text_file[MAX_PATH + 5], pdf_file[MAX_PATH + 5];
    wchar_t folder[MAX_PATH + 8], child[MAX_PATH + 32], entry[MAX_PATH + 32];
    DWORD length = GetTempPathW(ARRAYSIZE(temp_dir), temp_dir);
    if (!length || length >= ARRAYSIZE(temp_dir) || !GetTempFileNameW(temp_dir, L"aql", 0, temp_file)) return FALSE;
    swprintf(text_file, ARRAYSIZE(text_file), L"%ls.txt", temp_file);
    swprintf(pdf_file, ARRAYSIZE(pdf_file), L"%ls.pdf", temp_file);
    swprintf(folder, ARRAYSIZE(folder), L"%ls.folder", temp_file);
    swprintf(child, ARRAYSIZE(child), L"%ls\\子目录", folder);
    swprintf(entry, ARRAYSIZE(entry), L"%ls\\样本.txt", folder);
    static const char sample[] = "AquaShell preview\r\nTest row";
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
    BOOL have_text = write_preview_fixture(text_file, sample, sizeof(sample) - 1);
    BOOL have_pdf = write_preview_fixture(pdf_file, pdf, sizeof(pdf) - 1);
    BOOL have_folder = CreateDirectoryW(folder, NULL);
    BOOL have_child = have_folder && CreateDirectoryW(child, NULL);
    BOOL have_entry = have_folder && write_preview_fixture(entry, sample, sizeof(sample) - 1);
    BOOL ok = have_text && have_pdf && have_child && have_entry;
    if (ok) {
        show_preview(source, text_file, FALSE);
        as_quick_look_close();
        show_preview(source, text_file, FALSE);
        const as_ql_content *content = await_preview_fixture();
        ok = preview_window && as_quick_look_source() == source && content && content->kind == AS_QL_TEXT &&
            content->text && wcscmp(content->text, L"AquaShell preview\r\nTest row") == 0 &&
            preview_has_pixels(preview_window, FALSE) && row_count == 2;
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
        if (ok) {
            show_preview(source, folder, FALSE);
            content = await_preview_fixture();
            ok = content && content->kind == AS_QL_DIRECTORY && content->item_count == 2 &&
                content->items[0].directory && wcscmp(content->items[0].name, L"子目录") == 0 &&
                !content->items[1].directory && wcscmp(content->items[1].name, L"样本.txt") == 0 &&
                preview_has_pixels(preview_window, FALSE);
        }
        if (ok) {
            show_preview(source, child, FALSE);
            content = await_preview_fixture();
            ok = content && content->kind == AS_QL_DIRECTORY && !content->item_count && !content->truncated;
        }
        as_quick_look_close();
        ok = ok && !as_quick_look_source();
    }
    if (have_entry) DeleteFileW(entry);
    if (have_child) RemoveDirectoryW(child);
    if (have_folder) RemoveDirectoryW(folder);
    if (have_pdf) DeleteFileW(pdf_file);
    if (have_text) DeleteFileW(text_file);
    DeleteFileW(temp_file);
    return ok;
}
