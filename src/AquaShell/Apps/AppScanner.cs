using System.IO;
using AquaShell.Core;
using AquaShell.Native;
using AquaShell.Search;

namespace AquaShell.Apps;

/// <summary>
/// Enumerates installed apps from shell:AppsFolder (Win32 + Store apps, what Start shows) and
/// both Start Menu folders, then de-duplicates and filters junk shortcuts (PRD C2). STA only.
/// </summary>
public static class AppScanner
{
    private static readonly string[] JunkWords =
    {
        "uninstall", "卸载", "help", "帮助", "readme", "read me", "release notes", "documentation", "manual", "手册",
        "website", "官网", "license", "许可协议", "what's new", "faq", "support", "反馈", "修复", "repair",
    };

    private static readonly HashSet<string> LaunchableExt = new(StringComparer.OrdinalIgnoreCase) { ".exe", ".msc", ".cpl", ".bat", ".cmd", ".appref-ms" };

    public static bool IsJunk(string name, string? target)
    {
        var n = name.ToLowerInvariant();
        if (JunkWords.Any(w => n.Contains(w))) return true;
        if (!string.IsNullOrEmpty(target))
        {
            if (target.StartsWith("http:", StringComparison.OrdinalIgnoreCase) || target.StartsWith("https:", StringComparison.OrdinalIgnoreCase)) return true;
            var ext = Path.GetExtension(target);
            if (ext.Length > 0 && !LaunchableExt.Contains(ext) && LooksLikePath(target)) return true;
        }
        return false;
    }

    private static bool LooksLikePath(string s) => s.Length > 2 && (s[1] == ':' || s.StartsWith(@"\\"));

    public static IEnumerable<string> StartMenuFolders()
    {
        yield return Environment.GetFolderPath(Environment.SpecialFolder.CommonPrograms);
        yield return Environment.GetFolderPath(Environment.SpecialFolder.Programs);
    }

    public static List<ShortcutInfo> ScanShortcuts()
    {
        var list = new List<ShortcutInfo>();
        foreach (var dir in StartMenuFolders())
        {
            if (!Directory.Exists(dir)) continue;
            IEnumerable<string> files;
            try { files = Directory.EnumerateFiles(dir, "*.lnk", new EnumerationOptions { RecurseSubdirectories = true, MaxRecursionDepth = 6, IgnoreInaccessible = true }).ToList(); }
            catch (Exception ex) { Log.Warn($"Start menu scan failed for {dir}: {ex.Message}"); continue; }
            foreach (var f in files)
            {
                var info = ShortcutReader.Read(f);
                if (info != null) list.Add(info);
            }
        }
        return list;
    }

    /// <summary>Items of shell:AppsFolder as (display name, parsing path). Empty if the shell is unavailable.</summary>
    public static List<(string Name, string Path)> ScanAppsFolder()
    {
        var result = new List<(string, string)>();
        object? shell = null;
        try
        {
            var t = Type.GetTypeFromProgID("Shell.Application");
            if (t == null) return result;
            shell = Activator.CreateInstance(t);
            dynamic d = shell!;
            dynamic folder = d.NameSpace("shell:AppsFolder");
            if (folder == null) return result;
            dynamic items = folder.Items();
            int count = items.Count;
            for (int i = 0; i < count; i++)
            {
                dynamic item = items.Item(i);
                string name = item.Name;
                string path = item.Path;
                if (!string.IsNullOrWhiteSpace(name) && !string.IsNullOrWhiteSpace(path)) result.Add((name, path));
                ComHelper.Release((object)item);
            }
        }
        catch (Exception ex)
        {
            Log.Warn($"shell:AppsFolder enumeration failed, using Start menu shortcuts only: {ex.Message}");
        }
        finally
        {
            ComHelper.Release(shell);
        }
        return result;
    }

    /// <summary>"{1AC14E77-...}\notepad.exe" → "C:\Windows\System32\notepad.exe".</summary>
    public static string ResolveKnownFolderPath(string path)
    {
        if (path.Length > 38 && path[0] == '{' && path[37] == '}' && Guid.TryParse(path[..38], out var g))
        {
            var root = ShellApi.GetKnownFolder(g);
            if (root != null) return Path.Combine(root, path[38..].TrimStart('\\'));
        }
        return path;
    }

    public static List<AppEntry> Scan(bool showAll)
    {
        var shortcuts = ScanShortcuts();
        var byAumid = new Dictionary<string, ShortcutInfo>(StringComparer.OrdinalIgnoreCase);
        var byTarget = new Dictionary<string, ShortcutInfo>(StringComparer.OrdinalIgnoreCase);
        var byName = new Dictionary<string, ShortcutInfo>(StringComparer.OrdinalIgnoreCase);
        foreach (var s in shortcuts)
        {
            if (s.Aumid != null) byAumid.TryAdd(s.Aumid, s);
            if (!string.IsNullOrEmpty(s.Target)) byTarget.TryAdd(s.Target, s);
            byName.TryAdd(Path.GetFileNameWithoutExtension(s.LnkPath), s);
        }

        var entries = new List<AppEntry>();
        var seen = new HashSet<string>(StringComparer.OrdinalIgnoreCase);

        foreach (var (name, rawPath) in ScanAppsFolder())
        {
            if (rawPath.StartsWith("http", StringComparison.OrdinalIgnoreCase)) continue;
            bool isPackaged = rawPath.Contains('!') && !rawPath.Contains('\\');
            string resolved = ResolveKnownFolderPath(rawPath);
            bool isPath = LooksLikePath(resolved);

            ShortcutInfo? lnk = null;
            if (isPath) byTarget.TryGetValue(resolved, out lnk);
            else byAumid.TryGetValue(rawPath, out lnk);
            lnk ??= byName.GetValueOrDefault(name);

            string? exe = isPath ? resolved : lnk?.Target is { Length: > 0 } t && t.EndsWith(".exe", StringComparison.OrdinalIgnoreCase) ? t : null;
            if (!showAll && IsJunk(name, isPath ? resolved : lnk?.Target)) continue;

            // AppsFolder is already de-duplicated by the shell; only guard against repeats of the same item.
            if (!seen.Add(rawPath)) continue;
            if (exe != null) seen.Add(exe);
            if (lnk != null) { seen.Add(lnk.LnkPath); if (lnk.Aumid != null) seen.Add(lnk.Aumid); }

            entries.Add(new AppEntry
            {
                Id = "af:" + rawPath,
                Name = name,
                Kind = isPackaged ? "uwp" : (lnk != null ? "lnk" : isPath ? "exe" : "uwp"),
                // Launch through the shell so per-app activation (AUMID, jump lists, packaged identity) is honoured.
                LaunchTarget = lnk != null && !isPackaged ? lnk.LnkPath : isPath ? resolved : @"shell:AppsFolder\" + rawPath,
                ExePath = exe,
                Aumid = isPath ? lnk?.Aumid : rawPath,
                ShortcutPath = lnk?.LnkPath,
                Args = lnk?.Args ?? "",
                WorkingDirectory = lnk?.WorkingDirectory ?? "",
                IconSource = @"shell:AppsFolder\" + rawPath,
                Keys = PinyinMatcher.BuildKey(name),
            });
        }

        // Shortcuts the AppsFolder did not report (or everything, if AppsFolder failed).
        foreach (var s in shortcuts)
        {
            var name = Path.GetFileNameWithoutExtension(s.LnkPath);
            if (!showAll && IsJunk(name, s.Target)) continue;
            var key = string.IsNullOrEmpty(s.Target) ? s.LnkPath : s.Target;
            if (seen.Contains(s.LnkPath) || seen.Contains(key) || (s.Aumid != null && seen.Contains(s.Aumid))) continue;
            if (entries.Any(e => string.Equals(e.Name, name, StringComparison.OrdinalIgnoreCase))) continue;
            seen.Add(key);
            entries.Add(new AppEntry
            {
                Id = "lnk:" + s.LnkPath,
                Name = name,
                Kind = "lnk",
                LaunchTarget = s.LnkPath,
                ExePath = s.Target.EndsWith(".exe", StringComparison.OrdinalIgnoreCase) ? s.Target : null,
                Aumid = s.Aumid,
                ShortcutPath = s.LnkPath,
                Args = s.Args,
                WorkingDirectory = s.WorkingDirectory,
                IconSource = s.LnkPath,
                Keys = PinyinMatcher.BuildKey(name),
            });
        }

        var zh = System.Globalization.CultureInfo.GetCultureInfo("zh-CN").CompareInfo;
        entries.Sort((a, b) => zh.Compare(a.Name, b.Name, System.Globalization.CompareOptions.IgnoreCase));
        return entries;
    }
}
