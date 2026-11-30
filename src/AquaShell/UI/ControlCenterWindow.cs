using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;
using AquaShell.SystemStatus;
using Windows.Devices.Radios;

namespace AquaShell.UI;

/// <summary>Control Center popover (PRD B5): Wi-Fi, Bluetooth, focus, dark mode, brightness, volume.</summary>
public sealed class ControlCenterWindow : PopupWindow
{
    private readonly AudioController _audio;
    private readonly Action<string> _openUri;
    private readonly Action _toggleTheme;
    private readonly Tile _wifi, _bt, _focus, _theme;
    private readonly Slider _volume = new() { Style = null };
    private readonly Slider _brightness = new();
    private readonly StackPanel _brightnessPanel = new();
    private readonly TextBlock _muteGlyph = new();
    private bool _updating;

    public ControlCenterWindow(AudioController audio, Action<string> openUri, Action toggleTheme) : base(16)
    {
        _audio = audio;
        _openUri = openUri;
        _toggleTheme = toggleTheme;
        Card.Padding = new Thickness(14);

        var root = new StackPanel { Width = 292 };

        var row1 = new Grid { Margin = new Thickness(0, 0, 0, 8) };
        row1.ColumnDefinitions.Add(new ColumnDefinition());
        row1.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(8) });
        row1.ColumnDefinitions.Add(new ColumnDefinition());
        _wifi = new Tile("\uE701", "Wi-Fi", "…");
        _bt = new Tile("\uE702", "蓝牙", "…");
        Grid.SetColumn(_bt, 2);
        row1.Children.Add(_wifi);
        row1.Children.Add(_bt);
        root.Children.Add(row1);

        var row2 = new Grid { Margin = new Thickness(0, 0, 0, 12) };
        row2.ColumnDefinitions.Add(new ColumnDefinition());
        row2.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(8) });
        row2.ColumnDefinitions.Add(new ColumnDefinition());
        _focus = new Tile("\uE708", "专注", "打开系统设置");
        _theme = new Tile("\uE793", "深色模式", "");
        Grid.SetColumn(_theme, 2);
        row2.Children.Add(_focus);
        row2.Children.Add(_theme);
        root.Children.Add(row2);

        _brightness.Style = (Style)FindResource("WideSlider");
        _brightnessPanel.Children.Add(Section("显示器"));
        _brightnessPanel.Children.Add(_brightness);
        _brightnessPanel.Margin = new Thickness(0, 0, 0, 12);
        root.Children.Add(_brightnessPanel);

        root.Children.Add(Section("声音"));
        var volRow = new Grid();
        volRow.ColumnDefinitions.Add(new ColumnDefinition());
        volRow.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        _volume.Style = (Style)FindResource("WideSlider");
        volRow.Children.Add(_volume);
        var mute = new Button { Style = (Style)FindResource("BarButton"), Margin = new Thickness(6, 0, 0, 0), Width = 32, Height = 28, ToolTip = "静音" };
        _muteGlyph.Style = (Style)FindResource("IconText");
        mute.Content = _muteGlyph;
        mute.Click += (_, _) =>
        {
            var v = _audio.Read();
            if (v != null) _audio.SetMute(!v.Value.Muted);
            Refresh();
        };
        Grid.SetColumn(mute, 1);
        volRow.Children.Add(mute);
        root.Children.Add(volRow);

        var sep = new Border { Height = 1, Margin = new Thickness(0, 14, 0, 8) };
        sep.SetResourceReference(Border.BackgroundProperty, "Separator");
        root.Children.Add(sep);
        var links = new UniformGridRow();
        links.Children.Add(Link("显示器", "ms-settings:display"));
        links.Children.Add(Link("声音", "ms-settings:sound"));
        links.Children.Add(Link("电源", "ms-settings:powersleep"));
        root.Children.Add(links);
        Content = root;

        _volume.ValueChanged += (_, e) => { if (!_updating) _audio.SetVolume((float)(e.NewValue / 100)); };
        _brightness.ValueChanged += (_, e) =>
        {
            if (_updating) return;
            int v = (int)e.NewValue;
            ThreadPool.QueueUserWorkItem(_ => Brightness.Set(v));
        };
        _wifi.Click += async (_, _) => await ToggleRadio(RadioKind.WiFi, _wifi, "ms-settings:network-wifi");
        _bt.Click += async (_, _) => await ToggleRadio(RadioKind.Bluetooth, _bt, "ms-settings:bluetooth");
        _focus.Click += (_, _) => { Dismiss(); _openUri("ms-settings:notifications"); };
        _theme.Click += (_, _) => { _toggleTheme(); Refresh(); };
    }

    private Button Link(string text, string uri)
    {
        var b = new Button { Content = text, Style = (Style)FindResource("BarButton"), Height = 28, Padding = new Thickness(8, 0, 8, 0) };
        b.Click += (_, _) => { Dismiss(); _openUri(uri); };
        return b;
    }

    private static TextBlock Section(string text)
    {
        var t = new TextBlock { Text = text, FontWeight = FontWeights.SemiBold, FontSize = 12, Margin = new Thickness(2, 0, 0, 6) };
        return t;
    }

    protected override void OnShown() => Refresh();

    public async void Refresh()
    {
        _updating = true;
        try
        {
            var v = _audio.Read();
            _volume.IsEnabled = v != null;
            _volume.Value = v == null ? 0 : v.Value.Volume * 100;
            _muteGlyph.Text = v is { Muted: true } ? "\uE74F" : "\uE767";
            _theme.SetState(ThemeManager.IsDark, ThemeManager.IsDark ? "已开启" : "已关闭");
        }
        finally { _updating = false; }

        var brightness = await Task.Run(Brightness.Read);
        _updating = true;
        _brightnessPanel.Visibility = brightness == null ? Visibility.Collapsed : Visibility.Visible;
        if (brightness != null) _brightness.Value = brightness.Value;
        _updating = false;

        var wifi = await Radios.GetStateAsync(RadioKind.WiFi);
        _wifi.SetState(wifi == true, wifi == null ? "打开设置" : wifi.Value ? "已开启" : "已关闭");
        var bt = await Radios.GetStateAsync(RadioKind.Bluetooth);
        _bt.SetState(bt == true, bt == null ? "打开设置" : bt.Value ? "已开启" : "已关闭");
    }

    private async Task ToggleRadio(RadioKind kind, Tile tile, string fallbackUri)
    {
        var state = await Radios.GetStateAsync(kind);
        if (state == null || !await Radios.SetStateAsync(kind, !state.Value))
        {
            // Not controllable from here: degrade to Windows settings and say so (PRD B5).
            tile.SetState(state == true, "无法直接切换，已打开设置");
            Dismiss();
            _openUri(fallbackUri);
            return;
        }
        await Task.Delay(300);
        Refresh();
    }

    /// <summary>Square-ish toggle tile.</summary>
    private sealed class Tile : Button
    {
        private readonly Border _circle = new() { Width = 30, Height = 30, CornerRadius = new CornerRadius(15) };
        private readonly TextBlock _glyph;
        private readonly TextBlock _sub = new() { FontSize = 11, Opacity = 0.7, TextTrimming = TextTrimming.CharacterEllipsis };

        public Tile(string glyph, string title, string sub)
        {
            Style = (Style)Application.Current.FindResource("PlainButton");
            HorizontalContentAlignment = HorizontalAlignment.Stretch;
            Padding = new Thickness(10, 8, 10, 8);
            _glyph = new TextBlock { Text = glyph, FontSize = 14, HorizontalAlignment = HorizontalAlignment.Center, VerticalAlignment = VerticalAlignment.Center };
            _glyph.FontFamily = (FontFamily)Application.Current.FindResource("IconFont");
            _circle.Child = _glyph;
            _circle.SetResourceReference(Border.BackgroundProperty, "TileBg");
            var text = new StackPanel { Margin = new Thickness(8, 0, 0, 0), VerticalAlignment = VerticalAlignment.Center };
            text.Children.Add(new TextBlock { Text = title, FontWeight = FontWeights.SemiBold, FontSize = 12 });
            _sub.Text = sub;
            text.Children.Add(_sub);
            var sp = new StackPanel { Orientation = Orientation.Horizontal, HorizontalAlignment = HorizontalAlignment.Left };
            sp.Children.Add(_circle);
            sp.Children.Add(text);
            Content = sp;
        }

        public void SetState(bool on, string sub)
        {
            _circle.SetResourceReference(Border.BackgroundProperty, on ? "TileOnBg" : "TileBg");
            _glyph.Foreground = on ? Brushes.White : null;
            if (!on) _glyph.SetResourceReference(TextBlock.ForegroundProperty, "Text");
            _sub.Text = sub;
        }
    }

    private sealed class UniformGridRow : System.Windows.Controls.Primitives.UniformGrid
    {
        public UniformGridRow() { Rows = 1; }
    }
}
