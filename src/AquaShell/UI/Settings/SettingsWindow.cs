using System.Diagnostics;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;
using AquaShell.Core;
using AquaShell.Shell;
using AquaShell.SystemStatus;
using static AquaShell.UI.Settings.SettingsControls;

namespace AquaShell.UI.Settings;

/// <summary>Settings window (PRD 4.5): a normal app window that shows up in the Dock while open.</summary>
public sealed partial class SettingsWindow : Window
{
    private readonly ShellHost _host;
    private readonly ListBox _nav = new() { Width = 180, BorderThickness = new Thickness(0), Background = Brushes.Transparent, Padding = new Thickness(8) };
    private readonly ScrollViewer _scroll = new() { VerticalScrollBarVisibility = ScrollBarVisibility.Auto, Padding = new Thickness(28, 22, 28, 22) };

    private static readonly (string Id, string Title, string Glyph)[] Pages =
    {
        ("general", "常规", "\uE713"), ("dock", "Dock", "\uE8A9"), ("menubar", "菜单栏", "\uE8A0"),
        ("launchpad", "启动台", "\uE80A"), ("search", "搜索", "\uE721"), ("about", "关于", "\uE946"),
    };

    private AppConfig Cfg => _host.Config.Current;

    public SettingsWindow(ShellHost host)
    {
        _host = host;
        Title = "AquaShell 设置";
        Width = 820;
        Height = 580;
        MinWidth = 680;
        MinHeight = 440;
        WindowStartupLocation = WindowStartupLocation.CenterScreen;
        FontFamily = (FontFamily)Application.Current.FindResource("UiFont");
        Icon = InternalIconsBridge.Logo;
        SetResourceReference(BackgroundProperty, "WindowBg");
        SetResourceReference(ForegroundProperty, "Text");

        foreach (var p in Pages)
        {
            var row = new StackPanel { Orientation = Orientation.Horizontal, Margin = new Thickness(2, 5, 2, 5) };
            row.Children.Add(new TextBlock { Text = p.Glyph, FontFamily = (FontFamily)FindResource("IconFont"), FontSize = 14, Width = 26, VerticalAlignment = VerticalAlignment.Center });
            row.Children.Add(new TextBlock { Text = p.Title, FontSize = 13, VerticalAlignment = VerticalAlignment.Center });
            _nav.Items.Add(new ListBoxItem { Content = row, Tag = p.Id });
        }
        _nav.SetResourceReference(ForegroundProperty, "Text");
        _nav.SelectionChanged += (_, _) => { if (_nav.SelectedItem is ListBoxItem i) Render((string)i.Tag); };

        var side = new Border { Child = _nav, BorderThickness = new Thickness(0, 0, 1, 0) };
        side.SetResourceReference(Border.BorderBrushProperty, "Separator");
        var grid = new Grid();
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        grid.ColumnDefinitions.Add(new ColumnDefinition());
        grid.Children.Add(side);
        Grid.SetColumn(_scroll, 1);
        grid.Children.Add(_scroll);
        Content = grid;
        SourceInitialized += (_, _) => WindowEffects.SetDarkFrame(this, ThemeManager.IsDark);
        ThemeManager.Changed += OnTheme;
        Closed += (_, _) => ThemeManager.Changed -= OnTheme;
    }

    private void OnTheme() => WindowEffects.SetDarkFrame(this, ThemeManager.IsDark);

    internal bool DockPageVisible => IsVisible && _nav.IsVisible && _nav.ActualWidth > 0
        && _nav.SelectedItem is ListBoxItem { Tag: "dock", IsVisible: true } && _scroll.Content != null;

    public void ShowPage(string id)
    {
        var idx = Array.FindIndex(Pages, p => p.Id == id);
        _nav.SelectedIndex = idx < 0 ? 0 : idx;
        if (!IsVisible) Show();
        if (WindowState == WindowState.Minimized) WindowState = WindowState.Normal;
        WindowEffects.ForceActivate(this);
    }

    private void Save(Action<AppConfig> change)
    {
        _host.Config.Update(change);
        _host.ApplyConfig();
    }

    private void Render(string id)
    {
        var page = new StackPanel { MaxWidth = 640, HorizontalAlignment = HorizontalAlignment.Left };
        switch (id)
        {
            case "general": BuildGeneral(page); break;
            case "dock": BuildDock(page); break;
            case "menubar": BuildMenuBar(page); break;
            case "launchpad": BuildLaunchpad(page); break;
            case "search": BuildSearch(page); break;
            default: BuildAbout(page); break;
        }
        _scroll.Content = page;
        _scroll.ScrollToTop();
    }

    private void BuildGeneral(StackPanel p)
    {
        p.Children.Add(Header("常规"));
        var general = new List<UIElement>
        {
            Combo("外观", new[] { ("跟随系统", "system"), ("浅色", "light"), ("深色", "dark") }, Cfg.General.Theme, v => Save(c => c.General.Theme = v)),
            Combo("语言", new[] { ("简体中文", "zh-CN") }, Cfg.General.Language, v => Save(c => c.General.Language = v), "英文界面已预留，后续版本提供"),
            Toggle("自动隐藏 Windows 任务栏", Cfg.General.HideSystemTaskbar, v => Save(c => c.General.HideSystemTaskbar = v), "运行期间把系统任务栏设为自动隐藏，退出时还原"),
            Toggle("退出时恢复任务栏", Cfg.General.RestoreTaskbarOnExit, v => Save(c => c.General.RestoreTaskbarOnExit = v)),
            Toggle("减少动画", Cfg.General.DisableAnimations, v => Save(c => c.General.DisableAnimations = v), "开启后跳过动画，也会遵循 Windows 的“动画效果”设置"),
        };
        if (!_host.IsPanelOnly)
            general.Insert(0, Toggle("登录 Windows 时启动 AquaShell", Autostart.IsEnabled(),
                v => { Autostart.Set(v); Save(c => c.General.StartOnBoot = v); }));
        p.Children.Add(Card(general.ToArray()));

        if (_host.TaskbarProblem is { } problem) p.Children.Add(Note("任务栏：" + problem));

        if (!_host.IsPanelOnly)
        {
            p.Children.Add(Section("恢复"));
            p.Children.Add(Note("如果任务栏没有回来，或最大化窗口顶部被遮挡，可以用下面的按钮修复。“重启资源管理器”会让桌面闪一下。"));
            p.Children.Add(Buttons(
                Button("修复任务栏", () => _host.RepairTaskbar(restartExplorer: false)),
                Button("修复并重启资源管理器", () => ConfirmDialog.Ask("重启资源管理器？", "桌面和任务栏会短暂消失再出现。", "重启", () => _host.RepairTaskbar(restartExplorer: true))),
                Button("恢复 Windows 默认桌面并退出", () => _host.RestoreDesktopAndExit())));
        }

        p.Children.Add(Section("文件"));
        p.Children.Add(Buttons(
            Button("打开配置文件夹", () => OpenFolder(Paths.RoamingDir)),
            Button("打开日志文件夹", () => OpenFolder(Paths.LogDir))));
        if (_host.Config.RecoveredBackupPath is { } bak) p.Children.Add(Note($"上次的配置文件已损坏，已备份为 {bak} 并使用默认配置。"));
    }

    private static void OpenFolder(string path)
    {
        try { Process.Start(new ProcessStartInfo("explorer.exe", $"\"{path}\"") { UseShellExecute = true }); }
        catch (Exception ex) { Log.Warn($"Open folder failed: {ex.Message}"); }
    }

    private void BuildAbout(StackPanel p)
    {
        var top = new StackPanel { Orientation = Orientation.Horizontal, Margin = new Thickness(0, 0, 0, 16) };
        top.Children.Add(new Image { Source = InternalIconsBridge.Logo, Width = 72, Height = 72, Margin = new Thickness(0, 0, 16, 0) });
        var info = new StackPanel { VerticalAlignment = VerticalAlignment.Center };
        info.Children.Add(new TextBlock { Text = "AquaShell", FontSize = 22, FontWeight = FontWeights.SemiBold });
        info.Children.Add(Note($"版本 {typeof(SettingsWindow).Assembly.GetName().Version?.ToString(3)} · Windows 上的 macOS 风格桌面壳层"));
        top.Children.Add(info);
        p.Children.Add(top);

        // PRD 12: required non-affiliation notice.
        p.Children.Add(Card(new TextBlock
        {
            Text = "AquaShell 是一个独立的开源项目，用于在 Windows 上提供接近 macOS 的桌面交互。它与 Apple Inc. 没有任何从属或合作关系。macOS、Mac 和 Apple 是 Apple Inc. 的商标。本应用不包含 Apple 的专有字体、图标或系统组件。",
            TextWrapping = TextWrapping.Wrap, Margin = new Thickness(0, 8, 0, 8), LineHeight = 20,
        }));

        p.Children.Add(Section("开源许可"));
        p.Children.Add(Card(
            new TextBlock { Text = "AquaShell — MIT License", Margin = new Thickness(0, 6, 0, 6) },
            new TextBlock { Text = "ToolGood.Words.Pinyin — 拼音转换（MIT License）", Margin = new Thickness(0, 6, 0, 6) },
            new TextBlock { Text = "System.Management — .NET Foundation（MIT License）", Margin = new Thickness(0, 6, 0, 6) },
            new TextBlock { Text = "图标字体使用 Windows 自带的 Segoe Fluent Icons，未随应用分发；Logo 与内置图标为本项目自绘。", TextWrapping = TextWrapping.Wrap, Margin = new Thickness(0, 6, 0, 6) }));
    }
}

/// <summary>Keeps SettingsWindow independent of the Dock namespace.</summary>
internal static class InternalIconsBridge
{
    public static ImageSource Logo => Dock.InternalIcons.Logo;
}
