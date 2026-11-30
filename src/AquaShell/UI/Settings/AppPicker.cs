using System.Windows;
using System.Windows.Controls;
using System.Windows.Data;
using System.Windows.Media;
using AquaShell.Apps;
using AquaShell.Search;
using AquaShell.Shell;

namespace AquaShell.UI.Settings;

/// <summary>Searchable app list used by "添加应用…" in Dock settings.</summary>
public sealed class AppPicker : PopupWindow
{
    private readonly AppCatalog _catalog;
    private readonly IconService _icons;
    private readonly Action<AppEntry> _picked;
    private readonly TextBox _box = new() { Height = 30, FontSize = 14, Margin = new Thickness(6, 4, 6, 6) };
    private readonly StackPanel _list = new();

    private AppPicker(AppCatalog catalog, IconService icons, Action<AppEntry> picked) : base(12)
    {
        _catalog = catalog;
        _icons = icons;
        _picked = picked;
        Card.Padding = new Thickness(8);
        _box.Style = (Style)FindResource("SearchBox");
        var hint = new TextBlock { Text = "搜索应用（支持拼音首字母）", Opacity = 0.5, Margin = new Thickness(9, 0, 0, 0), VerticalAlignment = VerticalAlignment.Center, IsHitTestVisible = false };
        var boxHost = new Grid();
        var boxBg = new Border { CornerRadius = new CornerRadius(6), Margin = new Thickness(4, 2, 4, 4) };
        boxBg.SetResourceReference(Border.BackgroundProperty, "InputBg");
        boxHost.Children.Add(boxBg);
        boxHost.Children.Add(hint);
        boxHost.Children.Add(_box);
        _box.TextChanged += (_, _) => { hint.Visibility = _box.Text.Length == 0 ? Visibility.Visible : Visibility.Collapsed; Fill(); };

        var root = new StackPanel { Width = 380 };
        root.Children.Add(boxHost);
        root.Children.Add(new ScrollViewer { Content = _list, Height = 380, VerticalScrollBarVisibility = ScrollBarVisibility.Auto });
        Content = root;
        Fill();
    }

    private void Fill()
    {
        _list.Children.Clear();
        var q = _box.Text.Trim();
        var apps = q.Length == 0 ? _catalog.Apps.Take(200) : SearchService.MatchApps(_catalog.Apps, q, Array.Empty<string>()).Select(x => x.App).Take(60);
        foreach (var app in apps)
        {
            var img = new Image { Width = 24, Height = 24, Margin = new Thickness(0, 0, 10, 0) };
            img.SetBinding(Image.SourceProperty, new Binding(nameof(IconRef.Image)) { Source = _icons.Get(app.IconSource, 64) });
            var row = new StackPanel { Orientation = Orientation.Horizontal };
            row.Children.Add(img);
            row.Children.Add(new TextBlock { Text = app.Name, VerticalAlignment = VerticalAlignment.Center });
            var b = new Button { Content = row, Style = (Style)FindResource("MenuRow"), Height = 34 };
            b.Click += (_, _) => { Dismiss(); _picked(app); };
            _list.Children.Add(b);
        }
    }

    protected override void OnShown() => _box.Focus();

    public static void Pick(AppCatalog catalog, IconService icons, Action<AppEntry> picked)
    {
        var w = new AppPicker(catalog, icons, picked);
        w.Dismissed += () => w.Dispatcher.BeginInvoke(w.Close);
        var mon = Monitors.UnderCursor();
        w.ShowAt(new Native.POINT(mon.Bounds.Left + mon.Bounds.Width / 2 - (int)(200 * mon.Scale), mon.Bounds.Top + mon.Bounds.Height / 5));
    }
}
