using System.IO;
using AquaShell.Apps;
using AquaShell.Native;
using AquaShell.SystemStatus;
using AquaShell.UI;

namespace AquaShell.Shell;

/// <summary>Menu bar actions: logo menu, front-app menu and name, status items (PRD B2–B5).</summary>
public sealed partial class ShellHost
{
    private static readonly HashSet<string> DesktopClasses = new(StringComparer.Ordinal)
    {
        "Progman", "WorkerW", "Shell_TrayWnd", "Shell_SecondaryTrayWnd",
    };

    private readonly Dictionary<string, string> _nameCache = new(StringComparer.OrdinalIgnoreCase);
    private IntPtr _frontApp;

    private void OnMenuBarItem(string id, POINT anchor)
    {
        switch (id)
        {
            case "logo": ShowLogoMenu(anchor); break;
            case "app": ShowAppMenu(anchor); break;
            case "focus": OpenUri("ms-settings:notifications"); break;
            case "battery": OpenUri("ms-settings:batterysaver"); break;
            case "clock": ShowCalendar(anchor); break;
            default: ToggleControlCenter(anchor); break; // volume, network, control
        }
    }

    public static void OpenUri(string uri) => _ = Launcher.ShellOpenAsync(uri);

    private void ShowLogoMenu(POINT anchor)
    {
        PopupMenu.Show(new[]
        {
            new MenuSpec("关于 AquaShell", () => OpenSettings("about")),
            MenuSpec.Separator,
            new MenuSpec("系统设置…", () => OpenUri("ms-settings:")),
            new MenuSpec("AquaShell 设置…", () => OpenSettings()),
            new MenuSpec("启动台", () => ToggleLaunchpad(), Hint: Config.Current.Launchpad.Hotkey),
            new MenuSpec("搜索", () => ToggleSpotlight(), Hint: ActiveSpotlightHotkey),
            MenuSpec.Separator,
            new MenuSpec("睡眠…", () => ConfirmDialog.Ask("让电脑进入睡眠？", "未保存的工作会保留在内存中。", "睡眠", PowerActions.Sleep, glyph: "\uE708")),
            new MenuSpec("重新启动…", () => ConfirmDialog.Ask("确定要重新启动吗？", "请先保存正在进行的工作。", "重新启动", PowerActions.Restart, danger: true, glyph: "\uE777")),
            new MenuSpec("关机…", () => ConfirmDialog.Ask("确定要关机吗？", "请先保存正在进行的工作。", "关机", PowerActions.Shutdown, danger: true, glyph: "\uE7E8")),
            MenuSpec.Separator,
            new MenuSpec("锁定屏幕", PowerActions.Lock),
            new MenuSpec("退出 AquaShell", Quit, Hint: "恢复任务栏"),
        }, anchor);
    }

    /// <summary>Front-app menu (PRD B3): hide, minimize, close — no hijacking of the app's own menus.</summary>
    private void ShowAppMenu(POINT anchor)
    {
        var hwnd = _frontApp;
        var info = Tracker.Windows.FirstOrDefault(w => w.Hwnd == hwnd);
        if (hwnd == IntPtr.Zero || info == null)
        {
            PopupMenu.Show(new[] { new MenuSpec("显示桌面", ShowDesktop), new MenuSpec("文件资源管理器", () => OpenUri("explorer.exe")) }, anchor);
            return;
        }
        var name = AppNameFor(hwnd);
        var siblings = Tracker.Windows.Where(w => SameApp(w, info)).ToList();
        bool explorer = WindowTracker.IsExplorer(info.ExePath);
        PopupMenu.Show(new[]
        {
            new MenuSpec(name, null, Bold: true),
            MenuSpec.Separator,
            new MenuSpec($"隐藏 {name}", () => { foreach (var w in siblings) WindowActions.Minimize(w.Hwnd); }),
            new MenuSpec("最小化窗口", () => WindowActions.Minimize(hwnd)),
            new MenuSpec("关闭窗口", () => WindowActions.Close(hwnd)),
            MenuSpec.Separator,
            new MenuSpec(explorer ? "关闭所有窗口" : $"退出 {name}", () => { foreach (var w in siblings) WindowActions.Close(w.Hwnd); }),
        }, anchor);
    }

    private static bool SameApp(WindowInfo a, WindowInfo b) =>
        a.Aumid != null && b.Aumid != null ? string.Equals(a.Aumid, b.Aumid, StringComparison.OrdinalIgnoreCase)
            : string.Equals(a.ExePath, b.ExePath, StringComparison.OrdinalIgnoreCase);

    private void ShowDesktop()
    {
        foreach (var w in Tracker.Windows) WindowActions.Minimize(w.Hwnd);
    }

    /// <summary>Update the front-app name immediately on EVENT_SYSTEM_FOREGROUND (PRD B-AC2, &lt; 200 ms).</summary>
    private void OnForeground(IntPtr hwnd)
    {
        _fullscreen?.Check();
        if (_menuBar == null) return;
        if (hwnd == IntPtr.Zero) { _menuBar.SetAppName("桌面"); return; }
        if (IsOwnWindow(hwnd))
        {
            _menuBar.SetAppName("AquaShell");
            return;
        }
        var cls = User32.GetClassName(hwnd);
        if (DesktopClasses.Contains(cls))
        {
            _frontApp = IntPtr.Zero;
            _menuBar.SetAppName("桌面");
            return;
        }
        var root = User32.GetAncestor(hwnd, User32.GA_ROOTOWNER);
        _frontApp = root != IntPtr.Zero ? root : hwnd;
        _menuBar.SetAppName(AppNameFor(_frontApp));
    }

    private string AppNameFor(IntPtr hwnd)
    {
        var info = Tracker.Windows.FirstOrDefault(w => w.Hwnd == hwnd);
        string? exe = info?.ExePath, aumid = info?.Aumid;
        if (info == null)
        {
            User32.GetWindowThreadProcessId(hwnd, out uint pid);
            exe = ShellApi.GetProcessPath(pid);
            aumid = ShellApi.GetProcessAumid(pid);
        }
        var key = aumid ?? exe ?? "";
        if (key.Length > 0 && _nameCache.TryGetValue(key, out var cached)) return cached;

        string name;
        if (WindowTracker.IsExplorer(exe)) name = "文件资源管理器";
        else
        {
            var entry = Catalog.FindByAumid(aumid) ?? Catalog.FindByExe(exe);
            name = entry?.Name ?? WindowTracker.FriendlyNameFromExe(exe);
            if (string.IsNullOrWhiteSpace(name)) name = info?.Title ?? Path.GetFileNameWithoutExtension(exe ?? "") ?? "";
        }
        if (key.Length > 0 && Catalog.IsLoaded) _nameCache[key] = name;
        return name;
    }

    private void RegisterCommands()
    {
        Search.Commands.Add(new("睡眠", new[] { "sleep", "shuimian" }, "\uE708", () => ConfirmDialog.Ask("让电脑进入睡眠？", "", "睡眠", PowerActions.Sleep)));
        Search.Commands.Add(new("关机", new[] { "shutdown", "guanji" }, "\uE7E8", () => ConfirmDialog.Ask("确定要关机吗？", "请先保存正在进行的工作。", "关机", PowerActions.Shutdown, danger: true)));
        Search.Commands.Add(new("重新启动", new[] { "restart", "reboot", "chongqi" }, "\uE777", () => ConfirmDialog.Ask("确定要重新启动吗？", "请先保存正在进行的工作。", "重新启动", PowerActions.Restart, danger: true)));
        Search.Commands.Add(new("锁定屏幕", new[] { "lock", "suoping" }, "\uE72E", PowerActions.Lock));
        Search.Commands.Add(new("打开 AquaShell 设置", new[] { "settings", "aquashell", "shezhi" }, "\uE713", () => OpenSettings()));
        Search.Commands.Add(new("打开系统设置", new[] { "windows settings", "xitongshezhi" }, "\uE713", () => OpenUri("ms-settings:")));
        Search.Commands.Add(new("启动台", new[] { "launchpad", "qidongtai" }, "\uE80A", () => ToggleLaunchpad()));
        Search.Commands.Add(new("清空回收站", new[] { "empty trash", "recycle bin", "huishouzhan" }, "\uE74D",
            () => ConfirmDialog.Ask("清空回收站？", "回收站中的项目将被永久删除。", "清空", () => { RecycleBin.Empty(IntPtr.Zero); RefreshTrash(); }, danger: true)));
        Search.Commands.Add(new("退出 AquaShell", new[] { "quit aquashell", "tuichu" }, "\uE7E8", Quit));
    }
}
