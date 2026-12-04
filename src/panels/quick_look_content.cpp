#include "quick_look_content.h"
#include "quick_look_syntax.h"

#include <asyncinfo.h>
#include <roapi.h>
#include <shcore.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <shobjidl.h>
#include <wincodec.h>
#include <winstring.h>

#include <errno.h>
#include <float.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

namespace {

constexpr UINT kMaxPreviewSide = 2048;
constexpr uint64_t kMaxImagePixels = 64 * 1024 * 1024;
constexpr uint64_t kMaxImageBytes = 96 * 1024 * 1024;
constexpr uint64_t kMaxPdfBytes = 128 * 1024 * 1024;
constexpr DWORD kMaxTextBytes = 128 * 1024;
constexpr UINT kMaxDirectoryItems = 512;
constexpr size_t kMaxWinPathChars = 32768;
constexpr UINT kMaxAnimFrames = 120;
constexpr uint64_t kMaxAnimBudgetBytes = 32ull * 1024 * 1024;
constexpr uint64_t kMaxFontBytes = 24ull * 1024 * 1024;
constexpr uint64_t kMaxZipPreviewBytes = 8ull * 1024 * 1024;

template<typename T>
class ComPtr final {
public:
    ComPtr() = default;
    ~ComPtr() { if (pointer_) pointer_->Release(); }
    ComPtr(const ComPtr &) = delete;
    ComPtr &operator=(const ComPtr &) = delete;
    T *get() const { return pointer_; }
    T *operator->() const { return pointer_; }
    T **put() { return &pointer_; }
    void **put_void() { return reinterpret_cast<void **>(&pointer_); }

private:
    T *pointer_ = nullptr;
};

struct Bounds {
    UINT width;
    UINT height;
};

Bounds fit_bounds(double width, double height, Bounds limit, bool upscale)
{
    const double scale_x = limit.width / width;
    const double scale_y = limit.height / height;
    double scale = scale_x < scale_y ? scale_x : scale_y;
    if (!upscale && scale > 1.0) scale = 1.0;
    const UINT fitted_width = static_cast<UINT>(width * scale + 0.5);
    const UINT fitted_height = static_cast<UINT>(height * scale + 0.5);
    return { fitted_width ? fitted_width : 1, fitted_height ? fitted_height : 1 };
}

bool pixels_have_transparency(const BYTE *pixels, UINT width, UINT height, UINT stride)
{
    if (!pixels || !width || !height) return false;
    const UINT step_y = height > 256 ? height / 256 : 1;
    const UINT step_x = width > 256 ? width / 256 : 1;
    for (UINT y = 0; y < height; y += step_y) {
        const BYTE *row = pixels + static_cast<size_t>(y) * stride;
        for (UINT x = 0; x < width; x += step_x) {
            if (row[x * 4 + 3] < 250) return true;
        }
    }
    return false;
}

WICBitmapTransformOptions image_orientation(IWICBitmapFrameDecode *frame)
{
    ComPtr<IWICMetadataQueryReader> metadata;
    if (FAILED(frame->GetMetadataQueryReader(metadata.put()))) return WICBitmapTransformRotate0;
    PROPVARIANT value = {};
    if (FAILED(metadata->GetMetadataByName(L"/app1/ifd/{ushort=274}", &value))) {
        PropVariantClear(&value);
        if (FAILED(metadata->GetMetadataByName(L"/ifd/{ushort=274}", &value))) {
            PropVariantClear(&value);
            return WICBitmapTransformRotate0;
        }
    }
    const USHORT orientation = value.vt == VT_UI2 ? value.uiVal : 1;
    PropVariantClear(&value);
    switch (orientation) {
    case 2: return WICBitmapTransformFlipHorizontal;
    case 3: return WICBitmapTransformRotate180;
    case 4: return WICBitmapTransformFlipVertical;
    /* WIC mirrors before rotating, so orientation 5 is flip then 270°. */
    case 5: return static_cast<WICBitmapTransformOptions>(WICBitmapTransformRotate270 | WICBitmapTransformFlipHorizontal);
    case 6: return WICBitmapTransformRotate90;
    case 7: return static_cast<WICBitmapTransformOptions>(WICBitmapTransformRotate90 | WICBitmapTransformFlipHorizontal);
    case 8: return WICBitmapTransformRotate270;
    default: return WICBitmapTransformRotate0;
    }
}

bool read_metadata_uint(IWICMetadataQueryReader *reader, const wchar_t *query, UINT *out)
{
    if (!reader || !out) return false;
    PROPVARIANT v = {};
    if (FAILED(reader->GetMetadataByName(query, &v))) {
        PropVariantClear(&v);
        return false;
    }
    bool ok = true;
    switch (v.vt) {
    case VT_UI1: *out = v.bVal; break;
    case VT_UI2: *out = v.uiVal; break;
    case VT_UI4: *out = v.ulVal; break;
    case VT_I2: *out = v.iVal >= 0 ? static_cast<UINT>(v.iVal) : 0; break;
    case VT_I4: *out = v.lVal >= 0 ? static_cast<UINT>(v.lVal) : 0; break;
    default: ok = false; break;
    }
    PropVariantClear(&v);
    return ok;
}

HRESULT copy_bitmap(IWICImagingFactory *factory, IWICBitmapDecoder *decoder, Bounds limit, as_ql_content *out)
{
    ComPtr<IWICBitmapFrameDecode> frame;
    HRESULT status = decoder->GetFrame(0, frame.put());
    if (FAILED(status)) return status;
    UINT width = 0, height = 0;
    status = frame->GetSize(&width, &height);
    if (FAILED(status)) return status;
    if (!width || !height || static_cast<uint64_t>(width) * height > kMaxImagePixels) {
        return HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
    }

    const WICBitmapTransformOptions transform = image_orientation(frame.get());
    const bool swap_axes = (transform & 1) != 0;
    out->source_width = swap_axes ? height : width;
    out->source_height = swap_axes ? width : height;

    const Bounds scale_limit = swap_axes ? Bounds { limit.height, limit.width } : limit;
    const Bounds size = fit_bounds(width, height, scale_limit, false);
    IWICBitmapSource *source = frame.get();
    ComPtr<IWICBitmapScaler> scaler;
    if (size.width != width || size.height != height) {
        status = factory->CreateBitmapScaler(scaler.put());
        if (FAILED(status)) return status;
        status = scaler->Initialize(source, size.width, size.height, WICBitmapInterpolationModeFant);
        if (FAILED(status)) return status;
        source = scaler.get();
    }
    ComPtr<IWICBitmapFlipRotator> rotator;
    if (transform != WICBitmapTransformRotate0) {
        status = factory->CreateBitmapFlipRotator(rotator.put());
        if (FAILED(status)) return status;
        status = rotator->Initialize(source, transform);
        if (FAILED(status)) return status;
        source = rotator.get();
    }

    ComPtr<IWICFormatConverter> converter;
    status = factory->CreateFormatConverter(converter.put());
    if (FAILED(status)) return status;
    status = converter->Initialize(source, GUID_WICPixelFormat32bppPBGRA,
        WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom);
    if (FAILED(status)) return status;

    width = swap_axes ? size.height : size.width;
    height = swap_axes ? size.width : size.height;
    const UINT stride = width * 4;
    const UINT bytes = stride * height;
    BYTE *pixels = static_cast<BYTE *>(malloc(bytes));
    if (!pixels) return E_OUTOFMEMORY;
    status = converter->CopyPixels(nullptr, stride, bytes, pixels);
    if (FAILED(status)) {
        free(pixels);
        return status;
    }
    out->width = width;
    out->height = height;
    out->stride = stride;
    out->pixels = pixels;
    out->has_alpha = pixels_have_transparency(pixels, width, height, stride);
    return S_OK;
}

/* 对多帧 GIF / 动图进行逻辑画布合成与有界缩放，防止增量帧花屏或内存溢出 */
void try_decode_animation(IWICImagingFactory *factory, IWICBitmapDecoder *decoder, Bounds limit, as_ql_content *out)
{
    UINT frame_count = 0;
    if (FAILED(decoder->GetFrameCount(&frame_count)) || frame_count <= 1) return;

    UINT canvas_w = out->source_width;
    UINT canvas_h = out->source_height;
    ComPtr<IWICMetadataQueryReader> global_meta;
    if (SUCCEEDED(decoder->GetMetadataQueryReader(global_meta.put()))) {
        UINT gw = 0, gh = 0;
        if (read_metadata_uint(global_meta.get(), L"/logscrdesc/Width", &gw) && gw > 0) canvas_w = gw;
        if (read_metadata_uint(global_meta.get(), L"/logscrdesc/Height", &gh) && gh > 0) canvas_h = gh;
    }
    if (!canvas_w || !canvas_h || static_cast<uint64_t>(canvas_w) * canvas_h > 4ull * 1024 * 1024) return;

    const Bounds out_size = fit_bounds(canvas_w, canvas_h, limit, false);
    const UINT out_stride = out_size.width * 4;
    const size_t frame_bytes = static_cast<size_t>(out_stride) * out_size.height;
    if (!frame_bytes) return;

    UINT capped = frame_count > kMaxAnimFrames ? kMaxAnimFrames : frame_count;
    const UINT max_by_mem = static_cast<UINT>(kMaxAnimBudgetBytes / frame_bytes);
    if (max_by_mem < 2) return;
    if (capped > max_by_mem) capped = max_by_mem;

    const size_t canvas_bytes = static_cast<size_t>(canvas_w) * canvas_h * 4;
    BYTE *canvas = static_cast<BYTE *>(calloc(1, canvas_bytes));
    BYTE *previous = static_cast<BYTE *>(malloc(canvas_bytes));
    auto *frames = static_cast<as_ql_image_frame *>(calloc(capped, sizeof(as_ql_image_frame)));
    if (!canvas || !previous || !frames) {
        free(canvas);
        free(previous);
        free(frames);
        return;
    }

    UINT decoded = 0;
    for (UINT idx = 0; idx < capped; ++idx) {
        ComPtr<IWICBitmapFrameDecode> frame;
        if (FAILED(decoder->GetFrame(idx, frame.put()))) break;
        UINT fw = 0, fh = 0;
        if (FAILED(frame->GetSize(&fw, &fh)) || !fw || !fh) break;

        UINT left = 0, top = 0, delay_cs = 10, disposal = 0;
        ComPtr<IWICMetadataQueryReader> meta;
        if (SUCCEEDED(frame->GetMetadataQueryReader(meta.put()))) {
            read_metadata_uint(meta.get(), L"/imgdesc/Left", &left);
            read_metadata_uint(meta.get(), L"/imgdesc/Top", &top);
            read_metadata_uint(meta.get(), L"/grctlext/Delay", &delay_cs);
            read_metadata_uint(meta.get(), L"/grctlext/Disposal", &disposal);
        }
        if (disposal == 3) memcpy(previous, canvas, canvas_bytes);

        ComPtr<IWICFormatConverter> conv;
        if (FAILED(factory->CreateFormatConverter(conv.put()))) break;
        if (FAILED(conv->Initialize(frame.get(), GUID_WICPixelFormat32bppPBGRA,
                WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom))) break;

        const size_t fbytes = static_cast<size_t>(fw) * fh * 4;
        BYTE *fbuf = static_cast<BYTE *>(malloc(fbytes));
        if (!fbuf) break;
        if (FAILED(conv->CopyPixels(nullptr, fw * 4, static_cast<UINT>(fbytes), fbuf))) {
            free(fbuf);
            break;
        }

        /* 按 Premultiplied Alpha 叠画到逻辑画布 */
        for (UINT y = 0; y < fh && top + y < canvas_h; ++y) {
            const BYTE *src = fbuf + static_cast<size_t>(y) * fw * 4;
            BYTE *dst = canvas + (static_cast<size_t>(top + y) * canvas_w + left) * 4;
            for (UINT x = 0; x < fw && left + x < canvas_w; ++x) {
                const BYTE sa = src[3];
                if (sa == 255) {
                    dst[0] = src[0]; dst[1] = src[1]; dst[2] = src[2]; dst[3] = 255;
                } else if (sa > 0) {
                    const UINT inv = 255 - sa;
                    dst[0] = static_cast<BYTE>(src[0] + (dst[0] * inv + 127) / 255);
                    dst[1] = static_cast<BYTE>(src[1] + (dst[1] * inv + 127) / 255);
                    dst[2] = static_cast<BYTE>(src[2] + (dst[2] * inv + 127) / 255);
                    dst[3] = static_cast<BYTE>(sa + (dst[3] * inv + 127) / 255);
                }
                src += 4;
                dst += 4;
            }
        }
        free(fbuf);

        BYTE *out_pixels = static_cast<BYTE *>(malloc(frame_bytes));
        if (!out_pixels) break;
        if (out_size.width == canvas_w && out_size.height == canvas_h) {
            memcpy(out_pixels, canvas, frame_bytes);
        } else {
            /* 使用 WIC Bitmap + Scaler 高质量缩放当前合成帧 */
            ComPtr<IWICBitmap> wic_bmp;
            ComPtr<IWICBitmapScaler> scaler;
            HRESULT st = factory->CreateBitmapFromMemory(canvas_w, canvas_h, GUID_WICPixelFormat32bppPBGRA,
                canvas_w * 4, static_cast<UINT>(canvas_bytes), canvas, wic_bmp.put());
            if (SUCCEEDED(st)) st = factory->CreateBitmapScaler(scaler.put());
            if (SUCCEEDED(st)) st = scaler->Initialize(wic_bmp.get(), out_size.width, out_size.height, WICBitmapInterpolationModeLinear);
            if (SUCCEEDED(st)) st = scaler->CopyPixels(nullptr, out_stride, static_cast<UINT>(frame_bytes), out_pixels);
            if (FAILED(st)) {
                free(out_pixels);
                break;
            }
        }

        UINT delay_ms = delay_cs * 10;
        if (delay_ms < 20) delay_ms = 100;
        frames[decoded].pixels = out_pixels;
        frames[decoded].delay_ms = delay_ms;
        ++decoded;

        /* 帧后处理（Disposal） */
        if (disposal == 2) {
            for (UINT y = 0; y < fh && top + y < canvas_h; ++y) {
                BYTE *dst = canvas + (static_cast<size_t>(top + y) * canvas_w + left) * 4;
                const UINT clear_w = (left + fw <= canvas_w) ? fw : (canvas_w - left);
                memset(dst, 0, static_cast<size_t>(clear_w) * 4);
            }
        } else if (disposal == 3) {
            memcpy(canvas, previous, canvas_bytes);
        }
    }

    free(canvas);
    free(previous);

    if (decoded >= 2) {
        free(out->pixels);
        out->width = out_size.width;
        out->height = out_size.height;
        out->stride = out_stride;
        out->source_width = canvas_w;
        out->source_height = canvas_h;
        out->frames = frames;
        out->frame_count = decoded;
        out->pixels = frames[0].pixels;
        out->has_alpha = pixels_have_transparency(frames[0].pixels, out_size.width, out_size.height, out_stride);
    } else {
        for (UINT i = 0; i < decoded; ++i) free(frames[i].pixels);
        free(frames);
    }
}

HRESULT create_wic_factory(ComPtr<IWICImagingFactory> &factory)
{
    return CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
        __uuidof(IWICImagingFactory), factory.put_void());
}

HRESULT decode_image(const wchar_t *path, Bounds limit, as_ql_content *out)
{
    ComPtr<IWICImagingFactory> factory;
    HRESULT status = create_wic_factory(factory);
    if (FAILED(status)) return status;
    ComPtr<IWICBitmapDecoder> decoder;
    status = factory->CreateDecoderFromFilename(path, nullptr, GENERIC_READ,
        WICDecodeMetadataCacheOnDemand, decoder.put());
    if (FAILED(status)) return status;
    status = copy_bitmap(factory.get(), decoder.get(), limit, out);
    if (SUCCEEDED(status)) {
        try_decode_animation(factory.get(), decoder.get(), limit, out);
    }
    return status;
}

HRESULT decode_image_memory(const BYTE *data, size_t size, Bounds limit, as_ql_content *out)
{
    if (!data || !size || size > UINT_MAX) return E_INVALIDARG;
    ComPtr<IWICImagingFactory> factory;
    HRESULT status = create_wic_factory(factory);
    if (FAILED(status)) return status;
    ComPtr<IStream> stream;
    *stream.put() = SHCreateMemStream(data, static_cast<UINT>(size));
    if (!stream.get()) return E_OUTOFMEMORY;
    ComPtr<IWICBitmapDecoder> decoder;
    status = factory->CreateDecoderFromStream(stream.get(), nullptr, WICDecodeMetadataCacheOnDemand, decoder.put());
    if (FAILED(status)) return status;
    status = copy_bitmap(factory.get(), decoder.get(), limit, out);
    if (SUCCEEDED(status)) {
        try_decode_animation(factory.get(), decoder.get(), limit, out);
    }
    return status;
}

/* 提取文件类型描述、默认打开应用名称以及 Shell 缩略图/图标（供信息卡和音频封面使用） */
void populate_shell_metadata(const wchar_t *path, bool directory, bool offline, bool want_thumb, as_ql_content *out)
{
    SHFILEINFOW sfi = {};
    const DWORD attrs = directory ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
    if (SHGetFileInfoW(path, attrs, &sfi, sizeof(sfi), SHGFI_TYPENAME | SHGFI_USEFILEATTRIBUTES) && sfi.szTypeName[0]) {
        lstrcpynW(out->type_name, sfi.szTypeName, ARRAYSIZE(out->type_name));
    }

    if (!directory) {
        const wchar_t *name = wcsrchr(path, L'\\');
        const wchar_t *ext = wcsrchr(name ? name + 1 : path, L'.');
        if (ext && ext[1]) {
            DWORD len = ARRAYSIZE(out->default_app);
            if (FAILED(AssocQueryStringW(ASSOCF_NONE, ASSOCSTR_FRIENDLYAPPNAME, ext, L"open", out->default_app, &len))) {
                out->default_app[0] = L'\0';
            }
        }
    }

    if (!want_thumb) return;

    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool need_uninit = (com == S_OK || com == S_FALSE);
    ComPtr<IShellItemImageFactory> factory;
    if (SUCCEEDED(SHCreateItemFromParsingName(path, nullptr, IID_PPV_ARGS(factory.put())))) {
        HBITMAP hbmp = nullptr;
        const SIZE req = { 256, 256 };
        const int flags = offline ? (SIIGBF_ICONONLY | SIIGBF_BIGGERSIZEOK) : SIIGBF_BIGGERSIZEOK;
        HRESULT hr = factory->GetImage(req, flags, &hbmp);
        if (FAILED(hr) && !offline) {
            hr = factory->GetImage(req, SIIGBF_ICONONLY | SIIGBF_BIGGERSIZEOK, &hbmp);
        }
        if (SUCCEEDED(hr) && hbmp) {
            BITMAP bm = {};
            if (GetObjectW(hbmp, sizeof(bm), &bm) == sizeof(bm) && bm.bmWidth > 0 && bm.bmHeight > 0 &&
                bm.bmWidth <= 1024 && bm.bmHeight <= 1024) {
                const UINT w = static_cast<UINT>(bm.bmWidth);
                const UINT h = static_cast<UINT>(bm.bmHeight);
                const UINT stride = w * 4;
                const size_t total = static_cast<size_t>(stride) * h;
                BYTE *pixels = static_cast<BYTE *>(malloc(total));
                if (pixels) {
                    BITMAPINFO bi = {};
                    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
                    bi.bmiHeader.biWidth = static_cast<LONG>(w);
                    bi.bmiHeader.biHeight = -static_cast<LONG>(h);
                    bi.bmiHeader.biPlanes = 1;
                    bi.bmiHeader.biBitCount = 32;
                    bi.bmiHeader.biCompression = BI_RGB;
                    HDC dc = GetDC(nullptr);
                    if (dc && GetDIBits(dc, hbmp, 0, h, pixels, &bi, DIB_RGB_COLORS)) {
                        bool any_alpha = false;
                        for (size_t i = 3; i < total; i += 4) {
                            if (pixels[i] != 0) { any_alpha = true; break; }
                        }
                        if (!any_alpha) {
                            for (size_t i = 3; i < total; i += 4) pixels[i] = 255;
                        } else {
                            /* 确保 RGB 不超过 Alpha（合法 PBGRA） */
                            for (size_t i = 0; i < total; i += 4) {
                                BYTE a = pixels[i + 3];
                                if (pixels[i] > a) pixels[i] = static_cast<BYTE>((pixels[i] * a + 127) / 255);
                                if (pixels[i + 1] > a) pixels[i + 1] = static_cast<BYTE>((pixels[i + 1] * a + 127) / 255);
                                if (pixels[i + 2] > a) pixels[i + 2] = static_cast<BYTE>((pixels[i + 2] * a + 127) / 255);
                            }
                        }
                        out->thumb_pixels = pixels;
                        out->thumb_width = w;
                        out->thumb_height = h;
                        out->thumb_stride = stride;
                    } else {
                        free(pixels);
                    }
                    if (dc) ReleaseDC(nullptr, dc);
                }
            }
            DeleteObject(hbmp);
        }
    }
    if (need_uninit) CoUninitialize();
}

/* The Zig Windows headers omit Windows.Data.Pdf. These declarations contain
   just the WinRT ABI methods needed by the system decoder, in vtable order. */
struct PdfSize { float width, height; };
struct PdfRect { float x, y, width, height; };
struct PdfDocument;
struct PdfPage;
struct PdfOptions;

struct PdfDocumentOperation : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE put_Completed(IUnknown *) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Completed(IUnknown **) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetResults(PdfDocument **) = 0;
};

struct PdfRenderAction : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE put_Completed(IUnknown *) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Completed(IUnknown **) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetResults() = 0;
};

struct PdfDocumentStatics : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE LoadFromFileAsync(IInspectable *, PdfDocumentOperation **) = 0;
    virtual HRESULT STDMETHODCALLTYPE LoadFromFileWithPasswordAsync(IInspectable *, HSTRING, PdfDocumentOperation **) = 0;
    virtual HRESULT STDMETHODCALLTYPE LoadFromStreamAsync(IInspectable *, PdfDocumentOperation **) = 0;
};

struct PdfDocument : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE GetPage(UINT32, PdfPage **) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_PageCount(UINT32 *) = 0;
};

struct PdfOptions : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_SourceRect(PdfRect *) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_SourceRect(PdfRect) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_DestinationWidth(UINT32 *) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_DestinationWidth(UINT32) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_DestinationHeight(UINT32 *) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_DestinationHeight(UINT32) = 0;
};

struct PdfPage : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE RenderToStreamAsync(IInspectable *, PdfRenderAction **) = 0;
    virtual HRESULT STDMETHODCALLTYPE RenderWithOptionsToStreamAsync(IInspectable *, PdfOptions *, PdfRenderAction **) = 0;
    virtual HRESULT STDMETHODCALLTYPE PreparePageAsync(PdfRenderAction **) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Index(UINT32 *) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Size(PdfSize *) = 0;
};

constexpr GUID kPdfDocumentStatics = { 0x433a0b5f, 0xc007, 0x4788,
    { 0x90, 0xf2, 0x08, 0x14, 0x3d, 0x92, 0x25, 0x99 } };
constexpr GUID kPdfOptions = { 0x3c98056f, 0xb7cf, 0x4c29,
    { 0x9a, 0x04, 0x52, 0xd9, 0x02, 0x67, 0xf4, 0x25 } };
constexpr GUID kRandomAccessStream = { 0x905a0fe1, 0xbc53, 0x11df,
    { 0x8c, 0x49, 0x00, 0x1e, 0x4f, 0xc6, 0x86, 0xda } };

template<typename T>
T resolve(HMODULE module, const char *name)
{
    return module ? reinterpret_cast<T>(reinterpret_cast<void *>(GetProcAddress(module, name))) : nullptr;
}

struct PdfRuntime {
    HMODULE shcore = LoadLibraryExW(L"shcore.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    HMODULE combase = GetModuleHandleW(L"combase.dll");
    decltype(&RoInitialize) initialize = resolve<decltype(initialize)>(combase, "RoInitialize");
    decltype(&RoUninitialize) uninitialize = resolve<decltype(uninitialize)>(combase, "RoUninitialize");
    decltype(&RoGetActivationFactory) get_factory = resolve<decltype(get_factory)>(combase, "RoGetActivationFactory");
    decltype(&WindowsCreateStringReference) make_string =
        resolve<decltype(make_string)>(combase, "WindowsCreateStringReference");
    decltype(&CreateRandomAccessStreamOnFile) file_stream =
        resolve<decltype(file_stream)>(shcore, "CreateRandomAccessStreamOnFile");
    decltype(&CreateRandomAccessStreamOverStream) wrap_stream =
        resolve<decltype(wrap_stream)>(shcore, "CreateRandomAccessStreamOverStream");
    bool initialized = false;

    ~PdfRuntime()
    {
        if (initialized) uninitialize();
        if (shcore) FreeLibrary(shcore);
    }

    template<size_t Size>
    HRESULT factory(const wchar_t (&name)[Size], REFIID iid, void **out) const
    {
        HSTRING name_string = nullptr;
        HSTRING_HEADER header = {};
        HRESULT status = make_string(name, Size - 1, &header, &name_string);
        if (FAILED(status)) return status;
        return get_factory(name_string, iid, out);
    }
};

struct DecodeCancellation {
    as_ql_cancel_fn check;
    void *context;

    bool requested() const { return check && check(context); }
};

HRESULT await_winrt(IInspectable *operation, const DecodeCancellation &cancellation)
{
    ComPtr<IAsyncInfo> async;
    HRESULT status = operation->QueryInterface(__uuidof(IAsyncInfo), async.put_void());
    if (FAILED(status)) return status;

    constexpr ULONGLONG kTimeoutMs = 8000;
    const ULONGLONG start = GetTickCount64();
    AsyncStatus state = Started;
    while ((status = async->get_Status(&state), SUCCEEDED(status)) && state == Started) {
        if (cancellation.requested()) {
            async->Cancel();
            return HRESULT_FROM_WIN32(ERROR_CANCELLED);
        }
        if (GetTickCount64() - start >= kTimeoutMs) {
            async->Cancel();
            return HRESULT_FROM_WIN32(ERROR_TIMEOUT);
        }
        Sleep(10);
    }
    if (FAILED(status)) return status;
    if (state == Completed) return S_OK;
    if (state == Canceled) return HRESULT_FROM_WIN32(ERROR_CANCELLED);
    HRESULT error = E_FAIL;
    status = async->get_ErrorCode(&error);
    return SUCCEEDED(status) && FAILED(error) ? error : E_FAIL;
}

HRESULT decode_pdf(const wchar_t *path, Bounds limit, INT requested_page, as_ql_content *out,
    const DecodeCancellation &cancellation)
{
    if (cancellation.requested()) return HRESULT_FROM_WIN32(ERROR_CANCELLED);
    PdfRuntime runtime;
    if (!runtime.initialize || !runtime.uninitialize || !runtime.get_factory ||
        !runtime.make_string || !runtime.file_stream || !runtime.wrap_stream) return E_NOTIMPL;
    HRESULT status = runtime.initialize(RO_INIT_MULTITHREADED);
    if (FAILED(status)) return status;
    runtime.initialized = true;

    ComPtr<PdfDocumentStatics> factory;
    status = runtime.factory(L"Windows.Data.Pdf.PdfDocument", kPdfDocumentStatics, factory.put_void());
    if (FAILED(status)) return status;

    ComPtr<IInspectable> input;
    status = runtime.file_stream(path, 0, kRandomAccessStream, input.put_void()); /* FileAccessMode.Read */
    if (FAILED(status)) return status;
    if (cancellation.requested()) return HRESULT_FROM_WIN32(ERROR_CANCELLED);
    ComPtr<PdfDocumentOperation> load;
    status = factory->LoadFromStreamAsync(input.get(), load.put());
    if (FAILED(status)) return status;
    status = await_winrt(load.get(), cancellation);
    if (FAILED(status)) return status;
    if (cancellation.requested()) return HRESULT_FROM_WIN32(ERROR_CANCELLED);
    ComPtr<PdfDocument> document;
    status = load->GetResults(document.put());
    if (FAILED(status)) return status;

    UINT32 count = 0;
    status = document->get_PageCount(&count);
    if (FAILED(status)) return status;
    if (!count || count > INT_MAX) return E_INVALIDARG;
    UINT32 index = requested_page > 0 ? static_cast<UINT32>(requested_page) : 0;
    if (index >= count) index = count - 1;
    ComPtr<PdfPage> page;
    status = document->GetPage(index, page.put());
    if (FAILED(status)) return status;
    PdfSize page_size = {};
    status = page->get_Size(&page_size);
    if (FAILED(status)) return status;
    if (!(page_size.width > 0 && page_size.width <= FLT_MAX &&
        page_size.height > 0 && page_size.height <= FLT_MAX)) return E_INVALIDARG;
    const Bounds pixels = fit_bounds(page_size.width, page_size.height, limit, true);

    ComPtr<IActivationFactory> options_factory;
    status = runtime.factory(L"Windows.Data.Pdf.PdfPageRenderOptions",
        __uuidof(IActivationFactory), options_factory.put_void());
    if (FAILED(status)) return status;
    ComPtr<IInspectable> options_instance;
    status = options_factory->ActivateInstance(options_instance.put());
    if (FAILED(status)) return status;
    ComPtr<PdfOptions> options;
    status = options_instance->QueryInterface(kPdfOptions, options.put_void());
    if (FAILED(status)) return status;
    status = options->put_DestinationWidth(pixels.width);
    if (FAILED(status)) return status;
    status = options->put_DestinationHeight(pixels.height);
    if (FAILED(status)) return status;

    ComPtr<IStream> buffer;
    status = CreateStreamOnHGlobal(nullptr, TRUE, buffer.put());
    if (FAILED(status)) return status;
    ComPtr<IInspectable> output;
    status = runtime.wrap_stream(buffer.get(), BSOS_DEFAULT, kRandomAccessStream, output.put_void());
    if (FAILED(status)) return status;
    if (cancellation.requested()) return HRESULT_FROM_WIN32(ERROR_CANCELLED);
    ComPtr<PdfRenderAction> render;
    status = page->RenderWithOptionsToStreamAsync(output.get(), options.get(), render.put());
    if (FAILED(status)) return status;
    status = await_winrt(render.get(), cancellation);
    if (FAILED(status)) return status;
    if (cancellation.requested()) return HRESULT_FROM_WIN32(ERROR_CANCELLED);
    status = render->GetResults();
    if (FAILED(status)) return status;
    LARGE_INTEGER beginning = {};
    status = buffer->Seek(beginning, STREAM_SEEK_SET, nullptr);
    if (FAILED(status)) return status;
    ComPtr<IWICImagingFactory> wic;
    status = create_wic_factory(wic);
    if (FAILED(status)) return status;
    ComPtr<IWICBitmapDecoder> decoder;
    status = wic->CreateDecoderFromStream(buffer.get(), nullptr, WICDecodeMetadataCacheOnDemand, decoder.put());
    if (FAILED(status)) return status;
    status = copy_bitmap(wic.get(), decoder.get(), limit, out);
    if (SUCCEEDED(status)) {
        out->page_index = static_cast<INT>(index);
        out->page_count = static_cast<INT>(count);
        out->has_alpha = FALSE;
    }
    return status;
}

/* Windows' PDF renderer can fault during process teardown when it shares a
   process with a Direct2D HWND render target. Keep it in a windowless helper. */
constexpr wchar_t kPdfWorkerFlag[] = L"--quick-look-pdf-worker";
constexpr UINT32 kWorkerMagic = 0x514c5044; /* QLPD */

struct PdfWorkerPacket {
    UINT32 magic;
    UINT request_width;
    UINT request_height;
    INT requested_page;
    wchar_t path[kMaxWinPathChars];
    LONG ready;
    HRESULT status;
    UINT width;
    UINT height;
    UINT stride;
    UINT pixel_bytes;
    INT page_index;
    INT page_count;
};

struct PdfWorkerMapping {
    HANDLE handle = nullptr;
    PdfWorkerPacket *packet = nullptr;

    ~PdfWorkerMapping()
    {
        if (packet) UnmapViewOfFile(packet);
        if (handle) CloseHandle(handle);
    }
};

DWORD pdf_mapping_size(Bounds limit)
{
    return static_cast<DWORD>(sizeof(PdfWorkerPacket)) + limit.width * limit.height * 4;
}

BYTE *pdf_mapping_pixels(PdfWorkerPacket *packet)
{
    return reinterpret_cast<BYTE *>(packet + 1);
}

bool valid_worker_pixels(Bounds limit, UINT width, UINT height, UINT stride, UINT bytes)
{
    return width && height && width <= limit.width && height <= limit.height &&
        stride == width * 4 && bytes == stride * height;
}

HANDLE launch_pdf_worker(HANDLE mapping)
{
    wchar_t executable[kMaxWinPathChars];
    const DWORD length = GetModuleFileNameW(nullptr, executable, ARRAYSIZE(executable));
    if (!length || length >= ARRAYSIZE(executable)) return nullptr;
    wchar_t command[128];
    if (swprintf(command, ARRAYSIZE(command), L"AquaShell %ls %llu", kPdfWorkerFlag,
            static_cast<unsigned long long>(reinterpret_cast<UINT_PTR>(mapping))) < 0) return nullptr;

    SIZE_T bytes = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &bytes);
    if (!bytes) return nullptr;
    auto *attributes = static_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(HeapAlloc(GetProcessHeap(), 0, bytes));
    if (!attributes) return nullptr;
    PROCESS_INFORMATION process = {};
    if (InitializeProcThreadAttributeList(attributes, 1, 0, &bytes)) {
        if (UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
            &mapping, sizeof(mapping), nullptr, nullptr)) {
            STARTUPINFOEXW startup = {};
            startup.StartupInfo.cb = sizeof(startup);
            startup.lpAttributeList = attributes;
            CreateProcessW(executable, command, nullptr, nullptr, TRUE,
                EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW, nullptr, nullptr,
                &startup.StartupInfo, &process);
        }
        DeleteProcThreadAttributeList(attributes);
    }
    HeapFree(GetProcessHeap(), 0, attributes);
    if (process.hThread) CloseHandle(process.hThread);
    return process.hProcess;
}

HRESULT wait_pdf_worker(HANDLE process, const DecodeCancellation &cancellation)
{
    constexpr ULONGLONG kWorkerTimeoutMs = 20000;
    const ULONGLONG start = GetTickCount64();
    for (;;) {
        const DWORD wait = WaitForSingleObject(process, 15);
        if (wait == WAIT_OBJECT_0) {
            if (cancellation.requested()) return HRESULT_FROM_WIN32(ERROR_CANCELLED);
            DWORD exit_code = 0;
            return GetExitCodeProcess(process, &exit_code) && exit_code == 0 ? S_OK : E_FAIL;
        }
        if (wait != WAIT_TIMEOUT) return E_FAIL;
        DWORD abort_code = ERROR_SUCCESS;
        if (cancellation.requested()) abort_code = ERROR_CANCELLED;
        else if (GetTickCount64() - start >= kWorkerTimeoutMs) abort_code = ERROR_TIMEOUT;
        if (abort_code != ERROR_SUCCESS) {
            TerminateProcess(process, abort_code);
            WaitForSingleObject(process, 250);
            return HRESULT_FROM_WIN32(abort_code);
        }
    }
}

HRESULT decode_pdf_for_panel(const wchar_t *path, Bounds limit, INT requested_page, as_ql_content *out,
    const DecodeCancellation &cancellation)
{
    if (cancellation.requested()) return HRESULT_FROM_WIN32(ERROR_CANCELLED);
    const size_t path_chars = wcslen(path);
    if (path_chars >= kMaxWinPathChars) return HRESULT_FROM_WIN32(ERROR_FILENAME_EXCED_RANGE);

    PdfWorkerMapping mapping;
    SECURITY_ATTRIBUTES security = { sizeof(security), nullptr, TRUE };
    const DWORD mapping_size = pdf_mapping_size(limit);
    mapping.handle = CreateFileMappingW(INVALID_HANDLE_VALUE, &security, PAGE_READWRITE, 0, mapping_size, nullptr);
    if (!mapping.handle) return HRESULT_FROM_WIN32(GetLastError());
    mapping.packet = static_cast<PdfWorkerPacket *>(MapViewOfFile(mapping.handle, FILE_MAP_WRITE, 0, 0, mapping_size));
    if (!mapping.packet) return HRESULT_FROM_WIN32(GetLastError());
    PdfWorkerPacket *packet = mapping.packet;
    packet->magic = kWorkerMagic;
    packet->request_width = limit.width;
    packet->request_height = limit.height;
    packet->requested_page = requested_page;
    memcpy(packet->path, path, (path_chars + 1) * sizeof(wchar_t));

    if (cancellation.requested()) return HRESULT_FROM_WIN32(ERROR_CANCELLED);
    HANDLE process = launch_pdf_worker(mapping.handle);
    if (!process) return E_FAIL;
    const HRESULT wait = wait_pdf_worker(process, cancellation);
    CloseHandle(process);
    if (FAILED(wait)) return wait;
    if (InterlockedCompareExchange(&packet->ready, 0, 0) != 1 || packet->magic != kWorkerMagic) return E_FAIL;
    if (FAILED(packet->status)) return packet->status;
    if (packet->status != S_OK ||
        !valid_worker_pixels(limit, packet->width, packet->height, packet->stride, packet->pixel_bytes) ||
        packet->page_index < 0 || packet->page_index >= packet->page_count) return E_FAIL;

    BYTE *pixels = static_cast<BYTE *>(malloc(packet->pixel_bytes));
    if (!pixels) return E_OUTOFMEMORY;
    memcpy(pixels, pdf_mapping_pixels(packet), packet->pixel_bytes);
    out->width = packet->width;
    out->height = packet->height;
    out->stride = packet->stride;
    out->pixels = pixels;
    out->page_index = packet->page_index;
    out->page_count = packet->page_count;
    out->has_alpha = FALSE;
    return S_OK;
}

int render_pdf_worker(HANDLE inherited_mapping)
{
    PdfWorkerMapping mapping;
    mapping.handle = inherited_mapping;
    const auto *header = static_cast<const PdfWorkerPacket *>(
        MapViewOfFile(mapping.handle, FILE_MAP_READ, 0, 0, sizeof(PdfWorkerPacket)));
    if (!header) return ERROR_BAD_ARGUMENTS;
    const Bounds limit = { header->request_width, header->request_height };
    const bool valid_header = header->magic == kWorkerMagic && limit.width && limit.height &&
        limit.width <= kMaxPreviewSide && limit.height <= kMaxPreviewSide;
    UnmapViewOfFile(header);
    if (!valid_header) return ERROR_BAD_ARGUMENTS;
    mapping.packet = static_cast<PdfWorkerPacket *>(
        MapViewOfFile(mapping.handle, FILE_MAP_WRITE, 0, 0, pdf_mapping_size(limit)));
    if (!mapping.packet) return ERROR_BAD_ARGUMENTS;
    PdfWorkerPacket *packet = mapping.packet;
    if (!packet->path[0] || !wmemchr(packet->path, L'\0', kMaxWinPathChars)) return ERROR_BAD_ARGUMENTS;

    WIN32_FILE_ATTRIBUTE_DATA attributes = {};
    HRESULT status = E_ACCESSDENIED;
    as_ql_content decoded = {};
    if (GetFileAttributesExW(packet->path, GetFileExInfoStandard, &attributes) &&
        !(attributes.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY |
            FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS))) {
        const uint64_t bytes = (static_cast<uint64_t>(attributes.nFileSizeHigh) << 32) | attributes.nFileSizeLow;
        if (bytes <= kMaxPdfBytes) {
            status = decode_pdf(packet->path, limit, packet->requested_page, &decoded, {});
        }
    }
    if (SUCCEEDED(status)) {
        const UINT bytes = decoded.stride * decoded.height;
        if (!decoded.pixels || !valid_worker_pixels(limit, decoded.width, decoded.height, decoded.stride, bytes)) {
            status = E_FAIL;
        } else {
            packet->width = decoded.width;
            packet->height = decoded.height;
            packet->stride = decoded.stride;
            packet->pixel_bytes = bytes;
            packet->page_index = decoded.page_index;
            packet->page_count = decoded.page_count;
            memcpy(pdf_mapping_pixels(packet), decoded.pixels, bytes);
        }
    }
    as_ql_content_free(&decoded);
    packet->status = status;
    InterlockedExchange(&packet->ready, 1);
    return ERROR_SUCCESS;
}

as_ql_kind kind_for_path(const wchar_t *path)
{
    if (!path || !*path) return AS_QL_INFO;
    const wchar_t *slash = wcsrchr(path, L'\\');
    const wchar_t *fslash = wcsrchr(path, L'/');
    const wchar_t *name = path;
    if (slash && slash + 1 > name) name = slash + 1;
    if (fslash && fslash + 1 > name) name = fslash + 1;

    const wchar_t *extension = wcsrchr(name, L'.');
    if (!extension || extension == name) {
        /* 常见无扩展名纯文本文件 */
        static const wchar_t *const plain_names[] = {
            L"README", L"LICENSE", L"COPYING", L"MAKEFILE", L"DOCKERFILE",
            L"CHANGELOG", L"AUTHORS", L"NOTICE", L"GEMFILE", L"PROCFILE",
            L".gitignore", L".gitattributes", L".editorconfig", L".env",
        };
        for (const wchar_t *candidate : plain_names) {
            if (_wcsicmp(name, candidate) == 0) return AS_QL_TEXT;
        }
        return AS_QL_INFO;
    }

    if (_wcsicmp(extension, L".pdf") == 0) return AS_QL_PDF;
    if (_wcsicmp(extension, L".zip") == 0) return AS_QL_ARCHIVE;

    static const wchar_t *const font_extensions[] = { L".ttf", L".otf", L".ttc" };
    for (const wchar_t *candidate : font_extensions) {
        if (_wcsicmp(extension, candidate) == 0) return AS_QL_FONT;
    }

    static const wchar_t *const audio_extensions[] = {
        L".mp3", L".wav", L".flac", L".m4a", L".aac", L".ogg", L".wma", L".opus",
    };
    for (const wchar_t *candidate : audio_extensions) {
        if (_wcsicmp(extension, candidate) == 0) return AS_QL_AUDIO;
    }

    static const wchar_t *const video_extensions[] = {
        L".mp4", L".mkv", L".mov", L".avi", L".wmv", L".webm", L".m4v",
    };
    for (const wchar_t *candidate : video_extensions) {
        if (_wcsicmp(extension, candidate) == 0) return AS_QL_VIDEO;
    }

    static const wchar_t *const image_extensions[] = {
        L".jpg", L".jpeg", L".jpe", L".jfif", L".png", L".bmp", L".dib",
        L".gif", L".tif", L".tiff", L".ico", L".webp", L".heic", L".heif", L".avif", L".jxr",
    };
    for (const wchar_t *candidate : image_extensions) {
        if (_wcsicmp(extension, candidate) == 0) return AS_QL_IMAGE;
    }

    static const wchar_t *const text_extensions[] = {
        L".txt", L".text", L".md", L".markdown", L".log", L".ini", L".cfg", L".conf",
        L".json", L".jsonl", L".jsonc", L".csv", L".tsv", L".xml", L".yaml", L".yml", L".toml",
        L".c", L".h", L".cpp", L".hpp", L".cc", L".cxx", L".inl", L".cs", L".java", L".kt", L".rs",
        L".zig", L".go", L".py", L".pyw", L".rb", L".php", L".js", L".mjs", L".cjs", L".jsx", L".ts",
        L".tsx", L".vue", L".html", L".htm", L".svg", L".xaml", L".csproj", L".css", L".scss", L".less",
        L".sql", L".sh", L".bash", L".zsh", L".ps1", L".psm1", L".bat", L".cmd", L".reg", L".srt", L".vtt",
    };
    for (const wchar_t *candidate : text_extensions) {
        if (_wcsicmp(extension, candidate) == 0) return AS_QL_TEXT;
    }
    return AS_QL_INFO;
}

DWORD utf8_prefix_size(const BYTE *bytes, DWORD count)
{
    if (!count) return 0;
    DWORD lead = count - 1;
    while (lead > 0 && (bytes[lead] & 0xc0) == 0x80 && count - lead <= 4) --lead;
    const BYTE value = bytes[lead];
    const DWORD length = value >= 0xf0 && value <= 0xf4 ? 4 :
        value >= 0xe0 && value <= 0xef ? 3 : value >= 0xc2 && value <= 0xdf ? 2 : 1;
    return count - lead < length ? lead : count;
}

bool is_preview_text(const wchar_t *text, size_t length)
{
    for (size_t i = 0; i < length; ++i) {
        const wchar_t ch = text[i];
        if (ch < L' ' && ch != L'\t' && ch != L'\r' && ch != L'\n' && ch != L'\f') {
            return false;
        }
    }
    return true;
}

bool decode_text_bytes(const BYTE *bytes, DWORD count, bool truncated, const wchar_t *path_hint, as_ql_content *out)
{
    out->truncated = truncated ? TRUE : FALSE;
    const bool utf16le = count >= 2 && bytes[0] == 0xff && bytes[1] == 0xfe;
    const bool utf16be = count >= 2 && bytes[0] == 0xfe && bytes[1] == 0xff;
    const bool utf8_bom = count >= 3 && bytes[0] == 0xef && bytes[1] == 0xbb && bytes[2] == 0xbf;
    wchar_t *text = static_cast<wchar_t *>(malloc((count + 1) * sizeof(wchar_t)));
    if (!text) return false;
    size_t length = 0;
    bool valid = true;
    if (utf16le || utf16be) {
        valid = truncated || (count % 2) == 0;
        for (DWORD i = 2; i + 1 < count; i += 2) {
            const BYTE upper = bytes[utf16le ? i + 1 : i];
            const BYTE lower = bytes[utf16le ? i : i + 1];
            text[length++] = static_cast<wchar_t>((upper << 8) | lower);
        }
        if (truncated && length && text[length - 1] >= 0xd800 && text[length - 1] <= 0xdbff) --length;
    } else {
        const DWORD offset = utf8_bom ? 3 : 0;
        DWORD source_bytes = count - offset;
        if (truncated) source_bytes = utf8_prefix_size(bytes + offset, source_bytes);
        if (source_bytes) {
            int chars = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
                reinterpret_cast<const char *>(bytes + offset), source_bytes, text, count);
            if (!chars && !utf8_bom) {
                chars = MultiByteToWideChar(CP_ACP, 0, reinterpret_cast<const char *>(bytes),
                    count, text, count);
            }
            valid = chars > 0;
            length = static_cast<size_t>(chars);
        }
    }
    if (!valid || !is_preview_text(text, length)) {
        free(text);
        return false;
    }
    text[length] = L'\0';
    out->text = text;
    wchar_t delim = L',';
    if (as_ql_detect_text_view(path_hint, nullptr, &delim) == AS_QL_TEXT_TABLE) {
        out->is_table = TRUE;
        out->table_delimiter = delim;
    }
    return true;
}

bool decode_text(const wchar_t *path, as_ql_content *out)
{
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    BYTE *bytes = static_cast<BYTE *>(malloc(kMaxTextBytes + 1));
    if (!bytes) {
        CloseHandle(file);
        return false;
    }
    DWORD count = 0;
    const BOOL read = ReadFile(file, bytes, kMaxTextBytes + 1, &count, nullptr);
    CloseHandle(file);
    if (!read) {
        free(bytes);
        return false;
    }
    const bool truncated = count > kMaxTextBytes;
    if (truncated) count = kMaxTextBytes;
    const bool ok = decode_text_bytes(bytes, count, truncated, path, out);
    free(bytes);
    return ok;
}

bool decode_font(const wchar_t *path, as_ql_content *out)
{
    if (out->file_size == 0 || out->file_size > kMaxFontBytes) return false;
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    const DWORD size = static_cast<DWORD>(out->file_size);
    BYTE *buf = static_cast<BYTE *>(malloc(size));
    if (!buf) {
        CloseHandle(file);
        return false;
    }
    DWORD read_count = 0;
    const BOOL ok = ReadFile(file, buf, size, &read_count, nullptr) && read_count == size;
    CloseHandle(file);
    if (!ok) {
        free(buf);
        return false;
    }

    if (!as_ql_extract_font_family(buf, size, out->font_family, ARRAYSIZE(out->font_family))) {
        /* 无法读取字族表时回退为无扩展名文件名 */
        const wchar_t *name = wcsrchr(path, L'\\');
        name = name ? name + 1 : path;
        lstrcpynW(out->font_family, name, ARRAYSIZE(out->font_family));
        wchar_t *dot = wcsrchr(out->font_family, L'.');
        if (dot) *dot = L'\0';
    }
    out->font_bytes = buf;
    out->font_size = size;
    return true;
}

int compare_directory_items(const void *left, const void *right)
{
    const auto *a = static_cast<const as_ql_directory_item *>(left);
    const auto *b = static_cast<const as_ql_directory_item *>(right);
    if (a->directory != b->directory) return a->directory ? -1 : 1;
    const int natural = StrCmpLogicalW(a->name, b->name);
    return natural ? natural : wcscmp(a->name, b->name);
}

HRESULT decode_directory(const wchar_t *path, as_ql_content *out, const DecodeCancellation &cancellation)
{
    if (cancellation.requested()) return HRESULT_FROM_WIN32(ERROR_CANCELLED);
    const size_t length = wcslen(path);
    if (length >= kMaxWinPathChars - 2) return HRESULT_FROM_WIN32(ERROR_FILENAME_EXCED_RANGE);
    auto *search = static_cast<wchar_t *>(malloc((length + 3) * sizeof(wchar_t)));
    if (!search) return E_OUTOFMEMORY;
    wmemcpy(search, path, length);
    size_t end = length;
    if (search[end - 1] != L'\\' && search[end - 1] != L'/') search[end++] = L'\\';
    search[end++] = L'*';
    search[end] = L'\0';

    WIN32_FIND_DATAW entry = {};
    HANDLE enumeration = FindFirstFileExW(search, FindExInfoBasic, &entry, FindExSearchNameMatch, nullptr, 0);
    const DWORD first_error = enumeration == INVALID_HANDLE_VALUE ? GetLastError() : ERROR_SUCCESS;
    free(search);
    if (enumeration == INVALID_HANDLE_VALUE) {
        return first_error == ERROR_FILE_NOT_FOUND || first_error == ERROR_NO_MORE_FILES ?
            S_OK : HRESULT_FROM_WIN32(first_error);
    }

    HRESULT status = S_OK;
    do {
        if (cancellation.requested()) {
            status = HRESULT_FROM_WIN32(ERROR_CANCELLED);
            break;
        }
        if (wcscmp(entry.cFileName, L".") == 0 || wcscmp(entry.cFileName, L"..") == 0) continue;
        if (out->item_count == kMaxDirectoryItems) {
            out->truncated = TRUE;
            break;
        }
        if (!out->items) {
            out->items = static_cast<as_ql_directory_item *>(calloc(kMaxDirectoryItems, sizeof(*out->items)));
            if (!out->items) {
                status = E_OUTOFMEMORY;
                break;
            }
        }

        as_ql_directory_item *item = &out->items[out->item_count++];
        lstrcpynW(item->name, entry.cFileName, ARRAYSIZE(item->name));
        item->directory = (entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        item->can_preview = TRUE;
        item->file_size = item->directory ? 0 :
            (static_cast<uint64_t>(entry.nFileSizeHigh) << 32) | entry.nFileSizeLow;
        item->compressed_size = 0;
        item->modified = entry.ftLastWriteTime;
        if (item->directory) out->dir_folder_count++;
        else {
            out->dir_file_count++;
            out->total_dir_bytes += item->file_size;
        }
    } while (FindNextFileW(enumeration, &entry));

    if (SUCCEEDED(status) && !out->truncated) {
        const DWORD next_error = GetLastError();
        if (next_error != ERROR_NO_MORE_FILES) status = HRESULT_FROM_WIN32(next_error);
    }
    FindClose(enumeration);
    if (FAILED(status)) {
        free(out->items);
        out->items = nullptr;
        out->item_count = 0;
    } else if (out->item_count > 1) {
        qsort(out->items, out->item_count, sizeof(*out->items), compare_directory_items);
    }
    return status;
}

/* Read ZIP metadata by the PKWARE APPNOTE, sections 4.3.12–4.3.16. */
constexpr DWORD kZipEndSize = 22;
constexpr DWORD kZipHeaderSize = 46;
constexpr uint32_t kZipEnd = 0x06054b50;
constexpr uint32_t kZip64Locator = 0x07064b50;
constexpr uint32_t kZip64End = 0x06064b50;
constexpr uint32_t kZipHeader = 0x02014b50;
constexpr uint32_t kZipDirectorySignature = 0x05054b50;

uint16_t zip_u16(const BYTE *p)
{
    return static_cast<uint16_t>(p[0] | (p[1] << 8));
}

uint32_t zip_u32(const BYTE *p)
{
    return zip_u16(p) | (static_cast<uint32_t>(zip_u16(p + 2)) << 16);
}

uint64_t zip_u64(const BYTE *p)
{
    return zip_u32(p) | (static_cast<uint64_t>(zip_u32(p + 4)) << 32);
}

struct ZipReader {
    HANDLE file = INVALID_HANDLE_VALUE;
    uint64_t size = 0;

    ~ZipReader() { if (file != INVALID_HANDLE_VALUE) CloseHandle(file); }

    bool read(uint64_t offset, void *buffer, DWORD count) const
    {
        if (offset > size || count > size - offset) return false;
        LARGE_INTEGER position = {};
        position.QuadPart = static_cast<LONGLONG>(offset);
        DWORD read_count = 0;
        return SetFilePointerEx(file, position, nullptr, FILE_BEGIN) &&
            ReadFile(file, buffer, count, &read_count, nullptr) && read_count == count;
    }
};

struct ZipDirectory {
    uint64_t offset;
    uint64_t size;
    uint64_t count;
};

bool valid_zip_directory(const ZipReader &zip, const ZipDirectory &directory, uint64_t end)
{
    if (directory.offset > end || directory.size > end - directory.offset ||
        directory.count > directory.size / kZipHeaderSize) return false;
    const uint64_t directory_end = directory.offset + directory.size;
    if (directory_end != end) {
        BYTE signature[6];
        const uint64_t gap = end - directory_end;
        if (gap < sizeof(signature) || !zip.read(directory_end, signature, sizeof(signature)) ||
            zip_u32(signature) != kZipDirectorySignature || zip_u16(signature + 4) != gap - sizeof(signature)) {
            return false;
        }
    }
    BYTE signature[4];
    return !directory.count ||
        (zip.read(directory.offset, signature, sizeof(signature)) && zip_u32(signature) == kZipHeader);
}

bool read_zip_directory_end(const ZipReader &zip, const BYTE *end, uint64_t end_offset, ZipDirectory *directory)
{
    if (!zip_u16(end + 4) && !zip_u16(end + 6) && zip_u16(end + 8) == zip_u16(end + 10)) {
        *directory = { zip_u32(end + 16), zip_u32(end + 12), zip_u16(end + 10) };
        if (valid_zip_directory(zip, *directory, end_offset)) return true;
    }

    BYTE locator[20];
    if (end_offset < sizeof(locator)) return false;
    const uint64_t locator_offset = end_offset - sizeof(locator);
    if (!zip.read(locator_offset, locator, sizeof(locator)) || zip_u32(locator) != kZip64Locator ||
        zip_u32(locator + 4) != 0 || zip_u32(locator + 16) != 1) return false;
    const uint64_t record_offset = zip_u64(locator + 8);
    BYTE record[56];
    if (record_offset > locator_offset || sizeof(record) > locator_offset - record_offset ||
        !zip.read(record_offset, record, sizeof(record)) || zip_u32(record) != kZip64End ||
        zip_u64(record + 4) != locator_offset - record_offset - 12 ||
        zip_u32(record + 16) != 0 || zip_u32(record + 20) != 0 ||
        zip_u64(record + 24) != zip_u64(record + 32)) return false;
    *directory = { zip_u64(record + 48), zip_u64(record + 40), zip_u64(record + 32) };
    return valid_zip_directory(zip, *directory, record_offset);
}

bool find_zip_directory(const ZipReader &zip, BYTE *scratch, ZipDirectory *directory)
{
    if (zip.size < kZipEndSize) return false;
    constexpr DWORD kSearchBytes = kZipEndSize + UINT16_MAX;
    const DWORD bytes = zip.size < kSearchBytes ? static_cast<DWORD>(zip.size) : kSearchBytes;
    const uint64_t offset = zip.size - bytes;
    if (!zip.read(offset, scratch, bytes)) return false;
    for (DWORD i = bytes - kZipEndSize + 1; i-- > 0;) {
        const BYTE *candidate = scratch + i;
        if (zip_u32(candidate) == kZipEnd && zip_u16(candidate + 20) == bytes - i - kZipEndSize &&
            read_zip_directory_end(zip, candidate, offset + i, directory)) return true;
    }
    return false;
}

uint32_t zip_name_crc(const BYTE *name, UINT count)
{
    uint32_t crc = UINT32_MAX;
    for (UINT i = 0; i < count; ++i) {
        crc ^= name[i];
        for (UINT bit = 0; bit < 8; ++bit) crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320u : 0u);
    }
    return ~crc;
}

void set_zip_item_name(as_ql_directory_item *item, const BYTE *bytes, UINT count, UINT codepage, wchar_t *scratch)
{
    const int chars = MultiByteToWideChar(codepage, MB_ERR_INVALID_CHARS,
        reinterpret_cast<const char *>(bytes), count, scratch, UINT16_MAX);
    if (!chars) {
        lstrcpynW(item->name, L"无法识别的文件名", ARRAYSIZE(item->name));
        return;
    }
    size_t length = chars;
    while (item->directory && length > 1 && (scratch[length - 1] == L'/' || scratch[length - 1] == L'\\')) --length;
    const bool shorten = length >= ARRAYSIZE(item->name);
    if (shorten) {
        length = ARRAYSIZE(item->name) - 2;
        if (scratch[length - 1] >= 0xd800 && scratch[length - 1] <= 0xdbff) --length;
    }
    for (size_t i = 0; i < length; ++i) item->name[i] = scratch[i] < L' ' ? L'\ufffd' : scratch[i];
    if (shorten) item->name[length++] = L'\u2026';
    item->name[length] = L'\0';
}

bool read_zip_item(const ZipReader &zip, uint64_t end, uint64_t *cursor, BYTE *fields,
    wchar_t *name_scratch, as_ql_directory_item *item)
{
    BYTE header[kZipHeaderSize];
    if (*cursor > end || end - *cursor < sizeof(header) ||
        !zip.read(*cursor, header, sizeof(header)) || zip_u32(header) != kZipHeader) return false;
    *cursor += sizeof(header);
    const UINT filename_size = zip_u16(header + 28);
    UINT extra_size = zip_u16(header + 30);
    const UINT comment_size = zip_u16(header + 32);
    if (!filename_size || filename_size + extra_size + comment_size > end - *cursor ||
        !zip.read(*cursor, fields, filename_size + extra_size)) return false;
    *cursor += filename_size + extra_size + comment_size;

    const BYTE *filename = fields;
    UINT name_size = filename_size;
    const uint16_t flags = zip_u16(header + 8);
    const uint16_t method = zip_u16(header + 10);
    UINT codepage = (flags & (1u << 11)) ? CP_UTF8 : 437;
    const uint32_t size = zip_u32(header + 24);
    const uint32_t comp = zip_u32(header + 20);
    uint64_t file_size = size;
    uint64_t comp_size = comp;
    bool has_size = size != UINT32_MAX;
    bool has_comp = comp != UINT32_MAX;
    for (const BYTE *extra = fields + filename_size; extra_size >= 4;) {
        const uint16_t tag = zip_u16(extra);
        const UINT block_size = zip_u16(extra + 2);
        if (block_size > extra_size - 4) break;
        const BYTE *block = extra + 4;
        if (tag == 0x0001) {
            UINT off = 0;
            if (!has_size && block_size >= off + 8) {
                file_size = zip_u64(block + off);
                has_size = true;
                off += 8;
            }
            if (!has_comp && block_size >= off + 8) {
                comp_size = zip_u64(block + off);
                has_comp = true;
            }
        } else if (tag == 0x7075 && codepage != CP_UTF8 && block_size > 5 &&
            block[0] == 1 && zip_u32(block + 1) == zip_name_crc(fields, filename_size)) {
            filename = block + 5;
            name_size = block_size - 5;
            codepage = CP_UTF8;
        }
        extra += block_size + 4;
        extra_size -= block_size + 4;
    }

    const BYTE last = fields[filename_size - 1];
    const uint32_t attributes = zip_u32(header + 38);
    const BYTE creator = header[5];
    const bool unix_directory = (creator == 3 || creator == 19) && ((attributes >> 16) & 0170000) == 0040000;
    item->directory = last == '/' || last == '\\' || (attributes & FILE_ATTRIBUTE_DIRECTORY) || unix_directory;
    item->file_size = item->directory || !has_size ? 0 : file_size;
    item->compressed_size = item->directory || !has_comp ? 0 : comp_size;
    item->modified = {};
    FILETIME local_time;
    if (DosDateTimeToFileTime(zip_u16(header + 14), zip_u16(header + 12), &local_time)) {
        LocalFileTimeToFileTime(&local_time, &item->modified);
    }
    set_zip_item_name(item, filename, name_size, codepage, name_scratch);
    const as_ql_kind entry_kind = kind_for_path(item->name);
    item->can_preview = !item->directory && !(flags & 1) && (method == 0 || method == 8) &&
        has_size && file_size <= kMaxZipPreviewBytes &&
        (entry_kind == AS_QL_TEXT || entry_kind == AS_QL_IMAGE);
    return true;
}

HRESULT decode_zip(const wchar_t *path, as_ql_content *out, const DecodeCancellation &cancellation)
{
    if (cancellation.requested()) return HRESULT_FROM_WIN32(ERROR_CANCELLED);
    ZipReader zip;
    zip.file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (zip.file == INVALID_HANDLE_VALUE) return HRESULT_FROM_WIN32(GetLastError());
    LARGE_INTEGER size = {};
    if (!GetFileSizeEx(zip.file, &size)) return HRESULT_FROM_WIN32(GetLastError());
    zip.size = size.QuadPart;

    constexpr size_t kFieldBytes = 2 * UINT16_MAX;
    auto *fields = static_cast<BYTE *>(malloc(kFieldBytes));
    if (!fields) return E_OUTOFMEMORY;
    ZipDirectory directory = {};
    HRESULT status = E_FAIL;
    if (find_zip_directory(zip, fields, &directory)) {
        const UINT count = directory.count > kMaxDirectoryItems ? kMaxDirectoryItems : static_cast<UINT>(directory.count);
        status = S_OK;
        if (count) {
            auto *name = static_cast<wchar_t *>(malloc(UINT16_MAX * sizeof(wchar_t)));
            auto *items = static_cast<as_ql_directory_item *>(calloc(count, sizeof(*out->items)));
            if (!name || !items) status = E_OUTOFMEMORY;
            uint64_t cursor = directory.offset;
            for (UINT i = 0; SUCCEEDED(status) && i < count; ++i) {
                if (cancellation.requested()) status = HRESULT_FROM_WIN32(ERROR_CANCELLED);
                else if (!read_zip_item(zip, directory.offset + directory.size, &cursor, fields, name, &items[i])) status = E_FAIL;
                else {
                    if (items[i].directory) out->dir_folder_count++;
                    else {
                        out->dir_file_count++;
                        out->total_dir_bytes += items[i].file_size;
                    }
                }
            }
            free(name);
            if (SUCCEEDED(status)) {
                qsort(items, count, sizeof(*items), compare_directory_items);
                out->items = items;
                out->item_count = count;
                out->truncated = directory.count > count;
            } else {
                free(items);
            }
        }
    }
    free(fields);
    return status;
}

#include "quick_look_office.inl"

} // namespace

as_ql_kind as_ql_classify_path(const wchar_t *path)
{
    return kind_for_path(path);
}

BOOL as_ql_decode(const wchar_t *path, UINT width, UINT height, INT page_index, as_ql_content *out)
{
    return as_ql_decode_cancellable(path, width, height, page_index, out, nullptr, nullptr);
}

static BOOL decode_content(const wchar_t *path, UINT width, UINT height, INT page_index,
    as_ql_content *out, const DecodeCancellation &cancellation, bool isolate_pdf)
{
    if (!out) return FALSE;
    *out = {};
    WIN32_FILE_ATTRIBUTE_DATA attributes = {};
    if (!path || !*path || !GetFileAttributesExW(path, GetFileExInfoStandard, &attributes)) return FALSE;

    out->directory = (attributes.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    out->file_size = out->directory ? 0 :
        (static_cast<uint64_t>(attributes.nFileSizeHigh) << 32) | attributes.nFileSizeLow;
    out->created = attributes.ftCreationTime;
    out->modified = attributes.ftLastWriteTime;
    const bool offline = (attributes.dwFileAttributes &
        (FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS)) != 0;

    if (offline) {
        populate_shell_metadata(path, out->directory != FALSE, true, true, out);
        out->message = out->directory ? L"文件夹尚未下载到本机" : L"文件尚未下载到本机";
        return TRUE;
    }
    if (out->directory) {
        populate_shell_metadata(path, true, false, false, out);
        const HRESULT status = decode_directory(path, out, cancellation);
        if (status == HRESULT_FROM_WIN32(ERROR_CANCELLED)) {
            as_ql_content_free(out);
            return FALSE;
        }
        if (SUCCEEDED(status)) out->kind = AS_QL_DIRECTORY;
        else if (status == HRESULT_FROM_WIN32(ERROR_ACCESS_DENIED)) out->message = L"没有权限读取此文件夹";
        else out->message = L"无法读取此文件夹的内容";
        return TRUE;
    }

    const Bounds limit = {
        width ? (width < kMaxPreviewSide ? width : kMaxPreviewSide) : kMaxPreviewSide,
        height ? (height < kMaxPreviewSide ? height : kMaxPreviewSide) : kMaxPreviewSide,
    };
    const as_ql_kind kind = kind_for_path(path);
    const OfficeFormat office = office_format(path);
    const bool needs_thumb = (kind == AS_QL_INFO && office == OfficeFormat::none) ||
        kind == AS_QL_AUDIO || kind == AS_QL_VIDEO;
    populate_shell_metadata(path, false, false, needs_thumb, out);

    if (office != OfficeFormat::none) {
        out->prefer_shell_preview = (out->file_size > 0) ? TRUE : FALSE;
        const HRESULT status = decode_office(path, office, limit, out, cancellation);
        if (status == HRESULT_FROM_WIN32(ERROR_CANCELLED)) {
            as_ql_content_free(out);
            return FALSE;
        }
        if (status == S_OK) {
            if (out->kind != AS_QL_IMAGE) {
                out->kind = AS_QL_TEXT;
                if (office == OfficeFormat::sheets) {
                    out->is_table = TRUE;
                    out->table_delimiter = L'\t';
                }
            }
        } else {
            populate_shell_metadata(path, false, false, true, out);
            if (status == S_FALSE) out->message = (out->file_size == 0) ? L"此文档为空白文档" : L"文档里没有可显示的文字";
            else if (status == HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED)) out->message = L"旧版 Office 文档将优先使用系统预览器或默认应用打开";
            else if (status == HRESULT_FROM_WIN32(ERROR_FILE_ENCRYPTED)) out->message = L"文档受密码保护，请用默认应用打开";
            else if (status == HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE)) out->message = L"文档较大，请用默认应用打开";
            else out->message = L"无法读取文档内容，请用默认应用打开";
        }
        return TRUE;
    }

    if (kind == AS_QL_AUDIO || kind == AS_QL_VIDEO) {
        out->kind = kind;
        return TRUE;
    }

    if (kind == AS_QL_FONT) {
        if (decode_font(path, out)) out->kind = AS_QL_FONT;
        else {
            populate_shell_metadata(path, false, false, true, out);
            out->message = L"无法读取字体文件，请用默认应用打开";
        }
        return TRUE;
    }

    if (kind == AS_QL_ARCHIVE) {
        const HRESULT status = decode_zip(path, out, cancellation);
        if (status == HRESULT_FROM_WIN32(ERROR_CANCELLED)) {
            as_ql_content_free(out);
            return FALSE;
        }
        if (SUCCEEDED(status)) out->kind = AS_QL_ARCHIVE;
        else {
            populate_shell_metadata(path, false, false, true, out);
            out->message = L"无法读取 ZIP 的内容，请用默认应用打开";
        }
    } else if (kind == AS_QL_TEXT) {
        if (decode_text(path, out)) out->kind = AS_QL_TEXT;
        else {
            populate_shell_metadata(path, false, false, true, out);
            out->message = L"无法读取文本预览";
        }
    } else if (kind == AS_QL_IMAGE || kind == AS_QL_PDF) {
        if (out->file_size > (kind == AS_QL_IMAGE ? kMaxImageBytes : kMaxPdfBytes)) {
            populate_shell_metadata(path, false, false, true, out);
            out->message = L"文件较大，请用默认应用打开";
            return TRUE;
        }
        HRESULT status = E_FAIL;
        if (kind == AS_QL_PDF) {
            status = isolate_pdf ? decode_pdf_for_panel(path, limit, page_index, out, cancellation) :
                decode_pdf(path, limit, page_index, out, cancellation);
            if (cancellation.check && status == HRESULT_FROM_WIN32(ERROR_CANCELLED)) {
                as_ql_content_free(out);
                return FALSE;
            }
        } else {
            status = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            const bool need_uninit = (status == S_OK || status == S_FALSE);
            if (SUCCEEDED(status) || status == RPC_E_CHANGED_MODE) {
                status = decode_image(path, limit, out);
                if (need_uninit) CoUninitialize();
            }
        }
        if (SUCCEEDED(status)) out->kind = kind;
        else {
            populate_shell_metadata(path, false, false, true, out);
            if (status == HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE)) out->message = L"图片尺寸过大，请用默认应用打开";
            else if (status == HRESULT_FROM_WIN32(ERROR_TIMEOUT)) out->message = L"预览载入超时";
            else out->message = kind == AS_QL_PDF ? L"无法预览 PDF，请用默认应用打开" : L"无法读取图片预览";
        }
    }
    return TRUE;
}

BOOL as_ql_decode_cancellable(const wchar_t *path, UINT width, UINT height, INT page_index,
    as_ql_content *out, as_ql_cancel_fn check_cancelled, void *cancel_context)
{
    return decode_content(path, width, height, page_index, out, { check_cancelled, cancel_context }, false);
}

BOOL as_ql_decode_for_panel(const wchar_t *path, UINT width, UINT height, INT page_index,
    as_ql_content *out, as_ql_cancel_fn check_cancelled, void *cancel_context)
{
    return decode_content(path, width, height, page_index, out, { check_cancelled, cancel_context }, true);
}

BOOL as_ql_decode_zip_entry(const wchar_t *zip_path, const wchar_t *entry_name,
    UINT width, UINT height, as_ql_content *out)
{
    if (!zip_path || !entry_name || !*entry_name || !out) return FALSE;
    *out = {};
    char utf8_name[192] = {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, entry_name, -1, utf8_name, sizeof(utf8_name), nullptr, nullptr);
    if (n <= 1) return FALSE;

    OfficePackage package;
    if (FAILED(open_office_package(zip_path, &package))) return FALSE;
    const ZipPart *part = package.find(utf8_name);
    if (!part || part->size > kMaxZipPreviewBytes) return FALSE;

    char *raw = nullptr;
    size_t raw_size = 0;
    if (FAILED(read_office_part(package, *part, &raw, &raw_size))) return FALSE;

    out->file_size = part->size;
    const as_ql_kind kind = kind_for_path(entry_name);
    bool ok = false;
    if (kind == AS_QL_IMAGE) {
        const Bounds limit = {
            width ? (width < kMaxPreviewSide ? width : kMaxPreviewSide) : kMaxPreviewSide,
            height ? (height < kMaxPreviewSide ? height : kMaxPreviewSide) : kMaxPreviewSide,
        };
        const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        const bool need_uninit = (com == S_OK || com == S_FALSE);
        if (SUCCEEDED(com) || com == RPC_E_CHANGED_MODE) {
            if (SUCCEEDED(decode_image_memory(reinterpret_cast<const BYTE *>(raw), raw_size, limit, out))) {
                out->kind = AS_QL_IMAGE;
                ok = true;
            }
            if (need_uninit) CoUninitialize();
        }
    } else if (kind == AS_QL_TEXT) {
        const DWORD cap = raw_size > kMaxTextBytes ? kMaxTextBytes : static_cast<DWORD>(raw_size);
        if (decode_text_bytes(reinterpret_cast<const BYTE *>(raw), cap, raw_size > kMaxTextBytes, entry_name, out)) {
            out->kind = AS_QL_TEXT;
            ok = true;
        }
    }
    free(raw);
    if (!ok) {
        as_ql_content_free(out);
        out->file_size = part->size;
        out->message = L"此压缩包条目暂不支持直接预览";
    }
    return TRUE;
}

BYTE *as_ql_render_font_specimen(const as_ql_content *content, UINT width, UINT height,
    BOOL dark, UINT dpi, UINT *out_stride)
{
    if (!content || !content->font_bytes || !content->font_size || !width || !height || width > 2048 || height > 2048)
        return nullptr;

    DWORD installed = 0;
    HANDLE mem_font = AddFontMemResourceEx(content->font_bytes, content->font_size, nullptr, &installed);

    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = static_cast<LONG>(width);
    bi.bmiHeader.biHeight = -static_cast<LONG>(height);
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    HDC screen = GetDC(nullptr);
    HDC dc = CreateCompatibleDC(screen);
    if (screen) ReleaseDC(nullptr, screen);
    if (!dc) {
        if (mem_font) RemoveFontMemResourceEx(mem_font);
        return nullptr;
    }

    void *bits = nullptr;
    HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bmp || !bits) {
        if (bmp) DeleteObject(bmp);
        DeleteDC(dc);
        if (mem_font) RemoveFontMemResourceEx(mem_font);
        return nullptr;
    }

    HGDIOBJ old_bmp = SelectObject(dc, bmp);
    const COLORREF bg = dark ? RGB(28, 28, 31) : RGB(248, 248, 250);
    const COLORREF fg = dark ? RGB(245, 245, 247) : RGB(29, 29, 31);
    const COLORREF sub = dark ? RGB(156, 156, 164) : RGB(110, 110, 118);
    const COLORREF rule = dark ? RGB(58, 58, 64) : RGB(222, 222, 228);

    HBRUSH bg_brush = CreateSolidBrush(bg);
    RECT full = { 0, 0, static_cast<LONG>(width), static_cast<LONG>(height) };
    FillRect(dc, &full, bg_brush);
    DeleteObject(bg_brush);
    SetBkMode(dc, TRANSPARENT);

    const float s = static_cast<float>(dpi ? dpi : 96) / 96.0f;
    const int pad = static_cast<int>(28.0f * s);
    int y = static_cast<int>(22.0f * s);

    auto draw_sample = [&](const wchar_t *face, int pt, int weight, COLORREF color, const wchar_t *text, int gap) {
        if (y >= static_cast<int>(height) - pad / 2) return;
        const int px = -MulDiv(pt, static_cast<int>(dpi ? dpi : 96), 72);
        HFONT font = CreateFontW(px, 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
            OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, face);
        HGDIOBJ old = font ? SelectObject(dc, font) : nullptr;
        SetTextColor(dc, color);
        RECT rc = { pad, y, static_cast<LONG>(width) - pad, static_cast<LONG>(height) - pad / 2 };
        int h = DrawTextW(dc, text, -1, &rc, DT_LEFT | DT_WORDBREAK | DT_NOPREFIX);
        if (old) SelectObject(dc, old);
        if (font) DeleteObject(font);
        y += (h > 0 ? h : static_cast<int>(pt * s * 1.4f)) + static_cast<int>(gap * s);
    };

    const wchar_t *family = content->font_family[0] ? content->font_family : L"Segoe UI";
    draw_sample(family, 30, FW_SEMIBOLD, fg, family, 8);
    draw_sample(L"Microsoft YaHei UI", 10, FW_NORMAL, sub,
        L"ABCDEFGHIJKLMNOPQRSTUVWXYZ  ·  abcdefghijklmnopqrstuvwxyz  ·  0123456789", 10);

    HPEN pen = CreatePen(PS_SOLID, 1, rule);
    HGDIOBJ old_pen = SelectObject(dc, pen);
    MoveToEx(dc, pad, y, nullptr);
    LineTo(dc, static_cast<int>(width) - pad, y);
    SelectObject(dc, old_pen);
    DeleteObject(pen);
    y += static_cast<int>(16.0f * s);

    draw_sample(family, 24, FW_NORMAL, fg, L"AaBbCcDdEeFfGg 0123456789", 10);
    draw_sample(family, 20, FW_NORMAL, fg, L"永和九年，岁在癸丑，暮春之初，会于会稽山阴之兰亭。", 10);
    draw_sample(family, 16, FW_NORMAL, fg, L"The quick brown fox jumps over the lazy dog.", 12);
    draw_sample(family, 13, FW_NORMAL, sub, L"13pt · 清晰易读的字体排印与标点符号：《》「」！？@#%&*()[]{}+=-_/", 8);
    draw_sample(family, 11, FW_NORMAL, sub, L"11pt · Packed with my box with five dozen liquor jugs. 0123456789", 4);

    const UINT stride = width * 4;
    const size_t total = static_cast<size_t>(stride) * height;
    BYTE *pixels = static_cast<BYTE *>(malloc(total));
    if (pixels) {
        memcpy(pixels, bits, total);
        for (size_t i = 3; i < total; i += 4) pixels[i] = 255;
        if (out_stride) *out_stride = stride;
    }

    SelectObject(dc, old_bmp);
    DeleteObject(bmp);
    DeleteDC(dc);
    if (mem_font) RemoveFontMemResourceEx(mem_font);
    return pixels;
}

BOOL as_ql_pdf_worker_dispatch(int argc, const wchar_t *const *argv, int *exit_code)
{
    if (argc < 2 || !argv || !argv[1] || wcscmp(argv[1], kPdfWorkerFlag) != 0) return FALSE;
    if (!exit_code) return TRUE;
    *exit_code = ERROR_BAD_ARGUMENTS;
    if (argc != 3 || !argv[2] || !*argv[2] || argv[2][wcsspn(argv[2], L"0123456789")]) return TRUE;
    wchar_t *end = nullptr;
    errno = 0;
    const unsigned long long raw = _wcstoui64(argv[2], &end, 10);
    if (errno == ERANGE || *end || !raw || raw >= UINTPTR_MAX) return TRUE;
    *exit_code = render_pdf_worker(reinterpret_cast<HANDLE>(static_cast<UINT_PTR>(raw)));
    return TRUE;
}

void as_ql_content_free(as_ql_content *content)
{
    if (!content) return;
    if (content->frames && content->frame_count) {
        const bool shared_first = content->pixels == content->frames[0].pixels;
        for (UINT i = 0; i < content->frame_count; ++i) free(content->frames[i].pixels);
        free(content->frames);
        if (!shared_first) free(content->pixels);
    } else {
        free(content->pixels);
    }
    free(content->thumb_pixels);
    free(content->text);
    free(content->items);
    free(content->font_bytes);
    *content = {};
}
