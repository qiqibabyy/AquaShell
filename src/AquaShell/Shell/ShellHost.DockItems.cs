using System.IO;
using AquaShell.Apps;
using AquaShell.Core;
using AquaShell.SystemStatus;
using AquaShell.UI.Dock;

namespace AquaShell.Shell;

/// <summary>Builds the Dock's item list from pins + tracked windows (PRD A1–A3, A10).</summary>
public sealed partial class ShellHost
{
    private readonly record struct PinMatch(string? Exe, string? Aumid);

    private readonly Dictionary<string, PinMatch> _pinMatchCache = new();
    private readonly List<string> _runningOrder = new();
    private bool _trashFull;

    private static string WindowsDir => Environment.GetFolderPath(Environment.SpecialFolder.Windows);

    /// <summary>What a pinned item corresponds to among running windows: an exe path and/or an AUMID.</summary>
    private PinMatch MatchFor(PinnedApp pin)
    {
        var cacheKey = pin.Id + "|" + pin.Target + "|" + pin.AppUserModelId;
        if (_pinMatchCache.TryGetValue(cacheKey, out var m)) return m;
        string? exe = null;
        string? aumid = string.IsNullOrWhiteSpace(pin.AppUserModelId) ? null : pin.AppUserModelId;
        var target = Environment.ExpandEnvironmentVariables(pin.Target);
        switch (pin.Kind)
        {
            case "exe":
                exe = Path.IsPathRooted(target) ? target : ResolveOnPath(target);
                break;
            case "lnk":
                var info = target.EndsWith(".lnk", StringComparison.OrdinalIgnoreCase) ? ShortcutReader.Read(target) : null;
                exe = info?.Target is { Length: > 0 } t ? t : null;
                aumid ??= info?.Aumid;
                break;
            case "shell":
                exe = Path.IsPathRooted(target) ? target : ResolveOnPath(target);
                break;
            case "uwp":
                aumid ??= target.Replace(@"shell:AppsFolder\", "", StringComparison.OrdinalIgnoreCase);
                exe = Catalog.FindByAumid(aumid)?.ExePath;
                break;
        }
        m = new PinMatch(exe, aumid);
        if (pin.Kind != "uwp" || Catalog.IsLoaded) _pinMatchCache[cacheKey] = m;
        return m;
    }

    private static string? ResolveOnPath(string file)
    {
        foreach (var dir in new[] { Environment.SystemDirectory, WindowsDir })
        {
            var p = Path.Combine(dir, file);
            if (File.Exists(p)) return p;
        }
        return null;
    }

    /// <summary>If both sides have an AUMID compare only that (keeps PWAs apart from their browser); otherwise compare exe.</summary>
    private static bool Matches(PinMatch m, WindowInfo w)
    {
        if (m.Aumid != null && w.Aumid != null) return string.Equals(m.Aumid, w.Aumid, StringComparison.OrdinalIgnoreCase);
        return m.Exe != null && w.ExePath != null && string.Equals(m.Exe, w.ExePath, StringComparison.OrdinalIgnoreCase);
    }

    private string IconSourceFor(PinnedApp pin, PinMatch m)
    {
        var key = pin.IconCacheKey;
        if (!string.IsNullOrEmpty(key) && (key.StartsWith("shell:", StringComparison.OrdinalIgnoreCase) || Path.IsPathRooted(key))) return key;
        if (pin.Kind == "uwp" && m.Aumid != null) return @"shell:AppsFolder\" + m.Aumid;
        var target = Environment.ExpandEnvironmentVariables(pin.Target);
        if (Path.IsPathRooted(target) || target.StartsWith("shell:", StringComparison.OrdinalIgnoreCase)) return target;
        return m.Exe ?? target;
    }

    public int DockRebuildCount { get; private set; }

    private void RebuildDock()
    {
        DockRebuildCount++;
        if (_dock == null || _disposed) return;
        var cfg = Config.Current.Dock;
        var pool = Tracker.Windows.ToList();
        var items = new List<DockItem>();

        foreach (var pin in cfg.Pinned)
        {
            pin.IsBroken = !Launcher.TargetExists(pin);
            var item = new DockItem { Key = "pin:" + pin.Id, Name = pin.Name, Pin = pin };
            if (pin.Kind == "internal")
            {
                item.StaticIcon = pin.Target switch { "launchpad" => InternalIcons.Launchpad, _ => InternalIcons.Settings };
                item.InternalRunning = pin.Target == "settings" && _settings?.IsVisible == true;
            }
            else
            {
                var m = MatchFor(pin);
                item.Windows = pool.Where(w => Matches(m, w)).ToList();
                pool.RemoveAll(w => item.Windows.Contains(w));
                item.Icon = Icons.Get(IconSourceFor(pin, m), 256);
                item.ExePath = m.Exe;
                item.Aumid = m.Aumid;
                item.Entry = Catalog.FindByAumid(m.Aumid) ?? Catalog.FindByExe(m.Exe);
            }
            items.Add(item);
        }

        // Unpinned running apps: one icon per app, not per window (PRD A2).
        var groups = new Dictionary<string, DockItem>();
        if (cfg.ShowUnpinnedRunningApps)
        {
            foreach (var w in pool)
            {
                var entry = Catalog.FindByAumid(w.Aumid) ?? Catalog.FindByExe(w.ExePath);
                var key = "run:" + (entry?.Id ?? w.Aumid ?? w.ExePath ?? ("pid" + w.Pid));
                if (!groups.TryGetValue(key, out var g))
                {
                    var source = entry?.IconSource ?? (w.Aumid != null && w.ExePath == null ? @"shell:AppsFolder\" + w.Aumid : w.ExePath);
                    g = new DockItem
                    {
                        Key = key,
                        Name = entry?.Name ?? FriendlyName(w),
                        Entry = entry,
                        ExePath = w.ExePath,
                        Aumid = w.Aumid,
                        Icon = source != null ? Icons.Get(source, 256) : null,
                    };
                    groups[key] = g;
                }
                g.Windows.Add(w);
            }
            foreach (var k in groups.Keys) if (!_runningOrder.Contains(k)) _runningOrder.Add(k);
            _runningOrder.RemoveAll(k => !groups.ContainsKey(k));
        }

        if (groups.Count > 0)
        {
            items.Add(new DockItem { Key = "sep:running", Kind = DockItemKind.Separator });
            foreach (var k in _runningOrder) items.Add(groups[k]);
        }

        if (cfg.ShowRecycleBin)
        {
            items.Add(new DockItem { Key = "sep:trash", Kind = DockItemKind.Separator });
            items.Add(new DockItem { Key = "trash", Kind = DockItemKind.Trash, Name = "回收站", StaticIcon = InternalIcons.Trash(_trashFull) });
        }

        _dock.SetItems(items);
        _currentItems = items;
        CheckBounces(items);
    }

    private List<DockItem> _currentItems = new();

    private string FriendlyName(WindowInfo w)
    {
        if (WindowTracker.IsExplorer(w.ExePath)) return "文件资源管理器";
        var name = WindowTracker.FriendlyNameFromExe(w.ExePath);
        return string.IsNullOrWhiteSpace(name) ? w.Title : name;
    }

    private void RefreshTrash()
    {
        if (!Config.Current.Dock.ShowRecycleBin) return;
        bool full = !RecycleBin.IsEmpty;
        if (full == _trashFull) return;
        _trashFull = full;
        RebuildDock();
    }

    private void OnCatalogChanged()
    {
        _pinMatchCache.Clear();
        if (Config.WasCreatedFresh && !_defaultsResolved) ResolveDefaultPins();
        RebuildDock();
    }
}
