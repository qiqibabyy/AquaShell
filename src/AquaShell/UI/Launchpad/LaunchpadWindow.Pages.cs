using System.Windows;
using System.Windows.Controls;
using System.Windows.Controls.Primitives;
using System.Windows.Data;
using System.Windows.Documents;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Media.Animation;
using System.Windows.Shapes;
using AquaShell.Apps;
using AquaShell.Search;

namespace AquaShell.UI.Launchpad;

public sealed partial class LaunchpadWindow
{
    private const double IconPx = 72;   // PRD 5.2
    private const double CellHeight = 128;

    private readonly Grid _viewport = new() { ClipToBounds = true };
    private readonly StackPanel _strip = new() { Orientation = Orientation.Horizontal, HorizontalAlignment = HorizontalAlignment.Left };
    private readonly TranslateTransform _stripShift = new();
    private readonly StackPanel _dots = new() { Orientation = Orientation.Horizontal, HorizontalAlignment = HorizontalAlignment.Center, VerticalAlignment = VerticalAlignment.Top, Margin = new Thickness(0, 6, 0, 0) };
    private readonly ScrollViewer _resultsScroll = new() { VerticalScrollBarVisibility = ScrollBarVisibility.Auto, Visibility = Visibility.Collapsed };
    private readonly UniformGrid _resultsGrid = new() { VerticalAlignment = VerticalAlignment.Top };
    private readonly TextBlock _empty = new() { Text = "没有找到应用", FontSize = 16, Opacity = 0.7, HorizontalAlignment = HorizontalAlignment.Center, VerticalAlignment = VerticalAlignment.Center, Visibility = Visibility.Collapsed };
    private List<AppEntry> _searchResults = new();
    private IReadOnlyList<AppEntry> _pagedApps = Array.Empty<AppEntry>();
    private bool _dirty = true;
    private (double, double) _builtFor;
    private int _page;
    private int _pageCount = 1;
    private DateTime _lastWheel;
    private Point? _swipeStart;
    private bool _swiped;

    private void BuildPagingArea()
    {
        _strip.RenderTransform = _stripShift;
        _viewport.Children.Add(_strip);
        _resultsScroll.Content = _resultsGrid;
        _viewport.Children.Add(_resultsScroll);
        _viewport.Children.Add(_empty);
        Grid.SetRow(_viewport, 1);
        _content.Children.Add(_viewport);
        Grid.SetRow(_dots, 2);
        _content.Children.Add(_dots);

        // Click zones on the left / right edges flip pages (PRD C3).
        foreach (var (align, delta) in new[] { (HorizontalAlignment.Left, -1), (HorizontalAlignment.Right, 1) })
        {
            var zone = new Border { Width = 70, HorizontalAlignment = align, Background = new SolidColorBrush(Color.FromArgb(1, 0, 0, 0)), Cursor = Cursors.Hand };
            zone.MouseLeftButtonUp += (_, e) => { if (_search.Text.Length == 0) GoToPage(_page + delta, true); e.Handled = true; };
            Grid.SetRow(zone, 1);
            _content.Children.Add(zone);
        }
    }

    private (int Cols, int Rows) GridSize()
    {
        var cfg = _cfg();
        double h = Math.Max(CellHeight, _viewport.ActualHeight - 16);
        int rows = Math.Max(1, Math.Min(cfg.Rows, (int)(h / CellHeight)));
        double w = Math.Max(400, _viewport.ActualWidth - 160);
        int cols = Math.Max(3, Math.Min(cfg.Columns, (int)(w / 112)));
        return (cols, rows);
    }

    private void Rebuild()
    {
        _dirty = false;
        _builtFor = (_root.ActualWidth, _root.ActualHeight);
        _strip.Children.Clear();
        var (cols, rows) = GridSize();
        int perPage = cols * rows;
        _pagedApps = _catalog.Apps;
        _pageCount = Math.Max(1, (_pagedApps.Count + perPage - 1) / perPage);
        double pageWidth = _viewport.ActualWidth;
        double gridWidth = Math.Clamp(pageWidth - 160, 0, cols * 150);

        for (int p = 0; p < _pageCount; p++)
        {
            var grid = new UniformGrid { Columns = cols, Rows = rows, Width = gridWidth, Height = rows * CellHeight, HorizontalAlignment = HorizontalAlignment.Center, VerticalAlignment = VerticalAlignment.Center };
            var page = new Grid { Width = pageWidth, Height = _viewport.ActualHeight };
            page.Children.Add(grid);
            _strip.Children.Add(page);
        }
        _resultsGrid.Columns = cols;
        _resultsGrid.Width = gridWidth;
        BuildDots();
    }

    private void BuildDots()
    {
        _dots.Children.Clear();
        if (_pageCount <= 1) return;
        for (int i = 0; i < _pageCount; i++)
        {
            int index = i;
            var dot = new Ellipse { Width = 7, Height = 7, Margin = new Thickness(5), Fill = Brushes.White, Cursor = Cursors.Hand, Opacity = i == _page ? 0.95 : 0.35 };
            dot.MouseLeftButtonUp += (_, e) => { GoToPage(index, true); e.Handled = true; };
            _dots.Children.Add(dot);
        }
    }

    private FrameworkElement BuildTile(AppEntry app, MatchResult? match)
    {
        var img = new Image { Width = IconPx, Height = IconPx, HorizontalAlignment = HorizontalAlignment.Center };
        RenderOptions.SetBitmapScalingMode(img, BitmapScalingMode.HighQuality);
        img.SetBinding(Image.SourceProperty, new Binding(nameof(IconRef.Image)) { Source = _icons.Get(app.IconSource, 128) });

        var name = new TextBlock { FontSize = 12, Foreground = Brushes.White, TextAlignment = TextAlignment.Center, TextTrimming = TextTrimming.CharacterEllipsis, MaxWidth = 120, Margin = new Thickness(0, 8, 0, 0), HorizontalAlignment = HorizontalAlignment.Center };
        if (match is { HighlightStart: >= 0, HighlightLength: > 0 } m && m.HighlightStart + m.HighlightLength <= app.Name.Length)
        {
            name.Inlines.Add(new Run(app.Name[..m.HighlightStart]));
            name.Inlines.Add(new Run(app.Name.Substring(m.HighlightStart, m.HighlightLength)) { FontWeight = FontWeights.Bold, Foreground = new SolidColorBrush(Color.FromRgb(0x9C, 0xD4, 0xFF)) });
            name.Inlines.Add(new Run(app.Name[(m.HighlightStart + m.HighlightLength)..]));
        }
        else name.Text = app.Name;

        var stack = new StackPanel { VerticalAlignment = VerticalAlignment.Center };
        stack.Children.Add(img);
        stack.Children.Add(name);
        var tile = new Border { Child = stack, Background = new SolidColorBrush(Color.FromArgb(1, 0, 0, 0)), CornerRadius = new CornerRadius(14), Padding = new Thickness(6), Margin = new Thickness(4), ToolTip = app.Name, Cursor = Cursors.Hand };
        var scale = new ScaleTransform(1, 1);
        img.RenderTransformOrigin = new Point(0.5, 0.5);
        img.RenderTransform = scale;
        tile.MouseEnter += (_, _) => tile.Background = new SolidColorBrush(Color.FromArgb(0x22, 0xFF, 0xFF, 0xFF));
        tile.MouseLeave += (_, _) => tile.Background = new SolidColorBrush(Color.FromArgb(1, 0, 0, 0));
        tile.MouseLeftButtonDown += (_, e) =>
        {
            e.Handled = true;
            bool dbl = _cfg().ClickToOpen == "double";
            if (!dbl || e.ClickCount >= 2)
            {
                scale.BeginAnimation(ScaleTransform.ScaleXProperty, new DoubleAnimation(0.9, 1, ThemeManager.Ms(120)));
                scale.BeginAnimation(ScaleTransform.ScaleYProperty, new DoubleAnimation(0.9, 1, ThemeManager.Ms(120)));
                LaunchAndClose(app);
            }
        };
        return tile;
    }

    private void GoToPage(int page, bool animate)
    {
        if (_strip.Children.Count == 0) return;
        page = Math.Clamp(page, 0, _pageCount - 1);
        double width = _viewport.ActualWidth;
        double position = width > 0 ? -_stripShift.X / width : page;
        bool slide = animate && Math.Abs(page - position) is > 0 and <= 1;
        int from = slide ? (int)(page > position ? Math.Floor(position) : Math.Ceiling(position)) : page;
        from = Math.Clamp(from, 0, _pageCount - 1);

        // Only the pages involved in a one-page slide need app tiles. A jump between
        // distant dots goes straight to its destination without loading intervening icons.
        for (int i = 0; i < _pageCount; i++)
        {
            var grid = PageGrid(i);
            if (i != page && i != from)
            {
                grid.Children.Clear();
                continue;
            }
            if (grid.Children.Count != 0) continue;
            int perPage = grid.Rows * grid.Columns;
            foreach (var app in _pagedApps.Skip(i * perPage).Take(perPage))
                grid.Children.Add(BuildTile(app, null));
        }

        _page = page;
        double to = -page * width;
        if (slide)
            _stripShift.BeginAnimation(TranslateTransform.XProperty, new DoubleAnimation(to, ThemeManager.Ms(240)) { EasingFunction = ThemeManager.Ease });
        else
        {
            _stripShift.BeginAnimation(TranslateTransform.XProperty, null);
            _stripShift.X = to;
        }
        for (int i = 0; i < _dots.Children.Count; i++) ((Ellipse)_dots.Children[i]).Opacity = i == page ? 0.95 : 0.35;
    }

    private UniformGrid PageGrid(int index) => (UniformGrid)((Grid)_strip.Children[index]).Children[0];

    internal async Task VerifyPagingForSelfTest()
    {
        VerifyPage(0, maxLoadedPages: 1);
        if (_pageCount <= 1) return;

        GoToPage(1, animate: true);
        await Task.Delay(300);
        VerifyPage(1, maxLoadedPages: 2);

        int last = _pageCount - 1;
        GoToPage(last, animate: false);
        VerifyPage(last, maxLoadedPages: 1);

        var grid = PageGrid(last);
        var first = _pagedApps[last * grid.Rows * grid.Columns];
        _search.Text = first.Name;
        if (_resultsScroll.Visibility != Visibility.Visible || _searchResults.All(app => app.Id != first.Id))
            throw new InvalidOperationException("Launchpad search did not find an application on the last page.");
        _search.Clear();
        VerifyPage(last, maxLoadedPages: 1);

        GoToPage(0, animate: false);
        VerifyPage(0, maxLoadedPages: 1);
    }

    private void VerifyPage(int index, int maxLoadedPages)
    {
        var grid = PageGrid(index);
        int perPage = grid.Rows * grid.Columns;
        int expected = Math.Max(0, Math.Min(perPage, _pagedApps.Count - index * perPage));
        int loaded = Enumerable.Range(0, _pageCount).Count(i => PageGrid(i).Children.Count > 0);
        if (_page != index || grid.Children.Count != expected || loaded > maxLoadedPages ||
            Math.Abs(_stripShift.X + index * _viewport.ActualWidth) > 0.5 ||
            _strip.Visibility != Visibility.Visible)
            throw new InvalidOperationException($"Launchpad did not show page {index + 1} with the expected number of loaded tiles.");
    }

    private void WheelPage(int delta)
    {
        if (_search.Text.Length > 0) return;
        if (DateTime.UtcNow - _lastWheel < TimeSpan.FromMilliseconds(350)) return;
        _lastWheel = DateTime.UtcNow;
        GoToPage(_page + delta, true);
    }

    /// <summary>While searching, paging is replaced by one filtered page (PRD C4).</summary>
    private void ApplySearch()
    {
        var q = _search.Text.Trim();
        bool searching = q.Length > 0;
        _strip.Visibility = searching ? Visibility.Collapsed : Visibility.Visible;
        _dots.Visibility = searching ? Visibility.Hidden : Visibility.Visible;
        _resultsScroll.Visibility = searching ? Visibility.Visible : Visibility.Collapsed;
        _resultsGrid.Children.Clear();
        _searchResults.Clear();
        if (!searching) { _empty.Visibility = Visibility.Collapsed; return; }

        foreach (var (app, m) in SearchService.MatchApps(_catalog.Apps, q, _recent()).Take(70))
        {
            _searchResults.Add(app);
            _resultsGrid.Children.Add(BuildTile(app, m));
        }
        _empty.Visibility = _searchResults.Count == 0 ? Visibility.Visible : Visibility.Collapsed;
    }

    // Background press: swipe to page, or a plain click on empty space closes (PRD C1).
    private void OnBackgroundDown(object sender, MouseButtonEventArgs e)
    {
        _swipeStart = e.GetPosition(_root);
        _swiped = false;
    }

    private void OnBackgroundUp(object sender, MouseButtonEventArgs e)
    {
        if (_swipeStart is not { } start) return;
        _swipeStart = null;
        var dx = e.GetPosition(_root).X - start.X;
        if (Math.Abs(dx) > 80 && _search.Text.Length == 0)
        {
            _swiped = true;
            GoToPage(_page + (dx < 0 ? 1 : -1), true);
            return;
        }
        if (!_swiped && e.OriginalSource is not TextBox && !_search.IsMouseOver) Close(restoreFocus: true);
    }
}
