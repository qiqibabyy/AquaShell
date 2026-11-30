using System.Net.NetworkInformation;
using System.Runtime.InteropServices;
using System.Text;

namespace AquaShell.SystemStatus;

public enum NetworkKind { None, WiFi, Ethernet, Other }

public sealed record NetworkState(NetworkKind Kind, string Label, string? Ssid);

/// <summary>
/// Current connection from the OS (PRD B4, 11.16): which physical adapter is up with a gateway,
/// ignoring VPN / proxy tunnels such as Tailscale, WireGuard or Clash TAP adapters.
/// SSID comes from the WLAN API; on Windows 11 24H2+ it needs location permission, otherwise
/// the label falls back to "Wi-Fi".
/// </summary>
public static class NetworkStatus
{
    private static readonly string[] VirtualHints =
        { "virtual", "hyper-v", "vmware", "virtualbox", "tap-", "tap ", "wireguard", "tailscale", "loopback", "vpn", "clash", "wintun", "zerotier", "npcap", "bluetooth" };

    public static NetworkState Read()
    {
        NetworkKind best = NetworkKind.None;
        try
        {
            foreach (var ni in NetworkInterface.GetAllNetworkInterfaces())
            {
                if (ni.OperationalStatus != OperationalStatus.Up) continue;
                var desc = (ni.Description + " " + ni.Name).ToLowerInvariant();
                if (VirtualHints.Any(desc.Contains)) continue;
                bool hasGateway;
                try { hasGateway = ni.GetIPProperties().GatewayAddresses.Any(g => !g.Address.Equals(System.Net.IPAddress.Any) && !g.Address.Equals(System.Net.IPAddress.IPv6Any)); }
                catch { hasGateway = false; }
                if (!hasGateway) continue;

                var kind = ni.NetworkInterfaceType switch
                {
                    NetworkInterfaceType.Wireless80211 => NetworkKind.WiFi,
                    NetworkInterfaceType.Ethernet or NetworkInterfaceType.GigabitEthernet or NetworkInterfaceType.FastEthernetT => NetworkKind.Ethernet,
                    _ => NetworkKind.Other,
                };
                if (kind == NetworkKind.WiFi) { best = kind; break; }
                if (best == NetworkKind.None || (best == NetworkKind.Other && kind == NetworkKind.Ethernet)) best = kind;
            }
        }
        catch { /* treat as offline */ }

        return best switch
        {
            NetworkKind.WiFi => WiFiState(),
            NetworkKind.Ethernet => new NetworkState(NetworkKind.Ethernet, "以太网", null),
            NetworkKind.Other => new NetworkState(NetworkKind.Other, "已连接", null),
            _ => new NetworkState(NetworkKind.None, "未连接", null),
        };
    }

    private static NetworkState WiFiState()
    {
        var ssid = TryGetSsid();
        return new NetworkState(NetworkKind.WiFi, ssid ?? "Wi-Fi", ssid);
    }

    // ---- WLAN API ----
    [DllImport("wlanapi.dll")] private static extern int WlanOpenHandle(uint clientVersion, IntPtr reserved, out uint negotiated, out IntPtr handle);
    [DllImport("wlanapi.dll")] private static extern int WlanCloseHandle(IntPtr handle, IntPtr reserved);
    [DllImport("wlanapi.dll")] private static extern int WlanEnumInterfaces(IntPtr handle, IntPtr reserved, out IntPtr list);
    [DllImport("wlanapi.dll")] private static extern int WlanQueryInterface(IntPtr handle, ref Guid iface, int opCode, IntPtr reserved, out int size, out IntPtr data, out int valueType);
    [DllImport("wlanapi.dll")] private static extern void WlanFreeMemory(IntPtr p);

    public static string? TryGetSsid()
    {
        IntPtr handle = IntPtr.Zero, list = IntPtr.Zero;
        try
        {
            if (WlanOpenHandle(2, IntPtr.Zero, out _, out handle) != 0) return null;
            if (WlanEnumInterfaces(handle, IntPtr.Zero, out list) != 0) return null;
            int count = Marshal.ReadInt32(list);
            // WLAN_INTERFACE_INFO_LIST: dwNumberOfItems, dwIndex, then items of 532 bytes (GUID + 256 WCHAR + state).
            for (int i = 0; i < count; i++)
            {
                var item = list + 8 + i * 532;
                var guid = Marshal.PtrToStructure<Guid>(item);
                int state = Marshal.ReadInt32(item + 16 + 512);
                if (state != 1 /* wlan_interface_state_connected */) continue;
                if (WlanQueryInterface(handle, ref guid, 7 /* current_connection */, IntPtr.Zero, out _, out var data, out _) != 0) continue;
                try
                {
                    // WLAN_CONNECTION_ATTRIBUTES: state(4) mode(4) profileName(512) then DOT11_SSID { len(4), bytes[32] }
                    var ssidPtr = data + 4 + 4 + 512;
                    int len = Marshal.ReadInt32(ssidPtr);
                    if (len <= 0 || len > 32) continue;
                    var bytes = new byte[len];
                    Marshal.Copy(ssidPtr + 4, bytes, 0, len);
                    var ssid = Encoding.UTF8.GetString(bytes);
                    return string.IsNullOrWhiteSpace(ssid) ? null : ssid;
                }
                finally { WlanFreeMemory(data); }
            }
            return null;
        }
        catch { return null; }
        finally
        {
            if (list != IntPtr.Zero) WlanFreeMemory(list);
            if (handle != IntPtr.Zero) WlanCloseHandle(handle, IntPtr.Zero);
        }
    }
}
