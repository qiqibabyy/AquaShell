using System.IO;
using AquaShell.Apps;
using AquaShell.Core;
using AquaShell.Native;
using AquaShell.SystemStatus;
using AquaShell.UI;
using AquaShell.UI.Dock;

namespace AquaShell.Shell;

/// <summary>Dock clicks, context menu, pin management and launch feedback (PRD A4, A6–A8).</summary>
public sealed partial class ShellHost
{
    private string? _lastClickKey;
    private DateTime _lastClickAt;
    private int _cycleIndex;

    private void WireDock(DockWindow dock)
    {
        dock.ItemClicked += OnDockClick;
        dock.ItemContextMenu += OnDockMenu;
        dock.PinsReordered += ids => Config.Update(c =>
        {
            c.Dock.Pinned = ids.Select(id => c.Dock.Pinned.First(p => p.Id == id))
                .Concat(c.Dock.Pinned.Where(p => !ids.Contains(p.Id))).ToList();
        });
        dock.UnpinRequested += item => Unpin(item);
        dock.FilesDropped += PinFiles;
        dock.FullscreenReported += _ => _fullscreen?.Check();
    }

    private void OnDockClick(DockItem item)
    {
        if (item.Kind == DockItemKind.Trash) { RecycleBin.Open(); return; }
        if (item.Pin?.Kind == "internal")
        {
            if (item.Pin.Target == "launchpad") ToggleLaunchpad();
            else OpenSettings();
            return;
        }

        var windows = item.Windows;
        if (windows.Count == 0)
        {
            if (item.Pin != null) LaunchPin(item.Pin, item.Key);
            return;
        }

        bool repeat = _lastClickKey == item.Key && DateTime.UtcNow - _lastClickAt < TimeSpan.FromMilliseconds(400);
        _lastClickKey = item.Key;
        _lastClickAt = DateTime.UtcNow;

        if (windows.Count == 1)
        {
            var w = windows[0];
            if (WindowActions.IsForeground(w.Hwnd) && !w.IsMinimized)
            {
                if (Config.Current.Dock.ClickMinimizesIfFrontmost) WindowActions.Minimize(w.Hwnd);
                return;
            }
            WindowActions.Activate(w.Hwnd);
            return;
        }

        // Several windows: first click brings the most recent one, a quick second click cycles (PRD A4).
        _cycleIndex = repeat ? (_cycleIndex + 1) % windows.Count : 0;
        WindowActions.Activate(windows[_cycleIndex].Hwnd);
    }

    private void OnDockMenu(DockItem item, POINT anchor)
    {
        var specs = new List<MenuSpec>();
        if (item.Kind == DockItemKind.Trash)
        {
            specs.Add(new MenuSpec("打开", RecycleBin.Open));
            specs.Add(new MenuSpec("清空回收站…", () => ConfirmDialog.Ask("清空回收站？", "回收站中的项目将被永久删除，无法撤销。", "清空",
                () => { RecycleBin.Empty(IntPtr.Zero); RefreshTrash(); }, danger: true), Enabled: _trashFull));
        }
        else
        {
            if (item.Windows.Count > 1)
            {
                foreach (var w in item.Windows) specs.Add(new MenuSpec(CurrentTitle(w), () => WindowActions.Activate(w.Hwnd), IsChecked: WindowActions.IsForeground(w.Hwnd)));
                specs.Add(MenuSpec.Separator);
            }
            bool isInternal = item.Pin?.Kind == "internal";
            if (item.IsRunning) specs.Add(new MenuSpec("显示", () => OnDockClick(item)));
            else specs.Add(new MenuSpec("打开", () => OnDockClick(item)));
            specs.Add(MenuSpec.Separator);
            if (item.IsPinned) specs.Add(new MenuSpec("从 Dock 中移除", () => Unpin(item)));
            else specs.Add(new MenuSpec("保留在 Dock 中", () => PinRunning(item)));
            if (!isInternal)
            {
                var path = RevealPath(item);
                specs.Add(new MenuSpec("在资源管理器中显示", () => Launcher.RevealInExplorer(path), Enabled: path != null));
            }
            if (item.Windows.Count > 0)
            {
                specs.Add(MenuSpec.Separator);
                // Never terminate explorer.exe: closing its folder windows is the most we do (PRD A-AC7).
                bool explorer = WindowTracker.IsExplorer(item.ExePath) || item.Windows.Any(w => WindowTracker.IsExplorer(w.ExePath));
                specs.Add(new MenuSpec(explorer ? "关闭所有窗口" : "退出", () => { foreach (var w in item.Windows) WindowActions.Close(w.Hwnd); }));
            }
        }
        specs.Add(MenuSpec.Separator);
        specs.Add(new MenuSpec("Dock 设置…", () => OpenSettings("dock")));

        var menu = PopupMenu.Show(specs, anchor, above: true, centerX: true, title: "AquaShell Dock 菜单");
        if (_dock is { } dock)
        {
            dock.SetContextMenuOpen(menu.IsVisible);
            menu.Dismissed += () => dock.SetContextMenuOpen(false);
        }
    }

    private static string CurrentTitle(WindowInfo w) => User32.GetWindowText(w.Hwnd) is { Length: > 0 } t ? t : w.Title;

    private static string? RevealPath(DockItem item)
    {
        var candidates = new[] { item.Entry?.ShortcutPath, item.ExePath, item.Entry?.ExePath, item.Pin?.Target };
        return candidates.FirstOrDefault(p => !string.IsNullOrEmpty(p) && (File.Exists(p) || Directory.Exists(p)));
    }

    // ---------------- launching ----------------

    private readonly Dictionary<string, (DateTime Started, int WindowsBefore)> _bouncing = new();

    private async void LaunchPin(PinnedApp pin, string dockKey)
    {
        StartBounce(dockKey);
        var entry = Catalog.FindById(pin.Id.StartsWith("pin:") ? pin.Id[4..] : pin.Id);
        bool ok = await Launcher.LaunchAsync(pin);
        if (entry != null) RecordRecent(entry.Id);
        if (!ok) FailBounce(dockKey);
    }

    /// <summary>Launch from Launchpad / Spotlight; bounce the matching Dock icon if there is one.</summary>
    public async void LaunchEntry(AppEntry app)
    {
        RecordRecent(app.Id);
        var dockItem = _currentItems.FirstOrDefault(i => i.Entry?.Id == app.Id || i.Pin?.Id == "pin:" + app.Id);
        if (dockItem != null && !dockItem.IsRunning) StartBounce(dockItem.Key);
        bool ok = await Launcher.LaunchAsync(app);
        if (!ok && dockItem != null) FailBounce(dockItem.Key);
    }

    private void StartBounce(string key)
    {
        int before = _currentItems.FirstOrDefault(i => i.Key == key)?.Windows.Count ?? 0;
        _bouncing[key] = (DateTime.UtcNow, before);
        _dock?.Bounce(key);
        // Hard stop after 8 s (PRD A6).
        _ui.BeginInvoke(async () =>
        {
            await Task.Delay(TimeSpan.FromSeconds(8));
            if (_bouncing.TryGetValue(key, out var b) && DateTime.UtcNow - b.Started >= TimeSpan.FromSeconds(7.9))
            {
                _bouncing.Remove(key);
                _dock?.StopBounce(key);
            }
        });
    }

    private void FailBounce(string key)
    {
        _bouncing.Remove(key);
        _dock?.Shake(key);
        Log.Warn($"Launch failed for {key}");
    }

    /// <summary>Stop bouncing as soon as the app has a new window (PRD A-AC3).</summary>
    private void CheckBounces(List<DockItem> items)
    {
        foreach (var key in _bouncing.Keys.ToList())
        {
            var item = items.FirstOrDefault(i => i.Key == key);
            if (item == null || item.Windows.Count > _bouncing[key].WindowsBefore)
            {
                _bouncing.Remove(key);
                _dock?.StopBounce(key);
            }
        }
    }

    private void RecordRecent(string appId) => Config.Update(c =>
    {
        c.Recent.AppIds.Remove(appId);
        c.Recent.AppIds.Insert(0, appId);
        if (c.Recent.AppIds.Count > 20) c.Recent.AppIds.RemoveRange(20, c.Recent.AppIds.Count - 20);
    });
}
