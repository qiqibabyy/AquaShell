using System.IO;
using AquaShell.Apps;
using AquaShell.Core;
using AquaShell.UI.Dock;
using Microsoft.Win32;

namespace AquaShell.Shell;

/// <summary>Pinning, unpinning and default pins (PRD A1, A8).</summary>
public sealed partial class ShellHost
{
    private bool _defaultsResolved;

    public static PinnedApp PinFromEntry(AppEntry e) => new()
    {
        Id = "pin:" + e.Id,
        Name = e.Name,
        Kind = e.Kind,
        Target = e.LaunchTarget,
        Args = e.LaunchTarget.EndsWith(".lnk", StringComparison.OrdinalIgnoreCase) ? "" : e.Args,
        WorkingDirectory = e.WorkingDirectory,
        AppUserModelId = e.Aumid ?? "",
        IconCacheKey = e.IconSource,
    };

    public static PinnedApp PinFromFile(string path)
    {
        bool lnk = path.EndsWith(".lnk", StringComparison.OrdinalIgnoreCase);
        var info = lnk ? ShortcutReader.Read(path) : null;
        return new PinnedApp
        {
            Id = "file:" + path.ToLowerInvariant(),
            Name = lnk ? Path.GetFileNameWithoutExtension(path) : ShortcutReader.FriendlyExeName(path),
            Kind = lnk ? "lnk" : "exe",
            Target = path,
            WorkingDirectory = lnk ? "" : Path.GetDirectoryName(path) ?? "",
            AppUserModelId = info?.Aumid ?? "",
            IconCacheKey = path,
        };
    }

    private void AddPin(PinnedApp pin, int index = -1)
    {
        Config.Update(c =>
        {
            if (c.Dock.Pinned.Any(p => p.Id == pin.Id)) return;
            if (index < 0 || index > c.Dock.Pinned.Count) c.Dock.Pinned.Add(pin);
            else c.Dock.Pinned.Insert(index, pin);
        });
        RebuildDock();
    }

    public void PinApp(AppEntry app) => AddPin(PinFromEntry(app));

    private void PinRunning(DockItem item)
    {
        if (item.Entry != null) AddPin(PinFromEntry(item.Entry));
        else if (item.ExePath != null)
        {
            var pin = PinFromFile(item.ExePath);
            if (item.Aumid != null) pin.AppUserModelId = item.Aumid;
            AddPin(pin);
        }
    }

    private void PinFiles(string[] paths, int index)
    {
        foreach (var p in paths)
        {
            AddPin(PinFromFile(p), index);
            if (index >= 0) index++;
        }
    }

    private void Unpin(DockItem item)
    {
        if (item.Pin == null) return;
        var id = item.Pin.Id;
        Config.Update(c => c.Dock.Pinned.RemoveAll(p => p.Id == id));
        RebuildDock();
    }

    public void RestoreDefaultPins()
    {
        Config.Update(c => c.Dock.Pinned = AppConfig.DefaultPins());
        _defaultsResolved = false;
        ResolveDefaultPins();
        RebuildDock();
    }

    /// <summary>
    /// After the first app scan, add the default browser and Notepad next to Explorer if they exist
    /// (PRD A1: pin if present, skip otherwise).
    /// </summary>
    private void ResolveDefaultPins()
    {
        if (!Catalog.IsLoaded) return;
        _defaultsResolved = true;
        var extra = new List<PinnedApp>();
        var browser = FindDefaultBrowser();
        if (browser != null) extra.Add(PinFromEntry(browser));
        var notepad = Catalog.Apps.FirstOrDefault(a => a.Aumid?.Contains("WindowsNotepad", StringComparison.OrdinalIgnoreCase) == true)
                      ?? Catalog.FindByName("记事本", "Notepad");
        if (notepad != null) extra.Add(PinFromEntry(notepad));
        if (extra.Count == 0) return;
        Config.Update(c =>
        {
            int at = Math.Max(0, c.Dock.Pinned.FindIndex(p => p.Id == "app.explorer") + 1);
            foreach (var p in extra.Where(p => c.Dock.Pinned.All(x => x.Id != p.Id))) c.Dock.Pinned.Insert(at++, p);
        });
        Log.Info($"Default pins added: {string.Join(", ", extra.Select(e => e.Name))}");
    }

    private AppEntry? FindDefaultBrowser()
    {
        try
        {
            using var k = Registry.CurrentUser.OpenSubKey(@"Software\Microsoft\Windows\Shell\Associations\UrlAssociations\https\UserChoice");
            var progId = k?.GetValue("ProgId") as string;
            if (!string.IsNullOrEmpty(progId))
            {
                using var cmd = Registry.ClassesRoot.OpenSubKey($@"{progId}\shell\open\command");
                var line = cmd?.GetValue(null) as string;
                var exe = ExtractExe(line);
                var entry = Catalog.FindByExe(exe);
                if (entry != null) return entry;
                if (progId.StartsWith("MSEdge", StringComparison.OrdinalIgnoreCase)) return Catalog.FindByAumid("MSEdge") ?? Catalog.FindByName("Microsoft Edge");
            }
        }
        catch (Exception ex) { Log.Warn($"Default browser lookup failed: {ex.Message}"); }
        return Catalog.FindByAumid("MSEdge") ?? Catalog.FindByName("Microsoft Edge");
    }

    private static string? ExtractExe(string? commandLine)
    {
        if (string.IsNullOrWhiteSpace(commandLine)) return null;
        var s = commandLine.Trim();
        if (s.StartsWith('"'))
        {
            int end = s.IndexOf('"', 1);
            return end > 1 ? s[1..end] : null;
        }
        int space = s.IndexOf(".exe", StringComparison.OrdinalIgnoreCase);
        return space > 0 ? s[..(space + 4)] : null;
    }
}
