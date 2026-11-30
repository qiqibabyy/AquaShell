using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;
using AquaShell.Core;
using static AquaShell.UI.Settings.SettingsControls;

namespace AquaShell.UI.Settings;

public sealed partial class SettingsWindow
{
    private void BuildDock(StackPanel p)
    {
        var d = Cfg.Dock;
        p.Children.Add(Header("Dock"));
        p.Children.Add(Card(
            Combo("图标大小", new[] { ("小（36）", 36), ("中（48）", 48), ("大（64）", 64) }, d.IconSize, v => Save(c => c.Dock.IconSize = v)),
            Toggle("放大效果", d.MagnificationEnabled, v => Save(c => c.Dock.MagnificationEnabled = v), "关闭后仅保留轻微的悬停高亮"),
            Slider("最大放大倍数", 1.4, 2.2, 0.1, d.MagnificationMaxScale, v => Save(c => c.Dock.MagnificationMaxScale = Math.Round(v, 1)), v => $"{v:0.0}×"),
            Slider("放大影响范围", 1, 3, 1, d.MagnificationRange, v => Save(c => c.Dock.MagnificationRange = (int)v), v => $"{v:0} 个"),
            Toggle("自动隐藏 Dock", d.AutoHide, v => Save(c => c.Dock.AutoHide = v), "鼠标移到屏幕底部时滑出"),
            Combo("显示在", new[] { ("主显示器", "primary"), ("鼠标所在显示器", "cursor") }, d.Monitor, v => Save(c => c.Dock.Monitor = v)),
            Toggle("显示运行指示点", d.ShowRunningIndicator, v => Save(c => c.Dock.ShowRunningIndicator = v)),
            Toggle("显示未固定的运行中应用", d.ShowUnpinnedRunningApps, v => Save(c => c.Dock.ShowUnpinnedRunningApps = v)),
            Toggle("显示回收站", d.ShowRecycleBin, v => Save(c => c.Dock.ShowRecycleBin = v)),
            Toggle("点击前台应用时将其最小化", d.ClickMinimizesIfFrontmost, v => Save(c => c.Dock.ClickMinimizesIfFrontmost = v))));

        p.Children.Add(Section("已固定的应用"));
        p.Children.Add(Note("拖动 Dock 上的图标可以排序，拖出 Dock 可以移除；也可以把 .exe 或 .lnk 从资源管理器拖到 Dock 上固定。红色项目的路径已失效。"));
        var list = new ListBox { Height = 220, BorderThickness = new Thickness(1) };
        list.SetResourceReference(BackgroundProperty, "PanelBg");
        list.SetResourceReference(ForegroundProperty, "Text");
        list.SetResourceReference(BorderBrushProperty, "Border");
        void Fill()
        {
            list.Items.Clear();
            foreach (var pin in Cfg.Dock.Pinned)
            {
                var t = new TextBlock { Text = $"{pin.Name}    ({KindLabel(pin.Kind)})", Margin = new Thickness(4, 3, 4, 3) };
                if (pin.IsBroken) { t.Foreground = Brushes.IndianRed; t.Text += "  · 路径失效"; }
                list.Items.Add(new ListBoxItem { Content = t, Tag = pin.Id });
            }
        }
        Fill();
        p.Children.Add(list);

        string? SelectedId() => (list.SelectedItem as ListBoxItem)?.Tag as string;
        void Move(int delta)
        {
            var id = SelectedId();
            if (id == null) return;
            Save(c =>
            {
                int i = c.Dock.Pinned.FindIndex(x => x.Id == id);
                int j = Math.Clamp(i + delta, 0, c.Dock.Pinned.Count - 1);
                if (i < 0 || i == j) return;
                var item = c.Dock.Pinned[i];
                c.Dock.Pinned.RemoveAt(i);
                c.Dock.Pinned.Insert(j, item);
            });
            Fill();
            list.SelectedIndex = Cfg.Dock.Pinned.FindIndex(x => x.Id == id);
        }
        p.Children.Add(Buttons(
            Button("上移", () => Move(-1)),
            Button("下移", () => Move(1)),
            Button("移除", () =>
            {
                var id = SelectedId();
                if (id == null) return;
                Save(c => c.Dock.Pinned.RemoveAll(x => x.Id == id));
                Fill();
            }),
            Button("添加应用…", () => AppPicker.Pick(_host.Catalog, _host.Icons, app => { _host.PinApp(app); Fill(); })),
            Button("恢复默认", () => ConfirmDialog.Ask("恢复默认 Dock？", "已固定的应用列表将恢复为默认值。", "恢复", () => { _host.RestoreDefaultPins(); Fill(); }))));
    }

    private static string KindLabel(string kind) => kind switch
    {
        "exe" => "程序",
        "lnk" => "快捷方式",
        "uwp" => "应用商店应用",
        "shell" => "系统",
        "internal" => "AquaShell",
        _ => kind,
    };

    private void BuildMenuBar(StackPanel p)
    {
        var m = Cfg.MenuBar;
        p.Children.Add(Header("菜单栏"));
        p.Children.Add(Card(
            Toggle("显示菜单栏", m.Enabled, v => Save(c => c.MenuBar.Enabled = v)),
            Slider("高度", 24, 32, 1, m.Height, v => Save(c => c.MenuBar.Height = (int)v), v => $"{v:0} px"),
            Combo("时钟格式", new[] { ("周日 11月29日 23:52", "ddd M月d日 HH:mm"), ("11月29日 23:52", "M月d日 HH:mm"), ("周日 下午11:52", "ddd tth:mm"), ("23:52", "HH:mm") },
                m.ClockFormat, v => Save(c => c.MenuBar.ClockFormat = v)),
            Toggle("显示秒", m.ShowSeconds, v => Save(c => c.MenuBar.ShowSeconds = v))));

        p.Children.Add(Section("状态项"));
        UIElement Item(string id, string label) => Toggle(label, m.Items.Contains(id), v => Save(c =>
        {
            c.MenuBar.Items.Remove(id);
            if (v)
            {
                var order = new[] { "focus", "volume", "network", "battery", "clock" };
                c.MenuBar.Items.Add(id);
                c.MenuBar.Items = order.Where(c.MenuBar.Items.Contains).ToList();
            }
        }));
        p.Children.Add(Card(Item("focus", "专注 / 勿扰"), Item("volume", "音量"), Item("network", "网络"), Item("battery", "电池（仅在有电池时显示）"), Item("clock", "时钟")));
        p.Children.Add(Note("本版本只在主显示器上显示菜单栏，其他显示器不显示。"));
    }

    private void BuildLaunchpad(StackPanel p)
    {
        var l = Cfg.Launchpad;
        p.Children.Add(Header("启动台"));
        p.Children.Add(Card(
            Slider("列数", 4, 10, 1, l.Columns, v => Save(c => c.Launchpad.Columns = (int)v), v => $"{v:0}"),
            Slider("行数", 2, 8, 1, l.Rows, v => Save(c => c.Launchpad.Rows = (int)v), v => $"{v:0}", "屏幕较矮时会自动减少行数"),
            Hotkey("快捷键", l.Hotkey, combo => _host.RebindHotkey("launchpad", combo)),
            Combo("打开应用", new[] { ("单击", "single"), ("双击", "double") }, l.ClickToOpen, v => Save(c => c.Launchpad.ClickToOpen = v)),
            Toggle("显示全部快捷方式", l.ShowAllShortcuts, v => { Save(c => c.Launchpad.ShowAllShortcuts = v); _host.Catalog.Refresh(); }, "包括卸载程序、帮助文档等")));
        p.Children.Add(Buttons(Button("立即重新扫描应用", () => _host.Catalog.Refresh())));
        p.Children.Add(Note($"当前共 {_host.Catalog.Apps.Count} 个应用。应用列表每 5 分钟或开始菜单变化时自动刷新。"));
    }

    private void BuildSearch(StackPanel p)
    {
        var s = Cfg.Spotlight;
        p.Children.Add(Header("搜索"));
        p.Children.Add(Card(
            Hotkey("快捷键", _host.ActiveSpotlightHotkey ?? s.Hotkey, combo => _host.RebindHotkey("spotlight", combo),
                _host.ActiveSpotlightHotkey == null ? "当前快捷键注册失败，请换一个" : _host.ActiveSpotlightHotkey != s.Hotkey ? $"{s.Hotkey} 被占用，已改用 {_host.ActiveSpotlightHotkey}" : null),
            Toggle("计算器", s.EnableCalculator, v => Save(c => c.Spotlight.EnableCalculator = v)),
            Toggle("搜索文件", s.SearchFiles, v => { Save(c => c.Spotlight.SearchFiles = v); _host.RebuildFileIndex(); }),
            Slider("文件夹深度", 1, 8, 1, s.SearchDepth, v => Save(c => c.Spotlight.SearchDepth = (int)v), v => $"{v:0} 层", "目录很大时限制深度可以加快索引"),
            Toggle("全屏应用中禁用快捷键", s.DisableInFullscreen, v => Save(c => c.Spotlight.DisableInFullscreen = v))));

        p.Children.Add(Section("搜索范围"));
        var list = new ListBox { Height = 130 };
        list.SetResourceReference(BackgroundProperty, "PanelBg");
        list.SetResourceReference(ForegroundProperty, "Text");
        void Fill()
        {
            list.Items.Clear();
            foreach (var path in Cfg.Spotlight.Paths) list.Items.Add(new ListBoxItem { Content = $"{path}    {Search.FileIndex.ResolveRoot(path)}", Tag = path });
        }
        Fill();
        p.Children.Add(list);
        p.Children.Add(Buttons(
            Button("添加文件夹…", () =>
            {
                var dlg = new Microsoft.Win32.OpenFolderDialog { Title = "选择要搜索的文件夹" };
                if (dlg.ShowDialog(this) == true)
                {
                    Save(c => { if (!c.Spotlight.Paths.Contains(dlg.FolderName)) c.Spotlight.Paths.Add(dlg.FolderName); });
                    Fill();
                    _host.RebuildFileIndex();
                }
            }),
            Button("移除", () =>
            {
                if ((list.SelectedItem as ListBoxItem)?.Tag is not string path) return;
                Save(c => c.Spotlight.Paths.Remove(path));
                Fill();
                _host.RebuildFileIndex();
            }),
            Button("重建索引", () => _host.RebuildFileIndex())));
        var idx = _host.Files;
        p.Children.Add(Note($"已索引 {idx.Count} 个文件和文件夹{(idx.Truncated ? $"（已达上限 {s.MaxIndexEntries}，可减少深度或范围）" : "")}。不做全盘搜索和文件内容搜索；会跳过 node_modules、.git 等目录。"));
    }
}
