using System.Runtime.InteropServices;
using System.Windows.Interop;
using AquaShell.Core;
using AquaShell.Native;

namespace AquaShell.Shell;

/// <summary>
/// Reserves a strip of the work area for a shell window via SHAppBarMessage (PRD 2.3 / B1).
/// Maximized windows then stop at the reserved edge. Always call <see cref="Remove"/> on exit.
/// </summary>
public sealed class AppBar : IDisposable
{
    private static readonly uint CallbackMessage = User32.RegisterWindowMessageW("AquaShell.AppBarCallback");

    private readonly IntPtr _hwnd;
    private readonly uint _edge;
    private HwndSource? _source;
    private MonitorInfo? _monitor;
    private int _thicknessPx;

    public bool IsRegistered { get; private set; }

    /// <summary>Raised when the shell reports a fullscreen app opening (true) or closing (false) on our monitor.</summary>
    public event Action<bool>? FullscreenChanged;

    /// <summary>Raised when the shell asks us to recompute position (taskbar moved, resolution change, ...).</summary>
    public event Action? PositionChanged;

    private static readonly List<AppBar> Live = new();

    /// <summary>Emergency path for crashes and session end: drop every reservation we hold.</summary>
    public static void RemoveAll()
    {
        AppBar[] bars;
        lock (Live) bars = Live.ToArray();
        foreach (var b in bars)
        {
            try { b.Remove(); } catch { /* best effort */ }
        }
    }

    public AppBar(IntPtr hwnd, uint edge)
    {
        lock (Live) Live.Add(this);
        _hwnd = hwnd;
        _edge = edge;
        _source = HwndSource.FromHwnd(hwnd);
        _source?.AddHook(WndProc);
    }

    private APPBARDATA Data() => new() { cbSize = Marshal.SizeOf<APPBARDATA>(), hWnd = _hwnd, uCallbackMessage = CallbackMessage, uEdge = _edge };

    /// <summary>Register (if needed) and reserve <paramref name="thicknessPx"/> physical pixels on the given monitor edge.</summary>
    public RECT Reserve(MonitorInfo monitor, int thicknessPx)
    {
        _monitor = monitor;
        _thicknessPx = thicknessPx;
        var abd = Data();
        if (!IsRegistered)
        {
            if (ShellApi.SHAppBarMessage(ShellApi.ABM_NEW, ref abd) == UIntPtr.Zero)
            {
                Log.Warn("ABM_NEW failed; the bar will overlap windows instead of reserving space.");
                return FallbackRect(monitor, thicknessPx);
            }
            IsRegistered = true;
        }

        abd = Data();
        abd.rc = monitor.Bounds;
        if (_edge == ShellApi.ABE_TOP) abd.rc.Bottom = abd.rc.Top + thicknessPx;
        else abd.rc.Top = abd.rc.Bottom - thicknessPx;

        ShellApi.SHAppBarMessage(ShellApi.ABM_QUERYPOS, ref abd);
        // The shell may have moved one side; re-apply our thickness from the edge it left us.
        if (_edge == ShellApi.ABE_TOP) abd.rc.Bottom = abd.rc.Top + thicknessPx;
        else abd.rc.Top = abd.rc.Bottom - thicknessPx;

        // Re-sending an identical ABM_SETPOS makes the shell notify every other AppBar again,
        // and two bars answering each other would loop forever. Only set when it changed.
        if (_hasReserved && SameRect(abd.rc, _lastRect)) return abd.rc;
        ShellApi.SHAppBarMessage(ShellApi.ABM_SETPOS, ref abd);
        _lastRect = abd.rc;
        _hasReserved = true;
        Log.Info($"AppBar edge={_edge} reserved {abd.rc} on {monitor.Device}");
        return abd.rc;
    }

    private RECT _lastRect;
    private bool _hasReserved;

    private static bool SameRect(RECT a, RECT b) => a.Left == b.Left && a.Top == b.Top && a.Right == b.Right && a.Bottom == b.Bottom;

    private RECT FallbackRect(MonitorInfo m, int t)
    {
        var r = m.Bounds;
        if (_edge == ShellApi.ABE_TOP) r.Bottom = r.Top + t; else r.Top = r.Bottom - t;
        return r;
    }

    public void Remove()
    {
        if (!IsRegistered) return;
        var abd = Data();
        ShellApi.SHAppBarMessage(ShellApi.ABM_REMOVE, ref abd);
        IsRegistered = false;
        _hasReserved = false;
        Log.Info($"AppBar edge={_edge} removed");
    }

    private IntPtr WndProc(IntPtr hwnd, int msg, IntPtr wParam, IntPtr lParam, ref bool handled)
    {
        if (msg == CallbackMessage && IsRegistered)
        {
            switch (wParam.ToInt32())
            {
                case ShellApi.ABN_POSCHANGED:
                    PositionChanged?.Invoke(); // owner calls Reserve again; it is a no-op when nothing moved
                    break;
                case ShellApi.ABN_FULLSCREENAPP:
                    FullscreenChanged?.Invoke(lParam != IntPtr.Zero);
                    break;
            }
            handled = true;
        }
        else if (IsRegistered && msg == User32.WM_ACTIVATE)
        {
            var abd = Data();
            ShellApi.SHAppBarMessage(ShellApi.ABM_ACTIVATE, ref abd);
        }
        else if (IsRegistered && msg == User32.WM_WINDOWPOSCHANGED)
        {
            var abd = Data();
            ShellApi.SHAppBarMessage(ShellApi.ABM_WINDOWPOSCHANGED, ref abd);
        }
        return IntPtr.Zero;
    }

    public void Dispose()
    {
        Remove();
        _source?.RemoveHook(WndProc);
        _source = null;
    }
}
