#include "system_controls.h"
#include <objbase.h>
#include <oleauto.h>
#include <wbemidl.h>
#include <wlanapi.h>
#include <shellapi.h>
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

typedef struct {
    DWORD dwSize;
} AsBthFindRadioParams;

typedef HANDLE (WINAPI *BthFindFirstRadioFn)(const AsBthFindRadioParams *, HANDLE *);
typedef BOOL (WINAPI *BthFindRadioCloseFn)(HANDLE);

} // namespace

extern "C" AsRadioState as_ctrl_get_bluetooth_state(void)
{
    HMODULE mod = LoadLibraryW(L"bthprops.cpl");
    if (!mod) return AS_RADIO_UNKNOWN;
    auto find_first = reinterpret_cast<BthFindFirstRadioFn>(
        reinterpret_cast<void *>(GetProcAddress(mod, "BluetoothFindFirstRadio")));
    auto find_close = reinterpret_cast<BthFindRadioCloseFn>(
        reinterpret_cast<void *>(GetProcAddress(mod, "BluetoothFindRadioClose")));
    AsRadioState state = AS_RADIO_UNKNOWN;
    if (find_first && find_close) {
        AsBthFindRadioParams params = { sizeof(params) };
        HANDLE radio = nullptr;
        HANDLE find = find_first(&params, &radio);
        if (find) {
            state = AS_RADIO_ON;
            if (radio) CloseHandle(radio);
            find_close(find);
        } else {
            state = AS_RADIO_OFF;
        }
    }
    FreeLibrary(mod);
    return state;
}

extern "C" BOOL as_ctrl_set_bluetooth_state(BOOL on)
{
    (void)on;
    /* Win32 desktop Bluetooth radio power toggle is restricted to Windows Settings/WinRT;
       Control Center cleanly degrades to opening ms-settings:bluetooth with status feedback (PRD B5). */
    return FALSE;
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
