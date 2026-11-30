using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;

namespace AquaShell.UI.Settings;

/// <summary>Small builders so each settings page reads as a list of rows.</summary>
internal static class SettingsControls
{
    public static TextBlock Header(string text) => new()
    {
        Text = text, FontSize = 20, FontWeight = FontWeights.SemiBold, Margin = new Thickness(0, 0, 0, 14),
    };

    public static TextBlock Section(string text) => new()
    {
        Text = text, FontSize = 13, FontWeight = FontWeights.SemiBold, Margin = new Thickness(0, 18, 0, 6), Opacity = 0.8,
    };

    public static TextBlock Note(string text)
    {
        var t = new TextBlock { Text = text, FontSize = 12, TextWrapping = TextWrapping.Wrap, Margin = new Thickness(0, 2, 0, 8) };
        t.SetResourceReference(TextBlock.ForegroundProperty, "TextSecondary");
        return t;
    }

    public static Border Card(params UIElement[] rows)
    {
        var sp = new StackPanel();
        for (int i = 0; i < rows.Length; i++)
        {
            if (i > 0)
            {
                var sep = new Border { Height = 1, Margin = new Thickness(0, 2, 0, 2) };
                sep.SetResourceReference(Border.BackgroundProperty, "Separator");
                sp.Children.Add(sep);
            }
            sp.Children.Add(rows[i]);
        }
        var b = new Border { CornerRadius = new CornerRadius(10), Padding = new Thickness(14, 6, 14, 6), BorderThickness = new Thickness(1), Child = sp };
        b.SetResourceReference(Border.BackgroundProperty, "PanelBg");
        b.SetResourceReference(Border.BorderBrushProperty, "Border");
        return b;
    }

    private static Grid Row(string label, UIElement control, string? hint = null)
    {
        var g = new Grid { MinHeight = 38 };
        g.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        g.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        var labels = new StackPanel { VerticalAlignment = VerticalAlignment.Center, Margin = new Thickness(0, 6, 12, 6) };
        labels.Children.Add(new TextBlock { Text = label, FontSize = 13, TextWrapping = TextWrapping.Wrap });
        if (hint != null)
        {
            var h = new TextBlock { Text = hint, FontSize = 11, TextWrapping = TextWrapping.Wrap, Margin = new Thickness(0, 2, 0, 0) };
            h.SetResourceReference(TextBlock.ForegroundProperty, "TextSecondary");
            labels.Children.Add(h);
        }
        g.Children.Add(labels);
        if (control is FrameworkElement fe) fe.VerticalAlignment = VerticalAlignment.Center;
        Grid.SetColumn(control, 1);
        g.Children.Add(control);
        return g;
    }

    public static Grid Toggle(string label, bool value, Action<bool> set, string? hint = null)
    {
        var cb = new CheckBox { IsChecked = value };
        cb.Checked += (_, _) => set(true);
        cb.Unchecked += (_, _) => set(false);
        AutomationName(cb, label);
        return Row(label, cb, hint);
    }

    public static Grid Combo<T>(string label, IEnumerable<(string Text, T Value)> options, T value, Action<T> set, string? hint = null)
    {
        var box = new ComboBox { MinWidth = 160 };
        var list = options.ToList();
        foreach (var o in list) box.Items.Add(o.Text);
        box.SelectedIndex = Math.Max(0, list.FindIndex(o => Equals(o.Value, value)));
        box.SelectionChanged += (_, _) => { if (box.SelectedIndex >= 0) set(list[box.SelectedIndex].Value); };
        AutomationName(box, label);
        return Row(label, box, hint);
    }

    public static Grid Slider(string label, double min, double max, double step, double value, Action<double> set, Func<double, string> format, string? hint = null)
    {
        var text = new TextBlock { Width = 44, TextAlignment = TextAlignment.Right, VerticalAlignment = VerticalAlignment.Center, Text = format(value) };
        var s = new Slider { Minimum = min, Maximum = max, Value = value, Width = 180, TickFrequency = step, IsSnapToTickEnabled = true, VerticalAlignment = VerticalAlignment.Center };
        s.ValueChanged += (_, e) => { text.Text = format(e.NewValue); set(e.NewValue); };
        AutomationName(s, label);
        var sp = new StackPanel { Orientation = Orientation.Horizontal };
        sp.Children.Add(s);
        sp.Children.Add(text);
        return Row(label, sp, hint);
    }

    /// <summary>Press a key combination to record it, e.g. "Alt+Space" (PRD D1: hotkeys must be changeable).</summary>
    public static Grid Hotkey(string label, string value, Func<string, bool> set, string? hint = null)
    {
        var box = new TextBox { Text = value, Width = 160, IsReadOnly = true, Padding = new Thickness(6, 3, 6, 3), Cursor = Cursors.Hand, ToolTip = "点击后按下新的组合键" };
        var status = new TextBlock { Margin = new Thickness(8, 0, 0, 0), VerticalAlignment = VerticalAlignment.Center, FontSize = 11 };
        box.PreviewKeyDown += (_, e) =>
        {
            e.Handled = true;
            var key = e.Key == Key.System ? e.SystemKey : e.Key;
            if (key is Key.LeftCtrl or Key.RightCtrl or Key.LeftAlt or Key.RightAlt or Key.LeftShift or Key.RightShift or Key.LWin or Key.RWin) return;
            var parts = new List<string>();
            var mods = Keyboard.Modifiers;
            if (mods.HasFlag(ModifierKeys.Control)) parts.Add("Ctrl");
            if (mods.HasFlag(ModifierKeys.Alt)) parts.Add("Alt");
            if (mods.HasFlag(ModifierKeys.Shift)) parts.Add("Shift");
            if (mods.HasFlag(ModifierKeys.Windows)) parts.Add("Win");
            if (parts.Count == 0) { status.Text = "需要至少一个修饰键"; return; }
            parts.Add(key.ToString());
            var combo = string.Join("+", parts);
            if (set(combo)) { box.Text = combo; status.Text = "已生效"; status.Foreground = Brushes.SeaGreen; }
            else { status.Text = "被占用，请换一个"; status.Foreground = Brushes.IndianRed; }
        };
        AutomationName(box, label);
        var sp = new StackPanel { Orientation = Orientation.Horizontal };
        sp.Children.Add(box);
        sp.Children.Add(status);
        return Row(label, sp, hint);
    }

    public static Button Button(string text, Action click, bool accent = false)
    {
        var b = new Button { Content = text, Margin = new Thickness(0, 4, 8, 4), Padding = new Thickness(14, 6, 14, 6) };
        b.Style = (Style)Application.Current.FindResource(accent ? "AccentButton" : "PlainButton");
        b.Click += (_, _) => click();
        return b;
    }

    public static WrapPanel Buttons(params Button[] buttons)
    {
        var w = new WrapPanel { Margin = new Thickness(0, 8, 0, 0) };
        foreach (var b in buttons) w.Children.Add(b);
        return w;
    }

    private static void AutomationName(DependencyObject o, string name) => System.Windows.Automation.AutomationProperties.SetName(o, name);
}
