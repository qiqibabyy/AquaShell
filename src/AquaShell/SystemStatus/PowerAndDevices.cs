using System.Diagnostics;
using System.Management;
using AquaShell.Core;
using AquaShell.Native;
using Microsoft.Win32;

namespace AquaShell.SystemStatus;

public sealed record BatteryState(bool HasBattery, int Percent, bool Charging, bool OnAc, TimeSpan? Remaining);

public static class Battery
{
    public static BatteryState Read()
    {
        if (!ShellApi.GetSystemPowerStatus(out var s)) return new(false, 0, false, true, null);
        bool hasBattery = (s.BatteryFlag & 128) == 0 && s.BatteryFlag != 255 && s.BatteryLifePercent != 255;
        bool charging = (s.BatteryFlag & 8) != 0;
        bool onAc = s.ACLineStatus == 1;
        TimeSpan? remaining = s.BatteryLifeTime > 0 ? TimeSpan.FromSeconds(s.BatteryLifeTime) : null;
        return new(hasBattery, Math.Min(100, (int)s.BatteryLifePercent), charging, onAc, remaining);
    }
}

/// <summary>Laptop panel brightness through WMI (PRD B5). Hidden when no controllable display exists.</summary>
public static class Brightness
{
    public static int? Read()
    {
        try
        {
            using var searcher = new ManagementObjectSearcher(@"root\WMI", "SELECT CurrentBrightness FROM WmiMonitorBrightness");
            foreach (ManagementObject o in searcher.Get())
            {
                using (o) return Convert.ToInt32(o["CurrentBrightness"]);
            }
        }
        catch { /* no WMI brightness on desktops / external monitors */ }
        return null;
    }

    public static void Set(int percent)
    {
        try
        {
            using var searcher = new ManagementObjectSearcher(@"root\WMI", "SELECT * FROM WmiMonitorBrightnessMethods");
            foreach (ManagementObject o in searcher.Get())
            {
                using (o) o.InvokeMethod("WmiSetBrightness", new object[] { (uint)1, (byte)Math.Clamp(percent, 0, 100) });
            }
        }
        catch (Exception ex) { Log.Warn($"Set brightness failed: {ex.Message}"); }
    }
}

/// <summary>Wi-Fi / Bluetooth radios through WinRT (PRD B5). Callers fall back to Settings on failure.</summary>
public static class Radios
{
    public static async Task<bool?> GetStateAsync(Windows.Devices.Radios.RadioKind kind)
    {
        try
        {
            var radios = await Windows.Devices.Radios.Radio.GetRadiosAsync();
            var r = radios.FirstOrDefault(x => x.Kind == kind);
            return r == null ? null : r.State == Windows.Devices.Radios.RadioState.On;
        }
        catch { return null; }
    }

    /// <summary>Returns true if the radio was switched; false means the caller should open Settings instead.</summary>
    public static async Task<bool> SetStateAsync(Windows.Devices.Radios.RadioKind kind, bool on)
    {
        try
        {
            var access = await Windows.Devices.Radios.Radio.RequestAccessAsync();
            if (access != Windows.Devices.Radios.RadioAccessStatus.Allowed) return false;
            var radios = await Windows.Devices.Radios.Radio.GetRadiosAsync();
            var r = radios.FirstOrDefault(x => x.Kind == kind);
            if (r == null) return false;
            var result = await r.SetStateAsync(on ? Windows.Devices.Radios.RadioState.On : Windows.Devices.Radios.RadioState.Off);
            return result == Windows.Devices.Radios.RadioAccessStatus.Allowed;
        }
        catch (Exception ex)
        {
            Log.Warn($"Radio {kind} toggle failed: {ex.Message}");
            return false;
        }
    }
}

public static class SystemTheme
{
    public static bool AppsUseDarkMode()
    {
        try
        {
            using var k = Registry.CurrentUser.OpenSubKey(@"Software\Microsoft\Windows\CurrentVersion\Themes\Personalize");
            return k?.GetValue("AppsUseLightTheme") is int v && v == 0;
        }
        catch { return false; }
    }
}

/// <summary>Sleep / restart / shutdown / lock. Callers must confirm first (PRD B2).</summary>
public static class PowerActions
{
    public static void Sleep()
    {
        if (!ShellApi.SetSuspendState(false, false, false)) Log.Warn("SetSuspendState failed");
    }

    public static void Restart() => RunShutdown("/r /t 0");
    public static void Shutdown() => RunShutdown("/s /t 0");
    public static void Lock() => User32.LockWorkStation();

    private static void RunShutdown(string args)
    {
        try
        {
            Process.Start(new ProcessStartInfo(System.IO.Path.Combine(Environment.SystemDirectory, "shutdown.exe"), args)
            { UseShellExecute = false, CreateNoWindow = true });
        }
        catch (Exception ex) { Log.Error("shutdown.exe failed", ex); }
    }
}

public static class RecycleBin
{
    public static (long Items, long Bytes) Query()
    {
        var info = new SHQUERYRBINFO { cbSize = System.Runtime.InteropServices.Marshal.SizeOf<SHQUERYRBINFO>() };
        return ShellApi.SHQueryRecycleBinW(null, ref info) == 0 ? (info.i64NumItems, info.i64Size) : (0, 0);
    }

    public static bool IsEmpty => Query().Items == 0;

    public static void Empty(IntPtr owner)
    {
        // The confirmation is ours (shown before calling); Windows' own dialog is suppressed.
        int hr = ShellApi.SHEmptyRecycleBinW(owner, null, ShellApi.SHERB_NOCONFIRMATION);
        if (hr != 0 && hr != unchecked((int)0x8000FFFF)) Log.Warn($"SHEmptyRecycleBin hr=0x{hr:X8}");
    }

    public static void Open() => _ = Apps.Launcher.ShellOpenAsync("shell:RecycleBinFolder");
}

public static class Autostart
{
    private const string RunKey = @"Software\Microsoft\Windows\CurrentVersion\Run";
    private const string Name = "AquaShell";

    public static bool IsEnabled()
    {
        using var k = Registry.CurrentUser.OpenSubKey(RunKey);
        return k?.GetValue(Name) is string;
    }

    public static void Set(bool enabled)
    {
        try
        {
            using var k = Registry.CurrentUser.CreateSubKey(RunKey);
            if (enabled) k.SetValue(Name, $"\"{Paths.ExePath}\" --autostart");
            else k.DeleteValue(Name, false);
            Log.Info($"Autostart {(enabled ? "enabled" : "disabled")}");
        }
        catch (Exception ex) { Log.Error("Autostart change failed", ex); }
    }
}
