using System.Windows.Threading;
using AquaShell.Native;

namespace AquaShell.Shell;

/// <summary>
/// Detects a fullscreen foreground app (game, F11 browser, slideshow) on the shell's monitor (PRD F3).
/// Checks run on foreground changes and on a 1 s timer, both cheap (two Win32 calls).
/// Leaving fullscreen is reported only after 300 ms of stability to avoid flicker while games start.
/// </summary>
public sealed class FullscreenMonitor : IDisposable
{
    private static readonly HashSet<string> ShellClasses = new(StringComparer.OrdinalIgnoreCase)
    {
        "Progman", "WorkerW", "Shell_TrayWnd", "Shell_SecondaryTrayWnd", "XamlExplorerHostIslandWindow",
        "Windows.UI.Core.CoreWindow", "ForegroundStaging", "MultitaskingViewFrame", "TaskListThumbnailWnd",
    };

    private readonly DispatcherTimer _poll;
    private readonly DispatcherTimer _exitDelay;
    private readonly Func<IntPtr, bool> _isOwnWindow;
    private readonly Func<IntPtr> _shellMonitor;

    public bool IsFullscreen { get; private set; }
    public event Action<bool>? Changed;

    public FullscreenMonitor(Func<IntPtr, bool> isOwnWindow, Func<IntPtr> shellMonitor)
    {
        _isOwnWindow = isOwnWindow;
        _shellMonitor = shellMonitor;
        _poll = new DispatcherTimer(DispatcherPriority.Background) { Interval = TimeSpan.FromSeconds(1) };
        _poll.Tick += (_, _) => Check();
        _exitDelay = new DispatcherTimer { Interval = TimeSpan.FromMilliseconds(300) };
        _exitDelay.Tick += (_, _) =>
        {
            _exitDelay.Stop();
            if (!Detect()) Set(false);
        };
        _poll.Start();
    }

    /// <summary>Call on foreground change or when the shell reports ABN_FULLSCREENAPP.</summary>
    public void Check()
    {
        bool now = Detect();
        if (now)
        {
            _exitDelay.Stop();
            Set(true);
        }
        else if (IsFullscreen && !_exitDelay.IsEnabled)
        {
            _exitDelay.Start();
        }
    }

    private void Set(bool value)
    {
        if (IsFullscreen == value) return;
        IsFullscreen = value;
        Core.Log.Info($"Fullscreen app {(value ? "entered" : "left")}");
        Changed?.Invoke(value);
    }

    private bool Detect()
    {
        var fg = User32.GetForegroundWindow();
        if (fg == IntPtr.Zero || _isOwnWindow(fg)) return false;
        if (ShellClasses.Contains(User32.GetClassName(fg))) return false;

        var mon = User32.MonitorFromWindow(fg, User32.MONITOR_DEFAULTTONEAREST);
        if (mon != _shellMonitor()) return false;

        if (ShellApi.SHQueryUserNotificationState(out int state) == 0 &&
            state is ShellApi.QUNS_RUNNING_D3D_FULLSCREEN or ShellApi.QUNS_PRESENTATION_MODE)
            return true;

        if (!User32.GetWindowRect(fg, out var r)) return false;
        var m = User32.GetMonitorInfo(mon).rcMonitor;
        bool coversMonitor = r.Left <= m.Left && r.Top <= m.Top && r.Right >= m.Right && r.Bottom >= m.Bottom;
        if (!coversMonitor) return false;
        // A normal maximized window keeps its caption; a fullscreen one drops it.
        long style = User32.GetStyle(fg);
        return (style & User32.WS_CAPTION) != User32.WS_CAPTION;
    }

    public void Dispose()
    {
        _poll.Stop();
        _exitDelay.Stop();
    }
}
