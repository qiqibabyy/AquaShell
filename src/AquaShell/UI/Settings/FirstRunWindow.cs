using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;
using AquaShell.Shell;

namespace AquaShell.UI.Settings;

/// <summary>Three-step first-run guide (PRD 4.5): what changes, hotkeys + autostart, done / undo.</summary>
public sealed class FirstRunWindow : Window
{
    private readonly ContentControl _body = new();
    private readonly Action<bool> _finish;
    private readonly Action _restoreAndExit;
    private readonly string _spotlightKey;
    private readonly string _launchpadKey;
    private bool _autostart;
    private int _step;

    public FirstRunWindow(string spotlightKey, string launchpadKey, Action<bool> finish, Action restoreAndExit)
    {
        _spotlightKey = spotlightKey;
        _launchpadKey = launchpadKey;
        _finish = finish;
        _restoreAndExit = restoreAndExit;
        Title = "欢迎使用 AquaShell";
        Width = 520;
        SizeToContent = SizeToContent.Height;
        ResizeMode = ResizeMode.NoResize;
        WindowStartupLocation = WindowStartupLocation.CenterScreen;
        Topmost = true;
        FontFamily = (FontFamily)Application.Current.FindResource("UiFont");
        Icon = Dock.InternalIcons.Logo;
        SetResourceReference(BackgroundProperty, "WindowBg");
        SetResourceReference(ForegroundProperty, "Text");
        Content = new Border { Padding = new Thickness(32, 28, 32, 24), Child = _body };
        SourceInitialized += (_, _) => WindowEffects.SetDarkFrame(this, ThemeManager.IsDark);
        Render();
    }

    private void Render()
    {
        var p = new StackPanel();
        p.Children.Add(new Image { Source = Dock.InternalIcons.Logo, Width = 64, Height = 64, HorizontalAlignment = HorizontalAlignment.Left, Margin = new Thickness(0, 0, 0, 14) });
        var title = new TextBlock { FontSize = 20, FontWeight = FontWeights.SemiBold, Margin = new Thickness(0, 0, 0, 10) };
        var text = new TextBlock { FontSize = 13, TextWrapping = TextWrapping.Wrap, LineHeight = 21 };
        p.Children.Add(title);
        p.Children.Add(text);

        var buttons = new StackPanel { Orientation = Orientation.Horizontal, HorizontalAlignment = HorizontalAlignment.Right, Margin = new Thickness(0, 22, 0, 0) };
        Button Btn(string t, Action a, bool accent = false)
        {
            var b = new Button { Content = t, Margin = new Thickness(8, 0, 0, 0), Style = (Style)FindResource(accent ? "AccentButton" : "PlainButton") };
            b.Click += (_, _) => a();
            return b;
        }

        switch (_step)
        {
            case 0:
                title.Text = "欢迎使用 AquaShell";
                text.Text = "AquaShell 会在屏幕顶部显示菜单栏、底部显示 Dock。\n\n运行期间，Windows 任务栏会被设为自动隐藏，菜单栏会为最大化窗口预留空间；退出 AquaShell 时这些设置会自动还原。AquaShell 不需要管理员权限，也不会注入其他程序。";
                buttons.Children.Add(Btn("跳过", Finish));
                buttons.Children.Add(Btn("继续", Next, accent: true));
                break;
            case 1:
                title.Text = "快捷键与启动";
                text.Text = $"• {_spotlightKey}：打开搜索（应用、文件、计算）\n• {_launchpadKey}：打开启动台\n• 右键 Dock 图标：窗口列表、退出、固定\n\n快捷键可以在设置里修改。";
                var cb = new CheckBox { Content = "登录 Windows 时自动启动 AquaShell", Margin = new Thickness(0, 14, 0, 0), IsChecked = _autostart };
                cb.Checked += (_, _) => _autostart = true;
                cb.Unchecked += (_, _) => _autostart = false;
                p.Children.Add(cb);
                buttons.Children.Add(Btn("上一步", () => { _step = 0; Render(); }));
                buttons.Children.Add(Btn("继续", Next, accent: true));
                break;
            default:
                title.Text = "准备就绪";
                text.Text = "如果想回到 Windows 默认桌面，可以点下面的按钮，或随时在 AquaShell 菜单中选择“退出 AquaShell”。";
                buttons.Children.Add(Btn("恢复 Windows 默认桌面", () => { Close(); _restoreAndExit(); }));
                buttons.Children.Add(Btn("开始使用", Finish, accent: true));
                break;
        }
        p.Children.Add(buttons);
        _body.Content = p;
    }

    private void Next()
    {
        _step++;
        Render();
    }

    private void Finish()
    {
        Close();
        _finish(_autostart);
    }
}
