using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Media.Animation;
using AquaShell.Native;
using AquaShell.Shell;

namespace AquaShell.UI;

/// <summary>
/// Base for activatable shell popups (menus, control center, calendar): borderless, acrylic,
/// rounded, hidden from Alt-Tab, closes when it loses focus or on Esc (PRD 3.2).
/// </summary>
public class PopupWindow : Window
{
    private bool _acrylic;
    private bool _closing;
    protected readonly Border Card;

    /// <summary>Raised after the popup has been hidden for any reason.</summary>
    public event Action? Dismissed;

    public PopupWindow(double cornerRadius = 10)
    {
        WindowStyle = WindowStyle.None;
        ResizeMode = ResizeMode.NoResize;
        ShowInTaskbar = false;
        Topmost = true;
        ShowActivated = true;
        SizeToContent = SizeToContent.WidthAndHeight;
        Background = Brushes.Transparent;
        FontFamily = (FontFamily)Application.Current.FindResource("UiFont");
        FontSize = 13;
        SetResourceReference(ForegroundProperty, "Text");
        UseLayoutRounding = true;

        Card = new Border
        {
            CornerRadius = new CornerRadius(cornerRadius),
            BorderThickness = new Thickness(1),
            Padding = new Thickness(5),
        };
        Card.SetResourceReference(Border.BorderBrushProperty, "Border");
        base.Content = Card;

        SourceInitialized += (_, _) =>
        {
            WindowEffects.MakeToolWindow(this, noActivate: false);
            WindowEffects.SetCorners(this, ShellApi.DWMWCP_ROUND);
            ApplyMaterial();
        };
        ThemeManager.Changed += ApplyMaterial;
        Deactivated += (_, _) => Dismiss();
        PreviewKeyDown += (_, e) =>
        {
            if (e.Key == Key.Escape) { e.Handled = true; Dismiss(); }
        };
        Closed += (_, _) => ThemeManager.Changed -= ApplyMaterial;
    }

    public new object Content
    {
        get => Card.Child;
        set => Card.Child = (UIElement)value;
    }

    private void ApplyMaterial()
    {
        if (!IsLoaded && new System.Windows.Interop.WindowInteropHelper(this).Handle == IntPtr.Zero) return;
        WindowEffects.SetDarkFrame(this, ThemeManager.IsDark);
        _acrylic = WindowEffects.EnableAcrylic(this, ThemeManager.Tint("PopoverTintColor"));
        Card.SetResourceReference(Border.BackgroundProperty, _acrylic ? "PopoverBg" : "PopoverFallbackBg");
    }

    /// <summary>
    /// Show with the top-left (or top-right when <paramref name="alignRight"/>) corner at a physical-pixel
    /// anchor, kept inside the monitor work area.
    /// </summary>
    public void ShowAt(POINT anchor, bool alignRight = false, bool above = false, bool centerX = false)
    {
        _closing = false;
        Opacity = 0;
        Show();
        UpdateLayout();
        var hwnd = WindowEffects.Handle(this);
        var mon = Monitors.FromHandle(User32.MonitorFromPoint(anchor, User32.MONITOR_DEFAULTTONEAREST));
        double s = mon.Scale;
        int w = (int)Math.Ceiling(ActualWidth * s), h = (int)Math.Ceiling(ActualHeight * s);
        int x = centerX ? anchor.X - w / 2 : alignRight ? anchor.X - w : anchor.X;
        int y = above ? anchor.Y - h : anchor.Y;
        x = Math.Clamp(x, mon.Bounds.Left + 4, Math.Max(mon.Bounds.Left + 4, mon.Bounds.Right - w - 4));
        y = Math.Clamp(y, mon.Bounds.Top, Math.Max(mon.Bounds.Top, mon.Bounds.Bottom - h - 4));
        User32.SetWindowPos(hwnd, User32.HWND_TOPMOST, x, y, 0, 0, User32.SWP_NOSIZE);
        WindowEffects.ForceActivate(this);
        BeginAnimation(OpacityProperty, new DoubleAnimation(0, 1, ThemeManager.Ms(90)) { EasingFunction = ThemeManager.Ease });
        OnShown();
    }

    protected virtual void OnShown() { }

    public void Dismiss()
    {
        if (_closing || !IsVisible) return;
        _closing = true;
        BeginAnimation(OpacityProperty, null);
        Hide();
        Dismissed?.Invoke();
    }
}
