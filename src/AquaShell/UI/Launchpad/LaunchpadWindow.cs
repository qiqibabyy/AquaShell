using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Interop;
using System.Windows.Media;
using System.Windows.Media.Animation;
using AquaShell.Apps;
using AquaShell.Core;
using AquaShell.Native;
using AquaShell.Shell;

namespace AquaShell.UI.Launchpad;

/// <summary>
/// Full-screen app grid on the current monitor (PRD 4.3): blurred dark backdrop, paged 7x5 grid,
/// pinyin search, Esc / background click to close.
/// </summary>
public sealed partial class LaunchpadWindow : Window
{
    private readonly AppCatalog _catalog;
    private readonly IconService _icons;
    private readonly Func<LaunchpadConfig> _cfg;
    private readonly Func<IReadOnlyList<string>> _recent;
    private readonly Action<AppEntry> _launch;

    private readonly Grid _root = new();
    private readonly Border _tint = new();
    private readonly Grid _content = new();
    private readonly ScaleTransform _zoom = new(1, 1);
    private readonly TextBox _search = new() { Width = 260, Height = 30, FontSize = 14, Padding = new Thickness(26, 0, 8, 0) };
    private readonly TextBlock _searchHint = new() { Text = "搜索", FontSize = 14, IsHitTestVisible = false, VerticalAlignment = VerticalAlignment.Center, HorizontalAlignment = HorizontalAlignment.Center, Opacity = 0.55, Foreground = Brushes.White };
    private IntPtr _previousForeground;
    private bool _closing;

    public LaunchpadWindow(AppCatalog catalog, IconService icons, Func<LaunchpadConfig> cfg, Func<IReadOnlyList<string>> recent, Action<AppEntry> launch)
    {
        _catalog = catalog;
        _icons = icons;
        _cfg = cfg;
        _recent = recent;
        _launch = launch;

        Title = "AquaShell Launchpad";
        WindowStyle = WindowStyle.None;
        ResizeMode = ResizeMode.NoResize;
        ShowInTaskbar = false;
        Topmost = true;
        Background = Brushes.Transparent;
        UseLayoutRounding = true;
        FontFamily = (FontFamily)Application.Current.FindResource("UiFont");
        Foreground = Brushes.White;

        _root.Background = new SolidColorBrush(Color.FromArgb(1, 0, 0, 0)); // hit-testable background
        _tint.Background = new SolidColorBrush(Color.FromArgb(0x55, 0x10, 0x10, 0x14));
        _root.Children.Add(_tint);

        _content.RenderTransformOrigin = new Point(0.5, 0.5);
        _content.RenderTransform = _zoom;
        _content.RowDefinitions.Add(new RowDefinition { Height = new GridLength(88) });
        _content.RowDefinitions.Add(new RowDefinition { Height = new GridLength(1, GridUnitType.Star) });
        // Bottom row keeps the page dots above the Dock.
        _content.RowDefinitions.Add(new RowDefinition { Height = new GridLength(150) });
        _root.Children.Add(_content);

        // Search box at the top (PRD C4).
        var searchHost = new Grid { HorizontalAlignment = HorizontalAlignment.Center, VerticalAlignment = VerticalAlignment.Center };
        var searchBg = new Border { CornerRadius = new CornerRadius(8), Background = new SolidColorBrush(Color.FromArgb(0x33, 0xFF, 0xFF, 0xFF)), BorderBrush = new SolidColorBrush(Color.FromArgb(0x30, 0xFF, 0xFF, 0xFF)), BorderThickness = new Thickness(1) };
        _search.Style = (Style)FindResource("SearchBox");
        _search.Foreground = Brushes.White;
        _search.CaretBrush = Brushes.White;
        var glass = new TextBlock { Text = "\uE721", FontFamily = (FontFamily)FindResource("IconFont"), FontSize = 12, Foreground = Brushes.White, Opacity = 0.7, Margin = new Thickness(9, 0, 0, 0), VerticalAlignment = VerticalAlignment.Center, IsHitTestVisible = false };
        searchHost.Children.Add(searchBg);
        searchHost.Children.Add(_searchHint);
        searchHost.Children.Add(_search);
        searchHost.Children.Add(glass);
        _content.Children.Add(searchHost);

        BuildPagingArea();
        Content = _root;

        SourceInitialized += (_, _) =>
        {
            WindowEffects.MakeToolWindow(this, noActivate: false);
            WindowEffects.SetCorners(this, ShellApi.DWMWCP_DONOTROUND);
            WindowEffects.RemoveBorder(this);
            WindowEffects.EnableAcrylic(this, ThemeManager.Tint("LaunchpadTintColor"));
            HwndSource.FromHwnd(WindowEffects.Handle(this))?.AddHook(WndProc);
        };

        _search.TextChanged += (_, _) =>
        {
            _searchHint.Visibility = _search.Text.Length == 0 ? Visibility.Visible : Visibility.Collapsed;
            ApplySearch();
        };
        PreviewKeyDown += OnKeys;
        TextInput += (_, e) =>
        {
            // Typing anywhere goes to the search box (PRD C4).
            if (!_search.IsKeyboardFocused && !string.IsNullOrWhiteSpace(e.Text))
            {
                _search.Focus();
                _search.Text += e.Text;
                _search.CaretIndex = _search.Text.Length;
                e.Handled = true;
            }
        };
        Deactivated += (_, _) => Close(restoreFocus: false);
        _root.MouseLeftButtonDown += OnBackgroundDown;
        _root.MouseLeftButtonUp += OnBackgroundUp;
        _root.MouseWheel += (_, e) => WheelPage(e.Delta > 0 ? -1 : 1);
        _catalog.Changed += OnCatalogChanged;
        Closed += (_, _) => _catalog.Changed -= OnCatalogChanged;
    }

    public bool IsOpen => IsVisible && !_closing;

    /// <summary>Raised after the fade-out finished and the window is hidden.</summary>
    public event Action? Hidden;

    public void Toggle()
    {
        if (IsOpen) Close(restoreFocus: true);
        else Open();
    }

    public void Open()
    {
        _closing = false;
        _previousForeground = User32.GetForegroundWindow();
        var mon = Monitors.UnderCursor();
        Opacity = 0;
        Show();
        WindowEffects.PlacePhysical(this, mon.Bounds, topmost: true);
        UpdateLayout();
        _search.Text = "";
        if (_dirty || _builtFor != (_root.ActualWidth, _root.ActualHeight)) Rebuild();
        GoToPage(0, animate: false);
        WindowEffects.ForceActivate(this);
        _search.Focus();

        BeginAnimation(OpacityProperty, new DoubleAnimation(0, 1, ThemeManager.Ms(180)) { EasingFunction = ThemeManager.Ease });
        var zoom = new DoubleAnimation(1.06, 1, ThemeManager.Ms(220)) { EasingFunction = ThemeManager.Ease };
        _zoom.BeginAnimation(ScaleTransform.ScaleXProperty, zoom);
        _zoom.BeginAnimation(ScaleTransform.ScaleYProperty, zoom);
        Log.Info("Launchpad opened");
    }

    /// <summary>Hide (window is reused). Optionally give focus back to the previous app (PRD C-AC4).</summary>
    public void Close(bool restoreFocus)
    {
        if (_closing || !IsVisible) return;
        _closing = true;
        var fade = new DoubleAnimation(0, ThemeManager.Ms(140));
        fade.Completed += (_, _) =>
        {
            if (!_closing) return;
            Hide();
            BeginAnimation(OpacityProperty, null);
            Hidden?.Invoke();
            if (restoreFocus && _previousForeground != IntPtr.Zero) WindowActions.Activate(_previousForeground);
        };
        BeginAnimation(OpacityProperty, fade);
    }

    private void OnKeys(object sender, KeyEventArgs e)
    {
        switch (e.Key)
        {
            case Key.Escape:
                if (_search.Text.Length > 0) _search.Text = "";
                else Close(restoreFocus: true);
                e.Handled = true;
                break;
            case Key.Left when _search.Text.Length == 0:
                GoToPage(_page - 1, true);
                e.Handled = true;
                break;
            case Key.Right when _search.Text.Length == 0:
                GoToPage(_page + 1, true);
                e.Handled = true;
                break;
            case Key.Enter:
                if (_searchResults.Count > 0) LaunchAndClose(_searchResults[0]);
                e.Handled = true;
                break;
        }
    }

    private const int WM_MOUSEHWHEEL = 0x020E;

    private IntPtr WndProc(IntPtr hwnd, int msg, IntPtr wParam, IntPtr lParam, ref bool handled)
    {
        if (msg == WM_MOUSEHWHEEL)
        {
            int delta = (short)((wParam.ToInt64() >> 16) & 0xFFFF);
            WheelPage(delta > 0 ? 1 : -1);
            handled = true;
        }
        return IntPtr.Zero;
    }

    private void OnCatalogChanged()
    {
        _dirty = true;
        if (!IsOpen) return;
        Rebuild();
        GoToPage(_page, animate: false);
        ApplySearch();
    }

    private void LaunchAndClose(AppEntry app)
    {
        Close(restoreFocus: false);
        _launch(app);
    }
}
