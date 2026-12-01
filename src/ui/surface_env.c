#define COBJMACROS
#include "surface_env.h"
#include <dwmapi.h>
#include <objbase.h>
#include <shobjidl.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

static const GUID k_clsid_desktop_wallpaper =
    { 0xC2CF3110, 0x460E, 0x4FC1, { 0xB9, 0xD0, 0x8A, 0x1C, 0x0C, 0x9C, 0xC4, 0xBD } };
static const GUID k_iid_desktop_wallpaper =
    { 0xB92B56A9, 0x8B55, 0x4E14, { 0x9A, 0x89, 0x01, 0x99, 0xBB, 0xB6, 0xF9, 0x3B } };
static const GUID k_iid_shell_item_image_factory =
    { 0xBCC18B79, 0xBA16, 0x442F, { 0x80, 0xC4, 0x8A, 0x59, 0xC3, 0x0C, 0x46, 0x3B } };

typedef struct {
    RECT region;
    RECT sampled;
    BOOL has_sampled;
    BOOL pending;
    float luma;
    HWND hwnd;
    UINT msg;
} LumaSlot;

static LumaSlot g_slots[AS_SURFACE_SLOT_COUNT] = {
    { {0, 0, 0, 0}, {0, 0, 0, 0}, FALSE, FALSE, -1.0f, NULL, 0 },
    { {0, 0, 0, 0}, {0, 0, 0, 0}, FALSE, FALSE, -1.0f, NULL, 0 }
};
static CRITICAL_SECTION g_lock;
static BOOL g_lock_ready;
static BOOL g_worker_running;
static volatile LONG g_shutdown;

static AsColor color_from_colorref(COLORREF c)
{
    return as_rgba(GetRValue(c), GetGValue(c), GetBValue(c), 255);
}

void as_surface_env_query(AsSurfaceEnv *env, BOOL dark_theme)
{
    if (!env) return;
    as_surface_env_defaults(env, dark_theme);

    DWORD value = 1;
    DWORD size = sizeof(value);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
            L"EnableTransparency", RRF_RT_REG_DWORD, NULL, &value, &size) == ERROR_SUCCESS) {
        env->transparency_enabled = value != 0;
    }

    HIGHCONTRASTW hc;
    memset(&hc, 0, sizeof(hc));
    hc.cbSize = sizeof(hc);
    if (SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(hc), &hc, 0) && (hc.dwFlags & HCF_HIGHCONTRASTON)) {
        env->high_contrast = TRUE;
    }
    env->high_contrast_bg = color_from_colorref(GetSysColor(COLOR_WINDOW));
    env->high_contrast_text = color_from_colorref(GetSysColor(COLOR_WINDOWTEXT));

    SYSTEM_POWER_STATUS power;
    if (GetSystemPowerStatus(&power) && (power.SystemStatusFlag & 1)) env->battery_saver = TRUE;

    DWORD argb = 0;
    BOOL opaque = FALSE;
    if (SUCCEEDED(DwmGetColorizationColor(&argb, &opaque))) {
        env->system_accent = as_rgba((uint8_t)(argb >> 16), (uint8_t)(argb >> 8), (uint8_t)argb, 255);
    }
}

static float g_linear_lut[256];
static BOOL g_lut_ready;

static void ensure_lut(void)
{
    if (g_lut_ready) return;
    for (int i = 0; i < 256; i++) {
        float c = (float)i / 255.0f;
        g_linear_lut[i] = c <= 0.04045f ? (c / 12.92f) : powf((c + 0.055f) / 1.055f, 2.4f);
    }
    g_lut_ready = TRUE;
}

static float luma_of_colorref(COLORREF c)
{
    return as_surface_luminance(color_from_colorref(c));
}

static float sample_bitmap_luma(HBITMAP hbmp, int position, int mon_w, int mon_h, RECT region, float fallback)
{
    BITMAP bm;
    if (!GetObjectW(hbmp, sizeof(bm), &bm) || bm.bmWidth <= 0 || bm.bmHeight <= 0) return -1.0f;
    RECT img_rc;
    if (!as_surface_wallpaper_region(position, mon_w, mon_h, bm.bmWidth, bm.bmHeight, region, &img_rc)) {
        return fallback;
    }

    BITMAPINFO bi;
    memset(&bi, 0, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = bm.bmWidth;
    bi.bmiHeader.biHeight = -bm.bmHeight;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    size_t count = (size_t)bm.bmWidth * (size_t)bm.bmHeight;
    uint32_t *px = (uint32_t *)malloc(count * sizeof(uint32_t));
    if (!px) return -1.0f;

    float result = -1.0f;
    HDC dc = GetDC(NULL);
    if (dc && GetDIBits(dc, hbmp, 0, (UINT)bm.bmHeight, px, &bi, DIB_RGB_COLORS) > 0) {
        ensure_lut();
        double sum = 0.0;
        long n = 0;
        for (LONG y = img_rc.top; y < img_rc.bottom; y++) {
            const uint32_t *row = px + (size_t)y * (size_t)bm.bmWidth;
            for (LONG x = img_rc.left; x < img_rc.right; x++) {
                uint32_t p = row[x];
                sum += 0.2126f * g_linear_lut[(p >> 16) & 0xFF] + 0.7152f * g_linear_lut[(p >> 8) & 0xFF] +
                    0.0722f * g_linear_lut[p & 0xFF];
                n++;
            }
        }
        if (n > 0) result = (float)(sum / (double)n);
    }
    if (dc) ReleaseDC(NULL, dc);
    free(px);
    return result;
}

static HBITMAP wallpaper_thumbnail(const wchar_t *path)
{
    if (!path || !path[0]) return NULL;
    IShellItemImageFactory *factory = NULL;
    if (FAILED(SHCreateItemFromParsingName(path, NULL, &k_iid_shell_item_image_factory, (void **)&factory)) ||
        !factory) return NULL;
    SIZE size = {256, 256};
    HBITMAP bitmap = NULL;
    IShellItemImageFactory_GetImage(factory, size, SIIGBF_THUMBNAILONLY, &bitmap);
    IShellItemImageFactory_Release(factory);
    return bitmap;
}

HBITMAP as_surface_wallpaper_thumbnail(HMONITOR monitor)
{
    IDesktopWallpaper *wallpaper = NULL;
    if (FAILED(CoCreateInstance(&k_clsid_desktop_wallpaper, NULL, CLSCTX_ALL,
            &k_iid_desktop_wallpaper, (void **)&wallpaper)) || !wallpaper) return NULL;

    MONITORINFO info = {0};
    info.cbSize = sizeof(info);
    UINT count = 0;
    LPWSTR path = NULL;
    if (GetMonitorInfoW(monitor, &info) && SUCCEEDED(IDesktopWallpaper_GetMonitorDevicePathCount(wallpaper, &count))) {
        for (UINT i = 0; i < count; i++) {
            LPWSTR id = NULL;
            RECT rect;
            if (FAILED(IDesktopWallpaper_GetMonitorDevicePathAt(wallpaper, i, &id)) || !id) continue;
            BOOL same = SUCCEEDED(IDesktopWallpaper_GetMonitorRECT(wallpaper, id, &rect)) &&
                EqualRect(&rect, &info.rcMonitor);
            if (same) IDesktopWallpaper_GetWallpaper(wallpaper, id, &path);
            CoTaskMemFree(id);
            if (same) break;
        }
    }
    if (!path) IDesktopWallpaper_GetWallpaper(wallpaper, NULL, &path);
    HBITMAP bitmap = wallpaper_thumbnail(path);
    CoTaskMemFree(path);
    IDesktopWallpaper_Release(wallpaper);
    return bitmap;
}

static float sample_wallpaper_luma(RECT region)
{
    IDesktopWallpaper *dw = NULL;
    if (FAILED(CoCreateInstance(&k_clsid_desktop_wallpaper, NULL, CLSCTX_ALL, &k_iid_desktop_wallpaper, (void **)&dw)) || !dw) {
        return -1.0f;
    }

    POINT center = { (region.left + region.right) / 2, (region.top + region.bottom) / 2 };
    LPWSTR path = NULL;
    RECT mon_rc = {0};
    BOOL have_mon = FALSE;
    UINT count = 0;
    if (SUCCEEDED(IDesktopWallpaper_GetMonitorDevicePathCount(dw, &count))) {
        for (UINT i = 0; i < count && !have_mon; i++) {
            LPWSTR id = NULL;
            if (FAILED(IDesktopWallpaper_GetMonitorDevicePathAt(dw, i, &id)) || !id) continue;
            RECT rc;
            if (SUCCEEDED(IDesktopWallpaper_GetMonitorRECT(dw, id, &rc)) && PtInRect(&rc, center)) {
                mon_rc = rc;
                have_mon = TRUE;
                if (FAILED(IDesktopWallpaper_GetWallpaper(dw, id, &path))) path = NULL;
            }
            CoTaskMemFree(id);
        }
    }
    if (!have_mon) {
        HMONITOR mon = MonitorFromPoint(center, MONITOR_DEFAULTTOPRIMARY);
        MONITORINFO mi;
        mi.cbSize = sizeof(mi);
        if (!GetMonitorInfoW(mon, &mi)) {
            IDesktopWallpaper_Release(dw);
            return -1.0f;
        }
        mon_rc = mi.rcMonitor;
        if (FAILED(IDesktopWallpaper_GetWallpaper(dw, NULL, &path))) path = NULL;
    }

    COLORREF bg = GetSysColor(COLOR_DESKTOP);
    COLORREF wp_bg = 0;
    if (SUCCEEDED(IDesktopWallpaper_GetBackgroundColor(dw, &wp_bg))) bg = wp_bg;
    float bg_luma = luma_of_colorref(bg);

    DESKTOP_WALLPAPER_POSITION pos = DWPOS_FILL;
    if (FAILED(IDesktopWallpaper_GetPosition(dw, &pos))) pos = DWPOS_FILL;

    float result = bg_luma;
    if (path && path[0]) {
        HBITMAP hbmp = wallpaper_thumbnail(path);
        if (hbmp) {
            RECT rel = { region.left - mon_rc.left, region.top - mon_rc.top,
                region.right - mon_rc.left, region.bottom - mon_rc.top };
            result = sample_bitmap_luma(hbmp, (int)pos, mon_rc.right - mon_rc.left, mon_rc.bottom - mon_rc.top,
                rel, bg_luma);
            DeleteObject(hbmp);
        } else {
            result = -1.0f;
        }
    }
    if (path) CoTaskMemFree(path);
    IDesktopWallpaper_Release(dw);
    return result;
}

static DWORD WINAPI luma_worker(LPVOID param)
{
    (void)param;
    HRESULT co = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    for (;;) {
        int slot = -1;
        RECT region = {0};
        EnterCriticalSection(&g_lock);
        for (int i = 0; i < AS_SURFACE_SLOT_COUNT; i++) {
            if (g_slots[i].pending) {
                slot = i;
                region = g_slots[i].region;
                g_slots[i].pending = FALSE;
                break;
            }
        }
        if (slot < 0 || g_shutdown) g_worker_running = FALSE;
        LeaveCriticalSection(&g_lock);
        if (slot < 0 || g_shutdown) break;

        float luma = sample_wallpaper_luma(region);

        EnterCriticalSection(&g_lock);
        g_slots[slot].luma = luma;
        HWND hwnd = g_slots[slot].hwnd;
        UINT msg = g_slots[slot].msg;
        LeaveCriticalSection(&g_lock);
        if (hwnd && msg && !g_shutdown) PostMessageW(hwnd, msg, (WPARAM)slot, 0);
    }
    if (SUCCEEDED(co)) CoUninitialize();
    return 0;
}

void as_surface_env_request_luma(AsSurfaceSlot slot, RECT screen_region, HWND notify_hwnd, UINT msg, BOOL force)
{
    if ((unsigned)slot >= AS_SURFACE_SLOT_COUNT || g_shutdown) return;
    if (screen_region.right <= screen_region.left || screen_region.bottom <= screen_region.top) return;
    if (!g_lock_ready) {
        InitializeCriticalSection(&g_lock);
        g_lock_ready = TRUE;
    }

    EnterCriticalSection(&g_lock);
    LumaSlot *s = &g_slots[slot];
    s->hwnd = notify_hwnd;
    s->msg = msg;
    BOOL same = s->has_sampled && EqualRect(&s->sampled, &screen_region);
    if (force || !same) {
        s->region = screen_region;
        s->sampled = screen_region;
        s->has_sampled = TRUE;
        s->pending = TRUE;
    }
    BOOL start = s->pending && !g_worker_running;
    if (start) g_worker_running = TRUE;
    LeaveCriticalSection(&g_lock);

    if (start) {
        HANDLE th = CreateThread(NULL, 0, luma_worker, NULL, 0, NULL);
        if (th) {
            CloseHandle(th);
        } else {
            EnterCriticalSection(&g_lock);
            g_worker_running = FALSE;
            LeaveCriticalSection(&g_lock);
        }
    }
}

float as_surface_env_luma(AsSurfaceSlot slot)
{
    if ((unsigned)slot >= AS_SURFACE_SLOT_COUNT || !g_lock_ready) return -1.0f;
    EnterCriticalSection(&g_lock);
    float v = g_slots[slot].luma;
    LeaveCriticalSection(&g_lock);
    return v;
}

void as_surface_env_shutdown(void)
{
    InterlockedExchange(&g_shutdown, 1);
    if (!g_lock_ready) return;
    EnterCriticalSection(&g_lock);
    for (int i = 0; i < AS_SURFACE_SLOT_COUNT; i++) {
        g_slots[i].hwnd = NULL;
        g_slots[i].pending = FALSE;
    }
    LeaveCriticalSection(&g_lock);
}
