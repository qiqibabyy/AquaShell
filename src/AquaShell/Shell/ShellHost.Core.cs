using System.Windows;
using System.Windows.Threading;
using AquaShell.Apps;
using AquaShell.Core;
using AquaShell.Search;
using AquaShell.SystemStatus;
using AquaShell.UI;
using AquaShell.UI.Dock;
using AquaShell.UI.MenuBar;
using Microsoft.Win32;

namespace AquaShell.Shell;

/// <summary>
/// Owns every service and shell window and wires them together. Created once by App.
/// Split by area: Core (lifecycle), Dock, MenuBar, Popups.
/// </summary>
public sealed partial class ShellHost : IDisposable
{
    private readonly Application _app;
    private readonly Dispatcher _ui;
    private readonly bool _isAutostart;
    public bool IsPanelOnly { get; }
    private readonly TaskbarController _taskbar = new();
    private readonly DispatcherTimer _displayDebounce = new() { Interval = TimeSpan.FromMilliseconds(600) };
    private readonly DispatcherTimer _slowTimer = new(DispatcherPriority.Background) { Interval = TimeSpan.FromSeconds(5) };
    private HotkeyManager? _hotkeys;
    private FullscreenMonitor? _fullscreen;
    private MenuBarWindow? _menuBar;
    private DockWindow? _dock;
    private bool _disposed;

    public ConfigService Config { get; } = new();
    public IconService Icons { get; }
    public AppCatalog Catalog { get; }
    public FileIndex Files { get; }
    public WindowTracker Tracker { get; } = new();
    public StatusService Status { get; }
    public SearchService Search { get; }

    public string? ActiveSpotlightHotkey { get; private set; }
    public string? TaskbarProblem { get; private set; }

    public ShellHost(Application app, bool isAutostart, bool panelOnly = false)
    {
        _app = app;
        _ui = app.Dispatcher;
        _isAutostart = isAutostart;
        IsPanelOnly = panelOnly;
        Config.Load();
        Icons = new IconService(_ui);
        Catalog = new AppCatalog(_ui, () => Config.Current.Launchpad.ShowAllShortcuts);
        Files = new FileIndex(() =>
        {
            var s = Config.Current.Spotlight;
            return (s.Paths.ToList(), s.SearchDepth, s.MaxIndexEntries, s.SearchFiles);
        });
        Status = new StatusService(_ui);
        Search = new SearchService(Catalog, Files, () => Config.Current.Recent.AppIds, () => Config.Current.Spotlight.EnableCalculator,
            app => LaunchEntry(app), path => _ = Launcher.ShellOpenAsync(path));
        RegisterCommands();
    }

    public void Start()
    {
        var cfg = Config.Current;
        ThemeManager.AnimationsEnabled = !cfg.General.DisableAnimations;
        ThemeManager.Initialize(cfg.General.Theme);

        ApplyTaskbarSetting();

        _menuBar = new MenuBarWindow();
        _menuBar.ApplyConfig(cfg.MenuBar);
        _menuBar.ItemClicked += OnMenuBarItem;
        _menuBar.VolumeWheel += step => { Status.Audio.Step(step / 100f); Status.Poll(); };
        _menuBar.FullscreenReported += _ => _fullscreen?.Check();

        _dock = new DockWindow();
        _dock.ApplyConfig(cfg.Dock);
        WireDock(_dock);

        if (cfg.MenuBar.Enabled) _menuBar.Show();
        _dock.Show();
        PlaceWindows();

        _fullscreen = new FullscreenMonitor(IsOwnWindow, () => _menuBar?.MonitorHandle ?? IntPtr.Zero);
        _fullscreen.Changed += OnFullscreenChanged;

        Status.Changed += () => _menuBar?.UpdateStatus(Status);
        Tracker.WindowsChanged += RebuildDock;
        Tracker.ForegroundChanged += OnForeground;
        Catalog.Changed += OnCatalogChanged;

        _trashFull = !RecycleBin.IsEmpty;
        Catalog.Start();
        Tracker.Start();
        Status.Start();
        _menuBar.UpdateStatus(Status);
        OnForeground(Tracker.Foreground);
        RebuildDock();

        _hotkeys = new HotkeyManager();
        RegisterHotkeys();

        SystemEvents.DisplaySettingsChanged += OnDisplayChanged;
        SystemEvents.PowerModeChanged += OnPowerModeChanged;
        SystemEvents.TimeChanged += OnTimeChanged;
        _displayDebounce.Tick += (_, _) => { _displayDebounce.Stop(); PlaceWindows(); };
        _slowTimer.Tick += (_, _) => OnSlowTick();
        _slowTimer.Start();

        if (!cfg.General.FirstRunCompleted && !_isAutostart) _ui.BeginInvoke(ShowFirstRun, DispatcherPriority.ApplicationIdle);
        Log.Info("Shell started");
    }

    private static bool IsOwnWindow(IntPtr hwnd)
    {
        Native.User32.GetWindowThreadProcessId(hwnd, out uint pid);
        return pid == (uint)Environment.ProcessId;
    }

    private void ApplyTaskbarSetting()
    {
        TaskbarProblem = null;
        if (Config.Current.General.HideSystemTaskbar)
        {
            if (!_taskbar.EnableAutoHide()) TaskbarProblem = _taskbar.LastProblem;
        }
        else if (TaskbarController.HasPendingRestore)
        {
            TaskbarController.Restore();
        }
    }

    /// <summary>Put the menu bar and Dock on their monitors (also after display changes, PRD F2 / F-AC3).</summary>
    public void PlaceWindows()
    {
        if (_disposed) return;
        var cfg = Config.Current;
        if (_menuBar != null && cfg.MenuBar.Enabled && _menuBar.IsVisible) _menuBar.Place(Monitors.Primary());
        _dock?.Place(Monitors.Resolve(cfg.Dock.Monitor));
    }

    private void OnDisplayChanged(object? sender, EventArgs e) => _ui.BeginInvoke(() => { _displayDebounce.Stop(); _displayDebounce.Start(); });

    private void OnPowerModeChanged(object? sender, PowerModeChangedEventArgs e)
    {
        if (e.Mode == PowerModes.Resume) _ui.BeginInvoke(() => { _menuBar?.ForceClockRefresh(); PlaceWindows(); });
        if (e.Mode == PowerModes.StatusChange) _ui.BeginInvoke(Status.Poll);
    }

    private void OnTimeChanged(object? sender, EventArgs e) => _ui.BeginInvoke(() => _menuBar?.ForceClockRefresh());

    private void OnSlowTick()
    {
        RefreshTrash();
        // "Follow the mouse" Dock: move when the pointer settles on another monitor.
        if (Config.Current.Dock.Monitor == "cursor" && _dock != null)
        {
            var m = Monitors.UnderCursor();
            if (m.Handle != _dock.MonitorHandle) _dock.Place(m);
        }
    }

    private void OnFullscreenChanged(bool fullscreen)
    {
        _menuBar?.SetSuppressed(fullscreen || !Config.Current.MenuBar.Enabled);
        _dock?.SetSuppressed(fullscreen);
        if (!fullscreen && !Config.Current.MenuBar.Enabled) _menuBar?.Hide();
    }
}
