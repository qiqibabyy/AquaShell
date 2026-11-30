using System.Windows;
using System.Windows.Controls;
using System.Windows.Data;
using System.Windows.Media;
using System.Windows.Media.Animation;
using System.Windows.Shapes;

namespace AquaShell.UI.Dock;

/// <summary>Visual for one Dock slot. Size changes come from DockWindow's magnification loop.</summary>
public sealed class DockItemView : Grid
{
    public const double Gap = 8;          // PRD 5.2: icon spacing
    public const double IconBottom = 12;  // room for the running dot
    public const double SeparatorWidth = 13;

    private readonly Image _icon = new() { VerticalAlignment = VerticalAlignment.Bottom, HorizontalAlignment = HorizontalAlignment.Center, Stretch = Stretch.Uniform };
    private readonly TranslateTransform _shift = new();
    private readonly Ellipse _dot = new() { Width = 4, Height = 4, VerticalAlignment = VerticalAlignment.Bottom, HorizontalAlignment = HorizontalAlignment.Center, Margin = new Thickness(0, 0, 0, 4), Visibility = Visibility.Hidden };
    private readonly Border _badge;
    private readonly Rectangle? _line;
    private DateTime _bounceStarted;

    public DockItem Item { get; private set; }
    public double Scale { get; set; } = 1;
    public double TargetScale { get; set; } = 1;
    public bool IsSeparator => Item.Kind == DockItemKind.Separator;
    public bool IsBouncing { get; private set; }
    public bool IsLeaving { get; set; }

    public DockItemView(DockItem item, double iconSize)
    {
        Item = item;
        VerticalAlignment = VerticalAlignment.Bottom;
        if (item.Kind == DockItemKind.Separator)
        {
            _line = new Rectangle { Width = 1, VerticalAlignment = VerticalAlignment.Bottom, HorizontalAlignment = HorizontalAlignment.Center };
            _line.SetResourceReference(Shape.FillProperty, "Separator");
            Children.Add(_line);
            _badge = new Border();
            ApplySize(iconSize);
            return;
        }

        Background = Brushes.Transparent;
        RenderOptions.SetBitmapScalingMode(_icon, BitmapScalingMode.HighQuality);
        _icon.RenderTransform = _shift;
        _icon.Margin = new Thickness(0, 0, 0, IconBottom);
        Children.Add(_icon);
        _dot.SetResourceReference(Shape.FillProperty, "Dot");
        Children.Add(_dot);

        _badge = new Border
        {
            Width = 16, Height = 16, CornerRadius = new CornerRadius(8),
            HorizontalAlignment = HorizontalAlignment.Right, VerticalAlignment = VerticalAlignment.Bottom,
            Margin = new Thickness(0, 0, 4, IconBottom), Visibility = Visibility.Collapsed,
            Child = new TextBlock { Text = "!", Foreground = Brushes.White, FontWeight = FontWeights.Bold, FontSize = 11, HorizontalAlignment = HorizontalAlignment.Center, VerticalAlignment = VerticalAlignment.Center },
            ToolTip = "找不到此应用的路径",
        };
        _badge.SetResourceReference(Border.BackgroundProperty, "Danger");
        Children.Add(_badge);
        Update(item);
        ApplySize(iconSize);
    }

    /// <summary>Refresh icon / running / broken state from a (possibly new) model object.</summary>
    public void Update(DockItem item)
    {
        Item = item;
        if (IsSeparator) return;
        BindingOperations.ClearBinding(_icon, Image.SourceProperty);
        if (item.StaticIcon != null) _icon.Source = item.StaticIcon;
        else if (item.Icon != null) _icon.SetBinding(Image.SourceProperty, new Binding(nameof(Apps.IconRef.Image)) { Source = item.Icon });
        _badge.Visibility = item.IsBroken ? Visibility.Visible : Visibility.Collapsed;
        _icon.Opacity = item.IsBroken ? 0.55 : 1;
        AutomationProperties.SetName(this, item.Name);
    }

    public void SetRunning(bool running, bool showIndicator) =>
        _dot.Visibility = running && showIndicator ? Visibility.Visible : Visibility.Hidden;

    public void ApplySize(double iconSize)
    {
        if (IsSeparator)
        {
            Width = SeparatorWidth;
            _line!.Height = iconSize * 0.72;
            _line.Margin = new Thickness(0, 0, 0, IconBottom + iconSize * 0.14);
            return;
        }
        double s = iconSize * Scale;
        _icon.Width = s;
        _icon.Height = s;
        Width = s + Gap;
    }

    /// <summary>Base (unmagnified) slot width.</summary>
    public double BaseWidth(double iconSize) => IsSeparator ? SeparatorWidth : iconSize + Gap;

    /// <summary>Top of the icon in this view's coordinates (for placing the name label).</summary>
    public double IconTop => ActualHeight - IconBottom - (_icon.ActualHeight > 0 ? _icon.ActualHeight : _icon.Height);

    // ---------- animations ----------

    /// <summary>Launch bounce (PRD A6): ~40% of icon height, ~500 ms period, until stopped (max 8 s by caller).</summary>
    public void StartBounce(double iconSize)
    {
        if (IsSeparator) return;
        IsBouncing = true;
        _bounceStarted = DateTime.UtcNow;
        if (!ThemeManager.AnimationsEnabled) return;
        var a = new DoubleAnimationUsingKeyFrames { RepeatBehavior = RepeatBehavior.Forever };
        double h = -iconSize * 0.4;
        a.KeyFrames.Add(new EasingDoubleKeyFrame(0, KeyTime.FromTimeSpan(TimeSpan.Zero)));
        a.KeyFrames.Add(new EasingDoubleKeyFrame(h, KeyTime.FromTimeSpan(TimeSpan.FromMilliseconds(250)), new QuadraticEase { EasingMode = EasingMode.EaseOut }));
        a.KeyFrames.Add(new EasingDoubleKeyFrame(0, KeyTime.FromTimeSpan(TimeSpan.FromMilliseconds(500)), new QuadraticEase { EasingMode = EasingMode.EaseIn }));
        _shift.BeginAnimation(TranslateTransform.YProperty, a);
    }

    /// <summary>Stop bouncing, finishing at least one full bounce so quick launches still read as a bounce.</summary>
    public void StopBounce()
    {
        if (!IsBouncing) return;
        IsBouncing = false;
        var elapsed = DateTime.UtcNow - _bounceStarted;
        var remaining = TimeSpan.FromMilliseconds(500 - elapsed.TotalMilliseconds % 500);
        if (elapsed.TotalMilliseconds < 500) remaining = TimeSpan.FromMilliseconds(500 - elapsed.TotalMilliseconds);
        double current = _shift.Y;
        var land = new DoubleAnimation(current, 0, new Duration(remaining < TimeSpan.FromMilliseconds(60) ? TimeSpan.FromMilliseconds(60) : remaining))
        {
            EasingFunction = new QuadraticEase { EasingMode = EasingMode.EaseIn },
        };
        _shift.BeginAnimation(TranslateTransform.YProperty, land);
    }

    /// <summary>Short horizontal shake to signal a failed launch (PRD A6).</summary>
    public void Shake()
    {
        if (IsSeparator) return;
        var a = new DoubleAnimationUsingKeyFrames();
        double[] xs = { 0, -7, 7, -5, 5, -2, 0 };
        for (int i = 0; i < xs.Length; i++) a.KeyFrames.Add(new LinearDoubleKeyFrame(xs[i], KeyTime.FromTimeSpan(TimeSpan.FromMilliseconds(i * 60))));
        _shift.BeginAnimation(TranslateTransform.XProperty, a);
    }

    public void SetDragVisual(bool dragging, bool removing)
    {
        Opacity = !dragging ? 1 : removing ? 0.35 : 0.6;
    }
}

internal static class AutomationProperties
{
    public static void SetName(DependencyObject o, string name) => System.Windows.Automation.AutomationProperties.SetName(o, name);
}
