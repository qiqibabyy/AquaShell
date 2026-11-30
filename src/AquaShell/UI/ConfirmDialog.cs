using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using AquaShell.Native;
using AquaShell.Shell;

namespace AquaShell.UI;

/// <summary>Centered confirmation sheet used before shutdown, restart, sleep, emptying the bin, etc. (PRD B2).</summary>
public sealed class ConfirmDialog : PopupWindow
{
    private ConfirmDialog(string title, string message, string okText, bool danger, Action onOk, string? glyph) : base(14)
    {
        Card.Padding = new Thickness(20, 18, 20, 16);
        var root = new StackPanel { Width = 300 };

        var icon = new Image { Width = 56, Height = 56, Margin = new Thickness(0, 0, 0, 10), HorizontalAlignment = HorizontalAlignment.Center };
        icon.Source = new System.Windows.Media.Imaging.BitmapImage(new Uri("pack://application:,,,/AquaShell;component/Assets/AquaShell.png"));
        if (glyph == null) root.Children.Add(icon);
        else
        {
            var g = new TextBlock { Text = glyph, FontSize = 40, HorizontalAlignment = HorizontalAlignment.Center, Margin = new Thickness(0, 0, 0, 10), FontFamily = (FontFamily)FindResource("IconFont") };
            root.Children.Add(g);
        }

        root.Children.Add(new TextBlock { Text = title, FontSize = 14, FontWeight = FontWeights.SemiBold, TextAlignment = TextAlignment.Center, TextWrapping = TextWrapping.Wrap });
        var msg = new TextBlock { Text = message, FontSize = 12, Margin = new Thickness(0, 6, 0, 16), TextAlignment = TextAlignment.Center, TextWrapping = TextWrapping.Wrap };
        msg.SetResourceReference(TextBlock.ForegroundProperty, "TextSecondary");
        root.Children.Add(msg);

        var buttons = new UniformGrid2();
        var cancel = new Button { Content = "取消", Style = (Style)FindResource("PlainButton"), Margin = new Thickness(0, 0, 6, 0), IsCancel = true };
        var ok = new Button { Content = okText, Style = (Style)FindResource("AccentButton"), Margin = new Thickness(6, 0, 0, 0), IsDefault = true };
        if (danger) ok.SetResourceReference(BackgroundProperty, "Danger");
        cancel.Click += (_, _) => Dismiss();
        ok.Click += (_, _) =>
        {
            Dismiss();
            Dispatcher.BeginInvoke(onOk);
        };
        buttons.Children.Add(cancel);
        buttons.Children.Add(ok);
        root.Children.Add(buttons);
        Content = root;

        PreviewKeyDown += (_, e) =>
        {
            if (e.Key == Key.Enter) { e.Handled = true; Dismiss(); Dispatcher.BeginInvoke(onOk); }
        };
        Loaded += (_, _) => ok.Focus();
    }

    public static void Ask(string title, string message, string okText, Action onOk, bool danger = false, string? glyph = null)
    {
        var d = new ConfirmDialog(title, message, okText, danger, onOk, glyph);
        d.Dismissed += () => d.Dispatcher.BeginInvoke(d.Close);
        var mon = Monitors.UnderCursor();
        // Measure the card before showing so the sheet can be centered.
        d.Card.Measure(new Size(double.PositiveInfinity, double.PositiveInfinity));
        int w = (int)(d.Card.DesiredSize.Width * mon.Scale), h = (int)(d.Card.DesiredSize.Height * mon.Scale);
        var anchor = new POINT(mon.Bounds.Left + (mon.Bounds.Width - w) / 2, mon.Bounds.Top + (int)(mon.Bounds.Height * 0.28));
        d.ShowAt(anchor);
    }

    /// <summary>Two equal columns.</summary>
    private sealed class UniformGrid2 : System.Windows.Controls.Primitives.UniformGrid
    {
        public UniformGrid2() { Columns = 2; }
    }
}
