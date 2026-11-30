using System.Globalization;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Threading;
using AquaShell.Core;
using AquaShell.Native;
using AquaShell.Shell;
using AquaShell.SystemStatus;

namespace AquaShell.UI.MenuBar;

/// <summary>Top menu bar (PRD 4.2): logo menu, front app name, status items, clock.</summary>
public partial class MenuBarWindow : Window
{
    private static readonly CultureInfo Zh = CultureInfo.GetCultureInfo("zh-CN");
    private readonly DispatcherTimer _clockTimer = new(DispatcherPriority.Normal);
    private AppBar? _appBar;
    private MenuBarConfig _cfg = new();
    private MonitorInfo? _monitor;
    private bool _suppressed;
    private bool _acrylic;

    /// <summary>Raised with the physical-pixel bottom-left (or bottom-right) of the clicked item.</summary>
    public event Action<string, POINT>? ItemClicked;
    public event Action<int>? VolumeWheel;
    public event Action<bool>? FullscreenReported;

    public MenuBarWindow()
    {
        InitializeComponent();
        SourceInitialized += (_, _) =>
        {
            WindowEffects.MakeToolWindow(this, noActivate: true);
            WindowEffects.SetCorners(this, ShellApi.DWMWCP_DONOTROUND);
            WindowEffects.RemoveBorder(this);
            ApplyMaterial();
            _appBar = new AppBar(WindowEffects.Handle(this), ShellApi.ABE_TOP);
            _appBar.FullscreenChanged += f => FullscreenReported?.Invoke(f);
            _appBar.PositionChanged += () => { if (_monitor != null && !_suppressed) Place(_monitor); };
        };
        ThemeManager.Changed += ApplyMaterial;

        Wire(LogoButton, "logo", false);
        Wire(AppNameButton, "app", false);
        Wire(FocusButton, "focus", true);
        Wire(VolumeButton, "volume", true);
        Wire(NetworkButton, "network", true);
        Wire(BatteryButton, "battery", true);
        Wire(ControlCenterButton, "control", true);
        Wire(ClockButton, "clock", true);
        VolumeButton.MouseWheel += (_, e) => { VolumeWheel?.Invoke(e.Delta > 0 ? 2 : -2); e.Handled = true; };

        _clockTimer.Tick += (_, _) => UpdateClock();
    }

    private void Wire(Button b, string id, bool alignRight)
    {
        b.Click += (_, _) =>
        {
            var p = alignRight ? b.PointToScreen(new Point(b.ActualWidth, b.ActualHeight)) : b.PointToScreen(new Point(0, b.ActualHeight));
            ItemClicked?.Invoke(id, new POINT((int)p.X, (int)p.Y));
        };
    }

    private void ApplyMaterial()
    {
        if (new System.Windows.Interop.WindowInteropHelper(this).Handle == IntPtr.Zero) return;
        WindowEffects.SetDarkFrame(this, ThemeManager.IsDark);
        _acrylic = WindowEffects.EnableAcrylic(this, ThemeManager.Tint("BarTintColor"));
        Root.SetResourceReference(Border.BackgroundProperty, _acrylic ? "PopoverBg" : "BarFallbackBg");
    }

    public void ApplyConfig(MenuBarConfig cfg)
    {
        _cfg = cfg;
        var items = cfg.Items;
        FocusButton.Visibility = items.Contains("focus") ? Visibility.Visible : Visibility.Collapsed;
        VolumeButton.Visibility = items.Contains("volume") ? Visibility.Visible : Visibility.Collapsed;
        NetworkButton.Visibility = items.Contains("network") ? Visibility.Visible : Visibility.Collapsed;
        ClockButton.Visibility = items.Contains("clock") ? Visibility.Visible : Visibility.Collapsed;
        // Battery visibility also depends on hardware; refreshed in UpdateStatus.
        UpdateClock();
        if (_monitor != null && !_suppressed) Place(_monitor);
    }

    /// <summary>Position on a monitor and reserve the work area strip (PRD B1).</summary>
    public void Place(MonitorInfo monitor)
    {
        _monitor = monitor;
        int h = (int)Math.Round(_cfg.Height * monitor.Scale);
        var rect = _appBar?.Reserve(monitor, h) ?? new RECT(monitor.Bounds.Left, monitor.Bounds.Top, monitor.Bounds.Right, monitor.Bounds.Top + h);
        WindowEffects.PlacePhysical(this, rect, topmost: true);
    }

    public IntPtr MonitorHandle => _monitor?.Handle ?? IntPtr.Zero;

    /// <summary>Hide for fullscreen apps and release the reserved strip (PRD F3).</summary>
    public void SetSuppressed(bool suppressed)
    {
        if (_suppressed == suppressed) return;
        _suppressed = suppressed;
        if (suppressed)
        {
            _appBar?.Remove();
            Hide();
        }
        else
        {
            Show();
            if (_monitor != null) Place(_monitor);
        }
    }

    public void SetAppName(string name) => AppNameText.Text = string.IsNullOrWhiteSpace(name) ? "桌面" : name;

    public void UpdateStatus(StatusService s)
    {
        // Volume
        if (s.Volume is { } v)
        {
            VolumeGlyph.Text = v.Muted ? "\uE74F" : v.Volume < 0.01 ? "\uE992" : v.Volume < 0.34 ? "\uE993" : v.Volume < 0.67 ? "\uE994" : "\uE995";
            VolumeButton.ToolTip = v.Muted ? "已静音" : $"音量 {Math.Round(v.Volume * 100)}%";
        }
        else
        {
            VolumeGlyph.Text = "\uE74F";
            VolumeButton.ToolTip = "无音频输出设备";
        }

        // Network
        var n = s.Network;
        NetworkGlyph.Text = n.Kind switch
        {
            NetworkKind.WiFi => "\uE701",
            NetworkKind.Ethernet => "\uE839",
            NetworkKind.Other => "\uE774",
            _ => "\uEB5E",
        };
        NetworkLabel.Text = n.Kind == NetworkKind.WiFi ? n.Label : "";
        NetworkLabel.Visibility = NetworkLabel.Text.Length > 0 ? Visibility.Visible : Visibility.Collapsed;
        NetworkButton.ToolTip = n.Label;

        // Battery: only when present (PRD B-AC4). The bolt glyph shows charging without relying on colour (PRD 5.5).
        var b = s.Battery;
        BatteryButton.Visibility = b.HasBattery && _cfg.Items.Contains("battery") ? Visibility.Visible : Visibility.Collapsed;
        if (b.HasBattery)
        {
            int step = Math.Clamp((int)Math.Round(b.Percent / 10.0), 0, 10);
            BatteryGlyph.Text = ((char)((b.Charging || b.OnAc ? 0xEBAB : 0xEBA0) + step)).ToString();
            BatteryText.Text = $"{b.Percent}%";
            var tip = b.Charging ? "正在充电" : b.OnAc ? "已接通电源" : "使用电池";
            if (!b.OnAc && b.Remaining is { } r) tip += $"，剩余约 {(int)r.TotalHours} 小时 {r.Minutes} 分钟";
            BatteryButton.ToolTip = tip;
        }
    }

    /// <summary>Refresh the clock text and schedule the next tick on the minute (or second) boundary (PRD B4).</summary>
    private void UpdateClock()
    {
        var now = DateTime.Now;
        var fmt = _cfg.ClockFormat;
        if (_cfg.ShowSeconds && !fmt.Contains("ss")) fmt += ":ss";
        try { ClockText.Text = now.ToString(fmt, Zh); }
        catch (FormatException) { ClockText.Text = now.ToString("ddd M月d日 HH:mm", Zh); }
        ClockButton.ToolTip = now.ToString("yyyy年M月d日 dddd", Zh);

        _clockTimer.Stop();
        var next = _cfg.ShowSeconds
            ? TimeSpan.FromMilliseconds(1000 - now.Millisecond + 5)
            : TimeSpan.FromMilliseconds((60 - now.Second) * 1000 - now.Millisecond + 20);
        _clockTimer.Interval = next;
        _clockTimer.Start();
    }

    /// <summary>Called after resume or time-zone change so the clock never shows a stale weekday (PRD B-AC3).</summary>
    public void ForceClockRefresh()
    {
        CultureInfo.CurrentCulture.ClearCachedData();
        TimeZoneInfo.ClearCachedData();
        UpdateClock();
    }

    public void ReleaseAppBarReservation() => _appBar?.Remove();

    protected override void OnClosed(EventArgs e)
    {
        _clockTimer.Stop();
        ThemeManager.Changed -= ApplyMaterial;
        _appBar?.Dispose();
        base.OnClosed(e);
    }
}
