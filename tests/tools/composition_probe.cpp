/*
 * composition_probe: A3 plan B spike. Checks whether a Windows.UI.Composition
 * HostBackdrop sprite with a rounded geometric clip can share one HWND with an
 * existing DirectComposition target (the way the Dock window is built), using a
 * hand-written minimal WinRT ABI (the toolchain ships no WinRT composition headers).
 *
 *   composition_probe [seconds]
 *
 * Shows a 640x200 test window over a black/white checkerboard of its own at the
 * lower-left of the primary screen for the given time (default 8 s), animates the
 * sprite width for the first 2 s, and appends results to %TEMP%\composition_probe.log.
 * Build: zig c++ -std=c++17 -O2 -o composition_probe.exe composition_probe.cpp
 *        -luser32 -lgdi32 -lole32 -ld3d11 -ldxgi -ld2d1 -ldcomp -ldwmapi -lpsapi
 */
#ifndef UNICODE
#define UNICODE
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d2d1_1.h>
#include <d3d11.h>
#include <dcomp.h>
#include <dwmapi.h>
#include <dxgi.h>
#include <inspectable.h>
#include <psapi.h>
#include <stdio.h>

static FILE *g_log;
static void logf(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    if (g_log) {
        va_start(ap, fmt);
        vfprintf(g_log, fmt, ap);
        va_end(ap);
        fflush(g_log);
    }
}

static double ws_mb(void)
{
    PROCESS_MEMORY_COUNTERS pmc = {};
    pmc.cb = sizeof(pmc);
    GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc));
    return (double)pmc.WorkingSetSize / (1024.0 * 1024.0);
}

/* --- Minimal WinRT ABI --- */
struct Vec2 { float x, y; };
struct Vec3 { float x, y, z; };

static const GUID IID_ICompositorDesktopInterop = { 0x29E691FA, 0x4567, 0x4DCA, { 0xB3, 0x19, 0xD0, 0xF2, 0x07, 0xEB, 0x68, 0x07 } };
static const GUID IID_ICompositor  = { 0xB403CA50, 0x7F8C, 0x4E83, { 0x98, 0x5F, 0xCC, 0x45, 0x06, 0x00, 0x36, 0xD8 } };
static const GUID IID_ICompositor3 = { 0xC9DD8EF0, 0x6EB1, 0x4E3C, { 0xA6, 0x58, 0x67, 0x5D, 0x9C, 0x64, 0xD4, 0xAB } };
static const GUID IID_ICompositor5 = { 0x48EA31AD, 0x7FCD, 0x4076, { 0xA7, 0x9C, 0x90, 0xCC, 0x4B, 0x85, 0x2C, 0x9B } };
static const GUID IID_ICompositor6 = { 0x7A38B2BD, 0xCEC8, 0x4EEB, { 0x83, 0x0F, 0xD8, 0xD0, 0x7A, 0xED, 0xEB, 0xC3 } };
static const GUID IID_ICompositionTarget = { 0xA1BEA8BA, 0xD726, 0x4663, { 0x81, 0x29, 0x6B, 0x5E, 0x79, 0x27, 0xFF, 0xA6 } };
static const GUID IID_IVisual = { 0x117E202D, 0xA859, 0x4C89, { 0x87, 0x3B, 0xC2, 0xAA, 0x56, 0x67, 0x88, 0xE3 } };
static const GUID IID_ISpriteVisual = { 0x08E05581, 0x1AD1, 0x4F97, { 0x97, 0x57, 0x40, 0x2D, 0x76, 0xE4, 0x23, 0x3B } };
static const GUID IID_ICompositionBrush = { 0xAB0D7608, 0x30C0, 0x40E9, { 0xB5, 0x68, 0xB6, 0x0A, 0x6B, 0xD1, 0xFB, 0x46 } };
static const GUID IID_ICompositionClip = { 0x1CCD2A52, 0xCFC7, 0x4ACE, { 0x99, 0x83, 0x14, 0x6B, 0xB8, 0xEB, 0x6A, 0x3C } };
static const GUID IID_ICompositionGeometry = { 0xE985217C, 0x6A17, 0x4207, { 0xAB, 0xD8, 0x5F, 0xD3, 0xDD, 0x61, 0x2A, 0x9D } };
static const GUID IID_ICompositionRoundedRectangleGeometry = { 0x8770C822, 0x1D50, 0x4B8B, { 0xB0, 0x13, 0x7C, 0x9A, 0x0E, 0x46, 0x93, 0x5F } };

struct ICompositorDesktopInterop : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE CreateDesktopWindowTarget(HWND hwnd, BOOL topmost, IUnknown **out) = 0;
    virtual HRESULT STDMETHODCALLTYPE EnsureOnThread(DWORD tid) = 0;
};
struct ICompositorAbi : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE m00(void **) = 0; /* CreateColorKeyFrameAnimation */
    virtual HRESULT STDMETHODCALLTYPE m01(void **) = 0; /* CreateColorBrush */
    virtual HRESULT STDMETHODCALLTYPE m02(UINT32, void **) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateContainerVisual(void **) = 0;
    virtual HRESULT STDMETHODCALLTYPE m04(Vec2, Vec2, void **) = 0;
    virtual HRESULT STDMETHODCALLTYPE m05(void *, void **) = 0;
    virtual HRESULT STDMETHODCALLTYPE m06(void *, void *, void **) = 0;
    virtual HRESULT STDMETHODCALLTYPE m07(void **) = 0;
    virtual HRESULT STDMETHODCALLTYPE m08(void *, void **) = 0;
    virtual HRESULT STDMETHODCALLTYPE m09(void **) = 0;
    virtual HRESULT STDMETHODCALLTYPE m10(float, float, float, float, void **) = 0;
    virtual HRESULT STDMETHODCALLTYPE m11(void **) = 0;
    virtual HRESULT STDMETHODCALLTYPE m12(void **) = 0;
    virtual HRESULT STDMETHODCALLTYPE m13(void **) = 0;
    virtual HRESULT STDMETHODCALLTYPE m14(void **) = 0;
    virtual HRESULT STDMETHODCALLTYPE m15(int, void **) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateSpriteVisual(IInspectable **) = 0;
};
struct ICompositor3Abi : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE CreateHostBackdropBrush(IInspectable **) = 0;
};
struct ICompositor5Abi : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE m00(void **) = 0;
    virtual HRESULT STDMETHODCALLTYPE m01(void *) = 0;
    virtual HRESULT STDMETHODCALLTYPE m02(float *) = 0;
    virtual HRESULT STDMETHODCALLTYPE m03(float) = 0;
    virtual HRESULT STDMETHODCALLTYPE m04(void **) = 0;
    virtual HRESULT STDMETHODCALLTYPE m05(void **) = 0;
    virtual HRESULT STDMETHODCALLTYPE m06(void **) = 0;
    virtual HRESULT STDMETHODCALLTYPE m07(void **) = 0;
    virtual HRESULT STDMETHODCALLTYPE m08(void **) = 0;
    virtual HRESULT STDMETHODCALLTYPE m09(void **) = 0;
    virtual HRESULT STDMETHODCALLTYPE m10(void **) = 0;
    virtual HRESULT STDMETHODCALLTYPE m11(void *, void **) = 0;
    virtual HRESULT STDMETHODCALLTYPE m12(void **) = 0;
    virtual HRESULT STDMETHODCALLTYPE m13(void **) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateRoundedRectangleGeometry(IInspectable **) = 0;
};
struct ICompositor6Abi : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE CreateGeometricClip(void **) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateGeometricClipWithGeometry(IInspectable *geometry, IInspectable **) = 0;
};
struct ICompositionTargetAbi : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_Root(void **) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_Root(IInspectable *) = 0;
};
struct IVisualAbi : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE m00(Vec2 *) = 0;  /* AnchorPoint */
    virtual HRESULT STDMETHODCALLTYPE m01(Vec2) = 0;
    virtual HRESULT STDMETHODCALLTYPE m02(int *) = 0;   /* BackfaceVisibility */
    virtual HRESULT STDMETHODCALLTYPE m03(int) = 0;
    virtual HRESULT STDMETHODCALLTYPE m04(int *) = 0;   /* BorderMode */
    virtual HRESULT STDMETHODCALLTYPE m05(int) = 0;
    virtual HRESULT STDMETHODCALLTYPE m06(Vec3 *) = 0;  /* CenterPoint */
    virtual HRESULT STDMETHODCALLTYPE m07(Vec3) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Clip(void **) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_Clip(IInspectable *) = 0;
    virtual HRESULT STDMETHODCALLTYPE m10(int *) = 0;   /* CompositeMode */
    virtual HRESULT STDMETHODCALLTYPE m11(int) = 0;
    virtual HRESULT STDMETHODCALLTYPE m12(boolean *) = 0; /* IsVisible */
    virtual HRESULT STDMETHODCALLTYPE m13(boolean) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Offset(Vec3 *) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_Offset(Vec3) = 0;
    virtual HRESULT STDMETHODCALLTYPE m16(float *) = 0; /* Opacity */
    virtual HRESULT STDMETHODCALLTYPE m17(float) = 0;
    virtual HRESULT STDMETHODCALLTYPE m18(void *) = 0;  /* Orientation */
    virtual HRESULT STDMETHODCALLTYPE m19(void *) = 0;
    virtual HRESULT STDMETHODCALLTYPE m20(void **) = 0; /* Parent */
    virtual HRESULT STDMETHODCALLTYPE m21(float *) = 0; /* RotationAngle */
    virtual HRESULT STDMETHODCALLTYPE m22(float) = 0;
    virtual HRESULT STDMETHODCALLTYPE m23(float *) = 0; /* RotationAngleInDegrees */
    virtual HRESULT STDMETHODCALLTYPE m24(float) = 0;
    virtual HRESULT STDMETHODCALLTYPE m25(Vec3 *) = 0; /* RotationAxis */
    virtual HRESULT STDMETHODCALLTYPE m26(Vec3) = 0;
    virtual HRESULT STDMETHODCALLTYPE m27(Vec3 *) = 0; /* Scale */
    virtual HRESULT STDMETHODCALLTYPE m28(Vec3) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Size(Vec2 *) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_Size(Vec2) = 0;
};
struct ISpriteVisualAbi : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_Brush(void **) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_Brush(IInspectable *) = 0;
};
struct IRoundedRectGeometryAbi : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_CornerRadius(Vec2 *) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_CornerRadius(Vec2) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Offset(Vec2 *) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_Offset(Vec2) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Size(Vec2 *) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_Size(Vec2) = 0;
};

typedef HRESULT (WINAPI *PFN_RoInitialize)(int);
typedef HRESULT (WINAPI *PFN_RoActivateInstance)(HSTRING, IInspectable **);
typedef HRESULT (WINAPI *PFN_WindowsCreateString)(PCNZWCH, UINT32, HSTRING *);
typedef HRESULT (WINAPI *PFN_WindowsDeleteString)(HSTRING);
struct DQOptions { DWORD dwSize; int threadType; int apartmentType; };
typedef HRESULT (WINAPI *PFN_CreateDispatcherQueueController)(DQOptions, IUnknown **);

static LRESULT CALLBACK checker_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m == WM_PAINT) {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        RECT rc;
        GetClientRect(h, &rc);
        for (int y = 0; y < rc.bottom; y += 16) {
            for (int x = 0; x < rc.right; x += 16) {
                RECT c = { x, y, x + 16, y + 16 };
                FillRect(dc, &c, (HBRUSH)GetStockObject(((x + y) / 16) % 2 ? WHITE_BRUSH : BLACK_BRUSH));
            }
        }
        EndPaint(h, &ps);
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

#define STEP(name, expr) do { HRESULT _hr = (expr); logf("  %-44s hr=0x%08lX\n", name, (unsigned long)_hr); if (FAILED(_hr)) { ok = FALSE; goto done; } } while (0)

int main(int argc, char **argv)
{
    int seconds = argc > 1 ? atoi(argv[1]) : 8;
    if (seconds < 2) seconds = 2;
    wchar_t log_path[MAX_PATH];
    GetTempPathW(MAX_PATH, log_path);
    lstrcatW(log_path, L"composition_probe.log");
    g_log = _wfopen(log_path, L"a");
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    OSVERSIONINFOW ver = { sizeof(ver) };
    typedef LONG (WINAPI *PFN_RtlGetVersion)(OSVERSIONINFOW *);
    PFN_RtlGetVersion rtl = (PFN_RtlGetVersion)(void *)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion");
    if (rtl) rtl(&ver);
    SYSTEMTIME st;
    GetLocalTime(&st);
    logf("== composition_probe %04d-%02d-%02d %02d:%02d:%02d build %lu\n", st.wYear, st.wMonth, st.wDay,
        st.wHour, st.wMinute, st.wSecond, ver.dwBuildNumber);

    BOOL ok = TRUE;
    HINSTANCE inst = GetModuleHandleW(NULL);
    WNDCLASSW wc = {};
    wc.hInstance = inst;
    wc.lpfnWndProc = checker_proc;
    wc.lpszClassName = L"CompositionProbe.Checker";
    RegisterClassW(&wc);
    wc.lpfnWndProc = DefWindowProcW;
    wc.lpszClassName = L"CompositionProbe.Dock";
    RegisterClassW(&wc);

    const int W = 640, H = 200;
    int sh = GetSystemMetrics(SM_CYSCREEN);
    int X = 120, Y = sh - H - 420;
    HWND checker = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST, L"CompositionProbe.Checker", L"",
        WS_POPUP | WS_VISIBLE, X - 40, Y - 40, W + 80, H + 80, NULL, NULL, inst, NULL);
    HWND hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST | WS_EX_NOREDIRECTIONBITMAP,
        L"CompositionProbe.Dock", L"", WS_POPUP, X, Y, W, H, NULL, NULL, inst, NULL);
    logf("  window %dx%d at %d,%d (checkerboard behind it)\n", W, H, X, Y);

    /* 1. DirectComposition target with a D2D-drawn "icon row", like the Dock */
    ID3D11Device *d3d = nullptr;
    IDXGIDevice *dxgi = nullptr;
    IDCompositionDevice *dcomp = nullptr;
    IDCompositionTarget *dtarget = nullptr;
    IDCompositionVisual *dvis = nullptr;
    IDCompositionSurface *surf = nullptr;
    ID2D1Factory1 *d2f = nullptr;
    ID2D1Device *d2dev = nullptr;
    ID2D1DeviceContext *d2dc = nullptr;
    HMODULE combase = nullptr, coremsg = nullptr;
    IUnknown *dq = nullptr;
    IInspectable *compositor = nullptr;
    ICompositorDesktopInterop *interop = nullptr;
    IUnknown *wtarget_unk = nullptr;
    ICompositionTargetAbi *wtarget = nullptr;
    ICompositorAbi *comp = nullptr;
    ICompositor3Abi *comp3 = nullptr;
    ICompositor5Abi *comp5 = nullptr;
    ICompositor6Abi *comp6 = nullptr;
    IInspectable *sprite = nullptr, *brush = nullptr, *geom = nullptr, *clip = nullptr;
    ISpriteVisualAbi *sprite_sv = nullptr;
    IVisualAbi *sprite_v = nullptr;
    IInspectable *brush_b = nullptr, *geom_g = nullptr, *clip_c = nullptr, *sprite_root = nullptr;
    IRoundedRectGeometryAbi *rgeom = nullptr;
    double ws_dcomp = 0, ws_winrt = 0;
    HSTRING cls = nullptr;
    PFN_WindowsDeleteString del_str = nullptr;
    double frame_ms_max = 0, frame_ms_sum = 0;
    int frames = 0;
    BOOL dwm_ok = TRUE;
    ULONGLONG start = 0;
    const float plate_x = 40.0f, plate_y = 70.0f, plate_h = 68.0f, radius = 20.0f;

    STEP("D3D11CreateDevice", D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
        D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &d3d, nullptr, nullptr));
    STEP("QI IDXGIDevice", d3d->QueryInterface(__uuidof(IDXGIDevice), (void **)&dxgi));
    STEP("DCompositionCreateDevice", DCompositionCreateDevice(dxgi, __uuidof(IDCompositionDevice), (void **)&dcomp));
    STEP("DComp CreateTargetForHwnd(topmost=TRUE)", dcomp->CreateTargetForHwnd(hwnd, TRUE, &dtarget));
    STEP("DComp CreateVisual", dcomp->CreateVisual(&dvis));
    STEP("DComp CreateSurface", dcomp->CreateSurface(W, H, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_ALPHA_MODE_PREMULTIPLIED, &surf));
    STEP("D2D1CreateFactory", D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), nullptr, (void **)&d2f));
    STEP("D2D CreateDevice", d2f->CreateDevice(dxgi, &d2dev));
    STEP("D2D CreateDeviceContext", d2dev->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &d2dc));
    {
        IDXGISurface *ds = nullptr;
        POINT off = {};
        STEP("DComp surface BeginDraw", surf->BeginDraw(nullptr, __uuidof(IDXGISurface), (void **)&ds, &off));
        D2D1_BITMAP_PROPERTIES1 bp = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
        ID2D1Bitmap1 *bmp = nullptr;
        d2dc->CreateBitmapFromDxgiSurface(ds, &bp, &bmp);
        d2dc->SetTarget(bmp);
        d2dc->BeginDraw();
        d2dc->SetTransform(D2D1::Matrix3x2F::Translation((float)off.x, (float)off.y));
        d2dc->Clear(D2D1::ColorF(0, 0, 0, 0));
        ID2D1SolidColorBrush *b = nullptr;
        d2dc->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.18f), &b);
        D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(D2D1::RectF(plate_x, plate_y, W - plate_x, plate_y + plate_h), radius, radius);
        d2dc->FillRoundedRectangle(rr, b);
        b->SetColor(D2D1::ColorF(0.04f, 0.52f, 1.0f, 1.0f));
        for (int i = 0; i < 8; i++) {
            d2dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(plate_x + 14 + i * 70.0f, plate_y + 10,
                plate_x + 62 + i * 70.0f, plate_y + 58), 10, 10), b);
        }
        b->Release();
        d2dc->EndDraw();
        d2dc->SetTarget(nullptr);
        bmp->Release();
        ds->Release();
        surf->EndDraw();
    }
    dvis->SetContent(surf);
    dtarget->SetRoot(dvis);
    dcomp->Commit();
    ShowWindow(hwnd, SW_SHOWNOACTIVATE);
    ws_dcomp = ws_mb();
    logf("  working set after DComp: %.2f MB\n", ws_dcomp);

    /* 2. WinRT compositor on the same thread */
    combase = LoadLibraryW(L"combase.dll");
    coremsg = LoadLibraryW(L"CoreMessaging.dll");
    {
        PFN_RoInitialize ro_init = (PFN_RoInitialize)(void *)GetProcAddress(combase, "RoInitialize");
        PFN_RoActivateInstance ro_act = (PFN_RoActivateInstance)(void *)GetProcAddress(combase, "RoActivateInstance");
        PFN_WindowsCreateString mk_str = (PFN_WindowsCreateString)(void *)GetProcAddress(combase, "WindowsCreateString");
        del_str = (PFN_WindowsDeleteString)(void *)GetProcAddress(combase, "WindowsDeleteString");
        PFN_CreateDispatcherQueueController mk_dq = coremsg
            ? (PFN_CreateDispatcherQueueController)(void *)GetProcAddress(coremsg, "CreateDispatcherQueueController") : nullptr;
        if (!ro_init || !ro_act || !mk_str || !del_str || !mk_dq) {
            logf("  missing WinRT entry points\n");
            ok = FALSE;
            goto done;
        }
        HRESULT init_hr = ro_init(0 /* RO_INIT_SINGLETHREADED */);
        logf("  %-44s hr=0x%08lX\n", "RoInitialize(STA)", (unsigned long)init_hr);
        DQOptions opt = { sizeof(DQOptions), 2 /* DQTYPE_THREAD_CURRENT */, 2 /* DQTAT_COM_STA */ };
        STEP("CreateDispatcherQueueController", mk_dq(opt, &dq));
        const wchar_t *name = L"Windows.UI.Composition.Compositor";
        STEP("WindowsCreateString", mk_str(name, (UINT32)wcslen(name), &cls));
        STEP("RoActivateInstance(Compositor)", ro_act(cls, &compositor));
    }
    STEP("QI ICompositorDesktopInterop", compositor->QueryInterface(IID_ICompositorDesktopInterop, (void **)&interop));
    STEP("CreateDesktopWindowTarget(topmost=FALSE)", interop->CreateDesktopWindowTarget(hwnd, FALSE, &wtarget_unk));
    STEP("QI ICompositionTarget", wtarget_unk->QueryInterface(IID_ICompositionTarget, (void **)&wtarget));
    STEP("QI ICompositor", compositor->QueryInterface(IID_ICompositor, (void **)&comp));
    STEP("QI ICompositor3", compositor->QueryInterface(IID_ICompositor3, (void **)&comp3));
    STEP("QI ICompositor5", compositor->QueryInterface(IID_ICompositor5, (void **)&comp5));
    STEP("QI ICompositor6", compositor->QueryInterface(IID_ICompositor6, (void **)&comp6));
    STEP("CreateSpriteVisual", comp->CreateSpriteVisual(&sprite));
    STEP("CreateHostBackdropBrush", comp3->CreateHostBackdropBrush(&brush));
    STEP("CreateRoundedRectangleGeometry", comp5->CreateRoundedRectangleGeometry(&geom));
    STEP("QI ICompositionRoundedRectangleGeometry", geom->QueryInterface(IID_ICompositionRoundedRectangleGeometry, (void **)&rgeom));
    STEP("geometry put_CornerRadius", rgeom->put_CornerRadius(Vec2{ radius, radius }));
    STEP("geometry put_Size", rgeom->put_Size(Vec2{ W - 2 * plate_x, plate_h }));
    STEP("QI ICompositionGeometry", geom->QueryInterface(IID_ICompositionGeometry, (void **)&geom_g));
    STEP("CreateGeometricClipWithGeometry", comp6->CreateGeometricClipWithGeometry(geom_g, &clip));
    STEP("QI ICompositionClip", clip->QueryInterface(IID_ICompositionClip, (void **)&clip_c));
    STEP("QI ISpriteVisual", sprite->QueryInterface(IID_ISpriteVisual, (void **)&sprite_sv));
    STEP("QI ICompositionBrush", brush->QueryInterface(IID_ICompositionBrush, (void **)&brush_b));
    STEP("sprite put_Brush(HostBackdrop)", sprite_sv->put_Brush(brush_b));
    STEP("QI IVisual", sprite->QueryInterface(IID_IVisual, (void **)&sprite_v));
    STEP("visual put_Offset", sprite_v->put_Offset(Vec3{ plate_x, plate_y, 0 }));
    STEP("visual put_Size", sprite_v->put_Size(Vec2{ W - 2 * plate_x, plate_h }));
    STEP("visual put_Clip(rounded)", sprite_v->put_Clip(clip_c));
    sprite_root = sprite_v;
    STEP("target put_Root", wtarget->put_Root(sprite_root));
    {
        BOOL use_host = TRUE;
        HRESULT hr = DwmSetWindowAttribute(hwnd, 17 /* DWMWA_USE_HOSTBACKDROPBRUSH */, &use_host, sizeof(use_host));
        dwm_ok = SUCCEEDED(hr);
        logf("  %-44s hr=0x%08lX\n", "DWMWA_USE_HOSTBACKDROPBRUSH", (unsigned long)hr);
    }
    ws_winrt = ws_mb();
    logf("  working set after WinRT sprite: %.2f MB (delta %.2f MB)\n", ws_winrt, ws_winrt - ws_dcomp);

    /* 3. Animate the plate width for 2 s like Dock magnification; both trees updated per frame */
    start = GetTickCount64();
    while (GetTickCount64() - start < (ULONGLONG)seconds * 1000ULL) {
        MSG msg;
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        ULONGLONG t = GetTickCount64() - start;
        if (t < 2000) {
            LARGE_INTEGER f, a, b;
            QueryPerformanceFrequency(&f);
            QueryPerformanceCounter(&a);
            float k = 0.5f - 0.5f * cosf((float)t / 2000.0f * 6.2831853f);
            float w = (W - 2 * plate_x) - 160.0f * k;
            float x = (W - w) * 0.5f;
            sprite_v->put_Offset(Vec3{ x, plate_y, 0 });
            sprite_v->put_Size(Vec2{ w, plate_h });
            rgeom->put_Size(Vec2{ w, plate_h });
            dvis->SetOffsetX(x - plate_x);
            dcomp->Commit();
            QueryPerformanceCounter(&b);
            double ms = (double)(b.QuadPart - a.QuadPart) * 1000.0 / (double)f.QuadPart;
            frame_ms_sum += ms;
            if (ms > frame_ms_max) frame_ms_max = ms;
            frames++;
            DwmFlush();
        } else {
            MsgWaitForMultipleObjects(0, nullptr, FALSE, 50, QS_ALLINPUT);
        }
    }
    logf("  animation: %d frames, update cost avg %.3f ms max %.3f ms\n", frames,
        frames ? frame_ms_sum / frames : 0.0, frame_ms_max);
    logf("  final working set %.2f MB, delta vs DComp-only %.2f MB, dwmHostBackdropAttr=%d\n",
        ws_mb(), ws_mb() - ws_dcomp, dwm_ok ? 1 : 0);

done:
    logf("  RESULT %s\n", ok ? "all calls succeeded (verify the screenshot for blur + rounded edges)" : "FAILED");
    if (sprite_v) sprite_v->Release();
    if (sprite_sv) sprite_sv->Release();
    if (brush_b) brush_b->Release();
    if (clip_c) clip_c->Release();
    if (geom_g) geom_g->Release();
    if (rgeom) rgeom->Release();
    if (clip) clip->Release();
    if (geom) geom->Release();
    if (brush) brush->Release();
    if (sprite) sprite->Release();
    if (comp6) comp6->Release();
    if (comp5) comp5->Release();
    if (comp3) comp3->Release();
    if (comp) comp->Release();
    if (wtarget) wtarget->Release();
    if (wtarget_unk) wtarget_unk->Release();
    if (interop) interop->Release();
    if (compositor) compositor->Release();
    if (cls && del_str) del_str(cls);
    if (dq) dq->Release();
    if (d2dc) d2dc->Release();
    if (d2dev) d2dev->Release();
    if (d2f) d2f->Release();
    if (surf) surf->Release();
    if (dvis) dvis->Release();
    if (dtarget) dtarget->Release();
    if (dcomp) dcomp->Release();
    if (dxgi) dxgi->Release();
    if (d3d) d3d->Release();
    DestroyWindow(hwnd);
    DestroyWindow(checker);
    if (g_log) fclose(g_log);
    return ok ? 0 : 1;
}
