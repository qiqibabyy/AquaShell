using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using AquaShell.Native;

namespace AquaShell.UI;

public sealed record MenuSpec(string Text, Action? Action = null, bool Enabled = true, bool IsChecked = false, string? Hint = null, bool Bold = false, bool Danger = false)
{
    public static readonly MenuSpec Separator = new("-");
    public bool IsSeparator => Text == "-";
}

/// <summary>Custom rounded acrylic context menu (PRD A7: 10px radius, 28px rows, hover highlight).</summary>
public sealed class PopupMenu : PopupWindow
{
    private readonly StackPanel _rows = new() { MinWidth = 200 };

    public PopupMenu() : base(10)
    {
        Content = _rows;
        PreviewKeyDown += OnKeys;
    }

    public void SetItems(IEnumerable<MenuSpec> items)
    {
        _rows.Children.Clear();
        foreach (var item in items)
        {
            if (item.IsSeparator)
            {
                if (_rows.Children.Count == 0 || _rows.Children[^1] is Border) continue;
                var sep = new Border { Height = 1, Margin = new Thickness(10, 4, 10, 4) };
                sep.SetResourceReference(Border.BackgroundProperty, "Separator");
                _rows.Children.Add(sep);
                continue;
            }
            var grid = new Grid();
            grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(16) });
            grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
            grid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
            if (item.IsChecked)
            {
                var check = new TextBlock { Text = "\uE73E", FontSize = 11, VerticalAlignment = VerticalAlignment.Center };
                check.FontFamily = (FontFamily)FindResource("IconFont");
                grid.Children.Add(check);
            }
            var label = new TextBlock
            {
                Text = item.Text,
                FontWeight = item.Bold ? FontWeights.SemiBold : FontWeights.Normal,
                TextTrimming = TextTrimming.CharacterEllipsis,
                MaxWidth = 360,
                VerticalAlignment = VerticalAlignment.Center,
            };
            if (item.Danger) label.SetResourceReference(TextBlock.ForegroundProperty, "Danger");
            Grid.SetColumn(label, 1);
            grid.Children.Add(label);
            if (item.Hint != null)
            {
                var hint = new TextBlock { Text = item.Hint, Margin = new Thickness(24, 0, 0, 0), Opacity = 0.6, VerticalAlignment = VerticalAlignment.Center };
                Grid.SetColumn(hint, 2);
                grid.Children.Add(hint);
            }
            var btn = new Button { Content = grid, IsEnabled = item.Enabled && item.Action != null, Style = (Style)FindResource("MenuRow") };
            btn.Click += (_, _) =>
            {
                Dismiss();
                Dispatcher.BeginInvoke(() =>
                {
                    try { item.Action?.Invoke(); }
                    catch (Exception ex) { Core.Log.Error($"Menu action '{item.Text}' failed", ex); }
                });
            };
            _rows.Children.Add(btn);
        }
        if (_rows.Children.Count > 0 && _rows.Children[^1] is Border) _rows.Children.RemoveAt(_rows.Children.Count - 1);
    }

    private void OnKeys(object sender, KeyEventArgs e)
    {
        if (e.Key is Key.Down or Key.Up)
        {
            var buttons = _rows.Children.OfType<Button>().Where(b => b.IsEnabled).ToList();
            if (buttons.Count == 0) return;
            int idx = buttons.FindIndex(b => b.IsKeyboardFocused);
            idx = e.Key == Key.Down ? (idx + 1) % buttons.Count : (idx <= 0 ? buttons.Count - 1 : idx - 1);
            buttons[idx].Focus();
            e.Handled = true;
        }
    }

    public static PopupMenu? LastShown { get; private set; }

    /// <summary>Convenience: build, then show at a physical anchor.</summary>
    public static PopupMenu Show(IEnumerable<MenuSpec> items, POINT anchor, bool alignRight = false, bool above = false,
        bool centerX = false, string title = "AquaShell 菜单")
    {
        var m = new PopupMenu { Title = title };
        m.SetItems(items);
        m.Closed += (_, _) => { if (LastShown == m) LastShown = null; };
        m.Dismissed += () => m.Dispatcher.BeginInvoke(m.Close);
        LastShown = m;
        m.ShowAt(anchor, alignRight, above, centerX);
        return m;
    }
}
