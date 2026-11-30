using System.Windows;
using System.Windows.Controls;
using System.Windows.Data;
using System.Windows.Documents;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Media.Animation;
using System.Windows.Threading;
using AquaShell.Apps;
using AquaShell.Native;
using AquaShell.Search;
using AquaShell.Shell;

namespace AquaShell.UI.Spotlight;

/// <summary>Spotlight search panel (PRD 4.4): Alt+Space, 680 wide, sectioned keyboard-driven results.</summary>
public sealed class SpotlightWindow : PopupWindow
{
    private const double PanelWidth = 680;
    private readonly SearchService _search;
    private readonly IconService _icons;
    private readonly TextBox _box = new() { FontSize = 20, Height = 50, Margin = new Thickness(8, 0, 8, 0) };
    private readonly TextBlock _placeholder = new() { Text = "Spotlight 搜索", FontSize = 20, IsHitTestVisible = false, VerticalAlignment = VerticalAlignment.Center, Margin = new Thickness(11, 0, 0, 0), Opacity = 0.45 };
    private readonly StackPanel _list = new();
    private readonly ScrollViewer _scroll = new() { MaxHeight = 420, VerticalScrollBarVisibility = ScrollBarVisibility.Auto, HorizontalScrollBarVisibility = ScrollBarVisibility.Disabled };
    private readonly Border _divider = new() { Height = 1, Visibility = Visibility.Collapsed };
    private readonly DispatcherTimer _debounce = new() { Interval = TimeSpan.FromMilliseconds(100) };
    private readonly TranslateTransform _slide = new();
    private readonly List<(Border Row, SearchResult Result)> _rows = new();
    private int _selected = -1;
    private bool _pending;

    /// <summary>Raised after a result ran, so the host can record "recent" apps.</summary>
    public event Action<SearchResult>? Executed;

    public SpotlightWindow(SearchService search, IconService icons) : base(16)
    {
        _search = search;
        _icons = icons;
        Card.Padding = new Thickness(8, 4, 8, 6);
        Card.RenderTransform = _slide;
        _box.Style = (Style)FindResource("SearchBox");
        _divider.SetResourceReference(Border.BackgroundProperty, "Separator");
        _placeholder.SetResourceReference(TextBlock.ForegroundProperty, "Text");

        var searchRow = new DockPanel();
        var glyph = new TextBlock { Text = "\uE721", FontSize = 20, Margin = new Thickness(10, 0, 4, 0), Style = (Style)FindResource("IconText"), Opacity = 0.7 };
        DockPanel.SetDock(glyph, System.Windows.Controls.Dock.Left);
        searchRow.Children.Add(glyph);
        var boxHost = new Grid();
        boxHost.Children.Add(_placeholder);
        boxHost.Children.Add(_box);
        searchRow.Children.Add(boxHost);

        _scroll.Content = _list;
        var root = new StackPanel { Width = PanelWidth - 16 };
        root.Children.Add(searchRow);
        root.Children.Add(_divider);
        root.Children.Add(_scroll);
        Content = root;

        _box.TextChanged += (_, _) =>
        {
            _placeholder.Visibility = _box.Text.Length == 0 ? Visibility.Visible : Visibility.Collapsed;
            _pending = true;
            _debounce.Stop();
            _debounce.Start();
        };
        _debounce.Tick += (_, _) => { _debounce.Stop(); RunQuery(); };
        PreviewKeyDown += OnKeys;
    }

    /// <summary>Set the query text and search immediately.</summary>
    public void SetQuery(string q)
    {
        _box.Text = q;
        _box.CaretIndex = q.Length;
        RunQuery();
    }

    public void Toggle()
    {
        if (IsVisible) Dismiss();
        else Open();
    }

    public void Open()
    {
        var mon = Monitors.UnderCursor();
        int x = mon.Bounds.Left + (int)((mon.Bounds.Width - PanelWidth * mon.Scale) / 2);
        int y = mon.Bounds.Top + (int)(mon.Bounds.Height * 0.22);
        ShowAt(new POINT(x, y));
    }

    protected override void OnShown()
    {
        _slide.BeginAnimation(TranslateTransform.YProperty, new DoubleAnimation(-8, 0, ThemeManager.Ms(140)) { EasingFunction = ThemeManager.Ease });
        _box.Focus();
        Keyboard.Focus(_box);
        _box.SelectAll();
        if (_box.Text.Length > 0) RunQuery();
    }

    private void RunQuery()
    {
        _pending = false;
        var results = _search.Search(_box.Text);
        _list.Children.Clear();
        _rows.Clear();
        _selected = -1;
        ResultKind? lastKind = null;
        foreach (var r in results.OrderBy(r => r.Kind).ThenByDescending(r => r.Score).Take(10))
        {
            if (r.Kind != lastKind)
            {
                lastKind = r.Kind;
                var header = new TextBlock
                {
                    Text = r.Kind switch { ResultKind.Calculator => "计算", ResultKind.App => "应用", ResultKind.Command => "命令", _ => "文件" },
                    FontSize = 11, FontWeight = FontWeights.SemiBold, Margin = new Thickness(10, 8, 0, 3),
                };
                header.SetResourceReference(TextBlock.ForegroundProperty, "TextSecondary");
                _list.Children.Add(header);
            }
            var row = BuildRow(r);
            _rows.Add((row, r));
            _list.Children.Add(row);
        }
        _divider.Visibility = _rows.Count > 0 ? Visibility.Visible : Visibility.Collapsed;
        _scroll.Margin = new Thickness(0, _rows.Count > 0 ? 4 : 0, 0, 0);
        if (_rows.Count > 0) Select(0);
    }

    private Border BuildRow(SearchResult r)
    {
        var grid = new Grid { Height = 40 };
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(40) });
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });

        FrameworkElement icon;
        if (r.IconSource != null)
        {
            var img = new Image { Width = 28, Height = 28 };
            RenderOptions.SetBitmapScalingMode(img, BitmapScalingMode.HighQuality);
            img.SetBinding(Image.SourceProperty, new Binding(nameof(IconRef.Image)) { Source = _icons.Get(r.IconSource, 64) });
            icon = img;
        }
        else
        {
            icon = new TextBlock { Text = r.Glyph, FontSize = 20, Style = (Style)FindResource("IconText"), HorizontalAlignment = HorizontalAlignment.Center };
        }
        grid.Children.Add(icon);

        var title = new TextBlock { FontSize = r.Kind == ResultKind.Calculator ? 18 : 14, VerticalAlignment = VerticalAlignment.Center, TextTrimming = TextTrimming.CharacterEllipsis };
        if (r.HighlightStart >= 0 && r.HighlightLength > 0 && r.HighlightStart + r.HighlightLength <= r.Title.Length)
        {
            title.Inlines.Add(new Run(r.Title[..r.HighlightStart]));
            title.Inlines.Add(new Run(r.Title.Substring(r.HighlightStart, r.HighlightLength)) { FontWeight = FontWeights.Bold });
            title.Inlines.Add(new Run(r.Title[(r.HighlightStart + r.HighlightLength)..]));
        }
        else title.Text = r.Title;
        Grid.SetColumn(title, 1);
        grid.Children.Add(title);

        var sub = new TextBlock { Text = r.Subtitle, FontSize = 12, Opacity = 0.6, VerticalAlignment = VerticalAlignment.Center, Margin = new Thickness(12, 0, 6, 0), MaxWidth = 300, TextTrimming = TextTrimming.CharacterEllipsis };
        Grid.SetColumn(sub, 2);
        grid.Children.Add(sub);

        var row = new Border { CornerRadius = new CornerRadius(8), Child = grid, Padding = new Thickness(4, 0, 8, 0), Background = Brushes.Transparent };
        row.MouseEnter += (_, _) => Select(_rows.FindIndex(x => ReferenceEquals(x.Row, row)));
        row.MouseLeftButtonUp += (_, _) => Execute(r);
        return row;
    }

    private void Select(int index)
    {
        if (index < 0 || index >= _rows.Count) return;
        if (_selected >= 0 && _selected < _rows.Count)
        {
            var old = _rows[_selected].Row;
            old.Background = Brushes.Transparent;
            old.ClearValue(TextElement.ForegroundProperty);
        }
        _selected = index;
        var row = _rows[index].Row;
        row.SetResourceReference(Border.BackgroundProperty, "Accent");
        row.SetValue(TextElement.ForegroundProperty, Brushes.White);
        row.BringIntoView();
    }

    private void OnKeys(object sender, KeyEventArgs e)
    {
        switch (e.Key)
        {
            case Key.Down:
                Select(Math.Min(_rows.Count - 1, _selected + 1));
                e.Handled = true;
                break;
            case Key.Up:
                Select(Math.Max(0, _selected - 1));
                e.Handled = true;
                break;
            case Key.Enter:
                _debounce.Stop();
                if (_pending) RunQuery();
                if (_selected >= 0 && _selected < _rows.Count)
                {
                    var r = _rows[_selected].Result;
                    if (Keyboard.Modifiers.HasFlag(ModifierKeys.Control) && r.Kind == ResultKind.File) { Dismiss(); Launcher.RevealInExplorer(r.IconSource); }
                    else Execute(r);
                }
                e.Handled = true;
                break;
        }
    }

    private void Execute(SearchResult r)
    {
        Dismiss();
        try
        {
            r.Execute();
            Executed?.Invoke(r);
        }
        catch (Exception ex)
        {
            Core.Log.Error($"Spotlight action failed for {r.Title}", ex);
        }
    }
}
