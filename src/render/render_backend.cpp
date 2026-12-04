#include "../native/win32_common.h"
#include "render.h"
#include "transition_gpu.h"
#include "../core/log.h"

#include <d3d11.h>
#include <dxgi1_2.h>
#include <dxgi1_3.h>
#include <dxgi1_6.h>
#include <d2d1_1.h>
#include <d2d1helper.h>
#include <dwrite.h>
#include <dcomp.h>
#include <dwmapi.h>
#include <wincodec.h>
#include <shobjidl.h>
#include <shellapi.h>
#include <uxtheme.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif
#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE 33
#endif
#ifndef DWMWA_BORDER_COLOR
#define DWMWA_BORDER_COLOR 34
#endif
#ifndef DWMWA_COLOR_NONE
#define DWMWA_COLOR_NONE 0xFFFFFFFEu
#endif

typedef DWORD (WINAPI *PFN_DCompositionWaitForCompositorClock)(UINT count, const HANDLE *handles, DWORD timeoutInMs);

typedef struct {
    int AccentState;
    int AccentFlags;
    DWORD GradientColor;
    int AnimationId;
} WinAccentPolicy;

typedef struct {
    int Attribute;
    PVOID Data;
    SIZE_T SizeOfData;
} WinCompAttrData;

typedef BOOL (WINAPI *PFN_SetWindowCompositionAttribute)(HWND hwnd, WinCompAttrData *data);

struct AsBitmap {
    int width;
    int height;
    int stride;
    uint8_t *pixels; /* 32bpp pre-multiplied BGRA */
};

struct AsVisual {
    IDCompositionVisual *visual;
    IDCompositionScaleTransform *scale_tx;
    IDCompositionEffectGroup *fx_group;
    IDCompositionRectangleClip *clip;
    IDCompositionSurface *surface;
    int surf_w;
    int surf_h;
    float x;
    float y;
    float scale_x;
    float scale_y;
    float opacity;
    BOOL visible;
    BOOL attached_to_root;
    int hit_tag;
    RECT hit_rect;
};

enum { AS_MAX_WINDOW_VISUALS = 512 };

struct AsWindow {
    HWND hwnd;
    IDCompositionTarget *target;
    IDCompositionVisual *root;
    IDCompositionScaleTransform *root_scale_tx;
    IDCompositionEffectGroup *root_fx;
    float root_opacity;
    float root_scale;
    AsVisual *visuals[AS_MAX_WINDOW_VISUALS];
    int visual_count;
    BOOL acrylic_enabled;
    int accent_state;
    RECT bounds;
};

static struct {
    BOOL initialized;
    BOOL hardware_gpu;
    ID3D11Device *d3d_device;
    ID3D11DeviceContext *d3d_context;
    IDXGIDevice *dxgi_device;
    ID2D1Factory1 *d2d_factory;
    ID2D1Device *d2d_device;
    ID2D1DeviceContext *d2d_context;
    IDWriteFactory *dwrite_factory;
    IWICImagingFactory *wic_factory;
    IDCompositionDevice *dcomp_device;
    HMODULE dcomp_module;
    PFN_DCompositionWaitForCompositorClock wait_clock_fn;
    PFN_SetWindowCompositionAttribute set_wca_fn;
    ID2D1Bitmap1 *noise_bmp;
    LARGE_INTEGER qpc_freq;
    int live_windows;
    int live_visuals;
    volatile LONG live_bitmaps;
    uint64_t window_commits;
} g_rc;

template <typename T>
static inline void safe_release(T *&ptr)
{
    if (ptr) {
        ptr->Release();
        ptr = nullptr;
    }
}

static inline D2D1_COLOR_F to_d2d_color(AsColor c)
{
    return D2D1::ColorF(
        (float)c.r / 255.0f,
        (float)c.g / 255.0f,
        (float)c.b / 255.0f,
        (float)c.a / 255.0f
    );
}

static BOOL create_gpu_devices(void)
{
    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_SINGLETHREADED;
    D3D_FEATURE_LEVEL levels[] = {
        D3D_FEATURE_LEVEL_11_1,
        D3D_FEATURE_LEVEL_11_0,
        D3D_FEATURE_LEVEL_10_1,
        D3D_FEATURE_LEVEL_10_0,
    };
    D3D_FEATURE_LEVEL chosen = D3D_FEATURE_LEVEL_11_0;

    HRESULT hr = E_FAIL;

    /* On hybrid-GPU laptops (iGPU + dGPU), prefer the power-saving hardware adapter (same as DWM) */
    IDXGIFactory6 *factory6 = nullptr;
    if (SUCCEEDED(CreateDXGIFactory1(__uuidof(IDXGIFactory6), (void **)&factory6)) && factory6) {
        for (UINT idx = 0; ; idx++) {
            IDXGIAdapter1 *adapter = nullptr;
            if (FAILED(factory6->EnumAdapterByGpuPreference(
                    idx, DXGI_GPU_PREFERENCE_MINIMUM_POWER, __uuidof(IDXGIAdapter1), (void **)&adapter)) || !adapter) {
                break;
            }
            DXGI_ADAPTER_DESC1 desc = {};
            if (SUCCEEDED(adapter->GetDesc1(&desc)) && (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) == 0) {
                hr = D3D11CreateDevice(
                    adapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr, flags,
                    levels, ARRAYSIZE(levels), D3D11_SDK_VERSION,
                    &g_rc.d3d_device, &chosen, &g_rc.d3d_context);
                adapter->Release();
                if (SUCCEEDED(hr)) break;
            } else {
                adapter->Release();
            }
        }
        factory6->Release();
    }

    if (FAILED(hr)) {
        hr = D3D11CreateDevice(
            nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags,
            levels, ARRAYSIZE(levels), D3D11_SDK_VERSION,
            &g_rc.d3d_device, &chosen, &g_rc.d3d_context);
    }
    if (SUCCEEDED(hr)) {
        g_rc.hardware_gpu = TRUE;
    } else {
        g_rc.hardware_gpu = FALSE;
        hr = D3D11CreateDevice(
            nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags,
            levels, ARRAYSIZE(levels), D3D11_SDK_VERSION,
            &g_rc.d3d_device, &chosen, &g_rc.d3d_context);
        if (FAILED(hr)) return FALSE;
    }

    hr = g_rc.d3d_device->QueryInterface(__uuidof(IDXGIDevice), (void **)&g_rc.dxgi_device);
    if (FAILED(hr)) return FALSE;

    if (!g_rc.d2d_factory) {
        D2D1_FACTORY_OPTIONS opts = {};
        hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1),
            &opts, (void **)&g_rc.d2d_factory);
        if (FAILED(hr)) return FALSE;
    }

    hr = g_rc.d2d_factory->CreateDevice(g_rc.dxgi_device, &g_rc.d2d_device);
    if (FAILED(hr)) return FALSE;

    hr = g_rc.d2d_device->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &g_rc.d2d_context);
    if (FAILED(hr)) return FALSE;

    hr = DCompositionCreateDevice(g_rc.dxgi_device, __uuidof(IDCompositionDevice), (void **)&g_rc.dcomp_device);
    if (FAILED(hr)) return FALSE;

    return TRUE;
}

extern "C" BOOL as_render_init(void)
{
    if (g_rc.initialized) return TRUE;

    QueryPerformanceFrequency(&g_rc.qpc_freq);

    HRESULT hr = DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED,
        __uuidof(IDWriteFactory), (IUnknown **)&g_rc.dwrite_factory);
    if (FAILED(hr)) {
        as_render_shutdown();
        return FALSE;
    }

    hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
        __uuidof(IWICImagingFactory), (void **)&g_rc.wic_factory);
    if (FAILED(hr)) {
        as_render_shutdown();
        return FALSE;
    }

    if (!create_gpu_devices()) {
        as_render_shutdown();
        return FALSE;
    }

    g_rc.dcomp_module = LoadLibraryW(L"dcomp.dll");
    if (g_rc.dcomp_module) {
        g_rc.wait_clock_fn = reinterpret_cast<PFN_DCompositionWaitForCompositorClock>(
            reinterpret_cast<void *>(GetProcAddress(g_rc.dcomp_module, "DCompositionWaitForCompositorClock")));
    }

    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (user32) {
        g_rc.set_wca_fn = reinterpret_cast<PFN_SetWindowCompositionAttribute>(
            reinterpret_cast<void *>(GetProcAddress(user32, "SetWindowCompositionAttribute")));
    }

    g_rc.initialized = TRUE;
    return TRUE;
}

extern "C" void as_render_shutdown(void)
{
    as_transition_gpu_release_pipeline();
    safe_release(g_rc.noise_bmp);
    safe_release(g_rc.dcomp_device);
    safe_release(g_rc.d2d_context);
    safe_release(g_rc.d2d_device);
    safe_release(g_rc.d2d_factory);
    safe_release(g_rc.dxgi_device);
    safe_release(g_rc.d3d_context);
    safe_release(g_rc.d3d_device);
    safe_release(g_rc.dwrite_factory);
    safe_release(g_rc.wic_factory);

    if (g_rc.dcomp_module) {
        FreeLibrary(g_rc.dcomp_module);
        g_rc.dcomp_module = nullptr;
    }
    g_rc.wait_clock_fn = nullptr;
    g_rc.set_wca_fn = nullptr;
    g_rc.initialized = FALSE;
}

static AsColor g_ui_accent;

extern "C" void as_render_set_ui_accent(AsColor accent)
{
    g_ui_accent = accent;
}

extern "C" AsColor as_render_ui_accent(BOOL dark)
{
    return g_ui_accent.a ? g_ui_accent :
        (dark ? as_rgba(10, 132, 255, 255) : as_rgba(0, 122, 255, 255));
}

extern "C" void as_render_trim_memory(void)
{
    if (g_rc.dcomp_device) {
        g_rc.dcomp_device->Commit();
    }
    if (g_rc.d2d_device) {
        g_rc.d2d_device->ClearResources(0);
    }
    if (g_rc.d3d_context) {
        g_rc.d3d_context->ClearState();
        g_rc.d3d_context->Flush();
    }
    if (g_rc.dxgi_device) {
        IDXGIDevice3 *dxgi3 = nullptr;
        if (SUCCEEDED(g_rc.dxgi_device->QueryInterface(__uuidof(IDXGIDevice3), (void **)&dxgi3)) && dxgi3) {
            dxgi3->Trim();
            dxgi3->Release();
        }
    }
    CoFreeUnusedLibraries();
    SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1);
}

extern "C" AsRenderStats as_render_get_stats(void)
{
    AsRenderStats s = {};
    s.live_windows = g_rc.live_windows;
    s.live_visuals = g_rc.live_visuals;
    s.live_bitmaps = (int)InterlockedCompareExchange(&g_rc.live_bitmaps, 0, 0);
    s.window_commits = g_rc.window_commits;
    s.initialized = g_rc.initialized;
    s.using_dcomp_clock = g_rc.wait_clock_fn != nullptr;
    s.using_hardware_gpu = g_rc.hardware_gpu;
    return s;
}

extern "C" double as_render_qpc_seconds(void)
{
    LARGE_INTEGER now = {};
    if (!g_rc.qpc_freq.QuadPart) QueryPerformanceFrequency(&g_rc.qpc_freq);
    QueryPerformanceCounter(&now);
    return (double)now.QuadPart / (double)g_rc.qpc_freq.QuadPart;
}

extern "C" void as_render_wait_frame(DWORD max_wait_ms)
{
    DWORD cap_ms = max_wait_ms ? max_wait_ms : 32;
    if (g_rc.wait_clock_fn) {
        DWORD res = g_rc.wait_clock_fn(0, nullptr, cap_ms);
        if (res == WAIT_OBJECT_0 || res == WAIT_TIMEOUT) {
            return;
        }
    }
    if (FAILED(DwmFlush())) {
        Sleep(8);
    }
}

extern "C" BOOL as_render_get_gpu_handles(void **out_d3d_device, void **out_d3d_context,
    void **out_dxgi_device, void **out_dcomp_device)
{
    if (!g_rc.initialized || !g_rc.d3d_device || !g_rc.d3d_context ||
        !g_rc.dxgi_device || !g_rc.dcomp_device) {
        return FALSE;
    }
    if (out_d3d_device) *out_d3d_device = g_rc.d3d_device;
    if (out_d3d_context) *out_d3d_context = g_rc.d3d_context;
    if (out_dxgi_device) *out_dxgi_device = g_rc.dxgi_device;
    if (out_dcomp_device) *out_dcomp_device = g_rc.dcomp_device;
    return TRUE;
}

/* --- WIC Bitmap Decoding --- */

static AsBitmap *bitmap_from_wic_source_ex(IWICImagingFactory *wic, IWICBitmapSource *source, int target_px)
{
    if (!source || !wic) return nullptr;

    UINT src_w = 0, src_h = 0;
    if (FAILED(source->GetSize(&src_w, &src_h)) || !src_w || !src_h) return nullptr;

    IWICBitmapScaler *scaler = nullptr;
    IWICBitmapSource *stage = source;
    stage->AddRef();

    if (target_px > 0 && ((int)src_w != target_px || (int)src_h != target_px)) {
        const WICBitmapInterpolationMode kHighQualityCubic = static_cast<WICBitmapInterpolationMode>(4);
        if (SUCCEEDED(wic->CreateBitmapScaler(&scaler)) &&
            (SUCCEEDED(scaler->Initialize(source, (UINT)target_px, (UINT)target_px, kHighQualityCubic)) ||
             SUCCEEDED(scaler->Initialize(source, (UINT)target_px, (UINT)target_px, WICBitmapInterpolationModeFant)))) {
            stage->Release();
            stage = scaler;
            src_w = (UINT)target_px;
            src_h = (UINT)target_px;
        } else {
            safe_release(scaler);
        }
    }

    IWICFormatConverter *converter = nullptr;
    if (FAILED(wic->CreateFormatConverter(&converter))) {
        stage->Release();
        return nullptr;
    }

    HRESULT hr = converter->Initialize(
        stage,
        GUID_WICPixelFormat32bppPBGRA,
        WICBitmapDitherTypeNone,
        nullptr,
        0.0f,
        WICBitmapPaletteTypeMedianCut);
    stage->Release();
    if (FAILED(hr)) {
        converter->Release();
        return nullptr;
    }

    int stride = (int)src_w * 4;
    size_t byte_len = (size_t)stride * (size_t)src_h;
    uint8_t *pixels = (uint8_t *)malloc(byte_len);
    if (!pixels) {
        converter->Release();
        return nullptr;
    }

    hr = converter->CopyPixels(nullptr, (UINT)stride, (UINT)byte_len, pixels);
    converter->Release();
    if (FAILED(hr)) {
        free(pixels);
        return nullptr;
    }

    AsBitmap *bmp = (AsBitmap *)calloc(1, sizeof(AsBitmap));
    if (!bmp) {
        free(pixels);
        return nullptr;
    }
    bmp->width = (int)src_w;
    bmp->height = (int)src_h;
    bmp->stride = stride;
    bmp->pixels = pixels;
    InterlockedIncrement(&g_rc.live_bitmaps);
    return bmp;
}

static AsBitmap *bitmap_load_file_with_wic(IWICImagingFactory *wic, const wchar_t *path)
{
    if (!path || !path[0] || !wic) return nullptr;
    if (GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES) return nullptr;

    IWICBitmapDecoder *decoder = nullptr;
    HRESULT hr = wic->CreateDecoderFromFilename(
        path, nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder);
    if (FAILED(hr)) return nullptr;

    IWICBitmapFrameDecode *frame = nullptr;
    hr = decoder->GetFrame(0, &frame);
    decoder->Release();
    if (FAILED(hr)) return nullptr;

    AsBitmap *bmp = bitmap_from_wic_source_ex(wic, frame, 0);
    frame->Release();
    return bmp;
}

static AsBitmap *bitmap_load_shell_with_wic(IWICImagingFactory *wic, const wchar_t *shell_or_exe,
    const wchar_t *fallback_icon_file, int icon_index, int target_px)
{
    if (!wic) return nullptr;
    int desired = target_px > 0 ? target_px : 256;

    if (shell_or_exe && shell_or_exe[0]) {
        wchar_t expanded[AS_PATH_CAP];
        DWORD len = ExpandEnvironmentStringsW(shell_or_exe, expanded, ARRAYSIZE(expanded));
        const wchar_t *parse_name = (len && len < ARRAYSIZE(expanded)) ? expanded : shell_or_exe;

        IShellItemImageFactory *img_factory = nullptr;
        if (SUCCEEDED(SHCreateItemFromParsingName(parse_name, nullptr,
                __uuidof(IShellItemImageFactory), (void **)&img_factory)) && img_factory) {
            SIZE sz = { desired, desired };
            HBITMAP hbmp = nullptr;
            HRESULT hr = img_factory->GetImage(sz, SIIGBF_ICONONLY | SIIGBF_BIGGERSIZEOK, &hbmp);
            img_factory->Release();
            if (SUCCEEDED(hr) && hbmp) {
                IWICBitmap *wic_bmp = nullptr;
                AsBitmap *result = nullptr;
                if (SUCCEEDED(wic->CreateBitmapFromHBITMAP(
                        hbmp, nullptr, WICBitmapUseAlpha, &wic_bmp)) && wic_bmp) {
                    result = bitmap_from_wic_source_ex(wic, wic_bmp, desired);
                    wic_bmp->Release();
                }
                if (result && result->pixels) {
                    /* Legacy GDI 32bpp icons without alpha have A=0 everywhere; retry ignoring alpha */
                    BOOL any_alpha = FALSE;
                    int total_px = result->width * result->height;
                    for (int i = 0; i < total_px; i++) {
                        if (result->pixels[i * 4 + 3] != 0) {
                            any_alpha = TRUE;
                            break;
                        }
                    }
                    if (!any_alpha) {
                        as_bitmap_destroy(result);
                        result = nullptr;
                        IWICBitmap *opaque_bmp = nullptr;
                        if (SUCCEEDED(wic->CreateBitmapFromHBITMAP(
                                hbmp, nullptr, WICBitmapIgnoreAlpha, &opaque_bmp)) && opaque_bmp) {
                            result = bitmap_from_wic_source_ex(wic, opaque_bmp, desired);
                            opaque_bmp->Release();
                        }
                    }
                }
                DeleteObject(hbmp);
                if (result) return result;
            }
        }
    }

    HICON icon = nullptr;
    if (fallback_icon_file && fallback_icon_file[0]) {
        wchar_t expanded[AS_PATH_CAP];
        DWORD len = ExpandEnvironmentStringsW(fallback_icon_file, expanded, ARRAYSIZE(expanded));
        if (len && len < ARRAYSIZE(expanded)) {
            ExtractIconExW(expanded, icon_index, &icon, nullptr, 1);
        }
    }
    HICON effective = icon ? icon : LoadIconW(nullptr, IDI_APPLICATION);
    AsBitmap *result = nullptr;
    if (effective) {
        IWICBitmap *wic_bmp = nullptr;
        if (SUCCEEDED(wic->CreateBitmapFromHICON(effective, &wic_bmp)) && wic_bmp) {
            result = bitmap_from_wic_source_ex(wic, wic_bmp, 0);
            wic_bmp->Release();
        }
    }
    if (icon) DestroyIcon(icon);
    return result;
}

static BOOL bitmap_save_png_with_wic(IWICImagingFactory *wic, const AsBitmap *bmp, const wchar_t *path)
{
    if (!bmp || !bmp->pixels || bmp->width <= 0 || bmp->height <= 0 || !path || !path[0] || !wic) {
        return FALSE;
    }

    wchar_t tmp[AS_PATH_CAP];
    int tn = swprintf(tmp, ARRAYSIZE(tmp), L"%ls.%lu.tmp", path, (unsigned long)GetCurrentThreadId());
    if (tn <= 0 || (size_t)tn >= ARRAYSIZE(tmp)) return FALSE;

    IWICStream *stream = nullptr;
    if (FAILED(wic->CreateStream(&stream)) || !stream) return FALSE;
    if (FAILED(stream->InitializeFromFilename(tmp, GENERIC_WRITE))) {
        stream->Release();
        return FALSE;
    }

    IWICBitmapEncoder *encoder = nullptr;
    if (FAILED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)) || !encoder) {
        stream->Release();
        DeleteFileW(tmp);
        return FALSE;
    }

    BOOL ok = FALSE;
    IWICBitmapFrameEncode *frame = nullptr;
    if (SUCCEEDED(encoder->Initialize(stream, WICBitmapEncoderNoCache)) &&
        SUCCEEDED(encoder->CreateNewFrame(&frame, nullptr)) && frame &&
        SUCCEEDED(frame->Initialize(nullptr)) &&
        SUCCEEDED(frame->SetSize((UINT)bmp->width, (UINT)bmp->height))) {
        WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppPBGRA;
        if (SUCCEEDED(frame->SetPixelFormat(&fmt))) {
            UINT buf_size = (UINT)(bmp->stride * bmp->height);
            if (SUCCEEDED(frame->WritePixels((UINT)bmp->height, (UINT)bmp->stride, buf_size, bmp->pixels)) &&
                SUCCEEDED(frame->Commit()) &&
                SUCCEEDED(encoder->Commit())) {
                ok = TRUE;
            }
        }
    }

    safe_release(frame);
    safe_release(encoder);
    safe_release(stream);

    if (!ok) {
        DeleteFileW(tmp);
        return FALSE;
    }
    if (!MoveFileExW(tmp, path, MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileW(tmp);
        return FALSE;
    }
    return TRUE;
}

extern "C" AsBitmap *as_bitmap_load_file(const wchar_t *path)
{
    return bitmap_load_file_with_wic(g_rc.wic_factory, path);
}

extern "C" AsBitmap *as_bitmap_load_shell(const wchar_t *shell_or_exe,
    const wchar_t *fallback_icon_file, int icon_index, int target_px)
{
    return bitmap_load_shell_with_wic(g_rc.wic_factory, shell_or_exe, fallback_icon_file, icon_index, target_px);
}

static AsBitmap *bitmap_from_hicon(IWICImagingFactory *wic, HICON icon, int target_px)
{
    if (!icon || !wic) return nullptr;
    IWICBitmap *wic_bmp = nullptr;
    AsBitmap *result = nullptr;
    if (SUCCEEDED(wic->CreateBitmapFromHICON(icon, &wic_bmp)) && wic_bmp) {
        result = bitmap_from_wic_source_ex(wic, wic_bmp, target_px);
        wic_bmp->Release();
    }
    return result;
}

extern "C" AsBitmap *as_bitmap_from_hicon(HICON icon, int target_px)
{
    return bitmap_from_hicon(g_rc.wic_factory, icon, target_px);
}

extern "C" AsBitmap *as_bitmap_from_hicon_sta(HICON icon, int target_px)
{
    IWICImagingFactory *wic = nullptr;
    if (!icon || FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
            __uuidof(IWICImagingFactory), (void **)&wic))) return nullptr;
    AsBitmap *bitmap = bitmap_from_hicon(wic, icon, target_px);
    safe_release(wic);
    return bitmap;
}

extern "C" BOOL as_bitmap_save_png_file(const AsBitmap *bmp, const wchar_t *path)
{
    return bitmap_save_png_with_wic(g_rc.wic_factory, bmp, path);
}

extern "C" AsBitmap *as_bitmap_from_hbitmap_sta(HBITMAP bitmap, int target_px)
{
    IWICImagingFactory *wic = nullptr;
    if (!bitmap || FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
            __uuidof(IWICImagingFactory), (void **)&wic))) return nullptr;
    IWICBitmap *source = nullptr;
    AsBitmap *result = nullptr;
    if (SUCCEEDED(wic->CreateBitmapFromHBITMAP(bitmap, nullptr, WICBitmapUsePremultipliedAlpha, &source))) {
        result = bitmap_from_wic_source_ex(wic, source, target_px);
        source->Release();
    }
    wic->Release();
    return result;
}

extern "C" AsBitmap *as_bitmap_load_file_sta(const wchar_t *path)
{
    IWICImagingFactory *wic = nullptr;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
            __uuidof(IWICImagingFactory), (void **)&wic)) || !wic) {
        return nullptr;
    }
    AsBitmap *bmp = bitmap_load_file_with_wic(wic, path);
    wic->Release();
    return bmp;
}

extern "C" AsBitmap *as_bitmap_load_shell_sta(const wchar_t *shell_or_exe,
    const wchar_t *fallback_icon_file, int icon_index, int target_px)
{
    IWICImagingFactory *wic = nullptr;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
            __uuidof(IWICImagingFactory), (void **)&wic)) || !wic) {
        return nullptr;
    }
    AsBitmap *bmp = bitmap_load_shell_with_wic(wic, shell_or_exe, fallback_icon_file, icon_index, target_px);
    wic->Release();
    return bmp;
}

extern "C" BOOL as_bitmap_save_png_file_sta(const AsBitmap *bmp, const wchar_t *path)
{
    IWICImagingFactory *wic = nullptr;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
            __uuidof(IWICImagingFactory), (void **)&wic)) || !wic) {
        return FALSE;
    }
    BOOL ok = bitmap_save_png_with_wic(wic, bmp, path);
    wic->Release();
    return ok;
}

extern "C" AsBitmap *as_bitmap_create_dot(int d, AsColor fill, AsColor ring)
{
    if (d < 2 || d > 512) return nullptr;
    AsBitmap *bmp = (AsBitmap *)calloc(1, sizeof(*bmp));
    if (!bmp) return nullptr;
    bmp->pixels = (uint8_t *)calloc((size_t)d * (size_t)d, 4);
    if (!bmp->pixels) {
        free(bmp);
        return nullptr;
    }
    bmp->width = bmp->height = d;
    bmp->stride = d * 4;
    float radius = (float)d * 0.5f;
    float ring_w = ring.a ? fmaxf(1.0f, (float)d / 12.0f) : 0.0f;
    float fa = (float)fill.a / 255.0f, ra = (float)ring.a / 255.0f;
    for (int y = 0; y < d; y++) {
        for (int x = 0; x < d; x++) {
            float dx = (float)x + 0.5f - radius, dy = (float)y + 0.5f - radius;
            float dist = sqrtf(dx * dx + dy * dy);
            float outer = fminf(fmaxf(radius - dist, 0.0f), 1.0f);
            if (outer <= 0.0f) continue;
            float inner = fminf(fmaxf(radius - ring_w - dist, 0.0f), 1.0f);
            float wf = fa * inner, wr = ra * (outer - inner);
            float alpha = wf + wr;
            uint8_t *px = bmp->pixels + (size_t)y * (size_t)bmp->stride + (size_t)x * 4;
            px[0] = (uint8_t)fminf(255.0f, (float)fill.b * wf + (float)ring.b * wr + 0.5f);
            px[1] = (uint8_t)fminf(255.0f, (float)fill.g * wf + (float)ring.g * wr + 0.5f);
            px[2] = (uint8_t)fminf(255.0f, (float)fill.r * wf + (float)ring.r * wr + 0.5f);
            px[3] = (uint8_t)fminf(255.0f, alpha * 255.0f + 0.5f);
        }
    }
    InterlockedIncrement(&g_rc.live_bitmaps);
    return bmp;
}

extern "C" void as_bitmap_destroy(AsBitmap *bmp)
{
    if (!bmp) return;
    if (bmp->pixels) free(bmp->pixels);
    free(bmp);
    InterlockedDecrement(&g_rc.live_bitmaps);
}

extern "C" SIZE as_bitmap_size(const AsBitmap *bmp)
{
    if (!bmp) return SIZE{0, 0};
    return SIZE{bmp->width, bmp->height};
}

extern "C" BOOL as_bitmap_draw_gdi(HDC dc, const AsBitmap *bmp, int x, int y)
{
    if (!dc || !bmp || !bmp->pixels || bmp->width <= 0 || bmp->height <= 0) return FALSE;
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = bmp->width;
    bi.bmiHeader.biHeight = -bmp->height;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void *bits = nullptr;
    HBITMAP dib = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!dib || !bits) {
        if (dib) DeleteObject(dib);
        return FALSE;
    }
    for (int row = 0; row < bmp->height; row++) {
        memcpy((uint8_t *)bits + (size_t)row * (size_t)bmp->width * 4,
            bmp->pixels + (size_t)row * (size_t)bmp->stride, (size_t)bmp->width * 4);
    }
    HDC src = CreateCompatibleDC(dc);
    if (!src) {
        DeleteObject(dib);
        return FALSE;
    }
    HGDIOBJ old = SelectObject(src, dib);
    if (!old || old == HGDI_ERROR) {
        DeleteDC(src);
        DeleteObject(dib);
        return FALSE;
    }
    BLENDFUNCTION bf = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    BOOL ok = GdiAlphaBlend(dc, x, y, bmp->width, bmp->height, src, 0, 0, bmp->width, bmp->height, bf);
    SelectObject(src, old);
    DeleteDC(src);
    DeleteObject(dib);
    return ok;
}

/* --- DirectComposition Window Target --- */

extern "C" AsWindow *as_window_attach(HWND hwnd)
{
    if (!hwnd || !IsWindow(hwnd) || !g_rc.dcomp_device) return nullptr;

    AsWindow *win = (AsWindow *)calloc(1, sizeof(AsWindow));
    if (!win) return nullptr;
    win->hwnd = hwnd;
    win->root_opacity = 1.0f;
    win->root_scale = 1.0f;

    if (FAILED(g_rc.dcomp_device->CreateTargetForHwnd(hwnd, TRUE, &win->target)) ||
        FAILED(g_rc.dcomp_device->CreateVisual(&win->root)) ||
        FAILED(win->target->SetRoot(win->root))) {
        safe_release(win->root);
        safe_release(win->target);
        free(win);
        return nullptr;
    }

    /* Allow per-pixel alpha composition cleanly across Win10/11 */
    MARGINS margins = { -1, -1, -1, -1 };
    DwmExtendFrameIntoClientArea(hwnd, &margins);

    g_rc.live_windows++;
    return win;
}

extern "C" void as_window_destroy(AsWindow *win)
{
    if (!win) return;
    while (win->visual_count > 0) {
        as_visual_destroy(win, win->visuals[win->visual_count - 1]);
    }
    if (win->target) {
        win->target->SetRoot(nullptr);
    }
    if (win->root) {
        win->root->SetTransform((IDCompositionTransform *)nullptr);
        win->root->SetEffect(nullptr);
        win->root->RemoveAllVisuals();
    }
    safe_release(win->root_scale_tx);
    safe_release(win->root_fx);
    safe_release(win->root);
    safe_release(win->target);
    if (g_rc.dcomp_device) {
        g_rc.dcomp_device->Commit();
        g_rc.dcomp_device->WaitForCommitCompletion();
    }
    if (g_rc.d3d_context) {
        g_rc.d3d_context->Flush();
    }
    free(win);
    g_rc.live_windows--;
}

extern "C" HWND as_window_hwnd(const AsWindow *win)
{
    return win ? win->hwnd : nullptr;
}

static void place_window(AsWindow *win, RECT physical_rc, HWND after, UINT flags)
{
    if (!win || !win->hwnd) return;
    win->bounds = physical_rc;
    SetWindowPos(
        win->hwnd,
        after,
        physical_rc.left,
        physical_rc.top,
        physical_rc.right - physical_rc.left,
        physical_rc.bottom - physical_rc.top,
        SWP_NOACTIVATE | flags);
}

extern "C" void as_window_place_physical(AsWindow *win, RECT physical_rc, BOOL topmost)
{
    place_window(win, physical_rc, topmost ? HWND_TOPMOST : HWND_NOTOPMOST, 0);
}

extern "C" void as_window_move_physical(AsWindow *win, RECT physical_rc)
{
    place_window(win, physical_rc, nullptr, SWP_NOZORDER);
}

extern "C" void as_window_set_topmost(AsWindow *win, BOOL topmost, BOOL hide_when_not_topmost)
{
    if (!win || !win->hwnd) return;
    UINT flags = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE;
    if (!topmost && hide_when_not_topmost) flags |= SWP_HIDEWINDOW;
    SetWindowPos(win->hwnd, topmost ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0, flags);
}

extern "C" BOOL as_window_set_acrylic(AsWindow *win, AsColor tint, BOOL dark_frame, AsCornerPreference corners)
{
    AsBackdropSpec spec = {};
    spec.accent_state = 4;
    spec.gradient = tint;
    spec.dark_frame = dark_frame;
    spec.corners = corners;
    return as_window_set_backdrop(win, &spec);
}

extern "C" BOOL as_hwnd_set_backdrop(HWND hwnd, const AsBackdropSpec *spec)
{
    if (!hwnd || !spec) return FALSE;

    int dark_val = spec->dark_frame ? 1 : 0;
    DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark_val, sizeof(dark_val));

    if (spec->corners != AS_CORNER_DEFAULT) {
        int corner_val = (int)spec->corners;
        DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corner_val, sizeof(corner_val));
    }

    DWORD border_none = DWMWA_COLOR_NONE;
    DwmSetWindowAttribute(hwnd, DWMWA_BORDER_COLOR, &border_none, sizeof(border_none));

    MARGINS margins = { -1, -1, -1, -1 };
    DwmExtendFrameIntoClientArea(hwnd, &margins);

    return as_hwnd_set_accent(hwnd, spec->accent_state, spec->gradient);
}

extern "C" BOOL as_hwnd_set_accent(HWND hwnd, int accent_state, AsColor gradient)
{
    if (!hwnd) return FALSE;
    int state = (accent_state == 3 || accent_state == 4) ? accent_state : 0;
    if (!g_rc.set_wca_fn) return state == 0;

    DWORD alpha = gradient.a > 0 ? gradient.a : 1;
    WinAccentPolicy accent = {};
    accent.AccentState = state; /* 3 ACCENT_ENABLE_BLURBEHIND, 4 ACCENT_ENABLE_ACRYLICBLURBEHIND */
    /* Blur-behind with a gradient (flags 2) renders solid black on build 26200; the DComp tint layer
       supplies the colour instead. Acrylic needs the gradient. */
    if (state == 4) {
        accent.AccentFlags = 2;
        accent.GradientColor = (alpha << 24) | ((DWORD)gradient.b << 16) | ((DWORD)gradient.g << 8) | (DWORD)gradient.r;
    }

    WinCompAttrData data = {};
    data.Attribute = 19; /* WCA_ACCENT_POLICY */
    data.Data = &accent;
    data.SizeOfData = sizeof(accent);
    return g_rc.set_wca_fn(hwnd, &data) != FALSE;
}

extern "C" BOOL as_window_set_backdrop(AsWindow *win, const AsBackdropSpec *spec)
{
    if (!win || !win->hwnd || !spec) return FALSE;
    BOOL ok = as_hwnd_set_backdrop(win->hwnd, spec);
    int state = (spec->accent_state == 3 || spec->accent_state == 4) ? spec->accent_state : 0;
    win->accent_state = ok ? state : 0;
    win->acrylic_enabled = ok && state != 0;
    return ok;
}

extern "C" BOOL as_window_has_acrylic(const AsWindow *win)
{
    return win ? win->acrylic_enabled : FALSE;
}

extern "C" int as_window_backdrop_state(const AsWindow *win)
{
    return win ? win->accent_state : 0;
}

extern "C" void as_window_set_root_transform(AsWindow *win, float opacity, float scale, float center_x, float center_y)
{
    if (!win || !win->root || !g_rc.dcomp_device) return;

    float op = opacity < 0.0f ? 0.0f : (opacity > 1.0f ? 1.0f : opacity);
    float sc = scale < 0.1f ? 0.1f : (scale > 4.0f ? 4.0f : scale);

    if (fabsf(sc - 1.0f) < 0.0005f) {
        if (win->root_scale != 1.0f) {
            win->root->SetTransform((IDCompositionTransform *)nullptr);
            win->root_scale = 1.0f;
        }
    } else {
        if (!win->root_scale_tx) {
            g_rc.dcomp_device->CreateScaleTransform(&win->root_scale_tx);
        }
        if (win->root_scale_tx) {
            win->root_scale_tx->SetCenterX(center_x);
            win->root_scale_tx->SetCenterY(center_y);
            win->root_scale_tx->SetScaleX(sc);
            win->root_scale_tx->SetScaleY(sc);
            win->root->SetTransform(win->root_scale_tx);
            win->root_scale = sc;
        }
    }

    if (op >= 0.999f) {
        if (win->root_opacity < 0.999f) {
            win->root->SetEffect(nullptr);
            win->root_opacity = 1.0f;
        }
    } else {
        if (!win->root_fx) {
            g_rc.dcomp_device->CreateEffectGroup(&win->root_fx);
        }
        if (win->root_fx) {
            win->root_fx->SetOpacity(op);
            win->root->SetEffect(win->root_fx);
            win->root_opacity = op;
        }
    }
}

extern "C" BOOL as_window_commit(AsWindow *win)
{
    (void)win;
    if (!g_rc.dcomp_device || FAILED(g_rc.dcomp_device->Commit())) return FALSE;
    g_rc.window_commits++;
    return TRUE;
}

extern "C" int as_window_hit_test(const AsWindow *win, POINT client_pt, RECT *out_hit_rect)
{
    if (!win) return -1;
    for (int i = win->visual_count - 1; i >= 0; i--) {
        const AsVisual *v = win->visuals[i];
        if (!v || !v->visible || v->hit_tag < 0) continue;
        if (PtInRect(&v->hit_rect, client_pt)) {
            if (out_hit_rect) *out_hit_rect = v->hit_rect;
            return v->hit_tag;
        }
    }
    return -1;
}

/* --- Retained Visual Layer Nodes --- */

extern "C" AsVisual *as_visual_create(AsWindow *win)
{
    if (!win || !g_rc.dcomp_device || win->visual_count >= AS_MAX_WINDOW_VISUALS) return nullptr;

    AsVisual *v = (AsVisual *)calloc(1, sizeof(AsVisual));
    if (!v) return nullptr;

    if (FAILED(g_rc.dcomp_device->CreateVisual(&v->visual)) ||
        FAILED(g_rc.dcomp_device->CreateScaleTransform(&v->scale_tx))) {
        safe_release(v->scale_tx);
        safe_release(v->visual);
        free(v);
        return nullptr;
    }

    v->scale_x = 1.0f;
    v->scale_y = 1.0f;
    v->opacity = 1.0f;
    v->visible = TRUE;
    v->hit_tag = -1;

    v->scale_tx->SetCenterX(0.0f);
    v->scale_tx->SetCenterY(0.0f);
    v->scale_tx->SetScaleX(1.0f);
    v->scale_tx->SetScaleY(1.0f);
    v->visual->SetTransform(v->scale_tx);
    v->visual->SetBitmapInterpolationMode(DCOMPOSITION_BITMAP_INTERPOLATION_MODE_LINEAR);
    v->visual->SetBorderMode(DCOMPOSITION_BORDER_MODE_SOFT);

    if (SUCCEEDED(win->root->AddVisual(v->visual, FALSE, nullptr))) {
        v->attached_to_root = TRUE;
    }

    win->visuals[win->visual_count++] = v;
    g_rc.live_visuals++;
    return v;
}

extern "C" void as_visual_destroy(AsWindow *win, AsVisual *visual)
{
    if (!win || !visual) return;

    int idx = -1;
    for (int i = 0; i < win->visual_count; i++) {
        if (win->visuals[i] == visual) {
            idx = i;
            break;
        }
    }
    if (idx >= 0) {
        for (int i = idx; i < win->visual_count - 1; i++) {
            win->visuals[i] = win->visuals[i + 1];
        }
        win->visuals[--win->visual_count] = nullptr;
    }

    if (visual->attached_to_root && win->root && visual->visual) {
        win->root->RemoveVisual(visual->visual);
        visual->attached_to_root = FALSE;
    }
    if (visual->visual) {
        visual->visual->SetContent(nullptr);
        visual->visual->SetTransform((IDCompositionTransform *)nullptr);
        visual->visual->SetEffect(nullptr);
        visual->visual->SetClip((IDCompositionClip *)nullptr);
    }
    safe_release(visual->clip);
    safe_release(visual->surface);
    safe_release(visual->fx_group);
    safe_release(visual->scale_tx);
    safe_release(visual->visual);
    free(visual);
    g_rc.live_visuals--;
}

static void rebuild_root_z_order(AsWindow *win)
{
    if (!win || !win->root) return;
    win->root->RemoveAllVisuals();
    for (int i = 0; i < win->visual_count; i++) {
        AsVisual *v = win->visuals[i];
        if (!v || !v->visual) continue;
        if (v->visible) {
            win->root->AddVisual(v->visual, FALSE, nullptr);
            v->attached_to_root = TRUE;
        } else {
            v->attached_to_root = FALSE;
        }
    }
}

extern "C" void as_visual_set_transform(AsVisual *visual, float x, float y, float scale_x, float scale_y)
{
    if (!visual || !visual->visual) return;
    if (visual->x != x) {
        visual->x = x;
        visual->visual->SetOffsetX(x);
    }
    if (visual->y != y) {
        visual->y = y;
        visual->visual->SetOffsetY(y);
    }
    if (visual->scale_tx && (visual->scale_x != scale_x || visual->scale_y != scale_y)) {
        visual->scale_x = scale_x;
        visual->scale_y = scale_y;
        visual->scale_tx->SetScaleX(scale_x);
        visual->scale_tx->SetScaleY(scale_y);
    }
}

extern "C" void as_visual_set_opacity(AsVisual *visual, float alpha)
{
    if (!visual || !visual->visual || !g_rc.dcomp_device) return;
    float clamped = alpha < 0.0f ? 0.0f : (alpha > 1.0f ? 1.0f : alpha);
    if (fabsf(visual->opacity - clamped) < 0.001f) return;
    visual->opacity = clamped;

    /* If currently hidden, keep effect opacity at 0 until unhidden */
    if (!visual->visible) return;

    if (clamped >= 0.999f) {
        if (visual->fx_group) {
            visual->visual->SetEffect(nullptr);
        }
        return;
    }
    if (!visual->fx_group) {
        if (FAILED(g_rc.dcomp_device->CreateEffectGroup(&visual->fx_group))) return;
    }
    visual->fx_group->SetOpacity(clamped);
    visual->visual->SetEffect(visual->fx_group);
}

extern "C" void as_visual_set_visible(AsVisual *visual, BOOL visible)
{
    if (!visual || !visual->visual) return;
    BOOL norm = visible ? TRUE : FALSE;
    if (visual->visible == norm) return;
    visual->visible = norm;

    /* Fast path: toggle via opacity 0 vs restored opacity without mutating visual sibling order */
    if (!norm) {
        if (!visual->fx_group && g_rc.dcomp_device) {
            g_rc.dcomp_device->CreateEffectGroup(&visual->fx_group);
        }
        if (visual->fx_group) {
            visual->fx_group->SetOpacity(0.0f);
            visual->visual->SetEffect(visual->fx_group);
        }
    } else {
        if (visual->opacity >= 0.999f) {
            visual->visual->SetEffect(nullptr);
        } else if (visual->fx_group) {
            visual->fx_group->SetOpacity(visual->opacity);
            visual->visual->SetEffect(visual->fx_group);
        }
    }
    (void)rebuild_root_z_order;
}

extern "C" void as_visual_set_clip_round(AsVisual *visual, BOOL enabled, float left, float top,
    float right, float bottom, float radius)
{
    if (!visual || !visual->visual || !g_rc.dcomp_device) return;
    if (!enabled) {
        if (visual->clip) {
            visual->visual->SetClip((IDCompositionClip *)nullptr);
            safe_release(visual->clip);
        }
        return;
    }
    if (!visual->clip) {
        if (FAILED(g_rc.dcomp_device->CreateRectangleClip(&visual->clip)) || !visual->clip) return;
        visual->visual->SetClip(visual->clip);
    }
    float r = radius > 0.0f ? radius : 0.0f;
    visual->clip->SetLeft(left);
    visual->clip->SetTop(top);
    visual->clip->SetRight(right);
    visual->clip->SetBottom(bottom);
    visual->clip->SetTopLeftRadiusX(r);
    visual->clip->SetTopLeftRadiusY(r);
    visual->clip->SetTopRightRadiusX(r);
    visual->clip->SetTopRightRadiusY(r);
    visual->clip->SetBottomLeftRadiusX(r);
    visual->clip->SetBottomLeftRadiusY(r);
    visual->clip->SetBottomRightRadiusX(r);
    visual->clip->SetBottomRightRadiusY(r);
}

extern "C" void as_visual_set_hit_box(AsVisual *visual, int hit_tag, RECT client_hit_rc)
{
    if (!visual) return;
    visual->hit_tag = hit_tag;
    visual->hit_rect = client_hit_rc;
}

/* --- Retained Surface Drawing Helpers --- */

static BOOL ensure_visual_surface(AsVisual *v, int w, int h)
{
    if (!v || !v->visual || !g_rc.dcomp_device || w <= 0 || h <= 0) return FALSE;
    if (v->surface && v->surf_w == w && v->surf_h == h) return TRUE;

    IDCompositionSurface *fresh = nullptr;
    HRESULT hr = g_rc.dcomp_device->CreateSurface(
        (UINT)w, (UINT)h,
        DXGI_FORMAT_B8G8R8A8_UNORM,
        DXGI_ALPHA_MODE_PREMULTIPLIED,
        &fresh);
    if (FAILED(hr) || !fresh) return FALSE;

    v->visual->SetContent(fresh);
    safe_release(v->surface);
    v->surface = fresh;
    v->surf_w = w;
    v->surf_h = h;
    return TRUE;
}

static ID2D1DeviceContext *begin_surface_draw(AsVisual *v, int w, int h)
{
    if (!ensure_visual_surface(v, w, h) || !g_rc.d2d_context) return nullptr;

    RECT update_rc = { 0, 0, w, h };
    IDXGISurface *dxgi_surf = nullptr;
    POINT offset = {0, 0};
    if (FAILED(v->surface->BeginDraw(&update_rc, __uuidof(IDXGISurface), (void **)&dxgi_surf, &offset)) || !dxgi_surf) {
        return nullptr;
    }

    D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.0f, 96.0f);

    ID2D1Bitmap1 *target_bmp = nullptr;
    HRESULT hr = g_rc.d2d_context->CreateBitmapFromDxgiSurface(dxgi_surf, &props, &target_bmp);
    dxgi_surf->Release();
    if (FAILED(hr) || !target_bmp) {
        v->surface->EndDraw();
        return nullptr;
    }

    ID2D1DeviceContext *dc = g_rc.d2d_context;
    dc->SetTarget(target_bmp);
    target_bmp->Release();

    dc->BeginDraw();
    dc->SetDpi(96.0f, 96.0f);
    dc->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    dc->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    dc->SetTransform(D2D1::Matrix3x2F::Translation((float)offset.x, (float)offset.y));
    dc->PushAxisAlignedClip(D2D1::RectF(0.0f, 0.0f, (float)w, (float)h), D2D1_ANTIALIAS_MODE_ALIASED);
    dc->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
    return dc;
}

static BOOL end_surface_draw(AsVisual *v, ID2D1DeviceContext *dc)
{
    dc->PopAxisAlignedClip();
    HRESULT hr_d2d = dc->EndDraw();
    dc->SetTarget(nullptr);
    HRESULT hr_surf = v->surface->EndDraw();
    return SUCCEEDED(hr_d2d) && SUCCEEDED(hr_surf);
}

static IDWriteTextFormat *create_text_format(AsTextStyle style)
{
    if (!g_rc.dwrite_factory) return nullptr;
    const wchar_t *family = (style.font_family && style.font_family[0]) ? style.font_family : L"Segoe UI";
    DWRITE_FONT_WEIGHT weight = style.font_weight >= 600 ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL;
    if (style.font_weight >= 700) weight = DWRITE_FONT_WEIGHT_BOLD;

    IDWriteTextFormat *fmt = nullptr;
    HRESULT hr = g_rc.dwrite_factory->CreateTextFormat(
        family,
        nullptr,
        weight,
        DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL,
        style.font_size_px > 1.0f ? style.font_size_px : 12.0f,
        L"zh-CN",
        &fmt);
    if (FAILED(hr) || !fmt) return nullptr;

    fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    if (style.align == AS_TEXT_ALIGN_CENTER) fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
    else if (style.align == AS_TEXT_ALIGN_RIGHT) fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
    else fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);

    if (style.ellipsis) {
        IDWriteInlineObject *ellipsis_obj = nullptr;
        if (SUCCEEDED(g_rc.dwrite_factory->CreateEllipsisTrimmingSign(fmt, &ellipsis_obj))) {
            DWRITE_TRIMMING trim = { DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0 };
            fmt->SetTrimming(&trim, ellipsis_obj);
            ellipsis_obj->Release();
        }
    }
    return fmt;
}

extern "C" BOOL as_visual_measure_text(const wchar_t *text, AsTextStyle style, float max_w, float max_h, SIZE *out_px)
{
    if (!out_px) return FALSE;
    *out_px = SIZE{0, 0};
    if (!text || !text[0] || !g_rc.dwrite_factory) return TRUE;

    IDWriteTextFormat *fmt = create_text_format(style);
    if (!fmt) return FALSE;
    fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);

    IDWriteTextLayout *layout = nullptr;
    HRESULT hr = g_rc.dwrite_factory->CreateTextLayout(
        text, (UINT32)wcslen(text), fmt,
        max_w > 0.0f ? max_w : 4096.0f,
        max_h > 0.0f ? max_h : 256.0f,
        &layout);
    fmt->Release();
    if (FAILED(hr) || !layout) return FALSE;

    DWRITE_TEXT_METRICS metrics = {};
    hr = layout->GetMetrics(&metrics);
    layout->Release();
    if (FAILED(hr)) return FALSE;

    out_px->cx = (LONG)ceilf(metrics.widthIncludingTrailingWhitespace);
    out_px->cy = (LONG)ceilf(metrics.height);
    return TRUE;
}

extern "C" BOOL as_visual_render_solid_bar(AsVisual *visual, int w, int h, AsColor fill, AsColor bottom_border)
{
    ID2D1DeviceContext *dc = begin_surface_draw(visual, w, h);
    if (!dc) return FALSE;

    if (fill.a > 0) {
        ID2D1SolidColorBrush *brush = nullptr;
        if (SUCCEEDED(dc->CreateSolidColorBrush(to_d2d_color(fill), &brush))) {
            dc->FillRectangle(D2D1::RectF(0.0f, 0.0f, (float)w, (float)h), brush);
            brush->Release();
        }
    }
    if (bottom_border.a > 0 && h >= 1) {
        ID2D1SolidColorBrush *line = nullptr;
        if (SUCCEEDED(dc->CreateSolidColorBrush(to_d2d_color(bottom_border), &line))) {
            dc->FillRectangle(D2D1::RectF(0.0f, (float)(h - 1), (float)w, (float)h), line);
            line->Release();
        }
    }
    return end_surface_draw(visual, dc);
}

extern "C" BOOL as_visual_render_round_rect_in_canvas(AsVisual *visual, int canvas_w, int canvas_h,
    float rx, float ry, float rw, float rh, float radius,
    AsColor fill, AsColor border, float border_px)
{
    ID2D1DeviceContext *dc = begin_surface_draw(visual, canvas_w, canvas_h);
    if (!dc) return FALSE;

    float half = border_px > 0.0f ? border_px * 0.5f : 0.0f;
    D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(
        D2D1::RectF(rx + half, ry + half, rx + rw - half, ry + rh - half),
        radius, radius);

    if (fill.a > 0) {
        ID2D1SolidColorBrush *brush = nullptr;
        if (SUCCEEDED(dc->CreateSolidColorBrush(to_d2d_color(fill), &brush))) {
            dc->FillRoundedRectangle(rr, brush);
            brush->Release();
        }
    }
    if (border.a > 0 && border_px > 0.0f) {
        ID2D1SolidColorBrush *pen = nullptr;
        if (SUCCEEDED(dc->CreateSolidColorBrush(to_d2d_color(border), &pen))) {
            dc->DrawRoundedRectangle(rr, pen, border_px);
            pen->Release();
        }
    }
    return end_surface_draw(visual, dc);
}

extern "C" BOOL as_visual_render_circle(AsVisual *visual, int diameter_px, AsColor fill)
{
    int pad_size = diameter_px + 2;
    ID2D1DeviceContext *dc = begin_surface_draw(visual, pad_size, pad_size);
    if (!dc) return FALSE;

    ID2D1SolidColorBrush *brush = nullptr;
    if (SUCCEEDED(dc->CreateSolidColorBrush(to_d2d_color(fill), &brush))) {
        float c = (float)pad_size * 0.5f;
        float r = (float)diameter_px * 0.5f;
        dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(c, c), r, r), brush);
        brush->Release();
    }
    return end_surface_draw(visual, dc);
}

static const GUID k_clsid_d2d1_shadow = { 0xC67EA361, 0x1863, 0x4E69, { 0x89, 0xDB, 0x69, 0x5D, 0x3E, 0x9A, 0x5B, 0x6B } };

enum { k_noise = 64 };
static const uint32_t *plate_noise_pixels()
{
    static uint32_t px[k_noise * k_noise];
    static bool initialized = false;
    if (initialized) return px;
    initialized = true;
    uint32_t seed = 0x9E3779B9u;
    for (int i = 0; i < k_noise * k_noise; i++) {
        seed = seed * 1664525u + 1013904223u;
        uint32_t r = seed >> 16;
        uint32_t a = (r >> 1) % 9u;
        uint32_t c = (r & 1u) ? a : 0u; /* premultiplied white or black dot */
        px[i] = (a << 24) | (c << 16) | (c << 8) | c;
    }
    return px;
}

static ID2D1Bitmap1 *ensure_noise_bitmap(ID2D1DeviceContext *dc)
{
    if (g_rc.noise_bmp) return g_rc.noise_bmp;
    D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_NONE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.0f, 96.0f);
    if (FAILED(dc->CreateBitmap(D2D1::SizeU(k_noise, k_noise), plate_noise_pixels(), k_noise * 4, &props, &g_rc.noise_bmp))) {
        g_rc.noise_bmp = nullptr;
    }
    return g_rc.noise_bmp;
}

static ID2D1LinearGradientBrush *make_linear_brush(ID2D1RenderTarget *rt, D2D1_POINT_2F from, D2D1_POINT_2F to,
    const D2D1_GRADIENT_STOP *stops, UINT32 count)
{
    ID2D1GradientStopCollection *coll = nullptr;
    if (FAILED(rt->CreateGradientStopCollection(stops, count, D2D1_GAMMA_2_2, D2D1_EXTEND_MODE_CLAMP, &coll)) || !coll) {
        return nullptr;
    }
    D2D1_LINEAR_GRADIENT_BRUSH_PROPERTIES lp = D2D1::LinearGradientBrushProperties(from, to);
    ID2D1LinearGradientBrush *brush = nullptr;
    if (FAILED(rt->CreateLinearGradientBrush(&lp, nullptr, coll, &brush))) brush = nullptr;
    coll->Release();
    return brush;
}

static void fill_fade(ID2D1RenderTarget *dc, const D2D1_ROUNDED_RECT &rr, D2D1_POINT_2F from, D2D1_POINT_2F to,
    float r, float g, float b, float alpha)
{
    if (alpha <= 0.001f) return;
    D2D1_GRADIENT_STOP stops[2] = {
        { 0.0f, D2D1::ColorF(r, g, b, alpha) },
        { 1.0f, D2D1::ColorF(r, g, b, 0.0f) }
    };
    ID2D1LinearGradientBrush *brush = make_linear_brush(dc, from, to, stops, 2);
    if (!brush) return;
    dc->FillRoundedRectangle(rr, brush);
    brush->Release();
}

static ID2D1Bitmap1 *render_plate_shape(ID2D1DeviceContext *dc, int cw, int ch, const D2D1_ROUNDED_RECT &rr)
{
    D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.0f, 96.0f);
    ID2D1Bitmap1 *shape = nullptr;
    if (FAILED(dc->CreateBitmap(D2D1::SizeU((UINT32)cw, (UINT32)ch), nullptr, 0, &props, &shape)) || !shape) return nullptr;
    ID2D1SolidColorBrush *black = nullptr;
    dc->SetTarget(shape);
    dc->BeginDraw();
    dc->SetTransform(D2D1::Matrix3x2F::Identity());
    dc->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
    if (SUCCEEDED(dc->CreateSolidColorBrush(D2D1::ColorF(0.0f, 0.0f, 0.0f, 1.0f), &black))) {
        dc->FillRoundedRectangle(rr, black);
        black->Release();
    }
    HRESULT hr = dc->EndDraw();
    dc->SetTarget(nullptr);
    if (FAILED(hr)) safe_release(shape);
    return shape;
}

static void draw_plate_shadow(ID2D1DeviceContext *dc, ID2D1Bitmap1 *shape, int cw, int ch,
    const D2D1_ROUNDED_RECT &rr, const AsPlateSpec *spec)
{
    ID2D1Effect *fx = nullptr;
    if (FAILED(dc->CreateEffect(k_clsid_d2d1_shadow, &fx)) || !fx) return;
    fx->SetInput(0, shape);
    float sigma = spec->shadow_blur_px > 0.0f ? spec->shadow_blur_px * 0.5f : 1.0f;
    D2D1_VECTOR_4F color = { 0.0f, 0.0f, 0.0f, spec->shadow_alpha };
    fx->SetValue(0, (const BYTE *)&sigma, sizeof(sigma));   /* D2D1_SHADOW_PROP_BLUR_STANDARD_DEVIATION */
    fx->SetValue(1, (const BYTE *)&color, sizeof(color));   /* D2D1_SHADOW_PROP_COLOR */

    /* Keep the shadow outside the plate so translucent fills are not darkened from below */
    ID2D1RectangleGeometry *outer = nullptr;
    ID2D1RoundedRectangleGeometry *inner = nullptr;
    ID2D1PathGeometry *ring = nullptr;
    ID2D1GeometrySink *sink = nullptr;
    BOOL clipped = FALSE;
    if (SUCCEEDED(g_rc.d2d_factory->CreateRectangleGeometry(D2D1::RectF(0.0f, 0.0f, (float)cw, (float)ch), &outer)) &&
        SUCCEEDED(g_rc.d2d_factory->CreateRoundedRectangleGeometry(rr, &inner)) &&
        SUCCEEDED(g_rc.d2d_factory->CreatePathGeometry(&ring)) &&
        SUCCEEDED(ring->Open(&sink))) {
        if (SUCCEEDED(outer->CombineWithGeometry(inner, D2D1_COMBINE_MODE_EXCLUDE, nullptr, sink)) &&
            SUCCEEDED(sink->Close())) {
            ID2D1RenderTarget *rt = dc;
            D2D1_LAYER_PARAMETERS lp = D2D1::LayerParameters(D2D1::InfiniteRect(), ring);
            rt->PushLayer(&lp, nullptr);
            clipped = TRUE;
        }
    }

    ID2D1Image *out = nullptr;
    fx->GetOutput(&out);
    if (out) {
        D2D1_POINT_2F offset = D2D1::Point2F(0.0f, spec->shadow_offset_y);
        dc->DrawImage(out, &offset, nullptr, D2D1_INTERPOLATION_MODE_LINEAR, D2D1_COMPOSITE_MODE_SOURCE_OVER);
        out->Release();
    }
    if (clipped) dc->PopLayer();
    safe_release(sink);
    safe_release(ring);
    safe_release(inner);
    safe_release(outer);
    fx->Release();
}

static void draw_plate(ID2D1RenderTarget *dc, ID2D1Bitmap *noise, const D2D1_ROUNDED_RECT &rr,
    const AsPlateSpec *spec)
{
    float x = rr.rect.left, y = rr.rect.top, w = rr.rect.right - x, h = rr.rect.bottom - y;
    float radius = rr.radiusX, dp = spec->dp > 0.0f ? spec->dp : 1.0f;
    if (spec->fill.a > 0) {
        ID2D1SolidColorBrush *brush = nullptr;
        if (SUCCEEDED(dc->CreateSolidColorBrush(to_d2d_color(spec->fill), &brush))) {
            dc->FillRoundedRectangle(rr, brush);
            brush->Release();
        }
    }

    if (spec->noise > 0.001f) {
        if (noise) {
            D2D1_BITMAP_BRUSH_PROPERTIES bbp = D2D1::BitmapBrushProperties(
                D2D1_EXTEND_MODE_WRAP, D2D1_EXTEND_MODE_WRAP, D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
            D2D1_BRUSH_PROPERTIES bp = D2D1::BrushProperties(spec->noise > 1.0f ? 1.0f : spec->noise);
            ID2D1BitmapBrush *brush = nullptr;
            if (SUCCEEDED(dc->CreateBitmapBrush(noise, &bbp, &bp, &brush)) && brush) {
                dc->FillRoundedRectangle(rr, brush);
                brush->Release();
            }
        }
    }

    float hl = spec->highlight < 0.0f ? 0.0f : (spec->highlight > 1.0f ? 1.0f : spec->highlight);
    float edge = spec->edge < 0.0f ? 0.0f : (spec->edge > 1.0f ? 1.0f : spec->edge);
    if (hl > 0.0f || edge > 0.0f) {
        float bottom = y + h;
        float right = x + w;
        if (edge > 0.0f) {
            float band = edge * 10.0f * dp;
            fill_fade(dc, rr, D2D1::Point2F(x, bottom), D2D1::Point2F(x, bottom - band), 1.0f, 1.0f, 1.0f, 0.22f);
            if (!spec->bar) {
                fill_fade(dc, rr, D2D1::Point2F(x, y), D2D1::Point2F(x, y + band), 1.0f, 1.0f, 1.0f, 0.22f);
                fill_fade(dc, rr, D2D1::Point2F(x, y), D2D1::Point2F(x + band, y), 1.0f, 1.0f, 1.0f, 0.22f);
                fill_fade(dc, rr, D2D1::Point2F(right, y), D2D1::Point2F(right - band, y), 1.0f, 1.0f, 1.0f, 0.22f);
            }
        }
        fill_fade(dc, rr, D2D1::Point2F(x, y), D2D1::Point2F(x, y + h * 0.4f), 1.0f, 1.0f, 1.0f, 0.10f * hl);
        fill_fade(dc, rr, D2D1::Point2F(x, bottom), D2D1::Point2F(x, bottom - 6.0f * dp), 0.0f, 0.0f, 0.0f, 0.08f);

        if (hl > 0.0f) {
            float k = spec->dark ? 0.7f : 1.0f;
            D2D1_GRADIENT_STOP stops[3] = {
                { 0.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.55f * hl * k) },
                { 0.5f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.08f * k) },
                { 1.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.25f * hl * k) }
            };
            ID2D1LinearGradientBrush *spec_brush = make_linear_brush(dc, D2D1::Point2F(x, y),
                D2D1::Point2F(right, bottom), stops, 3);
            if (spec_brush) {
                float sw = 1.5f * dp;
                D2D1_ROUNDED_RECT inset = D2D1::RoundedRect(
                    D2D1::RectF(x + sw * 0.5f, y + sw * 0.5f, right - sw * 0.5f, bottom - sw * 0.5f),
                    radius > sw ? radius - sw * 0.5f : 0.0f, radius > sw ? radius - sw * 0.5f : 0.0f);
                dc->DrawRoundedRectangle(inset, spec_brush, sw);
                spec_brush->Release();
            }
        }
    }

    if (spec->border.a > 0 && spec->border_px > 0.0f) {
        ID2D1SolidColorBrush *pen = nullptr;
        if (SUCCEEDED(dc->CreateSolidColorBrush(to_d2d_color(spec->border), &pen))) {
            if (spec->bar) {
                dc->FillRectangle(D2D1::RectF(x, y + h - spec->border_px, x + w, y + h), pen);
            } else {
                float half = spec->border_px * 0.5f;
                D2D1_ROUNDED_RECT br = D2D1::RoundedRect(
                    D2D1::RectF(x + half, y + half, x + w - half, y + h - half), radius, radius);
                dc->DrawRoundedRectangle(br, pen, spec->border_px);
            }
            pen->Release();
        }
    }
}

extern "C" BOOL as_visual_render_plate(AsVisual *visual, int canvas_w, int canvas_h,
    float x, float y, float w, float h, const AsPlateSpec *spec)
{
    if (!spec || canvas_w <= 0 || canvas_h <= 0 || w <= 0.0f || h <= 0.0f || !g_rc.d2d_context) return FALSE;
    float radius = spec->radius > 0.0f ? spec->radius : 0.0f;
    D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(D2D1::RectF(x, y, x + w, y + h), radius, radius);

    ID2D1Bitmap1 *shape = nullptr;
    if (spec->shadow_alpha > 0.001f) shape = render_plate_shape(g_rc.d2d_context, canvas_w, canvas_h, rr);

    ID2D1DeviceContext *dc = begin_surface_draw(visual, canvas_w, canvas_h);
    if (!dc) {
        safe_release(shape);
        return FALSE;
    }

    if (shape) draw_plate_shadow(dc, shape, canvas_w, canvas_h, rr, spec);
    safe_release(shape);

    draw_plate(dc, spec->noise > 0.001f ? ensure_noise_bitmap(dc) : nullptr, rr, spec);
    return end_surface_draw(visual, dc);
}

extern "C" BOOL as_visual_render_specular_spot(AsVisual *visual, int diameter_px, float intensity)
{
    if (diameter_px <= 0 || !g_rc.d2d_context) return FALSE;
    float k = intensity < 0.0f ? 0.0f : (intensity > 1.0f ? 1.0f : intensity);
    ID2D1DeviceContext *dc = begin_surface_draw(visual, diameter_px, diameter_px);
    if (!dc) return FALSE;
    float r = (float)diameter_px * 0.5f;
    D2D1_GRADIENT_STOP stops[3] = {
        { 0.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.18f * k) },
        { 0.45f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.07f * k) },
        { 1.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.0f) }
    };
    ID2D1RenderTarget *rt = dc;
    ID2D1GradientStopCollection *coll = nullptr;
    ID2D1RadialGradientBrush *brush = nullptr;
    if (SUCCEEDED(rt->CreateGradientStopCollection(stops, 3, D2D1_GAMMA_2_2, D2D1_EXTEND_MODE_CLAMP, &coll)) && coll) {
        D2D1_RADIAL_GRADIENT_BRUSH_PROPERTIES rp = D2D1::RadialGradientBrushProperties(
            D2D1::Point2F(r, r), D2D1::Point2F(0.0f, 0.0f), r, r);
        if (SUCCEEDED(rt->CreateRadialGradientBrush(&rp, nullptr, coll, &brush)) && brush) {
            dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(r, r), r, r), brush);
            brush->Release();
        }
        coll->Release();
    }
    return end_surface_draw(visual, dc);
}

extern "C" BOOL as_visual_render_bitmap(AsVisual *visual, const AsBitmap *bmp, int target_w, int target_h)
{
    if (!bmp || !bmp->pixels || target_w <= 0 || target_h <= 0) return FALSE;
    ID2D1DeviceContext *dc = begin_surface_draw(visual, target_w, target_h);
    if (!dc) return FALSE;

    D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_NONE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.0f, 96.0f);

    ID2D1Bitmap1 *d2d_bmp = nullptr;
    D2D1_SIZE_U src_size = D2D1::SizeU((UINT32)bmp->width, (UINT32)bmp->height);
    if (SUCCEEDED(dc->CreateBitmap(src_size, bmp->pixels, (UINT32)bmp->stride, &props, &d2d_bmp)) && d2d_bmp) {
        D2D1_RECT_F dst = D2D1::RectF(0.0f, 0.0f, (float)target_w, (float)target_h);
        dc->DrawBitmap(
            d2d_bmp,
            &dst,
            1.0f,
            D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC,
            nullptr,
            nullptr);
        d2d_bmp->Release();
    }
    return end_surface_draw(visual, dc);
}

static void draw_text_with_shadow(ID2D1DeviceContext *dc, const wchar_t *text, UINT32 len,
    IDWriteTextFormat *fmt, D2D1_RECT_F rc, AsColor color, AsColor shadow, D2D1_DRAW_TEXT_OPTIONS opts)
{
    if (shadow.a > 0) {
        ID2D1SolidColorBrush *sb = nullptr;
        if (SUCCEEDED(dc->CreateSolidColorBrush(to_d2d_color(shadow), &sb))) {
            dc->DrawText(text, len, fmt, D2D1::RectF(rc.left, rc.top + 1.0f, rc.right, rc.bottom + 1.0f), sb, opts);
            sb->Release();
        }
    }
    ID2D1SolidColorBrush *brush = nullptr;
    if (SUCCEEDED(dc->CreateSolidColorBrush(to_d2d_color(color), &brush))) {
        dc->DrawText(text, len, fmt, rc, brush, opts);
        brush->Release();
    }
}

extern "C" BOOL as_visual_render_text(AsVisual *visual, int w, int h, const wchar_t *text, AsTextStyle style)
{
    return as_visual_render_text_ex(visual, w, h, text, style, AsColor{0, 0, 0, 0});
}

extern "C" BOOL as_visual_render_text_ex(AsVisual *visual, int w, int h, const wchar_t *text, AsTextStyle style,
    AsColor shadow)
{
    if (w <= 0 || h <= 0) return FALSE;
    ID2D1DeviceContext *dc = begin_surface_draw(visual, w, h);
    if (!dc) return FALSE;

    if (text && text[0]) {
        IDWriteTextFormat *fmt = create_text_format(style);
        if (fmt) {
            draw_text_with_shadow(dc, text, (UINT32)wcslen(text), fmt,
                D2D1::RectF(0.0f, 0.0f, (float)w, (float)h), style.color, shadow, D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }
        safe_release(fmt);
    }
    return end_surface_draw(visual, dc);
}

extern "C" BOOL as_visual_render_pill_label(AsVisual *visual, const wchar_t *text, AsTextStyle style,
    int pad_x, int min_width, int height_px, float radius, float border_px,
    AsColor bg_fill, AsColor border, SIZE *out_size)
{
    SIZE text_sz = {0, 0};
    if (!as_visual_measure_text(text, style, 600.0f, (float)height_px, &text_sz)) return FALSE;

    int w = text_sz.cx + 2 * pad_x;
    if (w < min_width) w = min_width;
    int h = height_px;
    if (out_size) *out_size = SIZE{w, h};

    ID2D1DeviceContext *dc = begin_surface_draw(visual, w, h);
    if (!dc) return FALSE;

    float inset = border_px * 0.5f;
    D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(
        D2D1::RectF(inset, inset, (float)w - inset, (float)h - inset), radius, radius);

    ID2D1SolidColorBrush *bg_brush = nullptr;
    if (SUCCEEDED(dc->CreateSolidColorBrush(to_d2d_color(bg_fill), &bg_brush))) {
        dc->FillRoundedRectangle(rr, bg_brush);
        bg_brush->Release();
    }
    ID2D1SolidColorBrush *bd_brush = nullptr;
    if (SUCCEEDED(dc->CreateSolidColorBrush(to_d2d_color(border), &bd_brush))) {
        dc->DrawRoundedRectangle(rr, bd_brush, border_px);
        bd_brush->Release();
    }

    if (text && text[0]) {
        AsTextStyle centered = style;
        centered.align = AS_TEXT_ALIGN_CENTER;
        IDWriteTextFormat *fmt = create_text_format(centered);
        ID2D1SolidColorBrush *ink = nullptr;
        if (fmt && SUCCEEDED(dc->CreateSolidColorBrush(to_d2d_color(style.color), &ink))) {
            dc->DrawText(text, (UINT32)wcslen(text), fmt,
                D2D1::RectF((float)pad_x, 0.0f, (float)(w - pad_x), (float)h),
                ink, D2D1_DRAW_TEXT_OPTIONS_CLIP);
            ink->Release();
        }
        safe_release(fmt);
    }

    return end_surface_draw(visual, dc);
}

extern "C" BOOL as_visual_render_icon_and_text(AsVisual *visual, int w, int h,
    wchar_t glyph, float glyph_px, AsColor glyph_color, int glyph_box_w,
    const wchar_t *text, AsTextStyle text_style, int text_left_x, BOOL glyph_on_right)
{
    return as_visual_render_icon_and_text_ex(visual, w, h, glyph, glyph_px, glyph_color, glyph_box_w,
        text, text_style, text_left_x, glyph_on_right, AsColor{0, 0, 0, 0});
}

extern "C" BOOL as_visual_render_icon_and_text_ex(AsVisual *visual, int w, int h,
    wchar_t glyph, float glyph_px, AsColor glyph_color, int glyph_box_w,
    const wchar_t *text, AsTextStyle text_style, int text_left_x, BOOL glyph_on_right, AsColor shadow)
{
    if (w <= 0 || h <= 0) return FALSE;
    ID2D1DeviceContext *dc = begin_surface_draw(visual, w, h);
    if (!dc) return FALSE;

    if (glyph) {
        wchar_t gs[2] = { glyph, 0 };
        AsTextStyle gstyle = {};
        gstyle.font_family = L"Segoe Fluent Icons";
        gstyle.font_size_px = glyph_px;
        gstyle.font_weight = 400;
        gstyle.color = glyph_color;
        gstyle.align = AS_TEXT_ALIGN_CENTER;
        IDWriteTextFormat *gfmt = create_text_format(gstyle);
        if (gfmt) {
            float gx0 = glyph_on_right ? (float)(w - glyph_box_w) : 0.0f;
            float gx1 = glyph_on_right ? (float)w : (float)glyph_box_w;
            draw_text_with_shadow(dc, gs, 1, gfmt, D2D1::RectF(gx0, 0.0f, gx1, (float)h),
                glyph_color, shadow, D2D1_DRAW_TEXT_OPTIONS_NONE);
        }
        safe_release(gfmt);
    }

    if (text && text[0]) {
        IDWriteTextFormat *tfmt = create_text_format(text_style);
        if (tfmt) {
            float tx0 = glyph_on_right ? 0.0f : (float)text_left_x;
            float tx1 = glyph_on_right ? (float)(w - glyph_box_w - 2) : (float)w;
            if (tx1 > tx0) {
                draw_text_with_shadow(dc, text, (UINT32)wcslen(text), tfmt, D2D1::RectF(tx0, 0.0f, tx1, (float)h),
                    text_style.color, shadow, D2D1_DRAW_TEXT_OPTIONS_CLIP);
            }
        }
        safe_release(tfmt);
    }

    return end_surface_draw(visual, dc);
}

extern "C" BOOL as_visual_measure_wrapped_text(const wchar_t *text, AsTextStyle style, float max_w, float max_h, SIZE *out_px)
{
    if (!out_px) return FALSE;
    *out_px = SIZE{0, 0};
    if (!text || !text[0] || !g_rc.dwrite_factory) return TRUE;

    IDWriteTextFormat *fmt = create_text_format(style);
    if (!fmt) return FALSE;
    fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
    fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);

    IDWriteTextLayout *layout = nullptr;
    HRESULT hr = g_rc.dwrite_factory->CreateTextLayout(
        text, (UINT32)wcslen(text), fmt,
        max_w > 0.0f ? max_w : 400.0f,
        max_h > 0.0f ? max_h : 600.0f,
        &layout);
    fmt->Release();
    if (FAILED(hr) || !layout) return FALSE;

    DWRITE_TEXT_METRICS metrics = {};
    hr = layout->GetMetrics(&metrics);
    layout->Release();
    if (FAILED(hr)) return FALSE;

    out_px->cx = (LONG)ceilf(metrics.widthIncludingTrailingWhitespace);
    out_px->cy = (LONG)ceilf(metrics.height);
    return TRUE;
}

extern "C" BOOL as_visual_render_wrapped_text(AsVisual *visual, int w, int h, const wchar_t *text, AsTextStyle style)
{
    if (w <= 0 || h <= 0) return FALSE;
    ID2D1DeviceContext *dc = begin_surface_draw(visual, w, h);
    if (!dc) return FALSE;

    if (text && text[0]) {
        IDWriteTextFormat *fmt = create_text_format(style);
        ID2D1SolidColorBrush *brush = nullptr;
        if (fmt) {
            fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
            fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
            if (SUCCEEDED(dc->CreateSolidColorBrush(to_d2d_color(style.color), &brush))) {
                dc->DrawText(text, (UINT32)wcslen(text), fmt,
                    D2D1::RectF(0.0f, 0.0f, (float)w, (float)h),
                    brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
                brush->Release();
            }
            fmt->Release();
        }
    }
    return end_surface_draw(visual, dc);
}

extern "C" BOOL as_visual_render_menu_row(AsVisual *visual, int w, int h, BOOL hovered, BOOL checked, BOOL enabled,
    const wchar_t *text, const wchar_t *hint, AsTextStyle style, AsColor hover_bg, AsColor check_color,
    AsColor hint_color, float radius, int pad_x, int check_col_w, int icon_col_w)
{
    if (w <= 0 || h <= 0) return FALSE;
    ID2D1DeviceContext *dc = begin_surface_draw(visual, w, h);
    if (!dc) return FALSE;

    if (hovered && enabled && hover_bg.a > 0) {
        D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(
            D2D1::RectF(0.0f, 0.0f, (float)w, (float)h), radius, radius);
        ID2D1SolidColorBrush *bg = nullptr;
        if (SUCCEEDED(dc->CreateSolidColorBrush(to_d2d_color(hover_bg), &bg))) {
            dc->FillRoundedRectangle(rr, bg);
            bg->Release();
        }
    }

    if (checked) {
        wchar_t chk[2] = { 0xE73E, 0 };
        AsTextStyle cstyle = {};
        cstyle.font_family = L"Segoe Fluent Icons";
        cstyle.font_size_px = style.font_size_px > 4.0f ? style.font_size_px * 0.85f : 11.0f;
        cstyle.font_weight = 600;
        cstyle.color = check_color;
        cstyle.align = AS_TEXT_ALIGN_CENTER;
        IDWriteTextFormat *cfmt = create_text_format(cstyle);
        ID2D1SolidColorBrush *cbrush = nullptr;
        if (cfmt && SUCCEEDED(dc->CreateSolidColorBrush(to_d2d_color(check_color), &cbrush))) {
            dc->DrawText(chk, 1, cfmt,
                D2D1::RectF((float)pad_x, 0.0f, (float)(pad_x + check_col_w), (float)h),
                cbrush, D2D1_DRAW_TEXT_OPTIONS_NONE);
            cbrush->Release();
        }
        safe_release(cfmt);
    }

    float hint_reserve = 0.0f;
    if (hint && hint[0]) {
        AsTextStyle hstyle = style;
        hstyle.font_weight = 400;
        hstyle.font_size_px = style.font_size_px > 3.0f ? style.font_size_px - 1.0f : style.font_size_px;
        hstyle.align = AS_TEXT_ALIGN_RIGHT;
        hstyle.color = hint_color;
        SIZE hsz = {0, 0};
        as_visual_measure_text(hint, hstyle, (float)w * 0.5f, (float)h, &hsz);
        hint_reserve = (float)hsz.cx + 14.0f;

        IDWriteTextFormat *hfmt = create_text_format(hstyle);
        ID2D1SolidColorBrush *hbrush = nullptr;
        if (hfmt && SUCCEEDED(dc->CreateSolidColorBrush(to_d2d_color(hint_color), &hbrush))) {
            dc->DrawText(hint, (UINT32)wcslen(hint), hfmt,
                D2D1::RectF((float)w - (float)pad_x - hint_reserve, 0.0f, (float)(w - pad_x), (float)h),
                hbrush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
            hbrush->Release();
        }
        safe_release(hfmt);
    }

    if (text && text[0]) {
        AsColor ink = style.color;
        if (!enabled && style.font_weight < 600) ink.a = (uint8_t)((unsigned)ink.a * 42u / 100u);
        AsTextStyle tstyle = style;
        tstyle.color = ink;
        tstyle.ellipsis = TRUE;
        IDWriteTextFormat *tfmt = create_text_format(tstyle);
        ID2D1SolidColorBrush *tbrush = nullptr;
        if (tfmt && SUCCEEDED(dc->CreateSolidColorBrush(to_d2d_color(ink), &tbrush))) {
            float tx0 = (float)(pad_x + check_col_w + icon_col_w);
            float tx1 = (float)(w - pad_x) - hint_reserve;
            if (tx1 > tx0) {
                dc->DrawText(text, (UINT32)wcslen(text), tfmt,
                    D2D1::RectF(tx0, 0.0f, tx1, (float)h),
                    tbrush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
            }
            tbrush->Release();
        }
        safe_release(tfmt);
    }

    return end_surface_draw(visual, dc);
}

extern "C" BOOL as_visual_render_round_button(AsVisual *visual, int w, int h, const wchar_t *text, AsTextStyle style,
    float radius, AsColor bg_fill, AsColor border)
{
    if (w <= 0 || h <= 0) return FALSE;
    ID2D1DeviceContext *dc = begin_surface_draw(visual, w, h);
    if (!dc) return FALSE;

    D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(
        D2D1::RectF(0.5f, 0.5f, (float)w - 0.5f, (float)h - 0.5f), radius, radius);

    if (bg_fill.a > 0) {
        ID2D1SolidColorBrush *bg = nullptr;
        if (SUCCEEDED(dc->CreateSolidColorBrush(to_d2d_color(bg_fill), &bg))) {
            dc->FillRoundedRectangle(rr, bg);
            bg->Release();
        }
    }
    if (border.a > 0) {
        ID2D1SolidColorBrush *bd = nullptr;
        if (SUCCEEDED(dc->CreateSolidColorBrush(to_d2d_color(border), &bd))) {
            dc->DrawRoundedRectangle(rr, bd, 1.0f);
            bd->Release();
        }
    }
    if (text && text[0]) {
        AsTextStyle centered = style;
        centered.align = AS_TEXT_ALIGN_CENTER;
        IDWriteTextFormat *fmt = create_text_format(centered);
        ID2D1SolidColorBrush *ink = nullptr;
        if (fmt && SUCCEEDED(dc->CreateSolidColorBrush(to_d2d_color(style.color), &ink))) {
            dc->DrawText(text, (UINT32)wcslen(text), fmt,
                D2D1::RectF(4.0f, 0.0f, (float)(w - 4), (float)h),
                ink, D2D1_DRAW_TEXT_OPTIONS_CLIP);
            ink->Release();
        }
        safe_release(fmt);
    }

    return end_surface_draw(visual, dc);
}

extern "C" BOOL as_visual_render_toggle_tile(AsVisual *visual, int w, int h,
    wchar_t glyph, const wchar_t *title, const wchar_t *subtitle,
    BOOL active, BOOL hovered, BOOL dark, UINT dpi)
{
    return as_visual_render_toggle_tile_split(visual, w, h, glyph, title, subtitle,
        active, hovered, 0, FALSE, dark, dpi);
}

extern "C" BOOL as_visual_render_toggle_tile_split(AsVisual *visual, int w, int h,
    wchar_t glyph, const wchar_t *title, const wchar_t *subtitle,
    BOOL active, BOOL hovered, int more_w, BOOL more_hovered, BOOL dark, UINT dpi)
{
    if (w <= 0 || h <= 0) return FALSE;
    if (more_w < 0 || more_w >= w / 2) more_w = 0;
    ID2D1DeviceContext *dc = begin_surface_draw(visual, w, h);
    if (!dc) return FALSE;

    float s = (dpi > 0) ? ((float)dpi / 96.0f) : 1.0f;
    float radius = 12.0f * s;
    D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(
        D2D1::RectF(0.5f, 0.5f, (float)w - 0.5f, (float)h - 0.5f), radius, radius);

    AsColor card_bg = dark ? as_rgba(255, 255, 255, 22) : as_rgba(0, 0, 0, 14);
    AsColor hover_bg = dark ? as_rgba(255, 255, 255, 18) : as_rgba(0, 0, 0, 12);
    AsColor card_bd = dark
        ? as_rgba(255, 255, 255, 28)
        : as_rgba(0, 0, 0, 18);
    float split_x = (float)(w - more_w);

    ID2D1SolidColorBrush *b = nullptr;
    if (SUCCEEDED(dc->CreateSolidColorBrush(to_d2d_color(card_bg), &b))) {
        dc->FillRoundedRectangle(rr, b);
        b->Release();
    }
    if ((hovered || more_hovered) && SUCCEEDED(dc->CreateSolidColorBrush(to_d2d_color(hover_bg), &b))) {
        if (hovered) {
            dc->PushAxisAlignedClip(D2D1::RectF(0.0f, 0.0f, more_w > 0 ? split_x : (float)w, (float)h),
                D2D1_ANTIALIAS_MODE_ALIASED);
            dc->FillRoundedRectangle(rr, b);
            dc->PopAxisAlignedClip();
        }
        if (more_hovered && more_w > 0) {
            dc->PushAxisAlignedClip(D2D1::RectF(split_x, 0.0f, (float)w, (float)h), D2D1_ANTIALIAS_MODE_ALIASED);
            dc->FillRoundedRectangle(rr, b);
            dc->PopAxisAlignedClip();
        }
        b->Release();
    }
    if (SUCCEEDED(dc->CreateSolidColorBrush(to_d2d_color(card_bd), &b))) {
        dc->DrawRoundedRectangle(rr, b, 1.0f);
        if (more_w > 0) {
            dc->DrawLine(D2D1::Point2F(split_x + 0.5f, (float)h * 0.28f),
                D2D1::Point2F(split_x + 0.5f, (float)h * 0.72f), b, 1.0f);
        }
        b->Release();
    }
    if (more_w > 0) {
        AsColor chev_col = dark ? as_rgba(255, 255, 255, 220) : as_rgba(24, 24, 28, 210);
        AsTextStyle cs = {};
        cs.font_family = L"Segoe Fluent Icons";
        cs.font_size_px = 11.0f * s;
        cs.color = chev_col;
        cs.align = AS_TEXT_ALIGN_CENTER;
        IDWriteTextFormat *cf = create_text_format(cs);
        if (cf && SUCCEEDED(dc->CreateSolidColorBrush(to_d2d_color(chev_col), &b))) {
            dc->DrawText(L"\xE76C", 1, cf, D2D1::RectF(split_x, 0.0f, (float)w, (float)h), b,
                D2D1_DRAW_TEXT_OPTIONS_NONE);
            b->Release();
        }
        safe_release(cf);
    }

    float circle_d = 30.0f * s;
    float cx = 10.0f * s + circle_d * 0.5f;
    float cy = (float)h * 0.5f;
    AsColor badge_bg = active
        ? as_rgba(10, 132, 255, 255)
        : (dark ? as_rgba(255, 255, 255, 34) : as_rgba(0, 0, 0, 26));
    if (SUCCEEDED(dc->CreateSolidColorBrush(to_d2d_color(badge_bg), &b))) {
        dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), circle_d * 0.5f, circle_d * 0.5f), b);
        b->Release();
    }

    wchar_t gbuf[2] = { glyph, 0 };
    AsColor gcolor = active
        ? as_rgba(255, 255, 255, 255)
        : (dark ? as_rgba(255, 255, 255, 235) : as_rgba(24, 24, 28, 235));
    AsTextStyle gstyle = {};
    gstyle.font_family = L"Segoe Fluent Icons";
    gstyle.font_size_px = 13.5f * s;
    gstyle.font_weight = 400;
    gstyle.color = gcolor;
    gstyle.align = AS_TEXT_ALIGN_CENTER;
    IDWriteTextFormat *gfmt = create_text_format(gstyle);
    if (gfmt && SUCCEEDED(dc->CreateSolidColorBrush(to_d2d_color(gcolor), &b))) {
        dc->DrawText(gbuf, 1, gfmt,
            D2D1::RectF(cx - circle_d * 0.5f, cy - circle_d * 0.5f, cx + circle_d * 0.5f, cy + circle_d * 0.5f),
            b, D2D1_DRAW_TEXT_OPTIONS_NONE);
        b->Release();
    }
    safe_release(gfmt);

    float tx = 10.0f * s + circle_d + 9.0f * s;
    float tx_end = (float)(w - more_w) - 8.0f * s;
    AsColor title_col = dark ? as_rgba(255, 255, 255, 245) : as_rgba(20, 20, 24, 245);
    AsColor sub_col = dark ? as_rgba(255, 255, 255, 160) : as_rgba(20, 20, 24, 150);

    if (title && title[0] && tx_end > tx) {
        AsTextStyle ts = {};
        ts.font_family = L"Segoe UI Variable Text";
        ts.font_size_px = 12.0f * s;
        ts.font_weight = 600;
        ts.color = title_col;
        ts.align = AS_TEXT_ALIGN_LEFT;
        ts.ellipsis = TRUE;
        IDWriteTextFormat *tf = create_text_format(ts);
        if (tf && SUCCEEDED(dc->CreateSolidColorBrush(to_d2d_color(title_col), &b))) {
            float top = (subtitle && subtitle[0]) ? ((float)h * 0.5f - 15.0f * s) : 0.0f;
            float bot = (subtitle && subtitle[0]) ? ((float)h * 0.5f + 2.0f * s) : (float)h;
            dc->DrawText(title, (UINT32)wcslen(title), tf,
                D2D1::RectF(tx, top, tx_end, bot), b, D2D1_DRAW_TEXT_OPTIONS_CLIP);
            b->Release();
        }
        safe_release(tf);
    }

    if (subtitle && subtitle[0] && tx_end > tx) {
        AsTextStyle ss = {};
        ss.font_family = L"Segoe UI Variable Text";
        ss.font_size_px = 10.5f * s;
        ss.font_weight = 400;
        ss.color = sub_col;
        ss.align = AS_TEXT_ALIGN_LEFT;
        ss.ellipsis = TRUE;
        IDWriteTextFormat *sf = create_text_format(ss);
        if (sf && SUCCEEDED(dc->CreateSolidColorBrush(to_d2d_color(sub_col), &b))) {
            dc->DrawText(subtitle, (UINT32)wcslen(subtitle), sf,
                D2D1::RectF(tx, (float)h * 0.5f + 1.0f * s, tx_end, (float)h * 0.5f + 16.0f * s),
                b, D2D1_DRAW_TEXT_OPTIONS_CLIP);
            b->Release();
        }
        safe_release(sf);
    }

    return end_surface_draw(visual, dc);
}

extern "C" BOOL as_visual_render_slider(AsVisual *visual, int w, int h,
    float value_0_1, BOOL enabled, BOOL dark, UINT dpi)
{
    if (w <= 0 || h <= 0) return FALSE;
    ID2D1DeviceContext *dc = begin_surface_draw(visual, w, h);
    if (!dc) return FALSE;

    if (value_0_1 < 0.0f) value_0_1 = 0.0f;
    if (value_0_1 > 1.0f) value_0_1 = 1.0f;
    float s = (dpi > 0) ? ((float)dpi / 96.0f) : 1.0f;

    float track_h = 18.0f * s;
    if (track_h > (float)h - 2.0f) track_h = (float)h - 2.0f;
    float top = ((float)h - track_h) * 0.5f;
    float r = track_h * 0.5f;

    AsColor track_bg = dark ? as_rgba(255, 255, 255, 38) : as_rgba(0, 0, 0, 26);
    AsColor fill_bg = enabled
        ? as_rgba(255, 255, 255, dark ? 232 : 245)
        : (dark ? as_rgba(255, 255, 255, 90) : as_rgba(0, 0, 0, 60));
    AsColor accent_fill = enabled
        ? as_rgba(10, 132, 255, 235)
        : track_bg;

    ID2D1SolidColorBrush *b = nullptr;
    D2D1_ROUNDED_RECT full_rr = D2D1::RoundedRect(
        D2D1::RectF(0.5f, top, (float)w - 0.5f, top + track_h), r, r);
    if (SUCCEEDED(dc->CreateSolidColorBrush(to_d2d_color(track_bg), &b))) {
        dc->FillRoundedRectangle(full_rr, b);
        b->Release();
    }

    float min_w = track_h;
    float avail = (float)w - 1.0f - min_w;
    if (avail < 0.0f) avail = 0.0f;
    float fill_w = min_w + avail * value_0_1;

    D2D1_ROUNDED_RECT fill_rr = D2D1::RoundedRect(
        D2D1::RectF(0.5f, top, 0.5f + fill_w, top + track_h), r, r);
    if (SUCCEEDED(dc->CreateSolidColorBrush(to_d2d_color(dark ? fill_bg : accent_fill), &b))) {
        dc->FillRoundedRectangle(fill_rr, b);
        b->Release();
    }

    float knob_r = r - 1.5f * s;
    if (knob_r < 3.0f) knob_r = 3.0f;
    float knob_cx = 0.5f + fill_w - r;
    float knob_cy = top + r;
    AsColor knob_col = as_rgba(255, 255, 255, 255);
    AsColor knob_bd = dark ? as_rgba(0, 0, 0, 55) : as_rgba(0, 0, 0, 42);
    if (SUCCEEDED(dc->CreateSolidColorBrush(to_d2d_color(knob_col), &b))) {
        dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(knob_cx, knob_cy), knob_r, knob_r), b);
        b->Release();
    }
    if (SUCCEEDED(dc->CreateSolidColorBrush(to_d2d_color(knob_bd), &b))) {
        dc->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(knob_cx, knob_cy), knob_r, knob_r), b, 1.0f);
        b->Release();
    }

    return end_surface_draw(visual, dc);
}

static void fill_text(ID2D1DeviceContext *dc, const wchar_t *text, const wchar_t *family, float px, int weight,
    AsColor color, AsTextAlign align, D2D1_RECT_F rc)
{
    if (!text || !text[0] || rc.right <= rc.left) return;
    AsTextStyle st = {};
    st.font_family = family;
    st.font_size_px = px;
    st.font_weight = weight;
    st.color = color;
    st.align = align;
    st.ellipsis = TRUE;
    IDWriteTextFormat *fmt = create_text_format(st);
    ID2D1SolidColorBrush *b = nullptr;
    if (fmt && SUCCEEDED(dc->CreateSolidColorBrush(to_d2d_color(color), &b))) {
        dc->DrawText(text, (UINT32)wcslen(text), fmt, rc, b, D2D1_DRAW_TEXT_OPTIONS_CLIP);
        b->Release();
    }
    safe_release(fmt);
}

static void fill_rrect(ID2D1DeviceContext *dc, D2D1_RECT_F rc, float r, AsColor fill, AsColor border)
{
    ID2D1SolidColorBrush *b = nullptr;
    D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(rc, r, r);
    if (fill.a && SUCCEEDED(dc->CreateSolidColorBrush(to_d2d_color(fill), &b))) {
        dc->FillRoundedRectangle(rr, b);
        b->Release();
    }
    if (border.a && SUCCEEDED(dc->CreateSolidColorBrush(to_d2d_color(border), &b))) {
        dc->DrawRoundedRectangle(rr, b, 1.0f);
        b->Release();
    }
}

extern "C" BOOL as_visual_render_wifi_row(AsVisual *visual, int w, int h, int row_h,
    int bars, BOOL secured, const wchar_t *ssid, const wchar_t *status,
    BOOL connected, BOOL hovered, BOOL expanded, BOOL dark, UINT dpi)
{
    if (w <= 0 || h <= 0) return FALSE;
    ID2D1DeviceContext *dc = begin_surface_draw(visual, w, h);
    if (!dc) return FALSE;
    float s = (dpi > 0) ? ((float)dpi / 96.0f) : 1.0f;
    if (row_h <= 0 || row_h > h) row_h = h;

    if (expanded || hovered) {
        AsColor bg = expanded
            ? (dark ? as_rgba(255, 255, 255, hovered ? 30 : 22) : as_rgba(0, 0, 0, hovered ? 16 : 11))
            : (dark ? as_rgba(255, 255, 255, 16) : as_rgba(0, 0, 0, 9));
        fill_rrect(dc, D2D1::RectF(0.5f, 0.5f, (float)w - 0.5f, (float)h - 0.5f), 8.0f * s, bg, as_rgba(0, 0, 0, 0));
    }

    AsColor fg = dark ? as_rgba(255, 255, 255, 240) : as_rgba(20, 20, 24, 240);
    AsColor faint = dark ? as_rgba(255, 255, 255, 60) : as_rgba(0, 0, 0, 52);
    AsColor sub = dark ? as_rgba(255, 255, 255, 160) : as_rgba(20, 20, 24, 150);
    float icon_l = 6.0f * s, icon_w = 32.0f * s;
    D2D1_RECT_F icon_rc = D2D1::RectF(icon_l, 0.0f, icon_l + icon_w, (float)row_h);
    static const wchar_t k_bars[5] = { 0, 0xE872, 0xE873, 0xE874, 0xE701 };
    if (bars < 0) bars = 0;
    if (bars > 4) bars = 4;
    fill_text(dc, L"\xE701", L"Segoe Fluent Icons", 16.0f * s, 400, faint, AS_TEXT_ALIGN_CENTER, icon_rc);
    if (bars > 0) {
        wchar_t g[2] = { k_bars[bars], 0 };
        fill_text(dc, g, L"Segoe Fluent Icons", 16.0f * s, 400, fg, AS_TEXT_ALIGN_CENTER, icon_rc);
    }
    if (secured) {
        float cx = icon_l + icon_w * 0.5f + 7.0f * s;
        float cy = (float)row_h * 0.5f + 5.0f * s;
        fill_text(dc, L"\xE72E", L"Segoe Fluent Icons", 8.0f * s, 400, fg, AS_TEXT_ALIGN_CENTER,
            D2D1::RectF(cx - 6.0f * s, cy - 6.0f * s, cx + 6.0f * s, cy + 6.0f * s));
    }

    float tx = icon_l + icon_w + 8.0f * s;
    float tx_end = (float)w - 10.0f * s;
    float mid = (float)row_h * 0.5f;
    BOOL two = status && status[0];
    fill_text(dc, ssid, L"Microsoft YaHei UI", 12.5f * s, connected ? 600 : 400, fg, AS_TEXT_ALIGN_LEFT,
        two ? D2D1::RectF(tx, mid - 17.0f * s, tx_end, mid + 1.0f * s) : D2D1::RectF(tx, 0.0f, tx_end, (float)row_h));
    if (two) {
        fill_text(dc, status, L"Microsoft YaHei UI", 10.5f * s, 400, sub, AS_TEXT_ALIGN_LEFT,
            D2D1::RectF(tx, mid + 1.0f * s, tx_end, mid + 17.0f * s));
    }
    return end_surface_draw(visual, dc);
}

extern "C" BOOL as_visual_render_text_field(AsVisual *visual, int w, int h,
    const wchar_t *text, const wchar_t *placeholder, BOOL focused, BOOL show_caret,
    wchar_t trailing_glyph, BOOL trailing_hovered, BOOL dark, UINT dpi)
{
    if (w <= 0 || h <= 0) return FALSE;
    ID2D1DeviceContext *dc = begin_surface_draw(visual, w, h);
    if (!dc) return FALSE;
    float s = (dpi > 0) ? ((float)dpi / 96.0f) : 1.0f;
    float r = 5.0f * s;

    AsColor fill = dark ? as_rgba(255, 255, 255, focused ? 10 : 16) : as_rgba(255, 255, 255, focused ? 255 : 200);
    AsColor border = dark ? as_rgba(255, 255, 255, 40) : as_rgba(0, 0, 0, 34);
    fill_rrect(dc, D2D1::RectF(0.5f, 0.5f, (float)w - 0.5f, (float)h - 0.5f), r, fill, border);
    if (focused) {
        ID2D1SolidColorBrush *b = nullptr;
        if (SUCCEEDED(dc->CreateSolidColorBrush(to_d2d_color(as_rgba(10, 132, 255, 255)), &b))) {
            dc->PushAxisAlignedClip(D2D1::RectF(0.0f, (float)h - 2.0f * s, (float)w, (float)h), D2D1_ANTIALIAS_MODE_ALIASED);
            dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(0.5f, 0.5f, (float)w - 0.5f, (float)h - 0.5f), r, r), b);
            dc->PopAxisAlignedClip();
            b->Release();
        }
    }

    AsColor fg = dark ? as_rgba(255, 255, 255, 240) : as_rgba(20, 20, 24, 240);
    AsColor sub = dark ? as_rgba(255, 255, 255, 130) : as_rgba(20, 20, 24, 120);
    float trail_w = trailing_glyph ? 30.0f * s : 0.0f;
    float tx = 10.0f * s;
    float tx_end = (float)w - 8.0f * s - trail_w;
    if (trailing_glyph) {
        D2D1_RECT_F tr = D2D1::RectF((float)w - trail_w - 3.0f * s, 3.0f * s, (float)w - 3.0f * s, (float)h - 3.0f * s);
        if (trailing_hovered) {
            fill_rrect(dc, tr, 4.0f * s, dark ? as_rgba(255, 255, 255, 24) : as_rgba(0, 0, 0, 14), as_rgba(0, 0, 0, 0));
        }
        wchar_t g[2] = { trailing_glyph, 0 };
        fill_text(dc, g, L"Segoe Fluent Icons", 12.0f * s, 400, sub, AS_TEXT_ALIGN_CENTER, tr);
    }

    float px = 12.5f * s;
    float caret_x = tx;
    if (text && text[0]) {
        AsTextStyle st = {};
        st.font_family = L"Microsoft YaHei UI";
        st.font_size_px = px;
        st.font_weight = 400;
        st.color = fg;
        IDWriteTextFormat *fmt = create_text_format(st);
        IDWriteTextLayout *layout = nullptr;
        if (fmt && SUCCEEDED(g_rc.dwrite_factory->CreateTextLayout(text, (UINT32)wcslen(text), fmt,
                4096.0f, (float)h, &layout)) && layout) {
            DWRITE_TEXT_METRICS m = {};
            layout->GetMetrics(&m);
            float avail = tx_end - tx;
            float scroll = m.widthIncludingTrailingWhitespace > avail ? m.widthIncludingTrailingWhitespace - avail : 0.0f;
            ID2D1SolidColorBrush *b = nullptr;
            if (SUCCEEDED(dc->CreateSolidColorBrush(to_d2d_color(fg), &b))) {
                dc->PushAxisAlignedClip(D2D1::RectF(tx, 0.0f, tx_end + 1.0f * s, (float)h), D2D1_ANTIALIAS_MODE_ALIASED);
                dc->DrawTextLayout(D2D1::Point2F(tx - scroll, 0.0f), layout, b, D2D1_DRAW_TEXT_OPTIONS_NONE);
                dc->PopAxisAlignedClip();
                b->Release();
            }
            caret_x = tx + m.widthIncludingTrailingWhitespace - scroll;
            layout->Release();
        }
        safe_release(fmt);
    } else if (placeholder) {
        fill_text(dc, placeholder, L"Microsoft YaHei UI", px, 400, sub, AS_TEXT_ALIGN_LEFT,
            D2D1::RectF(tx + 2.0f * s, 0.0f, tx_end, (float)h));
    }
    if (focused && show_caret) {
        ID2D1SolidColorBrush *b = nullptr;
        if (SUCCEEDED(dc->CreateSolidColorBrush(to_d2d_color(fg), &b))) {
            float cy0 = (float)h * 0.5f - 8.0f * s, cy1 = (float)h * 0.5f + 8.0f * s;
            dc->FillRectangle(D2D1::RectF(caret_x, cy0, caret_x + 1.0f * s, cy1), b);
            b->Release();
        }
    }
    return end_surface_draw(visual, dc);
}

extern "C" BOOL as_visual_render_switch(AsVisual *visual, int w, int h, BOOL on, BOOL hovered, BOOL dark, UINT dpi)
{
    if (w <= 0 || h <= 0) return FALSE;
    ID2D1DeviceContext *dc = begin_surface_draw(visual, w, h);
    if (!dc) return FALSE;
    float s = (dpi > 0) ? ((float)dpi / 96.0f) : 1.0f;
    float pw = 40.0f * s, ph = 20.0f * s;
    if (pw > (float)w - 1.0f) pw = (float)w - 1.0f;
    float left = ((float)w - pw) * 0.5f, top = ((float)h - ph) * 0.5f;
    D2D1_RECT_F rc = D2D1::RectF(left, top, left + pw, top + ph);
    AsColor accent = hovered ? as_rgba(40, 148, 255, 255) : as_rgba(10, 132, 255, 255);
    AsColor off_fill = dark ? as_rgba(255, 255, 255, hovered ? 26 : 12) : as_rgba(0, 0, 0, hovered ? 14 : 6);
    AsColor off_bd = dark ? as_rgba(255, 255, 255, 150) : as_rgba(0, 0, 0, 120);
    fill_rrect(dc, rc, ph * 0.5f, on ? accent : off_fill, on ? as_rgba(0, 0, 0, 0) : off_bd);

    float kr = (hovered ? 7.0f : 6.0f) * s;
    float kx = on ? (rc.right - ph * 0.5f) : (rc.left + ph * 0.5f);
    AsColor knob = on ? as_rgba(255, 255, 255, 255) : off_bd;
    ID2D1SolidColorBrush *b = nullptr;
    if (SUCCEEDED(dc->CreateSolidColorBrush(to_d2d_color(knob), &b))) {
        dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(kx, top + ph * 0.5f), kr, kr), b);
        b->Release();
    }
    return end_surface_draw(visual, dc);
}

extern "C" BOOL as_visual_render_checkbox(AsVisual *visual, int w, int h, BOOL checked, const wchar_t *label,
    BOOL hovered, BOOL dark, UINT dpi)
{
    if (w <= 0 || h <= 0) return FALSE;
    ID2D1DeviceContext *dc = begin_surface_draw(visual, w, h);
    if (!dc) return FALSE;
    float s = (dpi > 0) ? ((float)dpi / 96.0f) : 1.0f;
    float box = 16.0f * s;
    float top = ((float)h - box) * 0.5f;
    D2D1_RECT_F rc = D2D1::RectF(1.0f * s, top, 1.0f * s + box, top + box);
    AsColor accent = hovered ? as_rgba(40, 148, 255, 255) : as_rgba(10, 132, 255, 255);
    AsColor off_fill = dark ? as_rgba(255, 255, 255, hovered ? 24 : 10) : as_rgba(0, 0, 0, hovered ? 12 : 4);
    AsColor off_bd = dark ? as_rgba(255, 255, 255, 150) : as_rgba(0, 0, 0, 120);
    fill_rrect(dc, rc, 3.0f * s, checked ? accent : off_fill, checked ? as_rgba(0, 0, 0, 0) : off_bd);
    if (checked) {
        fill_text(dc, L"\xE73E", L"Segoe Fluent Icons", 11.0f * s, 400, as_rgba(255, 255, 255, 255),
            AS_TEXT_ALIGN_CENTER, rc);
    }
    AsColor fg = dark ? as_rgba(255, 255, 255, 235) : as_rgba(20, 20, 24, 235);
    fill_text(dc, label, L"Microsoft YaHei UI", 12.0f * s, 400, fg, AS_TEXT_ALIGN_LEFT,
        D2D1::RectF(rc.right + 8.0f * s, 0.0f, (float)w, (float)h));
    return end_surface_draw(visual, dc);
}

extern "C" BOOL as_visual_render_calendar_grid(AsVisual *visual, int w, int h,
    const int days[42], const BOOL in_month[42], const BOOL is_today[42],
    BOOL dark, UINT dpi)
{
    if (w <= 0 || h <= 0 || !days || !in_month || !is_today) return FALSE;
    ID2D1DeviceContext *dc = begin_surface_draw(visual, w, h);
    if (!dc) return FALSE;

    float s = (dpi > 0) ? ((float)dpi / 96.0f) : 1.0f;
    float cell_w = (float)w / 7.0f;
    float row_h = (float)h / 7.0f;

    static const wchar_t *k_headers[7] = { L"\x4E00", L"\x4E8C", L"\x4E09", L"\x56DB", L"\x4E94", L"\x516D", L"\x65E5" };
    AsColor hdr_col = dark ? as_rgba(255, 255, 255, 138) : as_rgba(20, 20, 24, 132);
    AsColor in_col = dark ? as_rgba(255, 255, 255, 238) : as_rgba(20, 20, 24, 238);
    AsColor out_col = dark ? as_rgba(255, 255, 255, 78) : as_rgba(20, 20, 24, 72);
    AsColor today_bg = as_rgba(10, 132, 255, 255);
    AsColor white_col = as_rgba(255, 255, 255, 255);

    AsTextStyle hstyle = {};
    hstyle.font_family = L"Segoe UI Variable Text";
    hstyle.font_size_px = 11.0f * s;
    hstyle.font_weight = 600;
    hstyle.color = hdr_col;
    hstyle.align = AS_TEXT_ALIGN_CENTER;
    IDWriteTextFormat *hfmt = create_text_format(hstyle);

    AsTextStyle dstyle = hstyle;
    dstyle.font_size_px = 12.0f * s;
    dstyle.font_weight = 400;
    IDWriteTextFormat *dfmt = create_text_format(dstyle);

    AsTextStyle bstyle = dstyle;
    bstyle.font_weight = 600;
    IDWriteTextFormat *bfmt = create_text_format(bstyle);

    ID2D1SolidColorBrush *b_hdr = nullptr;
    ID2D1SolidColorBrush *b_in = nullptr;
    ID2D1SolidColorBrush *b_out = nullptr;
    ID2D1SolidColorBrush *b_today = nullptr;
    ID2D1SolidColorBrush *b_white = nullptr;
    dc->CreateSolidColorBrush(to_d2d_color(hdr_col), &b_hdr);
    dc->CreateSolidColorBrush(to_d2d_color(in_col), &b_in);
    dc->CreateSolidColorBrush(to_d2d_color(out_col), &b_out);
    dc->CreateSolidColorBrush(to_d2d_color(today_bg), &b_today);
    dc->CreateSolidColorBrush(to_d2d_color(white_col), &b_white);

    if (hfmt && b_hdr) {
        for (int c = 0; c < 7; c++) {
            float x0 = (float)c * cell_w;
            dc->DrawText(k_headers[c], 1, hfmt,
                D2D1::RectF(x0, 0.0f, x0 + cell_w, row_h), b_hdr, D2D1_DRAW_TEXT_OPTIONS_NONE);
        }
    }

    float circle_r = ((cell_w < row_h ? cell_w : row_h) - 4.0f * s) * 0.5f;
    if (circle_r < 6.0f) circle_r = 6.0f;

    for (int i = 0; i < 42; i++) {
        int r = 1 + i / 7;
        int c = i % 7;
        float x0 = (float)c * cell_w;
        float y0 = (float)r * row_h;
        wchar_t num[8];
        swprintf(num, ARRAYSIZE(num), L"%d", days[i]);

        if (is_today[i] && b_today && b_white && bfmt) {
            dc->FillEllipse(
                D2D1::Ellipse(D2D1::Point2F(x0 + cell_w * 0.5f, y0 + row_h * 0.5f), circle_r, circle_r),
                b_today);
            dc->DrawText(num, (UINT32)wcslen(num), bfmt,
                D2D1::RectF(x0, y0, x0 + cell_w, y0 + row_h), b_white, D2D1_DRAW_TEXT_OPTIONS_NONE);
        } else if (dfmt) {
            ID2D1SolidColorBrush *br = in_month[i] ? b_in : b_out;
            if (br) {
                dc->DrawText(num, (UINT32)wcslen(num), dfmt,
                    D2D1::RectF(x0, y0, x0 + cell_w, y0 + row_h), br, D2D1_DRAW_TEXT_OPTIONS_NONE);
            }
        }
    }

    safe_release(b_hdr);
    safe_release(b_in);
    safe_release(b_out);
    safe_release(b_today);
    safe_release(b_white);
    safe_release(hfmt);
    safe_release(dfmt);
    safe_release(bfmt);

    return end_surface_draw(visual, dc);
}

extern "C" BOOL as_visual_render_launchpad_tile(AsVisual *visual, int w, int h,
    const AsBitmap *icon, int icon_px, const wchar_t *name,
    int hl_start, int hl_len, BOOL hovered, BOOL selected,
    BOOL show_remove, BOOL remove_hovered, UINT dpi)
{
    if (w <= 0 || h <= 0) return FALSE;
    ID2D1DeviceContext *dc = begin_surface_draw(visual, w, h);
    if (!dc) return FALSE;

    float s = (dpi > 0) ? ((float)dpi / 96.0f) : 1.0f;

    if (hovered || selected) {
        float rad = 14.0f * s;
        float pad = 2.0f * s;
        D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(
            D2D1::RectF(pad, pad, (float)w - pad, (float)h - pad), rad, rad);
        AsColor bg = selected ? as_rgba(255, 255, 255, 52) : as_rgba(255, 255, 255, 30);
        ID2D1SolidColorBrush *bg_br = nullptr;
        if (SUCCEEDED(dc->CreateSolidColorBrush(to_d2d_color(bg), &bg_br))) {
            dc->FillRoundedRectangle(rr, bg_br);
            bg_br->Release();
        }
        if (selected) {
            ID2D1SolidColorBrush *bd_br = nullptr;
            if (SUCCEEDED(dc->CreateSolidColorBrush(to_d2d_color(as_rgba(120, 190, 255, 200)), &bd_br))) {
                dc->DrawRoundedRectangle(rr, bd_br, 1.5f * s);
                bd_br->Release();
            }
        }
    }

    float ico = (icon_px > 0) ? (float)icon_px : (72.0f * s);
    float ix = ((float)w - ico) * 0.5f;
    float iy = 10.0f * s;

    if (icon && icon->pixels && icon->width > 0 && icon->height > 0) {
        D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(
            D2D1_BITMAP_OPTIONS_NONE,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            96.0f, 96.0f);
        ID2D1Bitmap1 *d2d_bmp = nullptr;
        D2D1_SIZE_U src_size = D2D1::SizeU((UINT32)icon->width, (UINT32)icon->height);
        if (SUCCEEDED(dc->CreateBitmap(src_size, icon->pixels, (UINT32)icon->stride, &props, &d2d_bmp)) && d2d_bmp) {
            D2D1_RECT_F dst = D2D1::RectF(ix, iy, ix + ico, iy + ico);
            dc->DrawBitmap(d2d_bmp, &dst, 1.0f, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC, nullptr, nullptr);
            d2d_bmp->Release();
        }
    } else {
        /* Subtle frosted squircle placeholder while icon loads asynchronously */
        float ph_r = ico * 0.22f;
        D2D1_ROUNDED_RECT ph_rr = D2D1::RoundedRect(
            D2D1::RectF(ix + 4.0f * s, iy + 4.0f * s, ix + ico - 4.0f * s, iy + ico - 4.0f * s), ph_r, ph_r);
        ID2D1SolidColorBrush *ph_br = nullptr;
        if (SUCCEEDED(dc->CreateSolidColorBrush(to_d2d_color(as_rgba(255, 255, 255, 28)), &ph_br))) {
            dc->FillRoundedRectangle(ph_rr, ph_br);
            ph_br->Release();
        }
    }

    if (show_remove) {
        float btn_r = 10.0f * s;
        float cx = (float)w - 16.0f * s;
        float cy = 16.0f * s;
        D2D1_ELLIPSE ell = D2D1::Ellipse(D2D1::Point2F(cx, cy), btn_r, btn_r);
        AsColor bg = remove_hovered ? as_rgba(232, 68, 68, 240) : as_rgba(24, 26, 34, 188);
        ID2D1SolidColorBrush *rb_br = nullptr;
        if (SUCCEEDED(dc->CreateSolidColorBrush(to_d2d_color(bg), &rb_br))) {
            dc->FillEllipse(ell, rb_br);
            rb_br->Release();
        }
        ID2D1SolidColorBrush *bd_br = nullptr;
        if (SUCCEEDED(dc->CreateSolidColorBrush(to_d2d_color(as_rgba(255, 255, 255, remove_hovered ? 210 : 95)), &bd_br))) {
            dc->DrawEllipse(ell, bd_br, 1.0f * s);
            bd_br->Release();
        }
        ID2D1SolidColorBrush *x_br = nullptr;
        if (SUCCEEDED(dc->CreateSolidColorBrush(to_d2d_color(as_rgba(255, 255, 255, 245)), &x_br))) {
            float arm = 3.8f * s;
            dc->DrawLine(D2D1::Point2F(cx - arm, cy - arm), D2D1::Point2F(cx + arm, cy + arm), x_br, 1.6f * s);
            dc->DrawLine(D2D1::Point2F(cx + arm, cy - arm), D2D1::Point2F(cx - arm, cy + arm), x_br, 1.6f * s);
            x_br->Release();
        }
    }

    if (name && name[0] && g_rc.dwrite_factory) {
        UINT32 nlen = (UINT32)wcslen(name);
        float text_top = iy + ico + 8.0f * s;
        float text_pad = 6.0f * s;
        float text_w = (float)w - 2.0f * text_pad;
        float text_h = (float)h - text_top - 4.0f * s;
        if (text_w > 8.0f && text_h > 8.0f) {
            AsTextStyle tstyle = {};
            tstyle.font_family = L"Microsoft YaHei UI";
            tstyle.font_size_px = 12.0f * s;
            tstyle.font_weight = 400;
            tstyle.color = as_rgba(255, 255, 255, 245);
            tstyle.align = AS_TEXT_ALIGN_CENTER;
            tstyle.ellipsis = TRUE;

            IDWriteTextFormat *fmt = create_text_format(tstyle);
            if (fmt) {
                fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
                IDWriteTextLayout *layout = nullptr;
                if (SUCCEEDED(g_rc.dwrite_factory->CreateTextLayout(name, nlen, fmt, text_w, text_h, &layout)) && layout) {
                    /* Soft dark shadow for crisp legibility on bright wallpapers */
                    ID2D1SolidColorBrush *sh_br = nullptr;
                    if (SUCCEEDED(dc->CreateSolidColorBrush(to_d2d_color(as_rgba(0, 0, 0, 145)), &sh_br))) {
                        dc->DrawTextLayout(D2D1::Point2F(text_pad, text_top + 1.0f * s), layout, sh_br, D2D1_DRAW_TEXT_OPTIONS_CLIP);
                        sh_br->Release();
                    }

                    ID2D1SolidColorBrush *hl_br = nullptr;
                    if (hl_start >= 0 && hl_len > 0 && (UINT32)(hl_start + hl_len) <= nlen) {
                        DWRITE_TEXT_RANGE range = { (UINT32)hl_start, (UINT32)hl_len };
                        layout->SetFontWeight(DWRITE_FONT_WEIGHT_BOLD, range);
                        if (SUCCEEDED(dc->CreateSolidColorBrush(to_d2d_color(as_rgba(0x9C, 0xD4, 0xFF, 255)), &hl_br)) && hl_br) {
                            layout->SetDrawingEffect(hl_br, range);
                        }
                    }

                    ID2D1SolidColorBrush *fg_br = nullptr;
                    if (SUCCEEDED(dc->CreateSolidColorBrush(to_d2d_color(tstyle.color), &fg_br))) {
                        dc->DrawTextLayout(D2D1::Point2F(text_pad, text_top), layout, fg_br, D2D1_DRAW_TEXT_OPTIONS_CLIP);
                        fg_br->Release();
                    }
                    safe_release(hl_br);
                    layout->Release();
                }
                fmt->Release();
            }
        }
    }

    return end_surface_draw(visual, dc);
}

extern "C" BOOL as_visual_render_launchpad_add_tile(AsVisual *visual, int w, int h,
    int icon_px, const wchar_t *label, BOOL hovered, UINT dpi)
{
    if (w <= 0 || h <= 0) return FALSE;
    ID2D1DeviceContext *dc = begin_surface_draw(visual, w, h);
    if (!dc) return FALSE;

    float s = (dpi > 0) ? ((float)dpi / 96.0f) : 1.0f;

    if (hovered) {
        float rad = 14.0f * s;
        float pad = 2.0f * s;
        D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(
            D2D1::RectF(pad, pad, (float)w - pad, (float)h - pad), rad, rad);
        ID2D1SolidColorBrush *bg_br = nullptr;
        if (SUCCEEDED(dc->CreateSolidColorBrush(to_d2d_color(as_rgba(255, 255, 255, 26)), &bg_br))) {
            dc->FillRoundedRectangle(rr, bg_br);
            bg_br->Release();
        }
    }

    float ico = (icon_px > 0) ? (float)icon_px : (72.0f * s);
    float ix = ((float)w - ico) * 0.5f;
    float iy = 10.0f * s;
    float sq_r = ico * 0.24f;
    D2D1_ROUNDED_RECT sq = D2D1::RoundedRect(
        D2D1::RectF(ix + 2.0f * s, iy + 2.0f * s, ix + ico - 2.0f * s, iy + ico - 2.0f * s), sq_r, sq_r);

    ID2D1SolidColorBrush *fill_br = nullptr;
    if (SUCCEEDED(dc->CreateSolidColorBrush(
            to_d2d_color(hovered ? as_rgba(255, 255, 255, 42) : as_rgba(255, 255, 255, 22)), &fill_br))) {
        dc->FillRoundedRectangle(sq, fill_br);
        fill_br->Release();
    }

    ID2D1StrokeStyle *dash = nullptr;
    D2D1_STROKE_STYLE_PROPERTIES sp = D2D1::StrokeStyleProperties(
        D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
        D2D1_LINE_JOIN_ROUND, 10.0f, D2D1_DASH_STYLE_DASH, 0.0f);
    if (g_rc.d2d_factory) {
        g_rc.d2d_factory->CreateStrokeStyle(&sp, nullptr, 0, &dash);
    }
    ID2D1SolidColorBrush *bd_br = nullptr;
    if (SUCCEEDED(dc->CreateSolidColorBrush(
            to_d2d_color(hovered ? as_rgba(255, 255, 255, 195) : as_rgba(255, 255, 255, 105)), &bd_br))) {
        dc->DrawRoundedRectangle(sq, bd_br, 1.5f * s, dash);
        bd_br->Release();
    }
    safe_release(dash);

    /* Crisp centered "+" icon */
    float cx = ix + ico * 0.5f;
    float cy = iy + ico * 0.5f;
    float arm = ico * 0.18f;
    ID2D1SolidColorBrush *plus_br = nullptr;
    if (SUCCEEDED(dc->CreateSolidColorBrush(
            to_d2d_color(hovered ? as_rgba(255, 255, 255, 255) : as_rgba(255, 255, 255, 210)), &plus_br))) {
        dc->DrawLine(D2D1::Point2F(cx - arm, cy), D2D1::Point2F(cx + arm, cy), plus_br, 2.4f * s);
        dc->DrawLine(D2D1::Point2F(cx, cy - arm), D2D1::Point2F(cx, cy + arm), plus_br, 2.4f * s);
        plus_br->Release();
    }

    if (label && label[0] && g_rc.dwrite_factory) {
        float text_top = iy + ico + 8.0f * s;
        float text_pad = 6.0f * s;
        float text_w = (float)w - 2.0f * text_pad;
        float text_h = (float)h - text_top - 4.0f * s;
        if (text_w > 8.0f && text_h > 8.0f) {
            AsTextStyle tstyle = {};
            tstyle.font_family = L"Microsoft YaHei UI";
            tstyle.font_size_px = 12.0f * s;
            tstyle.font_weight = 500;
            tstyle.color = hovered ? as_rgba(255, 255, 255, 250) : as_rgba(255, 255, 255, 200);
            tstyle.align = AS_TEXT_ALIGN_CENTER;
            tstyle.ellipsis = TRUE;
            IDWriteTextFormat *fmt = create_text_format(tstyle);
            if (fmt) {
                fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
                ID2D1SolidColorBrush *fg_br = nullptr;
                if (SUCCEEDED(dc->CreateSolidColorBrush(to_d2d_color(tstyle.color), &fg_br))) {
                    D2D1_RECT_F tr = D2D1::RectF(text_pad, text_top, text_pad + text_w, text_top + text_h);
                    dc->DrawText(label, (UINT32)wcslen(label), fmt, tr, fg_br, D2D1_DRAW_TEXT_OPTIONS_CLIP);
                    fg_br->Release();
                }
                fmt->Release();
            }
        }
    }

    return end_surface_draw(visual, dc);
}

extern "C" BOOL as_visual_render_search_box(AsVisual *visual, int w, int h,
    const wchar_t *text, const wchar_t *ime_comp, int caret_pos,
    const wchar_t *placeholder, BOOL show_caret, BOOL clear_hovered,
    UINT dpi, int *out_caret_x)
{
    if (w <= 0 || h <= 0) return FALSE;
    ID2D1DeviceContext *dc = begin_surface_draw(visual, w, h);
    if (!dc) return FALSE;

    float s = (dpi > 0) ? ((float)dpi / 96.0f) : 1.0f;
    float rad = 8.0f * s;
    D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(
        D2D1::RectF(0.5f, 0.5f, (float)w - 0.5f, (float)h - 0.5f), rad, rad);

    ID2D1SolidColorBrush *br = nullptr;
    if (SUCCEEDED(dc->CreateSolidColorBrush(to_d2d_color(as_rgba(255, 255, 255, 50)), &br))) {
        dc->FillRoundedRectangle(rr, br);
        br->Release();
    }
    if (SUCCEEDED(dc->CreateSolidColorBrush(to_d2d_color(as_rgba(255, 255, 255, 64)), &br))) {
        dc->DrawRoundedRectangle(rr, br, 1.0f);
        br->Release();
    }

    float icon_w = 28.0f * s;
    float clear_w = 26.0f * s;

    /* Magnifying glass icon (Segoe Fluent Icons \uE721) */
    {
        wchar_t g[2] = { 0xE721, 0 };
        AsTextStyle gs = {};
        gs.font_family = L"Segoe Fluent Icons";
        gs.font_size_px = 12.0f * s;
        gs.font_weight = 400;
        gs.color = as_rgba(255, 255, 255, 190);
        gs.align = AS_TEXT_ALIGN_CENTER;
        IDWriteTextFormat *gfmt = create_text_format(gs);
        if (gfmt && SUCCEEDED(dc->CreateSolidColorBrush(to_d2d_color(gs.color), &br))) {
            dc->DrawText(g, 1, gfmt, D2D1::RectF(2.0f * s, 0.0f, icon_w, (float)h), br, D2D1_DRAW_TEXT_OPTIONS_NONE);
            br->Release();
        }
        safe_release(gfmt);
    }

    size_t tlen = text ? wcslen(text) : 0;
    size_t clen = ime_comp ? wcslen(ime_comp) : 0;
    if (caret_pos < 0) caret_pos = 0;
    if ((size_t)caret_pos > tlen) caret_pos = (int)tlen;

    float text_x0 = icon_w;
    float text_x1 = (float)w - (tlen > 0 ? clear_w : 10.0f * s);
    float field_w = text_x1 - text_x0;
    if (field_w < 12.0f) field_w = 12.0f;

    float caret_screen_x = text_x0 + 1.0f;

    if (tlen == 0 && clen == 0) {
        /* Centered placeholder */
        if (placeholder && placeholder[0]) {
            AsTextStyle ps = {};
            ps.font_family = L"Microsoft YaHei UI";
            ps.font_size_px = 13.5f * s;
            ps.font_weight = 400;
            ps.color = as_rgba(255, 255, 255, 145);
            ps.align = AS_TEXT_ALIGN_CENTER;
            IDWriteTextFormat *pfmt = create_text_format(ps);
            if (pfmt && SUCCEEDED(dc->CreateSolidColorBrush(to_d2d_color(ps.color), &br))) {
                dc->DrawText(placeholder, (UINT32)wcslen(placeholder), pfmt,
                    D2D1::RectF(0.0f, 0.0f, (float)w, (float)h), br, D2D1_DRAW_TEXT_OPTIONS_CLIP);
                br->Release();
            }
            safe_release(pfmt);
        }
        if (show_caret) {
            float cy0 = 6.0f * s;
            float cy1 = (float)h - 6.0f * s;
            if (SUCCEEDED(dc->CreateSolidColorBrush(to_d2d_color(as_rgba(255, 255, 255, 235)), &br))) {
                dc->FillRectangle(D2D1::RectF(caret_screen_x, cy0, caret_screen_x + 1.5f * s, cy1), br);
                br->Release();
            }
        }
    } else if (g_rc.dwrite_factory) {
        wchar_t combined[384] = {0};
        size_t pos = 0;
        for (size_t i = 0; i < (size_t)caret_pos && pos + 1 < ARRAYSIZE(combined); i++) combined[pos++] = text[i];
        size_t comp_start = pos;
        for (size_t i = 0; i < clen && pos + 1 < ARRAYSIZE(combined); i++) combined[pos++] = ime_comp[i];
        size_t comp_end = pos;
        for (size_t i = (size_t)caret_pos; i < tlen && pos + 1 < ARRAYSIZE(combined); i++) combined[pos++] = text[i];
        combined[pos] = 0;

        AsTextStyle ts = {};
        ts.font_family = L"Microsoft YaHei UI";
        ts.font_size_px = 13.5f * s;
        ts.font_weight = 400;
        ts.color = as_rgba(255, 255, 255, 250);
        ts.align = AS_TEXT_ALIGN_LEFT;
        IDWriteTextFormat *tfmt = create_text_format(ts);
        if (tfmt) {
            IDWriteTextLayout *layout = nullptr;
            if (SUCCEEDED(g_rc.dwrite_factory->CreateTextLayout(combined, (UINT32)pos, tfmt, 4096.0f, (float)h, &layout)) && layout) {
                if (comp_end > comp_start) {
                    DWRITE_TEXT_RANGE comp_range = { (UINT32)comp_start, (UINT32)(comp_end - comp_start) };
                    layout->SetUnderline(TRUE, comp_range);
                }

                FLOAT hit_x = 0.0f, hit_y = 0.0f;
                DWRITE_HIT_TEST_METRICS htm = {};
                layout->HitTestTextPosition((UINT32)comp_end, FALSE, &hit_x, &hit_y, &htm);

                float scroll_x = 0.0f;
                if (hit_x > field_w - 4.0f * s) {
                    scroll_x = hit_x - (field_w - 4.0f * s);
                }
                caret_screen_x = text_x0 + hit_x - scroll_x;

                dc->PushAxisAlignedClip(D2D1::RectF(text_x0, 0.0f, text_x1, (float)h), D2D1_ANTIALIAS_MODE_ALIASED);
                if (SUCCEEDED(dc->CreateSolidColorBrush(to_d2d_color(ts.color), &br))) {
                    dc->DrawTextLayout(D2D1::Point2F(text_x0 - scroll_x, 0.0f), layout, br, D2D1_DRAW_TEXT_OPTIONS_NONE);
                    br->Release();
                }
                if (show_caret) {
                    float cy0 = 6.0f * s;
                    float cy1 = (float)h - 6.0f * s;
                    if (SUCCEEDED(dc->CreateSolidColorBrush(to_d2d_color(as_rgba(255, 255, 255, 240)), &br))) {
                        dc->FillRectangle(D2D1::RectF(caret_screen_x, cy0, caret_screen_x + 1.5f * s, cy1), br);
                        br->Release();
                    }
                }
                dc->PopAxisAlignedClip();
                layout->Release();
            }
            tfmt->Release();
        }
    }

    /* Clear (x) button when text is present */
    if (tlen > 0) {
        float cx = (float)w - clear_w * 0.5f;
        float cy = (float)h * 0.5f;
        float cr = 7.5f * s;
        AsColor cbg = clear_hovered ? as_rgba(255, 255, 255, 110) : as_rgba(255, 255, 255, 58);
        if (SUCCEEDED(dc->CreateSolidColorBrush(to_d2d_color(cbg), &br))) {
            dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), cr, cr), br);
            br->Release();
        }
        wchar_t xg[2] = { 0xE711, 0 };
        AsTextStyle xs = {};
        xs.font_family = L"Segoe Fluent Icons";
        xs.font_size_px = 7.5f * s;
        xs.font_weight = 700;
        xs.color = as_rgba(255, 255, 255, 240);
        xs.align = AS_TEXT_ALIGN_CENTER;
        IDWriteTextFormat *xfmt = create_text_format(xs);
        if (xfmt && SUCCEEDED(dc->CreateSolidColorBrush(to_d2d_color(xs.color), &br))) {
            dc->DrawText(xg, 1, xfmt, D2D1::RectF(cx - cr, cy - cr, cx + cr, cy + cr), br, D2D1_DRAW_TEXT_OPTIONS_NONE);
            br->Release();
        }
        safe_release(xfmt);
    }

    if (out_caret_x) *out_caret_x = (int)caret_screen_x;
    return end_surface_draw(visual, dc);
}

extern "C" BOOL as_visual_render_spotlight_search(AsVisual *visual, int w, int h,
    const wchar_t *text, const wchar_t *ime_comp, int sel_start, int sel_end,
    int comp_start, int comp_end, const wchar_t *placeholder,
    BOOL show_caret, BOOL clear_hovered, BOOL dark, UINT dpi, int *out_caret_x)
{
    if (w <= 0 || h <= 0) return FALSE;
    ID2D1DeviceContext *dc = begin_surface_draw(visual, w, h);
    if (!dc) return FALSE;

    float s = (dpi > 0) ? ((float)dpi / 96.0f) : 1.0f;
    float icon_x0 = 14.0f * s;
    float icon_w = 34.0f * s;
    float clear_w = 34.0f * s;

    AsColor fg_primary = dark ? as_rgba(246, 246, 248, 255) : as_rgba(18, 18, 20, 255);
    AsColor fg_muted = dark ? as_rgba(235, 235, 242, 118) : as_rgba(40, 40, 48, 120);
    AsColor fg_glyph = dark ? as_rgba(238, 238, 244, 188) : as_rgba(36, 36, 44, 185);
    AsColor sel_bg = dark ? as_rgba(10, 132, 255, 115) : as_rgba(10, 132, 255, 76);

    ID2D1SolidColorBrush *br = nullptr;

    /* Search icon (\uE721) */
    {
        wchar_t g[2] = { 0xE721, 0 };
        AsTextStyle gs = {};
        gs.font_family = L"Segoe Fluent Icons";
        gs.font_size_px = 20.0f * s;
        gs.font_weight = 400;
        gs.color = fg_glyph;
        gs.align = AS_TEXT_ALIGN_CENTER;
        IDWriteTextFormat *gfmt = create_text_format(gs);
        if (gfmt && SUCCEEDED(dc->CreateSolidColorBrush(to_d2d_color(fg_glyph), &br))) {
            dc->DrawText(g, 1, gfmt, D2D1::RectF(icon_x0, 0.0f, icon_x0 + icon_w, (float)h), br, D2D1_DRAW_TEXT_OPTIONS_NONE);
            br->Release();
        }
        safe_release(gfmt);
    }

    size_t tlen = text ? wcslen(text) : 0;
    size_t clen = ime_comp ? wcslen(ime_comp) : 0;
    if (sel_start < 0) sel_start = 0;
    if (sel_end < 0) sel_end = 0;
    if ((size_t)sel_start > tlen) sel_start = (int)tlen;
    if ((size_t)sel_end > tlen) sel_end = (int)tlen;
    if (sel_start > sel_end) { int tmp = sel_start; sel_start = sel_end; sel_end = tmp; }

    float text_x0 = icon_x0 + icon_w + 6.0f * s;
    float text_x1 = (float)w - ((tlen > 0 || clen > 0) ? (clear_w + 10.0f * s) : 16.0f * s);
    float field_w = text_x1 - text_x0;
    if (field_w < 20.0f) field_w = 20.0f;

    float caret_screen_x = text_x0 + 1.0f;

    if (tlen == 0 && clen == 0) {
        if (placeholder && placeholder[0]) {
            AsTextStyle ps = {};
            ps.font_family = L"Microsoft YaHei UI";
            ps.font_size_px = 20.0f * s;
            ps.font_weight = 400;
            ps.color = fg_muted;
            ps.align = AS_TEXT_ALIGN_LEFT;
            IDWriteTextFormat *pfmt = create_text_format(ps);
            if (pfmt && SUCCEEDED(dc->CreateSolidColorBrush(to_d2d_color(fg_muted), &br))) {
                dc->DrawText(placeholder, (UINT32)wcslen(placeholder), pfmt,
                    D2D1::RectF(text_x0, 0.0f, text_x1, (float)h), br, D2D1_DRAW_TEXT_OPTIONS_CLIP);
                br->Release();
            }
            safe_release(pfmt);
        }
        if (show_caret) {
            float cy0 = 13.0f * s;
            float cy1 = (float)h - 13.0f * s;
            if (SUCCEEDED(dc->CreateSolidColorBrush(to_d2d_color(as_rgba(10, 132, 255, 255)), &br))) {
                dc->FillRectangle(D2D1::RectF(caret_screen_x, cy0, caret_screen_x + 2.0f * s, cy1), br);
                br->Release();
            }
        }
    } else if (g_rc.dwrite_factory) {
        /* Build display buffer: if IMM ime_comp is active, splice it at sel_end; otherwise TSF already put it in text */
        wchar_t combined[512] = {0};
        size_t pos = 0;
        size_t ul_start = 0, ul_end = 0;
        size_t caret_pos_comb = (size_t)sel_end;

        if (clen > 0) {
            for (size_t i = 0; i < (size_t)sel_end && pos + 1 < ARRAYSIZE(combined); i++) combined[pos++] = text[i];
            ul_start = pos;
            for (size_t i = 0; i < clen && pos + 1 < ARRAYSIZE(combined); i++) combined[pos++] = ime_comp[i];
            ul_end = pos;
            caret_pos_comb = pos;
            for (size_t i = (size_t)sel_end; i < tlen && pos + 1 < ARRAYSIZE(combined); i++) combined[pos++] = text[i];
            combined[pos] = 0;
        } else {
            pos = (tlen < ARRAYSIZE(combined) - 1) ? tlen : (ARRAYSIZE(combined) - 1);
            memcpy(combined, text, pos * sizeof(wchar_t));
            combined[pos] = 0;
            if (comp_end > comp_start && comp_start >= 0 && (size_t)comp_end <= pos) {
                ul_start = (size_t)comp_start;
                ul_end = (size_t)comp_end;
            }
            caret_pos_comb = (size_t)sel_end;
            if (caret_pos_comb > pos) caret_pos_comb = pos;
        }

        AsTextStyle ts = {};
        ts.font_family = L"Microsoft YaHei UI";
        ts.font_size_px = 20.0f * s;
        ts.font_weight = 400;
        ts.color = fg_primary;
        ts.align = AS_TEXT_ALIGN_LEFT;
        IDWriteTextFormat *tfmt = create_text_format(ts);
        if (tfmt) {
            IDWriteTextLayout *layout = nullptr;
            if (SUCCEEDED(g_rc.dwrite_factory->CreateTextLayout(combined, (UINT32)pos, tfmt, 8192.0f, (float)h, &layout)) && layout) {
                if (ul_end > ul_start) {
                    DWRITE_TEXT_RANGE ur = { (UINT32)ul_start, (UINT32)(ul_end - ul_start) };
                    layout->SetUnderline(TRUE, ur);
                }

                FLOAT hit_x = 0.0f, hit_y = 0.0f;
                DWRITE_HIT_TEST_METRICS htm = {};
                layout->HitTestTextPosition((UINT32)caret_pos_comb, FALSE, &hit_x, &hit_y, &htm);

                float scroll_x = 0.0f;
                if (hit_x > field_w - 6.0f * s) {
                    scroll_x = hit_x - (field_w - 6.0f * s);
                }
                caret_screen_x = text_x0 + hit_x - scroll_x;

                dc->PushAxisAlignedClip(D2D1::RectF(text_x0, 0.0f, text_x1, (float)h), D2D1_ANTIALIAS_MODE_ALIASED);

                /* Selection highlight when non-empty range is selected */
                if (clen == 0 && sel_end > sel_start) {
                    FLOAT sx0 = 0.0f, sy0 = 0.0f, sx1 = 0.0f, sy1 = 0.0f;
                    DWRITE_HIT_TEST_METRICS m0 = {}, m1 = {};
                    layout->HitTestTextPosition((UINT32)sel_start, FALSE, &sx0, &sy0, &m0);
                    layout->HitTestTextPosition((UINT32)sel_end, FALSE, &sx1, &sy1, &m1);
                    if (sx1 > sx0 && SUCCEEDED(dc->CreateSolidColorBrush(to_d2d_color(sel_bg), &br))) {
                        D2D1_ROUNDED_RECT srr = D2D1::RoundedRect(
                            D2D1::RectF(text_x0 + sx0 - scroll_x, 10.0f * s, text_x0 + sx1 - scroll_x, (float)h - 10.0f * s),
                            4.0f * s, 4.0f * s);
                        dc->FillRoundedRectangle(srr, br);
                        br->Release();
                    }
                }

                if (SUCCEEDED(dc->CreateSolidColorBrush(to_d2d_color(fg_primary), &br))) {
                    dc->DrawTextLayout(D2D1::Point2F(text_x0 - scroll_x, 0.0f), layout, br, D2D1_DRAW_TEXT_OPTIONS_NONE);
                    br->Release();
                }

                if (show_caret) {
                    float cy0 = 13.0f * s;
                    float cy1 = (float)h - 13.0f * s;
                    if (SUCCEEDED(dc->CreateSolidColorBrush(to_d2d_color(as_rgba(10, 132, 255, 255)), &br))) {
                        dc->FillRectangle(D2D1::RectF(caret_screen_x, cy0, caret_screen_x + 2.0f * s, cy1), br);
                        br->Release();
                    }
                }

                dc->PopAxisAlignedClip();
                layout->Release();
            }
            tfmt->Release();
        }
    }

    /* Clear (x) button when query is non-empty */
    if (tlen > 0 || clen > 0) {
        float cx = (float)w - clear_w * 0.5f - 10.0f * s;
        float cy = (float)h * 0.5f;
        float cr = 9.0f * s;
        AsColor cbg = dark
            ? (clear_hovered ? as_rgba(255, 255, 255, 92) : as_rgba(255, 255, 255, 42))
            : (clear_hovered ? as_rgba(0, 0, 0, 56) : as_rgba(0, 0, 0, 26));
        if (SUCCEEDED(dc->CreateSolidColorBrush(to_d2d_color(cbg), &br))) {
            dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), cr, cr), br);
            br->Release();
        }
        wchar_t xg[2] = { 0xE711, 0 };
        AsTextStyle xs = {};
        xs.font_family = L"Segoe Fluent Icons";
        xs.font_size_px = 8.5f * s;
        xs.font_weight = 700;
        xs.color = dark ? as_rgba(246, 246, 248, 245) : as_rgba(28, 28, 32, 235);
        xs.align = AS_TEXT_ALIGN_CENTER;
        IDWriteTextFormat *xfmt = create_text_format(xs);
        if (xfmt && SUCCEEDED(dc->CreateSolidColorBrush(to_d2d_color(xs.color), &br))) {
            dc->DrawText(xg, 1, xfmt, D2D1::RectF(cx - cr, cy - cr, cx + cr, cy + cr), br, D2D1_DRAW_TEXT_OPTIONS_NONE);
            br->Release();
        }
        safe_release(xfmt);
    }

    if (out_caret_x) *out_caret_x = (int)caret_screen_x;
    return end_surface_draw(visual, dc);
}

extern "C" BOOL as_visual_render_spotlight_row(AsVisual *visual, int w, int h,
    const AsBitmap *icon, wchar_t fallback_glyph,
    const wchar_t *title, const wchar_t *subtitle,
    int hl_start, int hl_len, BOOL is_calculator, BOOL selected, BOOL dark, UINT dpi)
{
    if (w <= 0 || h <= 0) return FALSE;
    ID2D1DeviceContext *dc = begin_surface_draw(visual, w, h);
    if (!dc) return FALSE;

    float s = (dpi > 0) ? ((float)dpi / 96.0f) : 1.0f;
    ID2D1SolidColorBrush *br = nullptr;

    if (selected) {
        D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(
            D2D1::RectF(0.0f, 0.0f, (float)w, (float)h), 8.0f * s, 8.0f * s);
        if (SUCCEEDED(dc->CreateSolidColorBrush(to_d2d_color(as_rgba(10, 132, 255, 245)), &br))) {
            dc->FillRoundedRectangle(rr, br);
            br->Release();
        }
    }

    /* Icon slot (left 44 CSS px) */
    float icon_col_w = 44.0f * s;
    float icon_sz = 28.0f * s;
    if (icon && icon->pixels && icon->width > 0 && icon->height > 0) {
        D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(
            D2D1_BITMAP_OPTIONS_NONE,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            96.0f, 96.0f);
        ID2D1Bitmap1 *d2d_bmp = nullptr;
        D2D1_SIZE_U src_sz = D2D1::SizeU((UINT32)icon->width, (UINT32)icon->height);
        if (SUCCEEDED(dc->CreateBitmap(src_sz, icon->pixels, (UINT32)icon->stride, &props, &d2d_bmp)) && d2d_bmp) {
            float ix = (icon_col_w - icon_sz) * 0.5f + 4.0f * s;
            float iy = ((float)h - icon_sz) * 0.5f;
            D2D1_RECT_F dst = D2D1::RectF(ix, iy, ix + icon_sz, iy + icon_sz);
            dc->DrawBitmap(d2d_bmp, &dst, 1.0f, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC, nullptr, nullptr);
            d2d_bmp->Release();
        }
    } else if (fallback_glyph) {
        wchar_t gs[2] = { fallback_glyph, 0 };
        AsColor gcol = selected
            ? as_rgba(255, 255, 255, 255)
            : (is_calculator ? as_rgba(10, 132, 255, 255)
                             : (dark ? as_rgba(232, 232, 240, 225) : as_rgba(44, 44, 52, 220)));
        AsTextStyle gstyle = {};
        gstyle.font_family = L"Segoe Fluent Icons";
        gstyle.font_size_px = 19.0f * s;
        gstyle.font_weight = 400;
        gstyle.color = gcol;
        gstyle.align = AS_TEXT_ALIGN_CENTER;
        IDWriteTextFormat *gfmt = create_text_format(gstyle);
        if (gfmt && SUCCEEDED(dc->CreateSolidColorBrush(to_d2d_color(gcol), &br))) {
            dc->DrawText(gs, 1, gfmt, D2D1::RectF(4.0f * s, 0.0f, icon_col_w + 4.0f * s, (float)h), br, D2D1_DRAW_TEXT_OPTIONS_NONE);
            br->Release();
        }
        safe_release(gfmt);
    }

    AsColor title_col = selected
        ? as_rgba(255, 255, 255, 255)
        : (dark ? as_rgba(244, 244, 248, 255) : as_rgba(18, 18, 22, 255));
    AsColor hl_col = selected
        ? as_rgba(255, 255, 255, 255)
        : (dark ? as_rgba(100, 192, 255, 255) : as_rgba(0, 102, 214, 255));
    AsColor sub_col = selected
        ? as_rgba(255, 255, 255, 215)
        : (dark ? as_rgba(204, 204, 214, 155) : as_rgba(72, 72, 82, 165));

    float right_pad = 12.0f * s;
    float sub_w = 0.0f;
    float max_sub_w = 290.0f * s;
    if (subtitle && subtitle[0]) {
        AsTextStyle sstyle = {};
        sstyle.font_family = L"Microsoft YaHei UI";
        sstyle.font_size_px = 12.0f * s;
        sstyle.font_weight = 400;
        sstyle.color = sub_col;
        sstyle.align = AS_TEXT_ALIGN_RIGHT;
        sstyle.ellipsis = TRUE;
        SIZE ssz = {0, 0};
        if (as_visual_measure_text(subtitle, sstyle, max_sub_w, (float)h, &ssz)) {
            sub_w = (float)ssz.cx + 12.0f * s;
            if (sub_w > max_sub_w) sub_w = max_sub_w;
        }
        IDWriteTextFormat *sfmt = create_text_format(sstyle);
        if (sfmt && SUCCEEDED(dc->CreateSolidColorBrush(to_d2d_color(sub_col), &br))) {
            D2D1_RECT_F sr = D2D1::RectF((float)w - right_pad - sub_w, 0.0f, (float)w - right_pad, (float)h);
            dc->DrawText(subtitle, (UINT32)wcslen(subtitle), sfmt, sr, br, D2D1_DRAW_TEXT_OPTIONS_CLIP);
            br->Release();
        }
        safe_release(sfmt);
    }

    /* Title with optional bold/accent match highlight */
    float tx0 = icon_col_w + 8.0f * s;
    float tx1 = (float)w - right_pad - (sub_w > 0.0f ? sub_w + 8.0f * s : 0.0f);
    if (title && title[0] && tx1 > tx0 + 16.0f && g_rc.dwrite_factory) {
        AsTextStyle tstyle = {};
        tstyle.font_family = L"Microsoft YaHei UI";
        tstyle.font_size_px = is_calculator ? (18.0f * s) : (14.0f * s);
        tstyle.font_weight = is_calculator ? 600 : 400;
        tstyle.color = title_col;
        tstyle.align = AS_TEXT_ALIGN_LEFT;
        tstyle.ellipsis = TRUE;

        IDWriteTextFormat *tfmt = create_text_format(tstyle);
        if (tfmt) {
            size_t tlen = wcslen(title);
            IDWriteTextLayout *layout = nullptr;
            if (SUCCEEDED(g_rc.dwrite_factory->CreateTextLayout(
                    title, (UINT32)tlen, tfmt, tx1 - tx0, (float)h, &layout)) && layout) {
                ID2D1SolidColorBrush *hl_br = nullptr;
                if (!is_calculator && hl_start >= 0 && hl_len > 0 && (size_t)(hl_start + hl_len) <= tlen) {
                    DWRITE_TEXT_RANGE hr = { (UINT32)hl_start, (UINT32)hl_len };
                    layout->SetFontWeight(DWRITE_FONT_WEIGHT_BOLD, hr);
                    if (SUCCEEDED(dc->CreateSolidColorBrush(to_d2d_color(hl_col), &hl_br)) && hl_br) {
                        layout->SetDrawingEffect(hl_br, hr);
                    }
                }
                if (SUCCEEDED(dc->CreateSolidColorBrush(to_d2d_color(title_col), &br))) {
                    dc->DrawTextLayout(D2D1::Point2F(tx0, 0.0f), layout, br, D2D1_DRAW_TEXT_OPTIONS_CLIP);
                    br->Release();
                }
                safe_release(hl_br);
                layout->Release();
            }
            tfmt->Release();
        }
    }

    return end_surface_draw(visual, dc);
}

/* --- Direct2D HWND Canvas (normal resizable windows using the shared D2D/DWrite/WIC engine) --- */

struct AsCanvas {
    HWND hwnd;
    ID2D1RenderTarget *rt;
    IWICBitmap *offscreen;
    ID2D1SolidColorBrush *brush;
    int width;
    int height;
    BOOL transparent;
    int layer_depth;
    ID2D1Bitmap *plate_noise;
};

static BOOL canvas_ensure_target(AsCanvas *c)
{
    if (!c || !g_rc.d2d_factory) return FALSE;
    if (c->rt && c->brush) return TRUE;
    if (!c->hwnd || !IsWindow(c->hwnd)) return FALSE;

    RECT rc = {0, 0, 0, 0};
    GetClientRect(c->hwnd, &rc);
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;
    if (w < 1) w = 1;
    if (h < 1) h = 1;

    D2D1_RENDER_TARGET_PROPERTIES rt_props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, c->transparent ? D2D1_ALPHA_MODE_PREMULTIPLIED : D2D1_ALPHA_MODE_IGNORE),
        96.0f, 96.0f);
    D2D1_HWND_RENDER_TARGET_PROPERTIES hwnd_props = D2D1::HwndRenderTargetProperties(
        c->hwnd, D2D1::SizeU((UINT32)w, (UINT32)h), D2D1_PRESENT_OPTIONS_NONE);

    ID2D1HwndRenderTarget *hwnd_target = nullptr;
    if (FAILED(g_rc.d2d_factory->CreateHwndRenderTarget(&rt_props, &hwnd_props, &hwnd_target))) return FALSE;
    c->rt = hwnd_target;
    /* ClearType needs an opaque destination; over the DWM backdrop it fringes */
    c->rt->SetTextAntialiasMode(c->transparent ? D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE : D2D1_TEXT_ANTIALIAS_MODE_CLEARTYPE);
    c->rt->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    if (FAILED(c->rt->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f), &c->brush)) || !c->brush) {
        safe_release(c->rt);
        return FALSE;
    }
    c->width = w;
    c->height = h;
    return TRUE;
}

extern "C" AsCanvas *as_canvas_create(HWND hwnd)
{
    return as_canvas_create_ex(hwnd, FALSE);
}

extern "C" AsCanvas *as_canvas_create_ex(HWND hwnd, BOOL transparent)
{
    if (!hwnd || !IsWindow(hwnd) || !g_rc.d2d_factory) return nullptr;
    AsCanvas *c = (AsCanvas *)calloc(1, sizeof(AsCanvas));
    if (!c) return nullptr;
    c->hwnd = hwnd;
    c->transparent = transparent;
    if (!canvas_ensure_target(c)) {
        free(c);
        return nullptr;
    }
    g_rc.live_windows++;
    return c;
}

extern "C" AsCanvas *as_canvas_create_offscreen(int w, int h)
{
    if (w < 1 || h < 1 || !g_rc.wic_factory || !g_rc.d2d_factory) return nullptr;
    AsCanvas *canvas = (AsCanvas *)calloc(1, sizeof(AsCanvas));
    if (!canvas) return nullptr;
    D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96);
    if (FAILED(g_rc.wic_factory->CreateBitmap((UINT)w, (UINT)h, GUID_WICPixelFormat32bppPBGRA,
            WICBitmapCacheOnLoad, &canvas->offscreen)) ||
        FAILED(g_rc.d2d_factory->CreateWicBitmapRenderTarget(canvas->offscreen, &props, &canvas->rt)) ||
        FAILED(canvas->rt->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0), &canvas->brush))) {
        safe_release(canvas->rt);
        safe_release(canvas->offscreen);
        free(canvas);
        return nullptr;
    }
    canvas->rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    canvas->width = w;
    canvas->height = h;
    g_rc.live_windows++;
    return canvas;
}

extern "C" BOOL as_canvas_save_png(AsCanvas *canvas, const wchar_t *path)
{
    if (!canvas || !canvas->offscreen || !path) return FALSE;
    AsBitmap *image = bitmap_from_wic_source_ex(g_rc.wic_factory, canvas->offscreen, 0);
    BOOL ok = image && as_bitmap_save_png_file(image, path);
    as_bitmap_destroy(image);
    return ok;
}

extern "C" BOOL as_canvas_blit(AsCanvas *canvas, HDC destination)
{
    if (!canvas || !canvas->offscreen || !destination) return FALSE;
    UINT width = 0, height = 0;
    if (FAILED(canvas->offscreen->GetSize(&width, &height)) || !width || !height ||
        width > UINT_MAX / 4 || height > UINT_MAX / (width * 4)) return FALSE;

    BITMAPINFO info = {};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = (LONG)width;
    info.bmiHeader.biHeight = -(LONG)height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    HDC memory = CreateCompatibleDC(destination);
    if (!memory) return FALSE;
    void *pixels = nullptr;
    HBITMAP bitmap = CreateDIBSection(destination, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
    BOOL ok = FALSE;
    if (bitmap && pixels && SUCCEEDED(canvas->offscreen->CopyPixels(nullptr, width * 4,
            width * 4 * height, static_cast<BYTE *>(pixels)))) {
        HGDIOBJ previous = SelectObject(memory, bitmap);
        if (previous && previous != HGDI_ERROR) {
            ok = BitBlt(destination, 0, 0, (int)width, (int)height, memory, 0, 0, SRCCOPY);
            SelectObject(memory, previous);
        }
    }
    if (bitmap) DeleteObject(bitmap);
    DeleteDC(memory);
    return ok;
}

extern "C" BOOL as_canvas_present_layered(AsCanvas *canvas, HWND hwnd)
{
    if (!canvas || !canvas->offscreen || !hwnd || !IsWindow(hwnd)) return FALSE;
    UINT w = 0, h = 0;
    if (FAILED(canvas->offscreen->GetSize(&w, &h)) || !w || !h) return FALSE;
    BITMAPINFO info = {};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = (LONG)w;
    info.bmiHeader.biHeight = -(LONG)h;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    HDC screen = GetDC(nullptr);
    HDC memory = screen ? CreateCompatibleDC(screen) : nullptr;
    void *bits = nullptr;
    HBITMAP dib = memory ? CreateDIBSection(screen, &info, DIB_RGB_COLORS, &bits, nullptr, 0) : nullptr;
    BOOL ok = FALSE;
    /* WIC 32bppPBGRA is already the premultiplied BGRA layout UpdateLayeredWindow expects */
    if (dib && bits && SUCCEEDED(canvas->offscreen->CopyPixels(nullptr, w * 4, w * 4 * h, (BYTE *)bits))) {
        HGDIOBJ previous = SelectObject(memory, dib);
        SIZE size = { (LONG)w, (LONG)h };
        POINT origin = { 0, 0 };
        BLENDFUNCTION blend = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
        ok = UpdateLayeredWindow(hwnd, screen, nullptr, &size, memory, &origin, 0, &blend, ULW_ALPHA);
        SelectObject(memory, previous);
    }
    if (dib) DeleteObject(dib);
    if (memory) DeleteDC(memory);
    if (screen) ReleaseDC(nullptr, screen);
    return ok;
}

extern "C" void as_canvas_destroy(AsCanvas *canvas)
{
    if (!canvas) return;
    safe_release(canvas->brush);
    safe_release(canvas->plate_noise);
    safe_release(canvas->rt);
    safe_release(canvas->offscreen);
    free(canvas);
    g_rc.live_windows--;
}

extern "C" void as_canvas_set_dark_frame(HWND hwnd, BOOL dark_frame)
{
    if (!hwnd || !IsWindow(hwnd)) return;
    int dark_val = dark_frame ? 1 : 0;
    DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark_val, sizeof(dark_val));
    int corner = (int)AS_CORNER_ROUND;
    DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof(corner));
}

extern "C" BOOL as_canvas_set_mica(HWND hwnd, BOOL enable)
{
    if (!hwnd || !IsWindow(hwnd)) return FALSE;
    const DWORD k_systembackdrop_type = 38; /* DWMWA_SYSTEMBACKDROP_TYPE, Windows 11 22H2+ */
    const DWORD k_mica_effect = 1029;       /* DWMWA_MICA_EFFECT, Windows 11 21H2 */
    int type = enable ? 2 : 1;              /* DWMSBT_MAINWINDOW : DWMSBT_NONE */
    BOOL ok = SUCCEEDED(DwmSetWindowAttribute(hwnd, k_systembackdrop_type, &type, sizeof(type)));
    if (!ok) {
        int on = enable ? 1 : 0;
        ok = SUCCEEDED(DwmSetWindowAttribute(hwnd, k_mica_effect, &on, sizeof(on)));
    }
    MARGINS margins = { 0, 0, 0, 0 };
    if (ok && enable) margins = { -1, -1, -1, -1 };
    DwmExtendFrameIntoClientArea(hwnd, &margins);
    return ok && enable;
}
extern "C" BOOL as_canvas_resize(AsCanvas *canvas, int width_px, int height_px)
{
    if (!canvas || canvas->offscreen) return FALSE;
    if (width_px < 1) width_px = 1;
    if (height_px < 1) height_px = 1;
    canvas->width = width_px;
    canvas->height = height_px;
    if (!canvas->rt) return canvas_ensure_target(canvas);
    HRESULT hr = static_cast<ID2D1HwndRenderTarget *>(canvas->rt)->Resize(D2D1::SizeU((UINT32)width_px, (UINT32)height_px));
    if (hr == D2DERR_RECREATE_TARGET) {
        safe_release(canvas->brush);
        safe_release(canvas->plate_noise);
        safe_release(canvas->rt);
        return canvas_ensure_target(canvas);
    }
    return SUCCEEDED(hr);
}

extern "C" BOOL as_canvas_begin(AsCanvas *canvas, AsColor clear_color)
{
    if (!canvas || !canvas_ensure_target(canvas)) return FALSE;
    canvas->rt->BeginDraw();
    canvas->rt->SetTransform(D2D1::Matrix3x2F::Identity());
    canvas->rt->Clear(to_d2d_color(clear_color));
    return TRUE;
}

extern "C" void as_canvas_set_translation(AsCanvas *canvas, float dx, float dy)
{
    if (!canvas || !canvas->rt) return;
    canvas->rt->SetTransform(D2D1::Matrix3x2F::Translation(dx, dy));
}

extern "C" BOOL as_canvas_end(AsCanvas *canvas)
{
    if (!canvas || !canvas->rt) return FALSE;
    while (canvas->layer_depth > 0) as_canvas_pop_opacity(canvas);
    HRESULT hr = canvas->rt->EndDraw();
    if (FAILED(hr)) as_log_warn("Settings canvas EndDraw failed (0x%08lx)", (unsigned long)hr);
    if (hr == D2DERR_RECREATE_TARGET) {
        safe_release(canvas->brush);
        safe_release(canvas->plate_noise);
        safe_release(canvas->rt);
        return FALSE;
    }
    return SUCCEEDED(hr);
}

extern "C" void as_canvas_push_clip(AsCanvas *canvas, float x, float y, float w, float h)
{
    if (!canvas || !canvas->rt) return;
    canvas->rt->PushAxisAlignedClip(
        D2D1::RectF(x, y, x + w, y + h), D2D1_ANTIALIAS_MODE_ALIASED);
}

extern "C" void as_canvas_pop_clip(AsCanvas *canvas)
{
    if (!canvas || !canvas->rt) return;
    canvas->rt->PopAxisAlignedClip();
}

extern "C" void as_canvas_push_opacity(AsCanvas *canvas, float opacity)
{
    if (!canvas || !canvas->rt) return;
    ID2D1Layer *layer = nullptr;
    if (FAILED(canvas->rt->CreateLayer(nullptr, &layer)) || !layer) return;
    if (opacity < 0.0f) opacity = 0.0f;
    if (opacity > 1.0f) opacity = 1.0f;
    canvas->rt->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
        D2D1::IdentityMatrix(), opacity), layer);
    layer->Release();
    canvas->layer_depth++;
}

extern "C" void as_canvas_pop_opacity(AsCanvas *canvas)
{
    if (!canvas || !canvas->rt || canvas->layer_depth <= 0) return;
    canvas->rt->PopLayer();
    canvas->layer_depth--;
}

extern "C" void as_canvas_gradient_round_rect(AsCanvas *canvas, float x, float y, float w, float h, float radius,
    const AsColor *colors, const float *stops, int count, float x0, float y0, float x1, float y1)
{
    if (!canvas || !canvas->rt || !colors || count < 2) return;
    D2D1_GRADIENT_STOP gs[16];
    if (count > 16) count = 16;
    for (int i = 0; i < count; i++) {
        gs[i].position = stops ? stops[i] : (float)i / (float)(count - 1);
        gs[i].color = to_d2d_color(colors[i]);
    }
    ID2D1GradientStopCollection *coll = nullptr;
    if (FAILED(canvas->rt->CreateGradientStopCollection(gs, (UINT32)count, &coll)) || !coll) return;
    ID2D1LinearGradientBrush *lb = nullptr;
    if (SUCCEEDED(canvas->rt->CreateLinearGradientBrush(
            D2D1::LinearGradientBrushProperties(D2D1::Point2F(x0, y0), D2D1::Point2F(x1, y1)), coll, &lb)) && lb) {
        if (radius > 0.0f) {
            canvas->rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x, y, x + w, y + h), radius, radius), lb);
        } else {
            canvas->rt->FillRectangle(D2D1::RectF(x, y, x + w, y + h), lb);
        }
        lb->Release();
    }
    coll->Release();
}

extern "C" void as_canvas_fill_rect(AsCanvas *canvas, float x, float y, float w, float h, AsColor fill)
{
    if (!canvas || !canvas->rt || !canvas->brush || fill.a == 0) return;
    canvas->brush->SetColor(to_d2d_color(fill));
    canvas->rt->FillRectangle(D2D1::RectF(x, y, x + w, y + h), canvas->brush);
}

extern "C" void as_canvas_round_rect(AsCanvas *canvas, float x, float y, float w, float h, float radius,
    AsColor fill, AsColor border, float border_px)
{
    if (!canvas || !canvas->rt || !canvas->brush) return;
    float inset = border.a > 0 && border_px > 0.0f ? border_px * 0.5f : 0.0f;
    D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(
        D2D1::RectF(x + inset, y + inset, x + w - inset, y + h - inset), radius, radius);
    if (fill.a > 0) {
        canvas->brush->SetColor(to_d2d_color(fill));
        canvas->rt->FillRoundedRectangle(&rr, canvas->brush);
    }
    if (border.a > 0 && border_px > 0.0f) {
        canvas->brush->SetColor(to_d2d_color(border));
        canvas->rt->DrawRoundedRectangle(&rr, canvas->brush, border_px);
    }
}

extern "C" void as_canvas_fill_ellipse(AsCanvas *canvas, float cx, float cy, float rx, float ry, AsColor fill)
{
    if (!canvas || !canvas->rt || !canvas->brush || fill.a == 0) return;
    canvas->brush->SetColor(to_d2d_color(fill));
    canvas->rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), rx, ry), canvas->brush);
}

extern "C" void as_canvas_line(AsCanvas *canvas, float x1, float y1, float x2, float y2, AsColor color, float stroke_px)
{
    if (!canvas || !canvas->rt || !canvas->brush || color.a == 0) return;
    canvas->brush->SetColor(to_d2d_color(color));
    canvas->rt->DrawLine(D2D1::Point2F(x1, y1), D2D1::Point2F(x2, y2), canvas->brush, stroke_px);
}

extern "C" void as_canvas_draw_text(AsCanvas *canvas, float x, float y, float w, float h,
    const wchar_t *text, AsTextStyle style, BOOL wrap)
{
    if (!canvas || !canvas->rt || !canvas->brush || !text || !text[0]) return;
    IDWriteTextFormat *fmt = create_text_format(style);
    if (!fmt) return;
    if (wrap) {
        fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
        fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
    }
    canvas->brush->SetColor(to_d2d_color(style.color));
    canvas->rt->DrawText(
        text, (UINT32)wcslen(text), fmt,
        D2D1::RectF(x, y, x + w, y + h),
        canvas->brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
    fmt->Release();
}

extern "C" void as_canvas_draw_bitmap(AsCanvas *canvas, const AsBitmap *bmp, float x, float y, float w, float h)
{
    if (!bmp || bmp->width <= 0 || bmp->height <= 0) return;
    as_canvas_draw_pbgra(canvas, bmp->pixels, (UINT)bmp->width, (UINT)bmp->height, (UINT)bmp->stride, x, y, w, h);
}

extern "C" void as_canvas_draw_pbgra(AsCanvas *canvas, const BYTE *pixels, UINT width, UINT height, UINT stride,
    float x, float y, float w, float h)
{
    if (!canvas || !canvas->rt || !pixels || !width || !height) return;
    D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.0f, 96.0f);
    ID2D1Bitmap *d2d_bmp = nullptr;
    if (SUCCEEDED(canvas->rt->CreateBitmap(
            D2D1::SizeU(width, height), pixels, stride, &props, &d2d_bmp)) && d2d_bmp) {
        canvas->rt->DrawBitmap(
            d2d_bmp,
            D2D1::RectF(x, y, x + w, y + h),
            1.0f,
            D2D1_BITMAP_INTERPOLATION_MODE_LINEAR,
            nullptr);
        d2d_bmp->Release();
    }
}

extern "C" BOOL as_canvas_push_rounded_clip(AsCanvas *canvas, float x, float y, float w, float h, float radius)
{
    if (!canvas || !canvas->rt || w <= 0 || h <= 0) return FALSE;
    ID2D1RoundedRectangleGeometry *mask = nullptr;
    ID2D1Layer *layer = nullptr;
    D2D1_ROUNDED_RECT shape = D2D1::RoundedRect(D2D1::RectF(x, y, x + w, y + h), radius, radius);
    if (FAILED(g_rc.d2d_factory->CreateRoundedRectangleGeometry(shape, &mask))) return FALSE;
    BOOL ok = SUCCEEDED(canvas->rt->CreateLayer(nullptr, &layer));
    if (ok) {
        D2D1_LAYER_PARAMETERS params = D2D1::LayerParameters(D2D1::InfiniteRect(), mask);
        canvas->rt->PushLayer(&params, layer);
        canvas->layer_depth++;
    }
    safe_release(layer);
    safe_release(mask);
    return ok;
}

extern "C" void as_canvas_draw_plate(AsCanvas *canvas, float x, float y, float w, float h, const AsPlateSpec *spec)
{
    if (!canvas || !canvas->rt || !spec || w <= 0 || h <= 0) return;
    float radius = fmaxf(spec->radius, 0.0f);
    if (spec->noise > 0.001f && !canvas->plate_noise) {
        D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96);
        canvas->rt->CreateBitmap(D2D1::SizeU(k_noise, k_noise), plate_noise_pixels(), k_noise * 4,
            &props, &canvas->plate_noise);
    }
    if (spec->shadow_alpha > 0.001f) {
        for (int i = 4; i > 0; i--) {
            float margin = spec->shadow_blur_px * 0.25f * (float)i;
            AsColor shade = as_rgba(0, 0, 0, (uint8_t)(spec->shadow_alpha * 45.0f));
            as_canvas_round_rect(canvas, x - margin, y - margin + spec->shadow_offset_y,
                w + margin * 2, h + margin * 2, radius + margin, as_rgba(0, 0, 0, 0), shade, margin);
        }
    }
    draw_plate(canvas->rt, canvas->plate_noise,
        D2D1::RoundedRect(D2D1::RectF(x, y, x + w, y + h), radius, radius), spec);
}

extern "C" AsBitmap *as_bitmap_blur(const AsBitmap *src, float sigma)
{
    if (!src || !g_rc.d2d_device) return nullptr;
    ID2D1DeviceContext *dc = nullptr;
    if (FAILED(g_rc.d2d_device->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &dc))) return nullptr;
    static const GUID gaussian = {0x1feb6d69, 0x2fe6, 0x4ac9, {0x8c, 0x58, 0x1d, 0x7f, 0x93, 0xe7, 0xa6, 0xa5}};
    ID2D1Bitmap1 *input = nullptr, *output = nullptr, *readback = nullptr;
    ID2D1Effect *effect = nullptr;
    AsBitmap *result = nullptr;
    D2D1_SIZE_U size = D2D1::SizeU((UINT32)src->width, (UINT32)src->height);
    D2D1_PIXEL_FORMAT fmt = D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED);
    D2D1_BITMAP_PROPERTIES1 p = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE, fmt, 96, 96);
    if (SUCCEEDED(dc->CreateBitmap(size, src->pixels, (UINT32)src->stride, &p, &input)) &&
        SUCCEEDED(dc->CreateEffect(gaussian, &effect))) {
        p.bitmapOptions = D2D1_BITMAP_OPTIONS_TARGET;
        if (SUCCEEDED(dc->CreateBitmap(size, nullptr, 0, &p, &output))) {
            effect->SetInput(0, input);
            effect->SetValue(0, sigma);
            effect->SetValue(2, (UINT32)D2D1_BORDER_MODE_HARD);
            dc->SetTarget(output);
            dc->BeginDraw();
            dc->Clear(D2D1::ColorF(0, 0, 0, 0));
            D2D1_POINT_2F origin = D2D1::Point2F();
            D2D1_RECT_F region = D2D1::RectF(0, 0, (float)size.width, (float)size.height);
            dc->DrawImage(effect, &origin, &region, D2D1_INTERPOLATION_MODE_LINEAR, D2D1_COMPOSITE_MODE_SOURCE_OVER);
            HRESULT rendered = dc->EndDraw();
            dc->SetTarget(nullptr);

            p.bitmapOptions = D2D1_BITMAP_OPTIONS_CPU_READ | D2D1_BITMAP_OPTIONS_CANNOT_DRAW;
            D2D1_MAPPED_RECT data{};
            if (SUCCEEDED(rendered) && SUCCEEDED(dc->CreateBitmap(size, nullptr, 0, &p, &readback)) &&
                SUCCEEDED(readback->CopyFromBitmap(nullptr, output, nullptr)) &&
                SUCCEEDED(readback->Map(D2D1_MAP_OPTIONS_READ, &data))) {
                result = (AsBitmap *)calloc(1, sizeof(*result));
                uint8_t *pixels = (uint8_t *)malloc((size_t)src->stride * src->height);
                if (result && pixels) {
                    for (int y = 0; y < src->height; y++)
                        memcpy(pixels + (size_t)y * src->stride, data.bits + (size_t)y * data.pitch, src->stride);
                    *result = {src->width, src->height, src->stride, pixels};
                    InterlockedIncrement(&g_rc.live_bitmaps);
                } else {
                    free(pixels);
                    free(result);
                    result = nullptr;
                }
                readback->Unmap();
            }
        }
    }
    safe_release(effect);
    safe_release(readback);
    safe_release(output);
    safe_release(input);
    safe_release(dc);
    return result;
}

extern "C" AsBitmap *as_bitmap_load_shell_thumb(const wchar_t *path, int target_px)
{
    if (!g_rc.wic_factory || !path || !path[0]) return nullptr;
    int desired = target_px > 0 ? target_px : 192;

    wchar_t expanded[AS_PATH_CAP];
    DWORD len = ExpandEnvironmentStringsW(path, expanded, ARRAYSIZE(expanded));
    const wchar_t *parse_name = (len && len < ARRAYSIZE(expanded)) ? expanded : path;
    DWORD attrs = GetFileAttributesW(parse_name);
    BOOL is_dir = (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0);

    IShellItemImageFactory *img_factory = nullptr;
    if (SUCCEEDED(SHCreateItemFromParsingName(parse_name, nullptr,
            __uuidof(IShellItemImageFactory), (void **)&img_factory)) && img_factory) {
        SIZE sz = { desired, desired };
        HBITMAP hbmp = nullptr;
        /* Directories use clean icon only; files prefer rich thumbnails (photos/PDFs/videos) then icon */
        SIIGBF flags = is_dir
            ? (SIIGBF)(SIIGBF_ICONONLY | SIIGBF_BIGGERSIZEOK)
            : (SIIGBF)(SIIGBF_BIGGERSIZEOK | SIIGBF_THUMBNAILONLY);
        HRESULT hr = img_factory->GetImage(sz, flags, &hbmp);
        if ((FAILED(hr) || !hbmp) && !is_dir) {
            hr = img_factory->GetImage(sz, (SIIGBF)(SIIGBF_ICONONLY | SIIGBF_BIGGERSIZEOK), &hbmp);
        }
        img_factory->Release();
        if (SUCCEEDED(hr) && hbmp) {
            IWICBitmap *wic_bmp = nullptr;
            AsBitmap *result = nullptr;
            if (SUCCEEDED(g_rc.wic_factory->CreateBitmapFromHBITMAP(
                    hbmp, nullptr, WICBitmapUseAlpha, &wic_bmp)) && wic_bmp) {
                result = bitmap_from_wic_source_ex(g_rc.wic_factory, wic_bmp, desired);
                wic_bmp->Release();
            }
            if (result && result->pixels) {
                BOOL any_alpha = FALSE;
                int total_px = result->width * result->height;
                for (int i = 0; i < total_px; i++) {
                    if (result->pixels[i * 4 + 3] != 0) {
                        any_alpha = TRUE;
                        break;
                    }
                }
                if (!any_alpha) {
                    as_bitmap_destroy(result);
                    result = nullptr;
                    IWICBitmap *opaque_bmp = nullptr;
                    if (SUCCEEDED(g_rc.wic_factory->CreateBitmapFromHBITMAP(
                            hbmp, nullptr, WICBitmapIgnoreAlpha, &opaque_bmp)) && opaque_bmp) {
                        result = bitmap_from_wic_source_ex(g_rc.wic_factory, opaque_bmp, desired);
                        opaque_bmp->Release();
                    }
                }
            }
            DeleteObject(hbmp);
            if (result) return result;
        }
    }
    return as_bitmap_load_shell(path, nullptr, 0, desired);
}

static ID2D1LinearGradientBrush *make_vgrad(ID2D1RenderTarget *rt, float y0, float y1,
    AsColor top, AsColor bottom)
{
    D2D1_GRADIENT_STOP stops[2] = {
        { 0.0f, to_d2d_color(top) },
        { 1.0f, to_d2d_color(bottom) }
    };
    ID2D1GradientStopCollection *coll = nullptr;
    ID2D1LinearGradientBrush *brush = nullptr;
    if (SUCCEEDED(rt->CreateGradientStopCollection(stops, 2, D2D1_GAMMA_2_2, D2D1_EXTEND_MODE_CLAMP, &coll)) && coll) {
        D2D1_LINEAR_GRADIENT_BRUSH_PROPERTIES props = D2D1::LinearGradientBrushProperties(
            D2D1::Point2F(0.0f, y0), D2D1::Point2F(0.0f, y1));
        rt->CreateLinearGradientBrush(&props, nullptr, coll, &brush);
        coll->Release();
    }
    return brush;
}

static ID2D1StrokeStyle *make_round_stroke(void)
{
    if (!g_rc.d2d_factory) return nullptr;
    D2D1_STROKE_STYLE_PROPERTIES sp = D2D1::StrokeStyleProperties(
        D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
        D2D1_LINE_JOIN_ROUND, 4.0f, D2D1_DASH_STYLE_SOLID, 0.0f);
    ID2D1StrokeStyle *ss = nullptr;
    g_rc.d2d_factory->CreateStrokeStyle(&sp, nullptr, 0, &ss);
    return ss;
}

static void draw_folder_glyph_pass(ID2D1RenderTarget *rt, ID2D1SolidColorBrush *brush,
    ID2D1StrokeStyle *stroke, const AsMacFolderStyle *style, float ox, float oy)
{
    const float cx = 128.0f + ox;
    const float cy = 148.0f + oy;

    switch (style->glyph) {
    case AS_FOLDER_GLYPH_DOWNLOADS: {
        rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 33.0f, 33.0f), brush, 5.2f, stroke);
        rt->DrawLine(D2D1::Point2F(cx, cy - 17.0f), D2D1::Point2F(cx, cy + 15.0f), brush, 5.6f, stroke);
        rt->DrawLine(D2D1::Point2F(cx - 13.0f, cy + 3.0f), D2D1::Point2F(cx, cy + 16.5f), brush, 5.6f, stroke);
        rt->DrawLine(D2D1::Point2F(cx + 13.0f, cy + 3.0f), D2D1::Point2F(cx, cy + 16.5f), brush, 5.6f, stroke);
        break;
    }
    case AS_FOLDER_GLYPH_DOCUMENTS: {
        ID2D1PathGeometry *pg = nullptr;
        ID2D1GeometrySink *sink = nullptr;
        if (SUCCEEDED(g_rc.d2d_factory->CreatePathGeometry(&pg)) && pg && SUCCEEDED(pg->Open(&sink))) {
            sink->BeginFigure(D2D1::Point2F(cx - 24.0f, cy - 31.0f), D2D1_FIGURE_BEGIN_HOLLOW);
            sink->AddLine(D2D1::Point2F(cx + 9.0f, cy - 31.0f));
            sink->AddLine(D2D1::Point2F(cx + 24.0f, cy - 16.0f));
            sink->AddLine(D2D1::Point2F(cx + 24.0f, cy + 31.0f));
            sink->AddLine(D2D1::Point2F(cx - 24.0f, cy + 31.0f));
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            sink->Close();
            sink->Release();
            rt->DrawGeometry(pg, brush, 5.0f, stroke);
            pg->Release();
        }
        rt->DrawLine(D2D1::Point2F(cx + 9.0f, cy - 31.0f), D2D1::Point2F(cx + 9.0f, cy - 16.0f), brush, 4.5f, stroke);
        rt->DrawLine(D2D1::Point2F(cx + 9.0f, cy - 16.0f), D2D1::Point2F(cx + 24.0f, cy - 16.0f), brush, 4.5f, stroke);
        rt->DrawLine(D2D1::Point2F(cx - 13.0f, cy - 2.0f), D2D1::Point2F(cx + 13.0f, cy - 2.0f), brush, 4.4f, stroke);
        rt->DrawLine(D2D1::Point2F(cx - 13.0f, cy + 10.0f), D2D1::Point2F(cx + 13.0f, cy + 10.0f), brush, 4.4f, stroke);
        rt->DrawLine(D2D1::Point2F(cx - 13.0f, cy + 21.0f), D2D1::Point2F(cx + 4.0f, cy + 21.0f), brush, 4.4f, stroke);
        break;
    }
    case AS_FOLDER_GLYPH_DESKTOP: {
        D2D1_ROUNDED_RECT mon = D2D1::RoundedRect(
            D2D1::RectF(cx - 34.0f, cy - 27.0f, cx + 34.0f, cy + 17.0f), 7.0f, 7.0f);
        rt->DrawRoundedRectangle(mon, brush, 5.0f, stroke);
        rt->DrawLine(D2D1::Point2F(cx - 22.0f, cy + 8.0f), D2D1::Point2F(cx + 22.0f, cy + 8.0f), brush, 4.2f, stroke);
        rt->DrawLine(D2D1::Point2F(cx, cy + 17.0f), D2D1::Point2F(cx, cy + 29.0f), brush, 5.2f, stroke);
        rt->DrawLine(D2D1::Point2F(cx - 18.0f, cy + 29.0f), D2D1::Point2F(cx + 18.0f, cy + 29.0f), brush, 5.2f, stroke);
        break;
    }
    case AS_FOLDER_GLYPH_PICTURES: {
        D2D1_ROUNDED_RECT frame = D2D1::RoundedRect(
            D2D1::RectF(cx - 33.0f, cy - 26.0f, cx + 33.0f, cy + 26.0f), 8.0f, 8.0f);
        rt->DrawRoundedRectangle(frame, brush, 5.0f, stroke);
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx - 15.0f, cy - 10.0f), 6.0f, 6.0f), brush);
        ID2D1PathGeometry *pg = nullptr;
        ID2D1GeometrySink *sink = nullptr;
        if (SUCCEEDED(g_rc.d2d_factory->CreatePathGeometry(&pg)) && pg && SUCCEEDED(pg->Open(&sink))) {
            sink->BeginFigure(D2D1::Point2F(cx - 26.0f, cy + 21.0f), D2D1_FIGURE_BEGIN_FILLED);
            sink->AddLine(D2D1::Point2F(cx - 7.0f, cy + 2.0f));
            sink->AddLine(D2D1::Point2F(cx + 3.0f, cy + 12.0f));
            sink->AddLine(D2D1::Point2F(cx + 15.0f, cy - 3.0f));
            sink->AddLine(D2D1::Point2F(cx + 28.0f, cy + 21.0f));
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            sink->Close();
            sink->Release();
            rt->FillGeometry(pg, brush);
            pg->Release();
        }
        break;
    }
    case AS_FOLDER_GLYPH_MUSIC: {
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx - 16.0f, cy + 20.0f), 10.5f, 8.2f), brush);
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx + 16.0f, cy + 14.0f), 10.5f, 8.2f), brush);
        rt->DrawLine(D2D1::Point2F(cx - 7.5f, cy + 18.0f), D2D1::Point2F(cx - 7.5f, cy - 22.0f), brush, 5.4f, stroke);
        rt->DrawLine(D2D1::Point2F(cx + 24.5f, cy + 12.0f), D2D1::Point2F(cx + 24.5f, cy - 28.0f), brush, 5.4f, stroke);
        rt->DrawLine(D2D1::Point2F(cx - 7.5f, cy - 22.0f), D2D1::Point2F(cx + 24.5f, cy - 28.0f), brush, 8.0f, stroke);
        break;
    }
    case AS_FOLDER_GLYPH_VIDEOS: {
        D2D1_ROUNDED_RECT frame = D2D1::RoundedRect(
            D2D1::RectF(cx - 33.0f, cy - 25.0f, cx + 33.0f, cy + 25.0f), 8.0f, 8.0f);
        rt->DrawRoundedRectangle(frame, brush, 5.0f, stroke);
        ID2D1PathGeometry *pg = nullptr;
        ID2D1GeometrySink *sink = nullptr;
        if (SUCCEEDED(g_rc.d2d_factory->CreatePathGeometry(&pg)) && pg && SUCCEEDED(pg->Open(&sink))) {
            sink->BeginFigure(D2D1::Point2F(cx - 10.0f, cy - 13.0f), D2D1_FIGURE_BEGIN_FILLED);
            sink->AddLine(D2D1::Point2F(cx + 15.0f, cy));
            sink->AddLine(D2D1::Point2F(cx - 10.0f, cy + 13.0f));
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            sink->Close();
            sink->Release();
            rt->FillGeometry(pg, brush);
            pg->Release();
        }
        break;
    }
    case AS_FOLDER_GLYPH_HOME: {
        ID2D1PathGeometry *pg = nullptr;
        ID2D1GeometrySink *sink = nullptr;
        if (SUCCEEDED(g_rc.d2d_factory->CreatePathGeometry(&pg)) && pg && SUCCEEDED(pg->Open(&sink))) {
            sink->BeginFigure(D2D1::Point2F(cx - 32.0f, cy - 2.0f), D2D1_FIGURE_BEGIN_HOLLOW);
            sink->AddLine(D2D1::Point2F(cx, cy - 30.0f));
            sink->AddLine(D2D1::Point2F(cx + 32.0f, cy - 2.0f));
            sink->EndFigure(D2D1_FIGURE_END_OPEN);
            sink->Close();
            sink->Release();
            rt->DrawGeometry(pg, brush, 5.6f, stroke);
            pg->Release();
        }
        D2D1_ROUNDED_RECT body = D2D1::RoundedRect(
            D2D1::RectF(cx - 22.0f, cy - 5.0f, cx + 22.0f, cy + 28.0f), 4.0f, 4.0f);
        rt->DrawRoundedRectangle(body, brush, 5.0f, stroke);
        D2D1_ROUNDED_RECT door = D2D1::RoundedRect(
            D2D1::RectF(cx - 8.0f, cy + 7.0f, cx + 8.0f, cy + 28.0f), 3.0f, 3.0f);
        rt->FillRoundedRectangle(door, brush);
        break;
    }
    case AS_FOLDER_GLYPH_CODE: {
        rt->DrawLine(D2D1::Point2F(cx - 16.0f, cy - 17.0f), D2D1::Point2F(cx - 33.0f, cy), brush, 5.6f, stroke);
        rt->DrawLine(D2D1::Point2F(cx - 33.0f, cy), D2D1::Point2F(cx - 16.0f, cy + 17.0f), brush, 5.6f, stroke);
        rt->DrawLine(D2D1::Point2F(cx + 16.0f, cy - 17.0f), D2D1::Point2F(cx + 33.0f, cy), brush, 5.6f, stroke);
        rt->DrawLine(D2D1::Point2F(cx + 33.0f, cy), D2D1::Point2F(cx + 16.0f, cy + 17.0f), brush, 5.6f, stroke);
        rt->DrawLine(D2D1::Point2F(cx + 6.0f, cy - 22.0f), D2D1::Point2F(cx - 6.0f, cy + 22.0f), brush, 5.2f, stroke);
        break;
    }
    case AS_FOLDER_GLYPH_APPS: {
        const float gap = 6.0f;
        const float box = 24.0f;
        for (int r = 0; r < 2; r++) {
            for (int c = 0; c < 2; c++) {
                float x = cx - box - gap * 0.5f + (float)c * (box + gap);
                float y = cy - box - gap * 0.5f + (float)r * (box + gap);
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x, y, x + box, y + box), 6.0f, 6.0f), brush);
            }
        }
        break;
    }
    case AS_FOLDER_GLYPH_NONE:
    default: {
        if (style->monogram[0]) {
            size_t len = wcslen(style->monogram);
            float fsize = (len == 1) ? 62.0f : 50.0f;
            AsTextStyle ts = {
                L"Microsoft YaHei UI", fsize, 700, AsColor{0, 0, 0, 255}, AS_TEXT_ALIGN_CENTER, FALSE
            };
            IDWriteTextFormat *fmt = create_text_format(ts);
            if (fmt) {
                D2D1_RECT_F trc = D2D1::RectF(cx - 64.0f, cy - 42.0f, cx + 64.0f, cy + 42.0f);
                rt->DrawText(style->monogram, (UINT32)len, fmt, trc, brush, D2D1_DRAW_TEXT_OPTIONS_NONE);
                fmt->Release();
            }
        }
        break;
    }
    }
}

static void draw_mac_folder_256(ID2D1RenderTarget *rt, const AsMacFolderStyle *style)
{
    const AsDockFolderPalette *pal = &style->palette;

    /* 1. Soft ambient drop shadow */
    ID2D1SolidColorBrush *sb = nullptr;
    if (SUCCEEDED(rt->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0, 1), &sb)) && sb) {
        for (int i = 0; i < 4; i++) {
            float grow = (float)i * 3.5f;
            float a = 0.09f - (float)i * 0.018f;
            sb->SetColor(D2D1::ColorF(0.0f, 0.0f, 0.0f, a));
            D2D1_ROUNDED_RECT sh = D2D1::RoundedRect(
                D2D1::RectF(20.0f - grow, 84.0f + 5.0f, 236.0f + grow, 224.0f + grow * 0.7f),
                20.0f + grow * 0.3f, 20.0f + grow * 0.3f);
            rt->FillRoundedRectangle(sh, sb);
        }
    }

    /* 2. Back folder shell with smooth macOS S-curve tab */
    ID2D1PathGeometry *back_geo = nullptr;
    ID2D1GeometrySink *sink = nullptr;
    if (SUCCEEDED(g_rc.d2d_factory->CreatePathGeometry(&back_geo)) && back_geo &&
        SUCCEEDED(back_geo->Open(&sink))) {
        sink->BeginFigure(D2D1::Point2F(36.0f, 38.0f), D2D1_FIGURE_BEGIN_FILLED);
        /* Top of left tab */
        sink->AddLine(D2D1::Point2F(92.0f, 38.0f));
        /* Smooth macOS S-curve down to the right shoulder */
        sink->AddBezier(D2D1::BezierSegment(
            D2D1::Point2F(107.0f, 38.0f),
            D2D1::Point2F(110.0f, 62.0f),
            D2D1::Point2F(126.0f, 62.0f)));
        /* Right shoulder & rounded corner */
        sink->AddLine(D2D1::Point2F(220.0f, 62.0f));
        sink->AddArc(D2D1::ArcSegment(D2D1::Point2F(238.0f, 80.0f), D2D1::SizeF(18.0f, 18.0f),
            0.0f, D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
        /* Right side down to bottom-right */
        sink->AddLine(D2D1::Point2F(238.0f, 202.0f));
        sink->AddArc(D2D1::ArcSegment(D2D1::Point2F(220.0f, 220.0f), D2D1::SizeF(18.0f, 18.0f),
            0.0f, D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
        /* Bottom & bottom-left */
        sink->AddLine(D2D1::Point2F(36.0f, 220.0f));
        sink->AddArc(D2D1::ArcSegment(D2D1::Point2F(18.0f, 202.0f), D2D1::SizeF(18.0f, 18.0f),
            0.0f, D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
        /* Left side & top-left tab corner */
        sink->AddLine(D2D1::Point2F(18.0f, 56.0f));
        sink->AddArc(D2D1::ArcSegment(D2D1::Point2F(36.0f, 38.0f), D2D1::SizeF(18.0f, 18.0f),
            0.0f, D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
        sink->Close();
        sink->Release();

        ID2D1LinearGradientBrush *tab_brush = make_vgrad(rt, 38.0f, 110.0f, pal->tab_top, pal->tab_bottom);
        if (tab_brush) {
            rt->FillGeometry(back_geo, tab_brush);
            tab_brush->Release();
        }
        back_geo->Release();
    }

    /* 3. Subtle recessed fold shadow above the front pocket */
    if (sb) {
        sb->SetColor(to_d2d_color(pal->fold_shadow));
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(18.0f, 70.0f, 238.0f, 92.0f), 14.0f, 14.0f), sb);
    }

    /* 4. Front folder pocket with luminous gradient & rim highlight */
    D2D1_ROUNDED_RECT pocket = D2D1::RoundedRect(D2D1::RectF(18.0f, 76.0f, 238.0f, 220.0f), 18.0f, 18.0f);
    ID2D1LinearGradientBrush *body_brush = make_vgrad(rt, 76.0f, 220.0f, pal->body_top, pal->body_bottom);
    if (body_brush) {
        rt->FillRoundedRectangle(pocket, body_brush);
        body_brush->Release();
    }

    if (sb) {
        /* Top specular highlight along front pocket lip */
        sb->SetColor(to_d2d_color(pal->rim_highlight));
        rt->DrawLine(D2D1::Point2F(34.0f, 78.0f), D2D1::Point2F(222.0f, 78.0f), sb, 2.2f);
        /* Delicate outer rim stroke for crisp definition on both light & dark Docks */
        sb->SetColor(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.14f));
        rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(18.75f, 76.75f, 237.25f, 219.25f), 17.5f, 17.5f), sb, 1.5f);
        /* Subtle bottom bevel line */
        sb->SetColor(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.12f));
        rt->DrawLine(D2D1::Point2F(34.0f, 215.0f), D2D1::Point2F(222.0f, 215.0f), sb, 2.0f);
    }

    /* 5. Centered debossed macOS glyph or custom monogram (highlight pass + ink pass) */
    ID2D1StrokeStyle *stroke = make_round_stroke();
    if (sb) {
        sb->SetColor(to_d2d_color(pal->glyph_highlight));
        draw_folder_glyph_pass(rt, sb, stroke, style, 0.0f, 2.0f);
        sb->SetColor(to_d2d_color(pal->glyph_ink));
        draw_folder_glyph_pass(rt, sb, stroke, style, 0.0f, 0.0f);
    }
    safe_release(stroke);
    safe_release(sb);
}

extern "C" AsBitmap *as_bitmap_render_mac_folder(int size_px, const AsMacFolderStyle *style)
{
    if (!g_rc.wic_factory || !g_rc.d2d_factory || !style || size_px < 16 || size_px > 512) return nullptr;

    IWICBitmap *wic_bmp = nullptr;
    ID2D1RenderTarget *rt = nullptr;
    D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_SOFTWARE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.0f, 96.0f);
    if (FAILED(g_rc.wic_factory->CreateBitmap((UINT)size_px, (UINT)size_px, GUID_WICPixelFormat32bppPBGRA,
            WICBitmapCacheOnLoad, &wic_bmp)) ||
        FAILED(g_rc.d2d_factory->CreateWicBitmapRenderTarget(wic_bmp, &props, &rt))) {
        safe_release(rt);
        safe_release(wic_bmp);
        return nullptr;
    }

    rt->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    rt->BeginDraw();
    rt->Clear(D2D1::ColorF(0, 0, 0, 0));
    float s = (float)size_px / 256.0f;
    rt->SetTransform(D2D1::Matrix3x2F::Scale(s, s));
    draw_mac_folder_256(rt, style);
    HRESULT hr = rt->EndDraw();

    AsBitmap *result = SUCCEEDED(hr) ? bitmap_from_wic_source_ex(g_rc.wic_factory, wic_bmp, 0) : nullptr;
    safe_release(rt);
    safe_release(wic_bmp);
    return result;
}

static BOOL bitmap_looks_full_bleed(const AsBitmap *bmp)
{
    if (!bmp || !bmp->pixels || bmp->width < 16 || bmp->height < 16) return FALSE;
    int pts[4][2] = {
        { 2, 2 },
        { bmp->width - 3, 2 },
        { 2, bmp->height - 3 },
        { bmp->width - 3, bmp->height - 3 }
    };
    int opaque = 0;
    for (int i = 0; i < 4; i++) {
        uint8_t a = bmp->pixels[(size_t)pts[i][1] * (size_t)bmp->stride + (size_t)pts[i][0] * 4 + 3];
        if (a > 220) opaque++;
    }
    return opaque >= 3;
}

static void draw_stack_card(ID2D1RenderTarget *rt, const AsBitmap *bmp,
    float cx, float cy, float card_w, float card_h, float angle_deg, float dim_alpha)
{
    D2D1_MATRIX_3X2_F saved;
    rt->GetTransform(&saved);
    D2D1_MATRIX_3X2_F rot = D2D1::Matrix3x2F::Rotation(angle_deg, D2D1::Point2F(cx, cy));
    rt->SetTransform(rot * saved);

    float left = cx - card_w * 0.5f;
    float top = cy - card_h * 0.5f;
    float right = left + card_w;
    float bottom = top + card_h;
    float radius = 16.0f;

    /* Layered elevation drop shadow */
    ID2D1SolidColorBrush *sb = nullptr;
    if (SUCCEEDED(rt->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0, 1), &sb)) && sb) {
        for (int i = 0; i < 3; i++) {
            float g = (float)i * 3.0f;
            sb->SetColor(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.11f - (float)i * 0.028f));
            rt->FillRoundedRectangle(D2D1::RoundedRect(
                D2D1::RectF(left - g, top + 4.0f, right + g, bottom + 5.0f + g),
                radius + g * 0.3f, radius + g * 0.3f), sb);
        }
    }

    /* Frosted paper card surface */
    ID2D1LinearGradientBrush *card_bg = make_vgrad(rt, top, bottom,
        AsColor{ 255, 255, 255, 248 }, AsColor{ 238, 241, 246, 248 });
    D2D1_ROUNDED_RECT rrect = D2D1::RoundedRect(D2D1::RectF(left, top, right, bottom), radius, radius);
    if (card_bg) {
        rt->FillRoundedRectangle(rrect, card_bg);
        card_bg->Release();
    }

    /* Item thumbnail or Shell icon inside the card */
    if (bmp && bmp->pixels && bmp->width > 0 && bmp->height > 0) {
        ID2D1Bitmap *d2d_bmp = nullptr;
        D2D1_BITMAP_PROPERTIES bp = D2D1::BitmapProperties(
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.0f, 96.0f);
        if (SUCCEEDED(rt->CreateBitmap(D2D1::SizeU((UINT32)bmp->width, (UINT32)bmp->height),
                bmp->pixels, (UINT32)bmp->stride, &bp, &d2d_bmp)) && d2d_bmp) {
            BOOL full_bleed = bitmap_looks_full_bleed(bmp);
            float pad = full_bleed ? 6.0f : 16.0f;
            float avail_w = card_w - pad * 2.0f;
            float avail_h = card_h - pad * 2.0f;
            float bw = (float)bmp->width;
            float bh = (float)bmp->height;
            float scale = full_bleed
                ? fmaxf(avail_w / bw, avail_h / bh)
                : fminf(avail_w / bw, avail_h / bh);
            float dw = bw * scale;
            float dh = bh * scale;
            D2D1_RECT_F dst = D2D1::RectF(cx - dw * 0.5f, cy - dh * 0.5f, cx + dw * 0.5f, cy + dh * 0.5f);

            ID2D1RoundedRectangleGeometry *clip_geo = nullptr;
            ID2D1Layer *layer = nullptr;
            if (full_bleed &&
                SUCCEEDED(g_rc.d2d_factory->CreateRoundedRectangleGeometry(
                    D2D1::RoundedRect(D2D1::RectF(left + pad, top + pad, right - pad, bottom - pad), 11.0f, 11.0f),
                    &clip_geo)) &&
                SUCCEEDED(rt->CreateLayer(nullptr, &layer))) {
                rt->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), clip_geo), layer);
                rt->DrawBitmap(d2d_bmp, &dst, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, nullptr);
                rt->PopLayer();
            } else {
                rt->DrawBitmap(d2d_bmp, &dst, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, nullptr);
            }
            safe_release(layer);
            safe_release(clip_geo);
            d2d_bmp->Release();
        }
    }

    /* Subtle dimming on deeper cards for clear depth hierarchy */
    if (sb && dim_alpha > 0.001f) {
        sb->SetColor(D2D1::ColorF(0.08f, 0.10f, 0.14f, dim_alpha));
        rt->FillRoundedRectangle(rrect, sb);
    }

    /* Crisp border */
    if (sb) {
        sb->SetColor(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.16f));
        rt->DrawRoundedRectangle(rrect, sb, 1.8f);
        sb->Release();
    }

    rt->SetTransform(saved);
}

static void draw_stack_folder_badge(ID2D1RenderTarget *rt, const AsMacFolderStyle *style)
{
    if (!style) return;
    /* Refined macOS-style mini colored folder badge at bottom-right so every folder Stack stays distinct */
    const float bx = 202.0f;
    const float by = 202.0f;
    const float br = 34.0f;

    ID2D1SolidColorBrush *sb = nullptr;
    if (FAILED(rt->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0, 1), &sb)) || !sb) return;

    sb->SetColor(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.22f));
    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(bx, by + 3.0f), br + 2.0f, br + 2.0f), sb);

    sb->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.96f));
    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(bx, by), br + 3.5f, br + 3.5f), sb);

    ID2D1LinearGradientBrush *bg = make_vgrad(rt, by - br, by + br,
        style->palette.body_top, style->palette.body_bottom);
    if (bg) {
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(bx, by), br, br), bg);
        bg->Release();
    }

    /* Tiny white monogram or mini folder silhouette inside the corner badge */
    sb->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.96f));
    if (style->glyph == AS_FOLDER_GLYPH_NONE && style->monogram[0]) {
        size_t len = wcslen(style->monogram);
        AsTextStyle ts = {
            L"Microsoft YaHei UI", (len == 1) ? 30.0f : 24.0f, 700,
            AsColor{255, 255, 255, 255}, AS_TEXT_ALIGN_CENTER, FALSE
        };
        IDWriteTextFormat *fmt = create_text_format(ts);
        if (fmt) {
            rt->DrawText(style->monogram, (UINT32)len, fmt,
                D2D1::RectF(bx - br, by - br, bx + br, by + br), sb, D2D1_DRAW_TEXT_OPTIONS_NONE);
            fmt->Release();
        }
    } else {
        /* Crisp mini folder icon inside badge */
        rt->FillRoundedRectangle(D2D1::RoundedRect(
            D2D1::RectF(bx - 16.0f, by - 13.0f, bx - 1.0f, by - 4.0f), 3.0f, 3.0f), sb);
        rt->FillRoundedRectangle(D2D1::RoundedRect(
            D2D1::RectF(bx - 16.0f, by - 9.0f, bx + 16.0f, by + 13.0f), 4.5f, 4.5f), sb);
    }

    sb->Release();
}

extern "C" AsBitmap *as_bitmap_render_folder_stack(int size_px, const AsBitmap *const *cards,
    int card_count, const AsMacFolderStyle *folder_style)
{
    if (!g_rc.wic_factory || !g_rc.d2d_factory || !folder_style || size_px < 16 || size_px > 512) return nullptr;
    if (!cards || card_count <= 0) {
        return as_bitmap_render_mac_folder(size_px, folder_style);
    }
    if (card_count > 3) card_count = 3;

    IWICBitmap *wic_bmp = nullptr;
    ID2D1RenderTarget *rt = nullptr;
    D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_SOFTWARE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.0f, 96.0f);
    if (FAILED(g_rc.wic_factory->CreateBitmap((UINT)size_px, (UINT)size_px, GUID_WICPixelFormat32bppPBGRA,
            WICBitmapCacheOnLoad, &wic_bmp)) ||
        FAILED(g_rc.d2d_factory->CreateWicBitmapRenderTarget(wic_bmp, &props, &rt))) {
        safe_release(rt);
        safe_release(wic_bmp);
        return nullptr;
    }

    rt->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    rt->BeginDraw();
    rt->Clear(D2D1::ColorF(0, 0, 0, 0));
    float s = (float)size_px / 256.0f;
    rt->SetTransform(D2D1::Matrix3x2F::Scale(s, s));

    /* If only 1 file exists inside the folder, peek the styled macOS folder behind it */
    if (card_count == 1) {
        D2D1_MATRIX_3X2_F saved;
        rt->GetTransform(&saved);
        D2D1_MATRIX_3X2_F back_xf = D2D1::Matrix3x2F::Scale(0.76f, 0.76f, D2D1::Point2F(128.0f, 128.0f)) *
            D2D1::Matrix3x2F::Translation(0.0f, -26.0f);
        rt->SetTransform(back_xf * saved);
        draw_mac_folder_256(rt, folder_style);
        rt->SetTransform(saved);
        draw_stack_card(rt, cards[0], 128.0f, 146.0f, 174.0f, 174.0f, 0.0f, 0.0f);
    } else if (card_count == 2) {
        draw_stack_card(rt, cards[1], 122.0f, 114.0f, 152.0f, 152.0f, -5.0f, 0.14f);
        draw_stack_card(rt, cards[0], 130.0f, 144.0f, 172.0f, 172.0f, 2.0f, 0.0f);
    } else {
        /* Authentic 3-layer macOS Dock Stack cascade */
        draw_stack_card(rt, cards[2], 124.0f,  98.0f, 138.0f, 138.0f, -5.5f, 0.22f);
        draw_stack_card(rt, cards[1], 134.0f, 120.0f, 156.0f, 156.0f,  4.0f, 0.10f);
        draw_stack_card(rt, cards[0], 126.0f, 146.0f, 174.0f, 174.0f, -1.0f, 0.0f);
    }

    draw_stack_folder_badge(rt, folder_style);

    HRESULT hr = rt->EndDraw();
    AsBitmap *result = SUCCEEDED(hr) ? bitmap_from_wic_source_ex(g_rc.wic_factory, wic_bmp, 0) : nullptr;
    safe_release(rt);
    safe_release(wic_bmp);
    return result;
}
