#include "system_controls.h"
#include <objbase.h>
#include <oleauto.h>
#include <wbemidl.h>
#include <wlanapi.h>
#include <shellapi.h>
#include <inspectable.h>
#include <asyncinfo.h>
#include <winstring.h>
#include <wchar.h>

namespace {

struct ComScope {
    bool uninit;
    ComScope() : uninit(false) {
        HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        if (hr == S_OK || hr == S_FALSE) {
            uninit = true;
        }
    }
    ~ComScope() {
        if (uninit) CoUninitialize();
    }
};

IWbemServices *connect_wmi_root_wmi()
{
    IWbemLocator *loc = nullptr;
    HRESULT hr = CoCreateInstance(
        CLSID_WbemLocator, nullptr, CLSCTX_INPROC_SERVER,
        IID_IWbemLocator, reinterpret_cast<void **>(&loc));
    if (FAILED(hr) || !loc) return nullptr;

    BSTR ns = SysAllocString(L"ROOT\\WMI");
    IWbemServices *svc = nullptr;
    if (ns) {
        hr = loc->ConnectServer(ns, nullptr, nullptr, nullptr, 0, nullptr, nullptr, &svc);
        SysFreeString(ns);
    }
    loc->Release();
    if (FAILED(hr) || !svc) return nullptr;

    CoSetProxyBlanket(
        svc,
        RPC_C_AUTHN_WINNT,
        RPC_C_AUTHZ_NONE,
        nullptr,
        RPC_C_AUTHN_LEVEL_CALL,
        RPC_C_IMP_LEVEL_IMPERSONATE,
        nullptr,
        EOAC_NONE);
    return svc;
}

} // namespace

extern "C" int as_ctrl_get_brightness(void)
{
    ComScope com;
    IWbemServices *svc = connect_wmi_root_wmi();
    if (!svc) return -1;

    int result = -1;
    BSTR lang = SysAllocString(L"WQL");
    BSTR query = SysAllocString(L"SELECT CurrentBrightness FROM WmiMonitorBrightness");
    IEnumWbemClassObject *en = nullptr;
    if (lang && query &&
        SUCCEEDED(svc->ExecQuery(lang, query, WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, nullptr, &en)) &&
        en) {
        IWbemClassObject *obj = nullptr;
        ULONG returned = 0;
        if (en->Next(1500, 1, &obj, &returned) == S_OK && returned == 1 && obj) {
            VARIANT v;
            VariantInit(&v);
            if (SUCCEEDED(obj->Get(L"CurrentBrightness", 0, &v, nullptr, nullptr))) {
                if (v.vt == VT_UI1) result = (int)v.bVal;
                else if (v.vt == VT_I4) result = (int)v.lVal;
                else if (v.vt == VT_UI4) result = (int)v.ulVal;
                else if (v.vt == VT_I2) result = (int)v.iVal;
                if (result < 0) result = 0;
                if (result > 100) result = 100;
            }
            VariantClear(&v);
            obj->Release();
        }
        en->Release();
    }
    if (lang) SysFreeString(lang);
    if (query) SysFreeString(query);
    svc->Release();
    return result;
}

extern "C" BOOL as_ctrl_set_brightness(int percent_0_100)
{
    if (percent_0_100 < 0) percent_0_100 = 0;
    if (percent_0_100 > 100) percent_0_100 = 100;

    ComScope com;
    IWbemServices *svc = connect_wmi_root_wmi();
    if (!svc) return FALSE;

    BOOL ok = FALSE;
    BSTR class_name = SysAllocString(L"WmiMonitorBrightnessMethods");
    IWbemClassObject *cls = nullptr;
    IWbemClassObject *in_def = nullptr;
    IWbemClassObject *in_params = nullptr;

    if (class_name && SUCCEEDED(svc->GetObject(class_name, 0, nullptr, &cls, nullptr)) && cls) {
        if (SUCCEEDED(cls->GetMethod(L"WmiSetBrightness", 0, &in_def, nullptr)) && in_def) {
            if (SUCCEEDED(in_def->SpawnInstance(0, &in_params)) && in_params) {
                VARIANT v_timeout;
                VariantInit(&v_timeout);
                v_timeout.vt = VT_I4;
                v_timeout.lVal = 1;
                in_params->Put(L"Timeout", 0, &v_timeout, CIM_UINT32);

                VARIANT v_bright;
                VariantInit(&v_bright);
                v_bright.vt = VT_UI1;
                v_bright.bVal = (BYTE)percent_0_100;
                in_params->Put(L"Brightness", 0, &v_bright, CIM_UINT8);

                BSTR lang = SysAllocString(L"WQL");
                BSTR query = SysAllocString(L"SELECT * FROM WmiMonitorBrightnessMethods");
                IEnumWbemClassObject *en = nullptr;
                if (lang && query &&
                    SUCCEEDED(svc->ExecQuery(lang, query, WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, nullptr, &en)) &&
                    en) {
                    IWbemClassObject *inst = nullptr;
                    ULONG ret = 0;
                    while (en->Next(1500, 1, &inst, &ret) == S_OK && ret == 1 && inst) {
                        VARIANT path;
                        VariantInit(&path);
                        if (SUCCEEDED(inst->Get(L"__RELPATH", 0, &path, nullptr, nullptr)) &&
                            path.vt == VT_BSTR && path.bstrVal) {
                            BSTR method = SysAllocString(L"WmiSetBrightness");
                            if (method) {
                                IWbemClassObject *out_params = nullptr;
                                if (SUCCEEDED(svc->ExecMethod(path.bstrVal, method, 0, nullptr, in_params, &out_params, nullptr))) {
                                    ok = TRUE;
                                }
                                if (out_params) out_params->Release();
                                SysFreeString(method);
                            }
                        }
                        VariantClear(&path);
                        inst->Release();
                    }
                    en->Release();
                }
                if (lang) SysFreeString(lang);
                if (query) SysFreeString(query);
                in_params->Release();
            }
            in_def->Release();
        }
        cls->Release();
    }
    if (class_name) SysFreeString(class_name);
    svc->Release();
    return ok;
}

extern "C" AsRadioState as_ctrl_get_wifi_state(void)
{
    DWORD version = 0;
    HANDLE wlan = nullptr;
    if (WlanOpenHandle(2, nullptr, &version, &wlan) != ERROR_SUCCESS || !wlan) {
        return AS_RADIO_UNAVAILABLE;
    }

    WLAN_INTERFACE_INFO_LIST *list = nullptr;
    AsRadioState state = AS_RADIO_UNAVAILABLE;
    if (WlanEnumInterfaces(wlan, nullptr, &list) == ERROR_SUCCESS && list && list->dwNumberOfItems > 0) {
        state = AS_RADIO_OFF;
        for (DWORD i = 0; i < list->dwNumberOfItems; i++) {
            DWORD bytes = 0;
            WLAN_RADIO_STATE *rs = nullptr;
            if (WlanQueryInterface(wlan, &list->InterfaceInfo[i].InterfaceGuid,
                    wlan_intf_opcode_radio_state, nullptr, &bytes,
                    reinterpret_cast<void **>(&rs), nullptr) == ERROR_SUCCESS && rs) {
                for (DWORD p = 0; p < rs->dwNumberOfPhys; p++) {
                    if (rs->PhyRadioState[p].dot11SoftwareRadioState == dot11_radio_state_on &&
                        rs->PhyRadioState[p].dot11HardwareRadioState == dot11_radio_state_on) {
                        state = AS_RADIO_ON;
                        break;
                    }
                }
                WlanFreeMemory(rs);
            }
            if (state == AS_RADIO_ON) break;
        }
    }
    if (list) WlanFreeMemory(list);
    WlanCloseHandle(wlan, nullptr);
    return state;
}

extern "C" BOOL as_ctrl_set_wifi_state(BOOL on)
{
    DWORD version = 0;
    HANDLE wlan = nullptr;
    if (WlanOpenHandle(2, nullptr, &version, &wlan) != ERROR_SUCCESS || !wlan) {
        return FALSE;
    }

    WLAN_INTERFACE_INFO_LIST *list = nullptr;
    BOOL any_ok = FALSE;
    if (WlanEnumInterfaces(wlan, nullptr, &list) == ERROR_SUCCESS && list) {
        for (DWORD i = 0; i < list->dwNumberOfItems; i++) {
            DWORD bytes = 0;
            WLAN_RADIO_STATE *rs = nullptr;
            DWORD phy_count = 1;
            if (WlanQueryInterface(wlan, &list->InterfaceInfo[i].InterfaceGuid,
                    wlan_intf_opcode_radio_state, nullptr, &bytes,
                    reinterpret_cast<void **>(&rs), nullptr) == ERROR_SUCCESS && rs) {
                if (rs->dwNumberOfPhys > 0) phy_count = rs->dwNumberOfPhys;
                WlanFreeMemory(rs);
            }
            for (DWORD p = 0; p < phy_count; p++) {
                WLAN_PHY_RADIO_STATE prs = {};
                prs.dwPhyIndex = p;
                prs.dot11SoftwareRadioState = on ? dot11_radio_state_on : dot11_radio_state_off;
                if (WlanSetInterface(wlan, &list->InterfaceInfo[i].InterfaceGuid,
                        wlan_intf_opcode_radio_state, sizeof(prs), &prs, nullptr) == ERROR_SUCCESS) {
                    any_ok = TRUE;
                }
            }
        }
    }
    if (list) WlanFreeMemory(list);
    WlanCloseHandle(wlan, nullptr);
    return any_ok;
}

namespace {

/* Windows.Devices.Radios through the raw WinRT ABI; the SDK projection headers are not in the toolchain. */
struct IRadioStatics : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE GetRadiosAsync(IInspectable **op) = 0;
};

struct IRadio : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE SetStateAsync(int state, IInspectable **op) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_StateChanged(void *handler, INT64 *token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_StateChanged(INT64 token) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_State(int *state) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Name(HSTRING *name) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Kind(int *kind) = 0;
};

struct IAsyncOperationRaw : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE put_Completed(void *handler) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Completed(void **handler) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetResults(void *results) = 0;
};

struct IVectorViewRaw : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE GetAt(UINT32 index, IInspectable **item) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Size(UINT32 *size) = 0;
};

const IID k_iid_radio_statics = { 0x5fb6a12e, 0x67cb, 0x46ae, { 0xaa, 0xe9, 0x65, 0x91, 0x9f, 0x86, 0xef, 0xf4 } };
const IID k_iid_radio = { 0x252118df, 0xb33e, 0x416a, { 0x87, 0x5f, 0x1c, 0xf3, 0x8a, 0xe2, 0xd8, 0x3e } };
const IID k_iid_async_info = { 0x00000036, 0x0000, 0x0000, { 0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46 } };

enum { k_radio_kind_bluetooth = 3, k_radio_state_on = 1, k_radio_state_off = 2, k_radio_access_allowed = 1 };

typedef HRESULT (WINAPI *RoGetActivationFactoryFn)(HSTRING, REFIID, void **);
typedef HRESULT (WINAPI *WindowsCreateStringFn)(PCWSTR, UINT32, HSTRING *);
typedef HRESULT (WINAPI *WindowsDeleteStringFn)(HSTRING);

BOOL wait_async(IInspectable *op, DWORD timeout_ms)
{
    IAsyncInfo *info = nullptr;
    if (FAILED(op->QueryInterface(k_iid_async_info, reinterpret_cast<void **>(&info))) || !info) return FALSE;
    AsyncStatus status = Started;
    ULONGLONG deadline = GetTickCount64() + timeout_ms;
    while (SUCCEEDED(info->get_Status(&status)) && status == Started && GetTickCount64() < deadline) {
        Sleep(10);
    }
    info->Release();
    return status == Completed;
}

/* Returns an AddRef'd Bluetooth radio, or nullptr. */
IRadio *find_bluetooth_radio()
{
    HMODULE combase = GetModuleHandleW(L"combase.dll");
    if (!combase) combase = LoadLibraryW(L"combase.dll");
    if (!combase) return nullptr;
    auto get_factory = reinterpret_cast<RoGetActivationFactoryFn>(
        reinterpret_cast<void *>(GetProcAddress(combase, "RoGetActivationFactory")));
    auto create_string = reinterpret_cast<WindowsCreateStringFn>(
        reinterpret_cast<void *>(GetProcAddress(combase, "WindowsCreateString")));
    auto delete_string = reinterpret_cast<WindowsDeleteStringFn>(
        reinterpret_cast<void *>(GetProcAddress(combase, "WindowsDeleteString")));
    if (!get_factory || !create_string || !delete_string) return nullptr;

    static const wchar_t k_class[] = L"Windows.Devices.Radios.Radio";
    HSTRING name = nullptr;
    if (FAILED(create_string(k_class, (UINT32)(ARRAYSIZE(k_class) - 1), &name))) return nullptr;
    IRadioStatics *statics = nullptr;
    HRESULT hr = get_factory(name, k_iid_radio_statics, reinterpret_cast<void **>(&statics));
    delete_string(name);
    if (FAILED(hr) || !statics) return nullptr;

    IRadio *found = nullptr;
    IInspectable *op = nullptr;
    if (SUCCEEDED(statics->GetRadiosAsync(&op)) && op) {
        IVectorViewRaw *list = nullptr;
        if (wait_async(op, 4000) &&
            SUCCEEDED(static_cast<IAsyncOperationRaw *>(op)->GetResults(&list)) && list) {
            UINT32 n = 0;
            list->get_Size(&n);
            for (UINT32 i = 0; i < n && !found; i++) {
                IInspectable *item = nullptr;
                if (FAILED(list->GetAt(i, &item)) || !item) continue;
                IRadio *radio = nullptr;
                if (SUCCEEDED(item->QueryInterface(k_iid_radio, reinterpret_cast<void **>(&radio))) && radio) {
                    int kind = 0;
                    if (SUCCEEDED(radio->get_Kind(&kind)) && kind == k_radio_kind_bluetooth) found = radio;
                    else radio->Release();
                }
                item->Release();
            }
            list->Release();
        }
        op->Release();
    }
    statics->Release();
    return found;
}

} // namespace

extern "C" AsRadioState as_ctrl_get_bluetooth_state(void)
{
    ComScope com;
    IRadio *radio = find_bluetooth_radio();
    if (!radio) return AS_RADIO_UNAVAILABLE;
    int state = 0;
    AsRadioState out = AS_RADIO_UNKNOWN;
    if (SUCCEEDED(radio->get_State(&state))) {
        out = state == k_radio_state_on ? AS_RADIO_ON : state == k_radio_state_off ? AS_RADIO_OFF : AS_RADIO_UNAVAILABLE;
    }
    radio->Release();
    return out;
}

extern "C" BOOL as_ctrl_set_bluetooth_state(BOOL on)
{
    ComScope com;
    IRadio *radio = find_bluetooth_radio();
    if (!radio) return FALSE;
    BOOL ok = FALSE;
    IInspectable *op = nullptr;
    if (SUCCEEDED(radio->SetStateAsync(on ? k_radio_state_on : k_radio_state_off, &op)) && op) {
        int access = 0;
        ok = wait_async(op, 6000) &&
            SUCCEEDED(static_cast<IAsyncOperationRaw *>(op)->GetResults(&access)) &&
            access == k_radio_access_allowed;
        op->Release();
    }
    radio->Release();
    return ok;
}

namespace {

/* QuietHours.dll (hosted by WpnUserService) backs the Windows 11 "Do not disturb" switch. The interfaces are
   undocumented; slot order matches build 26200. */
struct IQuietMomentsManager : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetAllQuietMomentModes() = 0;
    virtual HRESULT STDMETHODCALLTYPE GetQuietMoment() = 0;
    virtual HRESULT STDMETHODCALLTYPE TurnOffCurrentlyActiveQuietMoment() = 0;
};

struct IQuietHoursSettings : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE get_UserSelectedProfile(LPWSTR *id) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_UserSelectedProfile(LPCWSTR id) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetProfile() = 0;
    virtual HRESULT STDMETHODCALLTYPE GetAllProfileData() = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDisplayNameForProfile() = 0;
    virtual HRESULT STDMETHODCALLTYPE get_QuietMomentsManager(IUnknown **manager) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_OffProfileId(LPWSTR *id) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_ActiveQuietMomentProfile(LPWSTR *id) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetActiveQuietMomentProfile() = 0;
    virtual HRESULT STDMETHODCALLTYPE get_ActiveProfile(LPWSTR *id) = 0;
};

const CLSID k_clsid_quiet_hours = { 0xf53321fa, 0x34f8, 0x4b7f, { 0xb9, 0xa3, 0x36, 0x18, 0x77, 0xcb, 0x94, 0xcf } };
const IID k_iid_quiet_hours = { 0x6bff4732, 0x81ec, 0x4ffb, { 0xae, 0x67, 0xb6, 0xc1, 0xbc, 0x29, 0x63, 0x1f } };
const IID k_iid_quiet_moments = { 0xb0217783, 0x87b7, 0x422c, { 0xb9, 0x02, 0x5c, 0x14, 0x8c, 0x14, 0xf1, 0x50 } };
const wchar_t k_profile_off[] = L"Microsoft.QuietHoursProfile.Unrestricted";
const wchar_t k_profile_dnd[] = L"Microsoft.QuietHoursProfile.PriorityOnly";

IQuietHoursSettings *quiet_hours()
{
    IQuietHoursSettings *q = nullptr;
    if (FAILED(CoCreateInstance(k_clsid_quiet_hours, nullptr, CLSCTX_ALL, k_iid_quiet_hours,
            reinterpret_cast<void **>(&q)))) {
        return nullptr;
    }
    return q;
}

BOOL active_profile_is_off(IQuietHoursSettings *q, BOOL *out_off)
{
    LPWSTR id = nullptr;
    if (FAILED(q->get_ActiveProfile(&id)) || !id) return FALSE;
    *out_off = _wcsicmp(id, k_profile_off) == 0;
    CoTaskMemFree(id);
    return TRUE;
}

} // namespace

extern "C" AsRadioState as_ctrl_get_focus_state(void)
{
    ComScope com;
    IQuietHoursSettings *q = quiet_hours();
    if (!q) return AS_RADIO_UNAVAILABLE;
    BOOL off = TRUE;
    AsRadioState out = active_profile_is_off(q, &off) ? (off ? AS_RADIO_OFF : AS_RADIO_ON) : AS_RADIO_UNKNOWN;
    q->Release();
    return out;
}

extern "C" BOOL as_ctrl_set_focus_state(BOOL on)
{
    ComScope com;
    IQuietHoursSettings *q = quiet_hours();
    if (!q) return FALSE;
    BOOL ok = SUCCEEDED(q->put_UserSelectedProfile(on ? k_profile_dnd : k_profile_off));
    BOOL off = TRUE;
    if (ok && !on && active_profile_is_off(q, &off) && !off) {
        IUnknown *unk = nullptr;
        IQuietMomentsManager *moments = nullptr;
        if (SUCCEEDED(q->get_QuietMomentsManager(&unk)) && unk &&
            SUCCEEDED(unk->QueryInterface(k_iid_quiet_moments, reinterpret_cast<void **>(&moments))) && moments) {
            moments->TurnOffCurrentlyActiveQuietMoment();
            moments->Release();
        }
        if (unk) unk->Release();
    }
    if (ok && active_profile_is_off(q, &off)) ok = (off == !on);
    q->Release();
    return ok;
}

namespace {

typedef DWORD (WINAPI *PowerGetOverlayFn)(GUID *);
typedef DWORD (WINAPI *PowerSetOverlayFn)(const GUID *);

const GUID k_overlay_efficiency = { 0x961cc777, 0x2547, 0x4f9d, { 0x81, 0x74, 0x7d, 0x86, 0x18, 0x1b, 0x8a, 0x7a } };
const GUID k_overlay_balanced = { 0, 0, 0, { 0, 0, 0, 0, 0, 0, 0, 0 } };
const GUID k_overlay_performance = { 0xded574b5, 0x45a0, 0x4f42, { 0x87, 0x37, 0x46, 0x34, 0x5c, 0x09, 0xc2, 0x38 } };

FARPROC powrprof_proc(const char *name)
{
    HMODULE mod = GetModuleHandleW(L"powrprof.dll");
    if (!mod) mod = LoadLibraryW(L"powrprof.dll");
    return mod ? GetProcAddress(mod, name) : nullptr;
}

} // namespace

extern "C" AsPowerMode as_ctrl_get_power_mode(void)
{
    auto get = reinterpret_cast<PowerGetOverlayFn>(
        reinterpret_cast<void *>(powrprof_proc("PowerGetEffectiveOverlayScheme")));
    GUID g = {};
    if (!get || get(&g) != ERROR_SUCCESS) return AS_POWER_MODE_UNKNOWN;
    if (IsEqualGUID(g, k_overlay_efficiency)) return AS_POWER_MODE_EFFICIENCY;
    if (IsEqualGUID(g, k_overlay_performance)) return AS_POWER_MODE_PERFORMANCE;
    return AS_POWER_MODE_BALANCED;
}

extern "C" BOOL as_ctrl_set_power_mode(AsPowerMode mode)
{
    auto set = reinterpret_cast<PowerSetOverlayFn>(
        reinterpret_cast<void *>(powrprof_proc("PowerSetActiveOverlayScheme")));
    if (!set) return FALSE;
    const GUID *g = mode == AS_POWER_MODE_EFFICIENCY ? &k_overlay_efficiency :
        mode == AS_POWER_MODE_PERFORMANCE ? &k_overlay_performance : &k_overlay_balanced;
    return set(g) == ERROR_SUCCESS;
}

extern "C" BOOL as_ctrl_open_settings_uri(const wchar_t *uri)
{
    if (!uri || !uri[0]) return FALSE;
    SHELLEXECUTEINFOW sei = {};
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_FLAG_NO_UI;
    sei.lpVerb = L"open";
    sei.lpFile = uri;
    sei.nShow = SW_SHOWNORMAL;
    return ShellExecuteExW(&sei);
}
