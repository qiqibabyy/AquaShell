using AquaShell.Native;

namespace AquaShell.Shell;

/// <summary>A display in physical pixels plus its DPI scale.</summary>
public sealed record MonitorInfo(IntPtr Handle, RECT Bounds, RECT WorkArea, bool IsPrimary, double Scale, string Device)
{
    public override string ToString() => $"{Device} {Bounds} scale={Scale:0.##} primary={IsPrimary}";
}

public static class Monitors
{
    public static List<MonitorInfo> All()
    {
        var list = new List<MonitorInfo>();
        User32.EnumDisplayMonitors(IntPtr.Zero, IntPtr.Zero, (IntPtr h, IntPtr _, ref RECT _, IntPtr _) =>
        {
            list.Add(FromHandle(h));
            return true;
        }, IntPtr.Zero);
        return list;
    }

    public static MonitorInfo FromHandle(IntPtr h)
    {
        var mi = User32.GetMonitorInfo(h);
        double scale = 1.0;
        if (ShellApi.GetDpiForMonitor(h, 0 /* MDT_EFFECTIVE_DPI */, out var dx, out _) == 0 && dx > 0) scale = dx / 96.0;
        return new MonitorInfo(h, mi.rcMonitor, mi.rcWork, (mi.dwFlags & User32.MONITORINFOF_PRIMARY) != 0, scale, mi.szDevice ?? "");
    }

    public static MonitorInfo Primary() =>
        FromHandle(User32.MonitorFromPoint(new POINT(0, 0), User32.MONITOR_DEFAULTTOPRIMARY));

    public static MonitorInfo UnderCursor()
    {
        User32.GetCursorPos(out var p);
        return FromHandle(User32.MonitorFromPoint(p, User32.MONITOR_DEFAULTTONEAREST));
    }

    public static MonitorInfo ForWindow(IntPtr hwnd) =>
        FromHandle(User32.MonitorFromWindow(hwnd, User32.MONITOR_DEFAULTTONEAREST));

    /// <summary>"primary" or "cursor" from config.</summary>
    public static MonitorInfo Resolve(string mode) => mode == "cursor" ? UnderCursor() : Primary();
}
