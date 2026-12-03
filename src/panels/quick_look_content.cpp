#include "quick_look_content.h"

#include <asyncinfo.h>
#include <roapi.h>
#include <shcore.h>
#include <shlwapi.h>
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
constexpr DWORD kMaxTextBytes = 64 * 1024;
constexpr UINT kMaxDirectoryItems = 256;
constexpr size_t kMaxWinPathChars = 32768;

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
    return S_OK;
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
    return copy_bitmap(factory.get(), decoder.get(), limit, out);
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
    const wchar_t *name = wcsrchr(path, L'\\');
    const wchar_t *extension = wcsrchr(name ? name + 1 : path, L'.');
    if (!extension) return AS_QL_INFO;
    if (_wcsicmp(extension, L".pdf") == 0) return AS_QL_PDF;
    if (_wcsicmp(extension, L".zip") == 0) return AS_QL_ARCHIVE;
    static const wchar_t *const image_extensions[] = {
        L".jpg", L".jpeg", L".jpe", L".jfif", L".png", L".bmp", L".dib",
        L".gif", L".tif", L".tiff", L".ico", L".webp", L".heic", L".heif", L".avif", L".jxr",
    };
    for (const wchar_t *candidate : image_extensions) {
        if (_wcsicmp(extension, candidate) == 0) return AS_QL_IMAGE;
    }
    static const wchar_t *const text_extensions[] = {
        L".txt", L".text", L".md", L".markdown", L".log", L".ini", L".cfg", L".conf",
        L".json", L".jsonl", L".csv", L".tsv", L".xml", L".yaml", L".yml", L".toml",
        L".c", L".h", L".cpp", L".hpp", L".cc", L".cxx", L".cs", L".java", L".kt", L".rs",
        L".zig", L".go", L".py", L".rb", L".php", L".js", L".mjs", L".jsx", L".ts",
        L".tsx", L".vue", L".html", L".htm", L".css", L".scss", L".sql", L".sh", L".ps1",
        L".bat", L".cmd", L".reg", L".srt", L".vtt",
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

    out->truncated = count > kMaxTextBytes;
    if (out->truncated) count = kMaxTextBytes;
    const bool utf16le = count >= 2 && bytes[0] == 0xff && bytes[1] == 0xfe;
    const bool utf16be = count >= 2 && bytes[0] == 0xfe && bytes[1] == 0xff;
    const bool utf8_bom = count >= 3 && bytes[0] == 0xef && bytes[1] == 0xbb && bytes[2] == 0xbf;
    wchar_t *text = static_cast<wchar_t *>(malloc((count + 1) * sizeof(wchar_t)));
    if (!text) {
        free(bytes);
        return false;
    }
    size_t length = 0;
    bool valid = true;
    if (utf16le || utf16be) {
        valid = out->truncated || (count % 2) == 0;
        for (DWORD i = 2; i + 1 < count; i += 2) {
            const BYTE upper = bytes[utf16le ? i + 1 : i];
            const BYTE lower = bytes[utf16le ? i : i + 1];
            text[length++] = static_cast<wchar_t>((upper << 8) | lower);
        }
        if (out->truncated && length && text[length - 1] >= 0xd800 && text[length - 1] <= 0xdbff) --length;
    } else {
        const DWORD offset = utf8_bom ? 3 : 0;
        DWORD source_bytes = count - offset;
        if (out->truncated) source_bytes = utf8_prefix_size(bytes + offset, source_bytes);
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
    free(bytes);
    if (!valid || !is_preview_text(text, length)) {
        free(text);
        return false;
    }
    text[length] = L'\0';
    out->text = text;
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
            out->items = static_cast<as_ql_directory_item *>(malloc(sizeof(*out->items) * kMaxDirectoryItems));
            if (!out->items) {
                status = E_OUTOFMEMORY;
                break;
            }
        }

        as_ql_directory_item *item = &out->items[out->item_count++];
        lstrcpynW(item->name, entry.cFileName, ARRAYSIZE(item->name));
        item->directory = (entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        item->file_size = item->directory ? 0 :
            (static_cast<uint64_t>(entry.nFileSizeHigh) << 32) | entry.nFileSizeLow;
        item->modified = entry.ftLastWriteTime;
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

/* Read ZIP metadata by the PKWARE APPNOTE, sections 4.3.12–4.3.16. Local
   file records and compressed payloads are intentionally never opened. */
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
        /* A central-directory digital signature can follow the listed size. */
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
    UINT codepage = (zip_u16(header + 8) & (1u << 11)) ? CP_UTF8 : 437;
    const uint32_t size = zip_u32(header + 24);
    uint64_t file_size = size;
    bool has_size = size != UINT32_MAX;
    for (const BYTE *extra = fields + filename_size; extra_size >= 4;) {
        const uint16_t tag = zip_u16(extra);
        const UINT block_size = zip_u16(extra + 2);
        if (block_size > extra_size - 4) break;
        const BYTE *block = extra + 4;
        if (tag == 0x0001 && !has_size && block_size >= 8) {
            file_size = zip_u64(block);
            has_size = true;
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
    item->modified = {};
    FILETIME local_time;
    if (DosDateTimeToFileTime(zip_u16(header + 14), zip_u16(header + 12), &local_time)) {
        LocalFileTimeToFileTime(&local_time, &item->modified);
    }
    set_zip_item_name(item, filename, name_size, codepage, name_scratch);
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
            auto *items = static_cast<as_ql_directory_item *>(malloc(count * sizeof(*out->items)));
            if (!name || !items) status = E_OUTOFMEMORY;
            uint64_t cursor = directory.offset;
            for (UINT i = 0; SUCCEEDED(status) && i < count; ++i) {
                if (cancellation.requested()) status = HRESULT_FROM_WIN32(ERROR_CANCELLED);
                else if (!read_zip_item(zip, directory.offset + directory.size, &cursor, fields, name, &items[i])) status = E_FAIL;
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
    out->modified = attributes.ftLastWriteTime;
    if (attributes.dwFileAttributes & (FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS)) {
        out->message = out->directory ? L"文件夹尚未下载到本机" : L"文件尚未下载到本机";
        return TRUE;
    }
    if (out->directory) {
        const HRESULT status = decode_directory(path, out, cancellation);
        if (status == HRESULT_FROM_WIN32(ERROR_CANCELLED)) {
            *out = {};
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
    if (office != OfficeFormat::none) {
        const HRESULT status = decode_office(path, office, out, cancellation);
        if (status == HRESULT_FROM_WIN32(ERROR_CANCELLED)) {
            *out = {};
            return FALSE;
        }
        if (status == S_OK) out->kind = AS_QL_TEXT;
        else if (status == S_FALSE) out->message = L"文档里没有可显示的文字";
        else if (status == HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED)) out->message = L"旧版 Office 文档暂不支持预览内容，请用默认应用打开";
        else if (status == HRESULT_FROM_WIN32(ERROR_FILE_ENCRYPTED)) out->message = L"文档受密码保护，请用默认应用打开";
        else if (status == HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE)) out->message = L"文档较大，请用默认应用打开";
        else out->message = L"无法读取文档内容，请用默认应用打开";
        return TRUE;
    }
    if (kind == AS_QL_ARCHIVE) {
        const HRESULT status = decode_zip(path, out, cancellation);
        if (status == HRESULT_FROM_WIN32(ERROR_CANCELLED)) {
            *out = {};
            return FALSE;
        }
        if (SUCCEEDED(status)) out->kind = AS_QL_ARCHIVE;
        else out->message = L"无法读取 ZIP 的内容，请用默认应用打开";
    } else if (kind == AS_QL_TEXT) {
        if (decode_text(path, out)) out->kind = AS_QL_TEXT;
        else out->message = L"无法读取文本预览";
    } else if (kind == AS_QL_IMAGE || kind == AS_QL_PDF) {
        if (out->file_size > (kind == AS_QL_IMAGE ? kMaxImageBytes : kMaxPdfBytes)) {
            out->message = L"文件较大，请用默认应用打开";
            return TRUE;
        }
        HRESULT status = E_FAIL;
        if (kind == AS_QL_PDF) {
            status = isolate_pdf ? decode_pdf_for_panel(path, limit, page_index, out, cancellation) :
                decode_pdf(path, limit, page_index, out, cancellation);
            if (cancellation.check && status == HRESULT_FROM_WIN32(ERROR_CANCELLED)) {
                *out = {};
                return FALSE;
            }
        } else {
            status = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            if (SUCCEEDED(status)) {
                status = decode_image(path, limit, out);
                CoUninitialize();
            }
        }
        if (SUCCEEDED(status)) out->kind = kind;
        else if (status == HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE)) out->message = L"图片尺寸过大，请用默认应用打开";
        else if (status == HRESULT_FROM_WIN32(ERROR_TIMEOUT)) out->message = L"预览载入超时";
        else out->message = kind == AS_QL_PDF ? L"无法预览 PDF，请用默认应用打开" : L"无法读取图片预览";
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
    free(content->pixels);
    free(content->text);
    free(content->items);
    *content = {};
}
