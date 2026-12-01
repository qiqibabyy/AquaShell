#define WIN32_LEAN_AND_MEAN
#define COBJMACROS
#include <windows.h>
#include <initguid.h>
#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include <wlanapi.h>
#include "menu_status.h"

wchar_t menu_volume_glyph(void)
{
    HRESULT apartment = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    if (FAILED(apartment) && apartment != RPC_E_CHANGED_MODE) return 0xE74F;
    IMMDeviceEnumerator *enumerator = NULL;
    IMMDevice *device = NULL;
    IAudioEndpointVolume *endpoint = NULL;
    wchar_t glyph = 0xE74F;
    if (SUCCEEDED(CoCreateInstance(&CLSID_MMDeviceEnumerator, NULL, CLSCTX_ALL,
        &IID_IMMDeviceEnumerator, (void **)&enumerator)) &&
        SUCCEEDED(IMMDeviceEnumerator_GetDefaultAudioEndpoint(enumerator, eRender, eMultimedia, &device)) &&
        SUCCEEDED(IMMDevice_Activate(device, &IID_IAudioEndpointVolume, CLSCTX_ALL, NULL, (void **)&endpoint))) {
        float volume = 0;
        BOOL muted = FALSE;
        if (SUCCEEDED(IAudioEndpointVolume_GetMasterVolumeLevelScalar(endpoint, &volume)) &&
            SUCCEEDED(IAudioEndpointVolume_GetMute(endpoint, &muted)) && !muted)
            glyph = volume < 0.01f ? 0xE992 : volume < 0.34f ? 0xE993 : volume < 0.67f ? 0xE994 : 0xE995;
    }
    if (endpoint) IAudioEndpointVolume_Release(endpoint);
    if (device) IMMDevice_Release(device);
    if (enumerator) IMMDeviceEnumerator_Release(enumerator);
    if (SUCCEEDED(apartment)) CoUninitialize();
    return glyph;
}

wchar_t menu_network_glyph(wchar_t *name, int capacity)
{
    name[0] = 0;
    DWORD version = 0;
    HANDLE wlan = NULL;
    WLAN_INTERFACE_INFO_LIST *interfaces = NULL;
    wchar_t glyph = 0xEB5E;
    if (WlanOpenHandle(2, NULL, &version, &wlan) != ERROR_SUCCESS) return glyph;
    if (WlanEnumInterfaces(wlan, NULL, &interfaces) == ERROR_SUCCESS && interfaces) {
        for (DWORD i = 0; i < interfaces->dwNumberOfItems; i++) {
            WLAN_INTERFACE_INFO *adapter = &interfaces->InterfaceInfo[i];
            if (adapter->isState != wlan_interface_state_connected) continue;
            glyph = 0xE701;
            lstrcpynW(name, L"Wi-Fi", capacity);
            DWORD bytes = 0;
            WLAN_CONNECTION_ATTRIBUTES *connection = NULL;
            if (WlanQueryInterface(wlan, &adapter->InterfaceGuid, wlan_intf_opcode_current_connection,
                NULL, &bytes, (void **)&connection, NULL) == ERROR_SUCCESS && connection) {
                DOT11_SSID *ssid = &connection->wlanAssociationAttributes.dot11Ssid;
                if (ssid->uSSIDLength > 0 && ssid->uSSIDLength <= sizeof(ssid->ucSSID)) {
                    wchar_t label[33];
                    int len = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (char *)ssid->ucSSID,
                        (int)ssid->uSSIDLength, label, ARRAYSIZE(label) - 1);
                    if (len > 0) {
                        label[len] = 0;
                        lstrcpynW(name, label, capacity);
                    }
                }
                WlanFreeMemory(connection);
            }
            break;
        }
    }
    if (interfaces) WlanFreeMemory(interfaces);
    WlanCloseHandle(wlan, NULL);
    return glyph;
}
