#include "virtual_desktop.h"
#include "../core/log.h"
#include <objbase.h>
#include <shobjidl.h>
#include <servprov.h>
#include <string.h>

/* Documented IVirtualDesktopManager CLSID / IID */
static const GUID k_clsid_vdm = {
    0xAA509086u, 0x5CA9u, 0x4C25u, { 0x8Fu, 0x95u, 0x58u, 0x9Du, 0x3Cu, 0x07u, 0xB4u, 0x8Au }
};
static const GUID k_iid_vdm = {
    0xA5CD92FFu, 0x29BEu, 0x454Cu, { 0x8Du, 0x04u, 0xD8u, 0x28u, 0x79u, 0xFBu, 0x3Fu, 0x1Bu }
};

/* ImmersiveShell service provider + VirtualDesktopManagerInternal service CLSID */
static const GUID k_clsid_immersive_shell = {
    0xC2F03A33u, 0x21F5u, 0x47FAu, { 0xB4u, 0xBBu, 0x15u, 0x63u, 0x62u, 0xA2u, 0xF2u, 0x39u }
};
static const GUID k_clsid_vdmi_service = {
    0xC5E0CDCAu, 0x7B6Eu, 0x41B2u, { 0x9Fu, 0xC4u, 0xD9u, 0x39u, 0x75u, 0xCCu, 0x46u, 0x7Bu }
};

/* Version-specific IIDs for IVirtualDesktopManagerInternal.
 * QueryService only succeeds when the running Windows build implements that exact vtable layout. */
static const GUID k_iid_vdmi_win11_24h2 = {
    0x53F5CA0Bu, 0x158Fu, 0x4124u, { 0x90u, 0x0Cu, 0x05u, 0x71u, 0x58u, 0x06u, 0x0Bu, 0x27u }
};
static const GUID k_iid_vdmi_win11_23h2 = {
    0xA3175F2Du, 0x239Cu, 0x4BD2u, { 0x8Au, 0xA0u, 0xEEu, 0xBAu, 0x8Bu, 0x0Bu, 0x13u, 0x8Eu }
};
static const GUID k_iid_vdmi_win11_22h2 = {
    0xB2F925B9u, 0x5A0Fu, 0x4D2Eu, { 0x9Fu, 0x4Du, 0x2Bu, 0x15u, 0x07u, 0x59u, 0x3Cu, 0x10u }
};
static const GUID k_iid_vdmi_win10 = {
    0xF31574D6u, 0xB682u, 0x4CDCu, { 0xBDu, 0x56u, 0x18u, 0x27u, 0x86u, 0x0Au, 0xBEu, 0xC6u }
};

/* Win11 24H2 / 25H2 (build 26100+ / 26200) */
struct IVirtualDesktopManagerInternal24H2 : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetCount(UINT *pCount) = 0;
    virtual HRESULT STDMETHODCALLTYPE MoveViewToDesktop(IUnknown *pView, IUnknown *pDesktop) = 0;
    virtual HRESULT STDMETHODCALLTYPE CanViewMoveDesktops(IUnknown *pView, int *pfCanMove) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetCurrentDesktop(IUnknown **ppDesktop) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDesktops(IUnknown **ppDesktops) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetAdjacentDesktop(IUnknown *pRef, int uDirection, IUnknown **ppAdj) = 0;
    virtual HRESULT STDMETHODCALLTYPE SwitchDesktop(IUnknown *pDesktop) = 0;
    virtual HRESULT STDMETHODCALLTYPE SwitchDesktopAndMoveForegroundView(IUnknown *pDesktop) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateDesktopW(IUnknown **ppDesktop) = 0;
    virtual HRESULT STDMETHODCALLTYPE MoveDesktop(IUnknown *pDesktop, int nIndex) = 0;
    virtual HRESULT STDMETHODCALLTYPE RemoveDesktop(IUnknown *pRemove, IUnknown *pFallback) = 0;
    virtual HRESULT STDMETHODCALLTYPE FindDesktop(const GUID *pDesktopId, IUnknown **ppDesktop) = 0;
};

/* Win11 23H2 (22621.2215+ / 22631) */
struct IVirtualDesktopManagerInternal23H2 : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetCount(UINT *pCount) = 0;
    virtual HRESULT STDMETHODCALLTYPE MoveViewToDesktop(IUnknown *pView, IUnknown *pDesktop) = 0;
    virtual HRESULT STDMETHODCALLTYPE CanViewMoveDesktops(IUnknown *pView, int *pfCanMove) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetCurrentDesktop(IUnknown **ppDesktop) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDesktops(IUnknown **ppDesktops) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetAdjacentDesktop(IUnknown *pRef, int uDirection, IUnknown **ppAdj) = 0;
    virtual HRESULT STDMETHODCALLTYPE SwitchDesktop(IUnknown *pDesktop) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateDesktopW(IUnknown **ppDesktop) = 0;
    virtual HRESULT STDMETHODCALLTYPE MoveDesktop(IUnknown *pDesktop, int nIndex) = 0;
    virtual HRESULT STDMETHODCALLTYPE RemoveDesktop(IUnknown *pRemove, IUnknown *pFallback) = 0;
    virtual HRESULT STDMETHODCALLTYPE FindDesktop(const GUID *pDesktopId, IUnknown **ppDesktop) = 0;
};

/* Win11 22H2 (22621) - methods take an HMONITOR argument */
struct IVirtualDesktopManagerInternal22H2 : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetCount(HMONITOR hMon, UINT *pCount) = 0;
    virtual HRESULT STDMETHODCALLTYPE MoveViewToDesktop(IUnknown *pView, IUnknown *pDesktop) = 0;
    virtual HRESULT STDMETHODCALLTYPE CanViewMoveDesktops(IUnknown *pView, int *pfCanMove) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetCurrentDesktop(HMONITOR hMon, IUnknown **ppDesktop) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetAllCurrentDesktops(IUnknown **ppDesktops) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDesktops(HMONITOR hMon, IUnknown **ppDesktops) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetAdjacentDesktop(IUnknown *pRef, int uDirection, IUnknown **ppAdj) = 0;
    virtual HRESULT STDMETHODCALLTYPE SwitchDesktop(HMONITOR hMon, IUnknown *pDesktop) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateDesktopW(HMONITOR hMon, IUnknown **ppDesktop) = 0;
    virtual HRESULT STDMETHODCALLTYPE MoveDesktop(IUnknown *pDesktop, HMONITOR hMon, int nIndex) = 0;
    virtual HRESULT STDMETHODCALLTYPE RemoveDesktop(IUnknown *pRemove, IUnknown *pFallback) = 0;
    virtual HRESULT STDMETHODCALLTYPE FindDesktop(const GUID *pDesktopId, IUnknown **ppDesktop) = 0;
};

/* Windows 10 (1809 - 22H2) */
struct IVirtualDesktopManagerInternalWin10 : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetCount(UINT *pCount) = 0;
    virtual HRESULT STDMETHODCALLTYPE MoveViewToDesktop(IUnknown *pView, IUnknown *pDesktop) = 0;
    virtual HRESULT STDMETHODCALLTYPE CanViewMoveDesktops(IUnknown *pView, int *pfCanMove) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetCurrentDesktop(IUnknown **ppDesktop) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDesktops(IUnknown **ppDesktops) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetAdjacentDesktop(IUnknown *pRef, int uDirection, IUnknown **ppAdj) = 0;
    virtual HRESULT STDMETHODCALLTYPE SwitchDesktop(IUnknown *pDesktop) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateDesktopW(IUnknown **ppDesktop) = 0;
    virtual HRESULT STDMETHODCALLTYPE RemoveDesktop(IUnknown *pRemove, IUnknown *pFallback) = 0;
    virtual HRESULT STDMETHODCALLTYPE FindDesktop(const GUID *pDesktopId, IUnknown **ppDesktop) = 0;
};

static IVirtualDesktopManager *g_vdm = nullptr;

static IVirtualDesktopManager *ensure_vdm(void)
{
    if (!g_vdm) {
        CoCreateInstance(k_clsid_vdm, nullptr, CLSCTX_INPROC_SERVER, k_iid_vdm, (void **)&g_vdm);
    }
    return g_vdm;
}

extern "C" BOOL as_vdesk_guid_is_empty(const GUID *guid)
{
    if (!guid) return TRUE;
    static const GUID zero = {};
    return memcmp(guid, &zero, sizeof(GUID)) == 0;
}

extern "C" BOOL as_vdesk_is_window_on_other_desktop(HWND hwnd, GUID *out_desktop_id)
{
    if (out_desktop_id) memset(out_desktop_id, 0, sizeof(*out_desktop_id));
    if (!hwnd || !IsWindow(hwnd)) return FALSE;

    IVirtualDesktopManager *vdm = ensure_vdm();
    if (!vdm) return FALSE;

    BOOL on_current = TRUE;
    HRESULT hr = vdm->IsWindowOnCurrentVirtualDesktop(hwnd, &on_current);
    if (FAILED(hr) || on_current) {
        return FALSE;
    }

    GUID desktop_id = {};
    hr = vdm->GetWindowDesktopId(hwnd, &desktop_id);
    if (FAILED(hr) || as_vdesk_guid_is_empty(&desktop_id)) {
        return FALSE;
    }

    if (out_desktop_id) *out_desktop_id = desktop_id;
    return TRUE;
}

static BOOL switch_desktop_by_guid_com(const GUID *desktop_id, HMONITOR hint_mon)
{
    if (!desktop_id || as_vdesk_guid_is_empty(desktop_id)) return FALSE;

    IServiceProvider *sp = nullptr;
    HRESULT hr = CoCreateInstance(
        k_clsid_immersive_shell,
        nullptr,
        CLSCTX_LOCAL_SERVER,
        IID_IServiceProvider,
        (void **)&sp);
    if (FAILED(hr) || !sp) {
        as_log_warn("Virtual desktop switch: ImmersiveShell unavailable (hr=0x%08lX)", (unsigned long)hr);
        return FALSE;
    }

    BOOL switched = FALSE;

    /* 1. Windows 11 24H2 / 25H2 (26100+) */
    IVirtualDesktopManagerInternal24H2 *vd24 = nullptr;
    if (SUCCEEDED(sp->QueryService(k_clsid_vdmi_service, k_iid_vdmi_win11_24h2, (void **)&vd24)) && vd24) {
        IUnknown *desk = nullptr;
        if (SUCCEEDED(vd24->FindDesktop(desktop_id, &desk)) && desk) {
            hr = vd24->SwitchDesktop(desk);
            switched = SUCCEEDED(hr);
            if (!switched) {
                as_log_warn("Virtual desktop SwitchDesktop(24H2) failed (hr=0x%08lX)", (unsigned long)hr);
            }
            desk->Release();
        }
        vd24->Release();
        sp->Release();
        return switched;
    }

    /* 2. Windows 11 23H2 (22631) */
    IVirtualDesktopManagerInternal23H2 *vd23 = nullptr;
    if (SUCCEEDED(sp->QueryService(k_clsid_vdmi_service, k_iid_vdmi_win11_23h2, (void **)&vd23)) && vd23) {
        IUnknown *desk = nullptr;
        if (SUCCEEDED(vd23->FindDesktop(desktop_id, &desk)) && desk) {
            hr = vd23->SwitchDesktop(desk);
            switched = SUCCEEDED(hr);
            if (!switched) {
                as_log_warn("Virtual desktop SwitchDesktop(23H2) failed (hr=0x%08lX)", (unsigned long)hr);
            }
            desk->Release();
        }
        vd23->Release();
        sp->Release();
        return switched;
    }

    /* 3. Windows 11 22H2 (22621) */
    IVirtualDesktopManagerInternal22H2 *vd22 = nullptr;
    if (SUCCEEDED(sp->QueryService(k_clsid_vdmi_service, k_iid_vdmi_win11_22h2, (void **)&vd22)) && vd22) {
        IUnknown *desk = nullptr;
        if (SUCCEEDED(vd22->FindDesktop(desktop_id, &desk)) && desk) {
            hr = vd22->SwitchDesktop(hint_mon, desk);
            switched = SUCCEEDED(hr);
            if (!switched) {
                as_log_warn("Virtual desktop SwitchDesktop(22H2) failed (hr=0x%08lX)", (unsigned long)hr);
            }
            desk->Release();
        }
        vd22->Release();
        sp->Release();
        return switched;
    }

    /* 4. Windows 10 (1809-22H2) */
    IVirtualDesktopManagerInternalWin10 *vd10 = nullptr;
    if (SUCCEEDED(sp->QueryService(k_clsid_vdmi_service, k_iid_vdmi_win10, (void **)&vd10)) && vd10) {
        IUnknown *desk = nullptr;
        if (SUCCEEDED(vd10->FindDesktop(desktop_id, &desk)) && desk) {
            hr = vd10->SwitchDesktop(desk);
            switched = SUCCEEDED(hr);
            if (!switched) {
                as_log_warn("Virtual desktop SwitchDesktop(Win10) failed (hr=0x%08lX)", (unsigned long)hr);
            }
            desk->Release();
        }
        vd10->Release();
        sp->Release();
        return switched;
    }

    sp->Release();
    as_log_warn("Virtual desktop switch: no matching IVirtualDesktopManagerInternal IID for this Windows build");
    return FALSE;
}

extern "C" BOOL as_vdesk_switch_to_window_desktop(HWND hwnd)
{
    if (!hwnd || !IsWindow(hwnd)) return FALSE;

    GUID desktop_id = {};
    if (!as_vdesk_is_window_on_other_desktop(hwnd, &desktop_id)) {
        return TRUE; /* Already on current virtual desktop */
    }

    HMONITOR mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    if (switch_desktop_by_guid_com(&desktop_id, mon)) {
        return TRUE;
    }

    /* Graceful fallback: ask Windows shell to switch via SwitchToThisWindow */
    SwitchToThisWindow(hwnd, TRUE);
    return !as_vdesk_is_window_on_other_desktop(hwnd, nullptr);
}

extern "C" BOOL as_vdesk_probe_internal_api(int *out_desktop_count)
{
    if (out_desktop_count) *out_desktop_count = 0;

    IServiceProvider *sp = nullptr;
    HRESULT hr = CoCreateInstance(
        k_clsid_immersive_shell,
        nullptr,
        CLSCTX_LOCAL_SERVER,
        IID_IServiceProvider,
        (void **)&sp);
    if (FAILED(hr) || !sp) return FALSE;

    UINT cnt = 0;
    BOOL ok = FALSE;

    IVirtualDesktopManagerInternal24H2 *vd24 = nullptr;
    if (SUCCEEDED(sp->QueryService(k_clsid_vdmi_service, k_iid_vdmi_win11_24h2, (void **)&vd24)) && vd24) {
        ok = SUCCEEDED(vd24->GetCount(&cnt)) && cnt >= 1;
        vd24->Release();
    } else {
        IVirtualDesktopManagerInternal23H2 *vd23 = nullptr;
        if (SUCCEEDED(sp->QueryService(k_clsid_vdmi_service, k_iid_vdmi_win11_23h2, (void **)&vd23)) && vd23) {
            ok = SUCCEEDED(vd23->GetCount(&cnt)) && cnt >= 1;
            vd23->Release();
        } else {
            IVirtualDesktopManagerInternal22H2 *vd22 = nullptr;
            if (SUCCEEDED(sp->QueryService(k_clsid_vdmi_service, k_iid_vdmi_win11_22h2, (void **)&vd22)) && vd22) {
                ok = SUCCEEDED(vd22->GetCount(nullptr, &cnt)) && cnt >= 1;
                vd22->Release();
            } else {
                IVirtualDesktopManagerInternalWin10 *vd10 = nullptr;
                if (SUCCEEDED(sp->QueryService(k_clsid_vdmi_service, k_iid_vdmi_win10, (void **)&vd10)) && vd10) {
                    ok = SUCCEEDED(vd10->GetCount(&cnt)) && cnt >= 1;
                    vd10->Release();
                }
            }
        }
    }

    sp->Release();
    if (ok && out_desktop_count) *out_desktop_count = (int)cnt;
    return ok;
}

extern "C" void as_vdesk_shutdown(void)
{
    if (g_vdm) {
        g_vdm->Release();
        g_vdm = nullptr;
    }
}
