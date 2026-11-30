using System.Globalization;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Controls.Primitives;
using System.Windows.Media;

namespace AquaShell.UI;

/// <summary>Small month calendar opened from the menu-bar clock (PRD B4).</summary>
public sealed class CalendarPopup : PopupWindow
{
    private static readonly CultureInfo Zh = CultureInfo.GetCultureInfo("zh-CN");
    private readonly TextBlock _title = new() { FontWeight = FontWeights.SemiBold, FontSize = 14, VerticalAlignment = VerticalAlignment.Center };
    private readonly TextBlock _today = new() { FontSize = 12, Margin = new Thickness(2, 0, 0, 10) };
    private readonly UniformGrid _grid = new() { Columns = 7 };
    private DateTime _month;

    public CalendarPopup(Action openDateSettings) : base(14)
    {
        Card.Padding = new Thickness(14);
        var root = new StackPanel { Width = 252 };
        _today.SetResourceReference(TextBlock.ForegroundProperty, "TextSecondary");
        root.Children.Add(_today);

        var header = new DockPanel { Margin = new Thickness(0, 0, 0, 8) };
        var prev = NavButton("\uE76B", -1);
        var next = NavButton("\uE76C", 1);
        DockPanel.SetDock(next, System.Windows.Controls.Dock.Right);
        DockPanel.SetDock(prev, System.Windows.Controls.Dock.Right);
        header.Children.Add(next);
        header.Children.Add(prev);
        header.Children.Add(_title);
        root.Children.Add(header);
        root.Children.Add(_grid);

        var settings = new Button { Content = "日期和时间设置…", Style = (Style)FindResource("BarButton"), Height = 28, Margin = new Thickness(0, 8, 0, 0), HorizontalAlignment = HorizontalAlignment.Left };
        settings.Click += (_, _) => { Dismiss(); openDateSettings(); };
        root.Children.Add(settings);
        Content = root;
    }

    private Button NavButton(string glyph, int delta)
    {
        var b = new Button { Style = (Style)FindResource("BarButton"), Width = 28, Height = 26 };
        b.Content = new TextBlock { Text = glyph, Style = (Style)FindResource("IconText"), FontSize = 11 };
        b.Click += (_, _) => { _month = _month.AddMonths(delta); Render(); };
        return b;
    }

    protected override void OnShown()
    {
        var now = DateTime.Now;
        _month = new DateTime(now.Year, now.Month, 1);
        _today.Text = now.ToString("yyyy年M月d日 dddd", Zh);
        Render();
    }

    private void Render()
    {
        _title.Text = _month.ToString("yyyy年 M月", Zh);
        _grid.Children.Clear();
        foreach (var d in new[] { "一", "二", "三", "四", "五", "六", "日" })
        {
            var t = new TextBlock { Text = d, FontSize = 11, HorizontalAlignment = HorizontalAlignment.Center, Margin = new Thickness(0, 0, 0, 4) };
            t.SetResourceReference(TextBlock.ForegroundProperty, "TextSecondary");
            _grid.Children.Add(t);
        }
        int offset = ((int)_month.DayOfWeek + 6) % 7; // Monday first
        var start = _month.AddDays(-offset);
        var today = DateTime.Today;
        for (int i = 0; i < 42; i++)
        {
            var day = start.AddDays(i);
            bool inMonth = day.Month == _month.Month;
            var cell = new Border { Width = 30, Height = 28, CornerRadius = new CornerRadius(14), HorizontalAlignment = HorizontalAlignment.Center };
            var text = new TextBlock { Text = day.Day.ToString(), FontSize = 12, HorizontalAlignment = HorizontalAlignment.Center, VerticalAlignment = VerticalAlignment.Center };
            if (day == today)
            {
                cell.SetResourceReference(Border.BackgroundProperty, "Accent");
                text.Foreground = Brushes.White;
                text.FontWeight = FontWeights.SemiBold;
            }
            else if (!inMonth)
            {
                text.Opacity = 0.35;
            }
            cell.Child = text;
            _grid.Children.Add(cell);
        }
    }
}
