using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;
using System.Windows.Media.Animation;
using System.Windows.Shapes;
using System.Windows.Threading;
using AquaShell.Core;
using AquaShell.Native;
using AquaShell.Shell;

namespace AquaShell.UI.Dock;

/// <summary>
/// The Dock (PRD 4.1). A transparent layered window: fully transparent pixels let clicks through,
/// so the window can be taller and wider than the tray to leave room for magnified icons.
/// This part holds layout, placement, auto-hide and the AppBar.
/// </summary>
public sealed partial class DockWindow : Window
{
    public const double BottomGap = 4;
    private const double LabelSpace = 40;

    private readonly Grid _root = new();
    private readonly Grid _stage = new() { HorizontalAlignment = HorizontalAlignment.Center, VerticalAlignment = VerticalAlignment.Bottom };
    private readonly Border _hoverZone = new() { VerticalAlignment = VerticalAlignment.Bottom, Background = new SolidColorBrush(Color.FromArgb(1, 0, 0, 0)), Visibility = Visibility.Collapsed };
    private readonly Border _tray = new() { VerticalAlignment = VerticalAlignment.Bottom, CornerRadius = new CornerRadius(20), BorderThickness = new Thickness(1) };
    private readonly StackPanel _items = new() { Orientation = Orientation.Horizontal, VerticalAlignment = VerticalAlignment.Bottom, Margin = new Thickness(8, 0, 8, 0) };
    private readonly Rectangle _hotStrip = new() { Height = 3, VerticalAlignment = VerticalAlignment.Bottom, Fill = new SolidColorBrush(Color.FromArgb(1, 0, 0, 0)), Visibility = Visibility.Collapsed };
    private readonly Canvas _labelLayer = new() { IsHitTestVisible = false };
    private readonly Border _label = new() { CornerRadius = new CornerRadius(7), Padding = new Thickness(10, 4, 10, 5), Visibility = Visibility.Collapsed, BorderThickness = new Thickness(1) };
    private readonly TextBlock _labelText = new() { FontSize = 13 };
    private readonly TranslateTransform _magShift = new();
    private readonly TranslateTransform _hideShift = new();
    private readonly DispatcherTimer _hideTimer = new() { Interval = TimeSpan.FromMilliseconds(300) };

    private DockConfig _cfg = new();
    private MonitorInfo? _monitor;
    private AppBar? _appBar;
    private bool _suppressed;
    private bool _hidden;

    public bool MenuOpen { get; private set; }

    internal void SetContextMenuOpen(bool open)
    {
        MenuOpen = open;
        if (open) _hideTimer.Stop();
        else if (CanAutoHide()) _hideTimer.Start();
    }

    public event Action<bool>? FullscreenReported;

    private double IconSize => _cfg.IconSize;
    private double MaxScale => _cfg.MagnificationEnabled ? _cfg.MagnificationMaxScale : 1.08;
    private double TrayHeight => IconSize + 8 + DockItemView.IconBottom;

    public DockWindow()
    {
        Title = "AquaShell Dock";
        WindowStyle = WindowStyle.None;
        AllowsTransparency = true;
        Background = Brushes.Transparent;
        ResizeMode = ResizeMode.NoResize;
        ShowInTaskbar = false;
        ShowActivated = false;
        Topmost = true;
        UseLayoutRounding = true;
        FontFamily = (FontFamily)Application.Current.FindResource("UiFont");
        SetResourceReference(ForegroundProperty, "Text");

        _tray.SetResourceReference(Border.BackgroundProperty, "BarBg");
        _tray.SetResourceReference(Border.BorderBrushProperty, "Border");
        // No pixel-shader effect here: effects pull in the D3D shader compiler and cost tens of MB.
        _stage.Children.Add(_hoverZone);
        _stage.Children.Add(_tray);
        _stage.Children.Add(_items);
        _stage.Margin = new Thickness(0, 0, 0, BottomGap);
        _stage.RenderTransform = new TransformGroup { Children = { _magShift, _hideShift } };

        _label.SetResourceReference(Border.BackgroundProperty, "TooltipBg");
        _label.SetResourceReference(Border.BorderBrushProperty, "Border");
        _label.Child = _labelText;
        _labelLayer.Children.Add(_label);

        _root.Children.Add(_stage);
        _root.Children.Add(_hotStrip);
        _root.Children.Add(_labelLayer);
        Content = _root;

        SourceInitialized += (_, _) =>
        {
            WindowEffects.MakeToolWindow(this, noActivate: true);
            _appBar = new AppBar(WindowEffects.Handle(this), ShellApi.ABE_BOTTOM);
            _appBar.FullscreenChanged += f => FullscreenReported?.Invoke(f);
            _appBar.PositionChanged += () => { if (_monitor != null && !_suppressed) Place(_monitor); };
        };

        _hideTimer.Tick += (_, _) =>
        {
            _hideTimer.Stop();
            if (CanAutoHide()) SlideTo(hidden: true);
        };
        _hotStrip.MouseEnter += (_, _) => SlideTo(hidden: false);
        WireInput();
    }

    public void ApplyConfig(DockConfig cfg)
    {
        _cfg = cfg;
        foreach (var v in _views.Values) { v.Scale = v.TargetScale = 1; v.ApplySize(IconSize); }
        _tray.Height = TrayHeight;
        _hoverZone.Height = TrayHeight + IconSize * (MaxScale - 1) + 10;
        if (!cfg.AutoHide && _hidden) SlideTo(hidden: false);
        if (cfg.AutoHide && !_hovering) _hideTimer.Start();
        if (_monitor != null) Place(_monitor);
    }

    private double BaseStageWidth() => _items.Children.OfType<DockItemView>().Sum(v => v.BaseWidth(IconSize)) + 16;

    /// <summary>Size the window for the current item count and anchor it bottom-center (PRD A-AC1).</summary>
    public void Place(MonitorInfo monitor)
    {
        _monitor = monitor;
        double extraSide = IconSize * (MaxScale - 1) * (_cfg.MagnificationRange + 1) + 60;
        double w = Math.Max(320, BaseStageWidth() + 2 * extraSide);
        double h = TrayHeight + Math.Max(IconSize * (MaxScale - 1), IconSize * 0.45) + LabelSpace + BottomGap;
        int wpx = Math.Min(monitor.Bounds.Width, (int)Math.Ceiling(w * monitor.Scale));
        int hpx = (int)Math.Ceiling(h * monitor.Scale);
        var r = new RECT(monitor.Bounds.Left + (monitor.Bounds.Width - wpx) / 2, monitor.Bounds.Bottom - hpx, 0, monitor.Bounds.Bottom);
        r.Right = r.Left + wpx;
        WindowEffects.PlacePhysical(this, r, topmost: true);
        _hotStrip.Width = BaseStageWidth();

        // Reserve work area only when the Dock is always shown (PRD 2.3 step 3).
        if (_appBar != null)
        {
            if (_cfg.AutoHide || _suppressed) _appBar.Remove();
            else _appBar.Reserve(monitor, (int)Math.Ceiling((TrayHeight + BottomGap) * monitor.Scale));
        }
    }

    public IntPtr MonitorHandle => _monitor?.Handle ?? IntPtr.Zero;

    /// <summary>Hide completely for fullscreen apps and drop the reservation (PRD F3).</summary>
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

    private bool CanAutoHide() => _cfg.AutoHide && !_hovering && !_dragging && !MenuOpen && !_views.Values.Any(v => v.IsBouncing);

    private void SlideTo(bool hidden)
    {
        if (_hidden == hidden) return;
        _hidden = hidden;
        _hotStrip.Visibility = hidden ? Visibility.Visible : Visibility.Collapsed;
        double to = hidden ? TrayHeight + BottomGap + 6 : 0;
        _hideShift.BeginAnimation(TranslateTransform.YProperty, new DoubleAnimation(to, ThemeManager.Ms(200)) { EasingFunction = ThemeManager.Ease });
        if (hidden) _label.Visibility = Visibility.Collapsed;
    }

    /// <summary>Bring the Dock up for attention (launch bounce) even when auto-hidden.</summary>
    public void Reveal()
    {
        SlideTo(hidden: false);
        if (_cfg.AutoHide) _hideTimer.Start();
    }

    public void ReleaseAppBarReservation() => _appBar?.Remove();

    protected override void OnClosed(EventArgs e)
    {
        _appBar?.Dispose();
        base.OnClosed(e);
    }
}
