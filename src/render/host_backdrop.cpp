#include "host_backdrop.h"
#include "../core/log.h"

#include <dwmapi.h>
#include <inspectable.h>
#include <stdlib.h>
#include <wchar.h>

/* Minimal hand-written WinRT ABI: the toolchain ships no Windows.UI.Composition headers.
   Unused vtable slots are placeholders and must stay in declaration order. */
namespace {

struct Vec2 { float x, y; };
struct Vec3 { float x, y, z; };

const GUID k_iid_compositor_desktop_interop = { 0x29E691FA, 0x4567, 0x4DCA, { 0xB3, 0x19, 0xD0, 0xF2, 0x07, 0xEB, 0x68, 0x07 } };
const GUID k_iid_compositor = { 0xB403CA50, 0x7F8C, 0x4E83, { 0x98, 0x5F, 0xCC, 0x45, 0x06, 0x00, 0x36, 0xD8 } };
const GUID k_iid_compositor3 = { 0xC9DD8EF0, 0x6EB1, 0x4E3C, { 0xA6, 0x58, 0x67, 0x5D, 0x9C, 0x64, 0xD4, 0xAB } };
const GUID k_iid_compositor5 = { 0x48EA31AD, 0x7FCD, 0x4076, { 0xA7, 0x9C, 0x90, 0xCC, 0x4B, 0x85, 0x2C, 0x9B } };
const GUID k_iid_compositor6 = { 0x7A38B2BD, 0xCEC8, 0x4EEB, { 0x83, 0x0F, 0xD8, 0xD0, 0x7A, 0xED, 0xEB, 0xC3 } };
const GUID k_iid_composition_target = { 0xA1BEA8BA, 0xD726, 0x4663, { 0x81, 0x29, 0x6B, 0x5E, 0x79, 0x27, 0xFF, 0xA6 } };
const GUID k_iid_visual = { 0x117E202D, 0xA859, 0x4C89, { 0x87, 0x3B, 0xC2, 0xAA, 0x56, 0x67, 0x88, 0xE3 } };
const GUID k_iid_sprite_visual = { 0x08E05581, 0x1AD1, 0x4F97, { 0x97, 0x57, 0x40, 0x2D, 0x76, 0xE4, 0x23, 0x3B } };
const GUID k_iid_composition_brush = { 0xAB0D7608, 0x30C0, 0x40E9, { 0xB5, 0x68, 0xB6, 0x0A, 0x6B, 0xD1, 0xFB, 0x46 } };
const GUID k_iid_composition_clip = { 0x1CCD2A52, 0xCFC7, 0x4ACE, { 0x99, 0x83, 0x14, 0x6B, 0xB8, 0xEB, 0x6A, 0x3C } };
const GUID k_iid_composition_geometry = { 0xE985217C, 0x6A17, 0x4207, { 0xAB, 0xD8, 0x5F, 0xD3, 0xDD, 0x61, 0x2A, 0x9D } };
const GUID k_iid_rounded_rect_geometry = { 0x8770C822, 0x1D50, 0x4B8B, { 0xB0, 0x13, 0x7C, 0x9A, 0x0E, 0x46, 0x93, 0x5F } };

struct ICompositorDesktopInterop : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE CreateDesktopWindowTarget(HWND hwnd, BOOL topmost, IUnknown **out) = 0;
    virtual HRESULT STDMETHODCALLTYPE EnsureOnThread(DWORD tid) = 0;
};
struct ICompositorAbi : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE m00(void **) = 0;
    virtual HRESULT STDMETHODCALLTYPE m01(void **) = 0;
    virtual HRESULT STDMETHODCALLTYPE m02(UINT32, void **) = 0;
    virtual HRESULT STDMETHODCALLTYPE m03(void **) = 0;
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
    virtual HRESULT STDMETHODCALLTYPE m00(void **) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateGeometricClipWithGeometry(IInspectable *geometry, IInspectable **) = 0;
};
struct ICompositionTargetAbi : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_Root(void **) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_Root(IInspectable *) = 0;
};
struct IVisualAbi : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE m00(Vec2 *) = 0;
    virtual HRESULT STDMETHODCALLTYPE m01(Vec2) = 0;
    virtual HRESULT STDMETHODCALLTYPE m02(int *) = 0;
    virtual HRESULT STDMETHODCALLTYPE m03(int) = 0;
    virtual HRESULT STDMETHODCALLTYPE m04(int *) = 0;
    virtual HRESULT STDMETHODCALLTYPE m05(int) = 0;
    virtual HRESULT STDMETHODCALLTYPE m06(Vec3 *) = 0;
    virtual HRESULT STDMETHODCALLTYPE m07(Vec3) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Clip(void **) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_Clip(IInspectable *) = 0;
    virtual HRESULT STDMETHODCALLTYPE m10(int *) = 0;
    virtual HRESULT STDMETHODCALLTYPE m11(int) = 0;
    virtual HRESULT STDMETHODCALLTYPE m12(boolean *) = 0;
    virtual HRESULT STDMETHODCALLTYPE m13(boolean) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Offset(Vec3 *) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_Offset(Vec3) = 0;
    virtual HRESULT STDMETHODCALLTYPE m16(float *) = 0;
    virtual HRESULT STDMETHODCALLTYPE m17(float) = 0;
    virtual HRESULT STDMETHODCALLTYPE m18(void *) = 0;
    virtual HRESULT STDMETHODCALLTYPE m19(void *) = 0;
    virtual HRESULT STDMETHODCALLTYPE m20(void **) = 0;
    virtual HRESULT STDMETHODCALLTYPE m21(float *) = 0;
    virtual HRESULT STDMETHODCALLTYPE m22(float) = 0;
    virtual HRESULT STDMETHODCALLTYPE m23(float *) = 0;
    virtual HRESULT STDMETHODCALLTYPE m24(float) = 0;
    virtual HRESULT STDMETHODCALLTYPE m25(Vec3 *) = 0;
    virtual HRESULT STDMETHODCALLTYPE m26(Vec3) = 0;
    virtual HRESULT STDMETHODCALLTYPE m27(Vec3 *) = 0;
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
struct DispatcherQueueOptions { DWORD dwSize; int threadType; int apartmentType; };
typedef HRESULT (WINAPI *PFN_CreateDispatcherQueueController)(DispatcherQueueOptions, IUnknown **);

const DWORD k_dwmwa_use_host_backdrop_brush = 17;

struct CompositorState {
    BOOL tried;
    DWORD thread_id;
    IUnknown *dispatcher;
    ICompositorDesktopInterop *interop;
    ICompositorAbi *comp;
    ICompositor3Abi *comp3;
    ICompositor5Abi *comp5;
    ICompositor6Abi *comp6;
};

CompositorState g_cs;

template <typename T> void release(T *&p)
{
    if (p) p->Release();
    p = nullptr;
}

BOOL init_compositor()
{
    if (g_cs.tried) return g_cs.comp6 != nullptr && g_cs.thread_id == GetCurrentThreadId();
    g_cs.tried = TRUE;
    g_cs.thread_id = GetCurrentThreadId();

    HMODULE combase = LoadLibraryW(L"combase.dll");
    HMODULE coremsg = LoadLibraryW(L"CoreMessaging.dll");
    if (!combase || !coremsg) return FALSE;
    PFN_RoInitialize ro_init = (PFN_RoInitialize)(void *)GetProcAddress(combase, "RoInitialize");
    PFN_RoActivateInstance ro_act = (PFN_RoActivateInstance)(void *)GetProcAddress(combase, "RoActivateInstance");
    PFN_WindowsCreateString mk_str = (PFN_WindowsCreateString)(void *)GetProcAddress(combase, "WindowsCreateString");
    PFN_WindowsDeleteString del_str = (PFN_WindowsDeleteString)(void *)GetProcAddress(combase, "WindowsDeleteString");
    PFN_CreateDispatcherQueueController mk_dq =
        (PFN_CreateDispatcherQueueController)(void *)GetProcAddress(coremsg, "CreateDispatcherQueueController");
    if (!ro_init || !ro_act || !mk_str || !del_str || !mk_dq) return FALSE;

    /* The UI thread is already an OLE STA; this only confirms it (S_FALSE). */
    HRESULT hr = ro_init(0 /* RO_INIT_SINGLETHREADED */);
    if (FAILED(hr) && hr != RPC_E_CHANGED_MODE) {
        as_log_warn("Host backdrop: RoInitialize failed 0x%08lX", (unsigned long)hr);
        return FALSE;
    }
    DispatcherQueueOptions opt = { sizeof(DispatcherQueueOptions), 2 /* DQTYPE_THREAD_CURRENT */, 0 /* DQTAT_COM_NONE */ };
    hr = mk_dq(opt, &g_cs.dispatcher);
    if (FAILED(hr)) {
        as_log_warn("Host backdrop: CreateDispatcherQueueController failed 0x%08lX", (unsigned long)hr);
        return FALSE;
    }

    const wchar_t *name = L"Windows.UI.Composition.Compositor";
    HSTRING cls = nullptr;
    IInspectable *compositor = nullptr;
    hr = mk_str(name, (UINT32)wcslen(name), &cls);
    if (SUCCEEDED(hr)) hr = ro_act(cls, &compositor);
    if (cls) del_str(cls);
    if (SUCCEEDED(hr)) hr = compositor->QueryInterface(k_iid_compositor_desktop_interop, (void **)&g_cs.interop);
    if (SUCCEEDED(hr)) hr = compositor->QueryInterface(k_iid_compositor, (void **)&g_cs.comp);
    if (SUCCEEDED(hr)) hr = compositor->QueryInterface(k_iid_compositor3, (void **)&g_cs.comp3);
    if (SUCCEEDED(hr)) hr = compositor->QueryInterface(k_iid_compositor5, (void **)&g_cs.comp5);
    if (SUCCEEDED(hr)) hr = compositor->QueryInterface(k_iid_compositor6, (void **)&g_cs.comp6);
    release(compositor);
    if (FAILED(hr)) {
        as_log_warn("Host backdrop: compositor unavailable 0x%08lX", (unsigned long)hr);
        release(g_cs.comp6);
        release(g_cs.comp5);
        release(g_cs.comp3);
        release(g_cs.comp);
        release(g_cs.interop);
        return FALSE;
    }
    return TRUE;
}

} // namespace

struct AsHostBackdrop {
    HWND hwnd;
    ICompositionTargetAbi *target;
    IVisualAbi *visual;
    IRoundedRectGeometryAbi *geometry;
    float w, h, radius;
};

extern "C" BOOL as_host_backdrop_available(void)
{
    return init_compositor();
}

extern "C" void as_host_backdrop_destroy(AsHostBackdrop *hb)
{
    if (!hb) return;
    if (hb->target) hb->target->put_Root(nullptr);
    release(hb->geometry);
    release(hb->visual);
    release(hb->target);
    free(hb);
}

extern "C" AsHostBackdrop *as_host_backdrop_create(HWND hwnd)
{
    if (!hwnd || !init_compositor()) return nullptr;
    AsHostBackdrop *hb = (AsHostBackdrop *)calloc(1, sizeof(AsHostBackdrop));
    if (!hb) return nullptr;
    hb->hwnd = hwnd;

    IUnknown *target_unk = nullptr;
    IInspectable *sprite = nullptr, *brush = nullptr, *brush_b = nullptr, *geom = nullptr, *geom_g = nullptr;
    IInspectable *clip = nullptr, *clip_c = nullptr;
    ISpriteVisualAbi *sprite_sv = nullptr;
    BOOL use_host = TRUE;

    HRESULT hr = DwmSetWindowAttribute(hwnd, k_dwmwa_use_host_backdrop_brush, &use_host, sizeof(use_host));
    if (SUCCEEDED(hr)) hr = g_cs.interop->CreateDesktopWindowTarget(hwnd, TRUE, &target_unk);
    if (SUCCEEDED(hr)) hr = target_unk->QueryInterface(k_iid_composition_target, (void **)&hb->target);
    if (SUCCEEDED(hr)) hr = g_cs.comp->CreateSpriteVisual(&sprite);
    if (SUCCEEDED(hr)) hr = g_cs.comp3->CreateHostBackdropBrush(&brush);
    if (SUCCEEDED(hr)) hr = g_cs.comp5->CreateRoundedRectangleGeometry(&geom);
    if (SUCCEEDED(hr)) hr = geom->QueryInterface(k_iid_rounded_rect_geometry, (void **)&hb->geometry);
    if (SUCCEEDED(hr)) hr = geom->QueryInterface(k_iid_composition_geometry, (void **)&geom_g);
    if (SUCCEEDED(hr)) hr = g_cs.comp6->CreateGeometricClipWithGeometry(geom_g, &clip);
    if (SUCCEEDED(hr)) hr = clip->QueryInterface(k_iid_composition_clip, (void **)&clip_c);
    if (SUCCEEDED(hr)) hr = sprite->QueryInterface(k_iid_sprite_visual, (void **)&sprite_sv);
    if (SUCCEEDED(hr)) hr = brush->QueryInterface(k_iid_composition_brush, (void **)&brush_b);
    if (SUCCEEDED(hr)) hr = sprite_sv->put_Brush(brush_b);
    if (SUCCEEDED(hr)) hr = sprite->QueryInterface(k_iid_visual, (void **)&hb->visual);
    if (SUCCEEDED(hr)) hr = hb->visual->put_Clip(clip_c);
    if (SUCCEEDED(hr)) hr = hb->target->put_Root(hb->visual);

    release(clip_c);
    release(clip);
    release(geom_g);
    release(geom);
    release(brush_b);
    release(brush);
    release(sprite_sv);
    release(sprite);
    release(target_unk);
    if (FAILED(hr)) {
        as_log_warn("Host backdrop: window setup failed 0x%08lX", (unsigned long)hr);
        as_host_backdrop_destroy(hb);
        return nullptr;
    }
    return hb;
}

extern "C" BOOL as_host_backdrop_resize(AsHostBackdrop *hb, float w, float h, float radius)
{
    if (!hb) return FALSE;
    if (hb->w == w && hb->h == h && hb->radius == radius) return TRUE;
    float r = radius < 0.0f ? 0.0f : radius;
    HRESULT hr = hb->visual->put_Size(Vec2{ w, h });
    if (SUCCEEDED(hr)) hr = hb->geometry->put_Size(Vec2{ w, h });
    if (SUCCEEDED(hr)) hr = hb->geometry->put_CornerRadius(Vec2{ r, r });
    if (FAILED(hr)) return FALSE;
    hb->w = w;
    hb->h = h;
    hb->radius = radius;
    return TRUE;
}
