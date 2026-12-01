#include "sp_widgets.h"
#include "../ui/surface_env.h"
#include <objbase.h>
#include <math.h>
#include <stdlib.h>
#include <stdio.h>
#include <wchar.h>

typedef struct SpWallpaperJob {
    volatile LONG refs, ready;
    HWND hwnd;
    HMONITOR monitor;
    AsBitmap *bitmap;
} SpWallpaperJob;

static void wallpaper_release(SpWallpaperJob *job)
{
    if (job && InterlockedDecrement(&job->refs) == 0) {
        as_bitmap_destroy(job->bitmap);
        free(job);
    }
}

static DWORD WINAPI wallpaper_worker(void *arg)
{
    SpWallpaperJob *job = (SpWallpaperJob *)arg;
    HRESULT hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    if (SUCCEEDED(hr)) {
        HBITMAP thumb = as_surface_wallpaper_thumbnail(job->monitor);
        if (thumb) {
            job->bitmap = as_bitmap_from_opaque_hbitmap_sta(thumb);
            DeleteObject(thumb);
        }
        CoUninitialize();
    }
    InterlockedExchange(&job->ready, 1);
    PostMessageW(job->hwnd, k_sp_msg_wallpaper_ready, 0, 0);
    wallpaper_release(job);
    return 0;
}

void sp_preview_wallpaper_request(SpState *st, BOOL refresh)
{
    if (st->selftest || !st->hwnd) return;
    HMONITOR monitor = MonitorFromWindow(st->hwnd, MONITOR_DEFAULTTONEAREST);
    if (!refresh && st->wallpaper_monitor == monitor) return;
    SpWallpaperJob *job = (SpWallpaperJob *)calloc(1, sizeof(*job));
    if (!job) return;
    job->refs = 2;
    job->hwnd = st->hwnd;
    job->monitor = monitor;
    HANDLE thread = CreateThread(NULL, 0, wallpaper_worker, job, 0, NULL);
    if (!thread) { free(job); return; }
    CloseHandle(thread);
    wallpaper_release(st->wallpaper_job);
    st->wallpaper_job = job;
    st->wallpaper_monitor = monitor;
}

void sp_preview_wallpaper_ready(SpState *st)
{
    SpWallpaperJob *job = st->wallpaper_job;
    if (!job || !InterlockedCompareExchange(&job->ready, 0, 0)) return;
    AsBitmap *blur = as_bitmap_blur(job->bitmap, 4.0f);
    as_bitmap_destroy(st->wallpaper);
    if (!blur) {
        blur = job->bitmap;
        job->bitmap = NULL;
    }
    st->wallpaper = blur;
    st->wallpaper_job = NULL;
    wallpaper_release(job);
    sp_invalidate(st);
}

void sp_preview_wallpaper_close(SpState *st)
{
    wallpaper_release(st->wallpaper_job);
    as_bitmap_destroy(st->wallpaper);
}

void sp_paint_surface_sample(SpState *st, const AsSurfaceStyle *style, BOOL dock,
    float x, float y, float w, float h, float scale)
{
    AsSurfaceEnv env = st->preview_env;
    env.dark_theme = st->dark;
    AsSurfaceResolved res;
    as_surface_resolve(style, &env, dock, 96, &res);
    AsPlateSpec plate = {0};
    BOOL rounded = dock || st->cfg.menu_bar.floating;
    plate.radius = rounded ? fminf(res.corner_px * scale, h * 0.48f) : 0;
    plate.fill = res.effective == AS_MAT_ACRYLIC ? res.accent_gradient : res.fill;
    plate.border = res.border;
    plate.border_px = fmaxf(0.6f, scale);
    plate.shadow_alpha = rounded ? res.shadow_alpha : 0;
    plate.shadow_blur_px = 16 * scale;
    plate.shadow_offset_y = 4 * scale;
    plate.highlight = res.highlight;
    plate.edge = res.edge;
    plate.noise = res.noise;
    plate.dp = scale;
    plate.dark = st->dark;
    plate.bar = !rounded;
    as_canvas_draw_plate(st->canvas, x, y, w, h, &plate);
}

void sp_draw_desktop_preview(SpState *st, float x, float y, float w, float h,
    const AsSurfaceStyle *menu, const AsSurfaceStyle *dock, int menu_height, int icon_size)
{
    if (!painting(st)) return;
    float scale = w / 880;
    float radius = fminf(S(st, 12), h * 0.12f);
    as_canvas_round_rect(st->canvas, x, y, w, h, radius, rgb(st->dark ? 0x183849 : 0x5DA9B4), SP_NONE, 0);
    if (as_canvas_push_rounded_clip(st->canvas, x, y, w, h, radius)) {
        if (st->wallpaper) {
            SIZE bitmap = as_bitmap_size(st->wallpaper);
            float fit = fmaxf(w / bitmap.cx, h / bitmap.cy);
            float bw = fit * bitmap.cx, bh = fit * bitmap.cy;
            as_canvas_draw_bitmap(st->canvas, st->wallpaper, x + (w - bw) * 0.5f, y + (h - bh) * 0.5f, bw, bh);
        } else {
            as_canvas_fill_ellipse(st->canvas, x + w * 0.64f, y + h * 0.76f, w * 0.60f, h * 0.44f,
                rgb(st->dark ? 0x276A73 : 0x4F8ABF));
            as_canvas_fill_ellipse(st->canvas, x + w * 0.73f, y + h * 0.98f, w * 0.47f, h * 0.48f,
                rgb(st->dark ? 0x63508A : 0x807AAE));
        }
        float bar_h = fmaxf(3, (float)menu_height * scale);
        float bar_gap = st->cfg.menu_bar.floating ? 8 * scale : 0;
        sp_paint_surface_sample(st, menu, FALSE, x + bar_gap, y + bar_gap, w - bar_gap * 2, bar_h, scale);
        if (w >= S(st, 220)) {
            AsSurfaceEnv env = st->preview_env;
            env.dark_theme = st->dark;
            AsSurfaceResolved res;
            as_surface_resolve(menu, &env, FALSE, 96, &res);
            AsTextStyle small = {SP_FONT, bar_h * 0.54f, 600, res.text, AS_TEXT_ALIGN_LEFT, FALSE};
            as_canvas_draw_text(st->canvas, x + bar_gap + bar_h * 0.60f, y + bar_gap, w * 0.3f, bar_h, L"\u684c\u9762", small, FALSE);
            SYSTEMTIME local;
            GetLocalTime(&local);
            wchar_t clock[16];
            swprintf(clock, ARRAYSIZE(clock), L"%02u:%02u", local.wHour, local.wMinute);
            small.align = AS_TEXT_ALIGN_RIGHT;
            as_canvas_draw_text(st->canvas, x + w * 0.75f, y + bar_gap, w * 0.25f - bar_gap - bar_h * 0.6f, bar_h, clock, small, FALSE);
        }
        float icon = (float)icon_size * scale * 0.81f;
        float gutter = fmaxf(1, 7 * scale);
        float plate_w = icon * 7 + gutter * 9, plate_h = icon + gutter * 2;
        float left = x + (w - plate_w) / 2, top = y + h - plate_h - gutter;
        sp_paint_surface_sample(st, dock, TRUE, left, top, plate_w, plate_h, scale);
        static const uint32_t colors[] = {0x53A8FF, 0x75B889, 0x7658DF, 0xF59C56, 0xF66C81, 0x4AA3AA, 0xA3A7B7};
        float ix = left + gutter;
        for (size_t i = 0; i < ARRAYSIZE(colors); i++) {
            if (i == 5) {
                as_canvas_line(st->canvas, ix, top + gutter, ix, top + plate_h - gutter,
                    as_rgba(255, 255, 255, 120), fmaxf(0.5f, scale));
                ix += gutter;
            }
            as_canvas_round_rect(st->canvas, ix, top + gutter, icon, icon, icon * 0.23f, rgb(colors[i]), SP_NONE, 0);
            ix += icon + gutter;
        }
        as_canvas_pop_opacity(st->canvas);
    }
    as_canvas_round_rect(st->canvas, x, y, w, h, radius, SP_NONE, st->pal.border, S(st, 1));
}
