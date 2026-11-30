using System.IO;
using System.Windows.Threading;
using AquaShell.Core;
using AquaShell.Native;

namespace AquaShell.Apps;

public sealed record WindowInfo(IntPtr Hwnd, string Title, uint Pid, string? ExePath, string? Aumid, bool IsMinimized, string ClassName);

/// <summary>
/// Keeps the list of "taskbar-visible" top-level windows current using SetWinEventHook
/// (out-of-context, on the UI thread's message loop) plus EnumWindows (PRD M4 / 11.2 / 11.3).
/// The hook callback only schedules work; enumeration happens on a short debounce.
/// </summary>
public sealed class WindowTracker : IDisposable
{
    private const uint EVENT_SYSTEM_FOREGROUND = 0x0003;
    private const uint EVENT_SYSTEM_MINIMIZESTART = 0x0016;
    private const uint EVENT_SYSTEM_MINIMIZEEND = 0x0017;
    private const uint EVENT_OBJECT_CREATE = 0x8000;
    private const uint EVENT_OBJECT_DESTROY = 0x8001;
    private const uint EVENT_OBJECT_SHOW = 0x8002;
    private const uint EVENT_OBJECT_HIDE = 0x8003;
    private const uint EVENT_OBJECT_NAMECHANGE = 0x800C;
    private const uint EVENT_OBJECT_CLOAKED = 0x8017;
    private const uint EVENT_OBJECT_UNCLOAKED = 0x8018;
    private const uint WINEVENT_OUTOFCONTEXT = 0x0000;
    private const uint WINEVENT_SKIPOWNPROCESS = 0x0002;

    private delegate void WinEventDelegate(IntPtr hook, uint evt, IntPtr hwnd, int idObject, int idChild, uint thread, uint time);

    [System.Runtime.InteropServices.DllImport("user32.dll")]
    private static extern IntPtr SetWinEventHook(uint min, uint max, IntPtr mod, WinEventDelegate proc, uint pid, uint tid, uint flags);
    [System.Runtime.InteropServices.DllImport("user32.dll")]
    private static extern bool UnhookWinEvent(IntPtr hook);

    private static readonly HashSet<string> IgnoredClasses = new(StringComparer.Ordinal)
    {
        "Progman", "WorkerW", "Shell_TrayWnd", "Shell_SecondaryTrayWnd", "Windows.UI.Core.CoreWindow",
        "XamlExplorerHostIslandWindow", "ForegroundStaging", "MultitaskingViewFrame", "TaskListThumbnailWnd",
        "Shell_InputSwitchTopLevelWindow", "NotifyIconOverflowWindow", "TopLevelWindowForOverflowXamlIsland",
    };

    private readonly WinEventDelegate _proc; // kept alive for the hook's lifetime
    private readonly List<IntPtr> _hooks = new();
    private readonly DispatcherTimer _debounce;
    private readonly uint _ownPid = (uint)Environment.ProcessId;
    private readonly Dictionary<uint, (string? Exe, string? Aumid)> _procCache = new();
    private readonly Dictionary<IntPtr, string?> _windowAumidCache = new();
    private IVirtualDesktopManager? _vdm;
    private HashSet<IntPtr> _tracked = new();

    public IReadOnlyList<WindowInfo> Windows { get; private set; } = Array.Empty<WindowInfo>();
    public IntPtr Foreground { get; private set; }

    /// <summary>Diagnostics: number of enumerations since start.</summary>
    public int RefreshCount { get; private set; }

    public event Action? WindowsChanged;
    public event Action<IntPtr>? ForegroundChanged;

    public WindowTracker()
    {
        _proc = OnWinEvent;
        _debounce = new DispatcherTimer(DispatcherPriority.Normal) { Interval = TimeSpan.FromMilliseconds(80) };
        _debounce.Tick += (_, _) => { _debounce.Stop(); Refresh(); };
        try { _vdm = (IVirtualDesktopManager)new VirtualDesktopManagerCoClass(); }
        catch (Exception ex) { Log.Warn($"Virtual desktop manager unavailable: {ex.Message}"); }
    }

    public void Start()
    {
        void Hook(uint min, uint max)
        {
            var h = SetWinEventHook(min, max, IntPtr.Zero, _proc, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
            if (h == IntPtr.Zero) Log.Warn($"SetWinEventHook {min:X}-{max:X} failed");
            else _hooks.Add(h);
        }
        Hook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND);
        Hook(EVENT_SYSTEM_MINIMIZESTART, EVENT_SYSTEM_MINIMIZEEND);
        Hook(EVENT_OBJECT_CREATE, EVENT_OBJECT_HIDE);
        Hook(EVENT_OBJECT_CLOAKED, EVENT_OBJECT_UNCLOAKED);
        Foreground = User32.GetForegroundWindow();
        Refresh();
    }

    private void OnWinEvent(IntPtr hook, uint evt, IntPtr hwnd, int idObject, int idChild, uint thread, uint time)
    {
        if (idObject != 0 || idChild != 0 || hwnd == IntPtr.Zero) return;
        switch (evt)
        {
            case EVENT_SYSTEM_FOREGROUND:
                Foreground = hwnd;
                ForegroundChanged?.Invoke(hwnd);
                Schedule();
                break;
            case EVENT_OBJECT_NAMECHANGE:
                if (_tracked.Contains(hwnd)) Schedule();
                break;
            default:
                if (evt == EVENT_OBJECT_DESTROY ? _tracked.Contains(hwnd) : User32.GetAncestor(hwnd, User32.GA_ROOT) == hwnd) Schedule();
                break;
        }
    }

    private void Schedule()
    {
        if (!_debounce.IsEnabled) _debounce.Start();
    }

    public void Refresh()
    {
        var list = new List<WindowInfo>();
        var seenPids = new HashSet<uint>();
        User32.EnumWindows((hwnd, _) =>
        {
            try
            {
                var info = Inspect(hwnd, seenPids);
                if (info != null) list.Add(info);
            }
            catch (Exception ex) { Log.Warn($"Window inspect failed: {ex.Message}"); }
            return true;
        }, IntPtr.Zero);

        foreach (var pid in _procCache.Keys.Where(p => !seenPids.Contains(p)).ToList()) _procCache.Remove(pid);
        var hset = list.Select(w => w.Hwnd).ToHashSet();
        foreach (var h in _windowAumidCache.Keys.Where(h => !hset.Contains(h)).ToList()) _windowAumidCache.Remove(h);

        // Titles change constantly (browsers, terminals); they are read on demand, so only structure counts here.
        bool changed = list.Count != Windows.Count || list.Where((w, i) => w with { Title = "" } != Windows[i] with { Title = "" }).Any();
        RefreshCount++;
        _tracked = hset;
        Windows = list;
        if (changed) WindowsChanged?.Invoke();
    }

    /// <summary>Applies the Alt-Tab / taskbar visibility rules (PRD 11.3).</summary>
    private WindowInfo? Inspect(IntPtr hwnd, HashSet<uint> seenPids)
    {
        if (!User32.IsWindowVisible(hwnd)) return null;
        long ex = User32.GetExStyle(hwnd);
        bool appWindow = (ex & User32.WS_EX_APPWINDOW) != 0;
        if (!appWindow && (ex & User32.WS_EX_TOOLWINDOW) != 0) return null;
        if (!appWindow && (ex & User32.WS_EX_NOACTIVATE) != 0) return null;
        if (!appWindow && User32.GetWindow(hwnd, User32.GW_OWNER) != IntPtr.Zero) return null;

        var cls = User32.GetClassName(hwnd);
        if (IgnoredClasses.Contains(cls)) return null;

        User32.GetWindowThreadProcessId(hwnd, out uint pid);
        if (pid == _ownPid) return null;

        if (IsCloakedHere(hwnd)) return null;

        var title = User32.GetWindowText(hwnd);
        if (string.IsNullOrWhiteSpace(title)) return null;

        bool minimized = User32.IsIconic(hwnd);
        if (!minimized && User32.GetWindowRect(hwnd, out var r) && (r.Width <= 0 || r.Height <= 0)) return null;

        // UWP apps live inside ApplicationFrameHost; the real app is the CoreWindow child's process.
        uint appPid = pid;
        if (cls == "ApplicationFrameWindow")
        {
            uint child = FindCoreWindowPid(hwnd, pid);
            if (child != 0) appPid = child;
        }
        seenPids.Add(appPid);
        var (exe, procAumid) = ProcessInfo(appPid);
        var aumid = WindowAumid(hwnd) ?? procAumid;
        if (cls == "ApplicationFrameWindow" && appPid == pid && aumid == null) return null; // suspended/empty frame

        return new WindowInfo(hwnd, title, appPid, exe, aumid, minimized, cls);
    }

    private bool IsCloakedHere(IntPtr hwnd)
    {
        if (ShellApi.DwmGetWindowAttribute(hwnd, ShellApi.DWMWA_CLOAKED, out int cloaked, sizeof(int)) != 0 || cloaked == 0) return false;
        // Windows on another virtual desktop are cloaked by the shell but still count as running (PRD F4).
        if (_vdm == null) return true;
        try
        {
            if (_vdm.GetWindowDesktopId(hwnd, out var id) != 0 || id == Guid.Empty) return true;
            return _vdm.IsWindowOnCurrentVirtualDesktop(hwnd, out bool onCurrent) != 0 || onCurrent;
        }
        catch { return true; }
    }

    private static uint FindCoreWindowPid(IntPtr frame, uint framePid)
    {
        uint found = 0;
        User32.EnumChildWindows(frame, (child, _) =>
        {
            User32.GetWindowThreadProcessId(child, out uint cpid);
            if (cpid != framePid && User32.GetClassName(child) == "Windows.UI.Core.CoreWindow")
            {
                found = cpid;
                return false;
            }
            return true;
        }, IntPtr.Zero);
        return found;
    }

    private (string? Exe, string? Aumid) ProcessInfo(uint pid)
    {
        if (_procCache.TryGetValue(pid, out var v)) return v;
        v = (ShellApi.GetProcessPath(pid), ShellApi.GetProcessAumid(pid));
        _procCache[pid] = v;
        return v;
    }

    private string? WindowAumid(IntPtr hwnd)
    {
        if (_windowAumidCache.TryGetValue(hwnd, out var cached)) return cached;
        string? id = null;
        try
        {
            ShellApi.SHGetPropertyStoreForWindow(hwnd, typeof(IPropertyStore).GUID, out var store);
            id = ComHelper.ReadString(store, PropertyKeys.AppUserModelId);
            ComHelper.Release(store);
        }
        catch { /* no explicit id */ }
        if (string.IsNullOrWhiteSpace(id)) id = null;
        _windowAumidCache[hwnd] = id;
        return id;
    }

    public static string FriendlyNameFromExe(string? exe)
    {
        if (string.IsNullOrEmpty(exe)) return "";
        return ShortcutReader.FriendlyExeName(exe);
    }

    public static bool IsExplorer(string? exe) =>
        exe != null && string.Equals(Path.GetFileName(exe), "explorer.exe", StringComparison.OrdinalIgnoreCase);

    public void Dispose()
    {
        foreach (var h in _hooks) UnhookWinEvent(h);
        _hooks.Clear();
        _debounce.Stop();
        ComHelper.Release(_vdm);
        _vdm = null;
    }
}
