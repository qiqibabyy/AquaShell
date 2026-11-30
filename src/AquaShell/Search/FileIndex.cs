using System.IO;
using AquaShell.Core;
using AquaShell.Native;

namespace AquaShell.Search;

public readonly record struct FileHit(string Path, bool IsDirectory, int Score);

/// <summary>
/// In-memory file-name index of the user's chosen folders (PRD D4). Built on a background thread,
/// limited by depth and entry count, skipping node_modules / .git / hidden / reparse points,
/// and rebuilt every 10 minutes. Queries are a linear scan of names: tens of ms for 80k entries.
/// </summary>
public sealed class FileIndex : IDisposable
{
    private static readonly HashSet<string> ExcludedDirs = new(StringComparer.OrdinalIgnoreCase)
    {
        "node_modules", ".git", ".svn", ".hg", ".vs", ".idea", "bin", "obj", "__pycache__", ".venv", "venv",
        "$RECYCLE.BIN", "System Volume Information", ".gradle", ".m2", "target", "dist", "build", ".next", ".cache",
    };

    private readonly Timer _timer;
    private volatile Entry[] _entries = Array.Empty<Entry>();
    private int _building;
    private Func<(IReadOnlyList<string> Roots, int Depth, int Max, bool Enabled)> _settings;

    private readonly record struct Entry(string Path, int NameStart, bool IsDir);

    public int Count => _entries.Length;
    public DateTime BuiltAt { get; private set; }
    public bool Truncated { get; private set; }

    public FileIndex(Func<(IReadOnlyList<string> Roots, int Depth, int Max, bool Enabled)> settings)
    {
        _settings = settings;
        _timer = new Timer(_ => Rebuild(), null, TimeSpan.FromSeconds(3), TimeSpan.FromMinutes(10));
    }

    /// <summary>Map config names ("Desktop", "Documents", ...) or absolute paths to folders.</summary>
    public static string? ResolveRoot(string name) => name switch
    {
        "Desktop" => Environment.GetFolderPath(Environment.SpecialFolder.DesktopDirectory),
        "Documents" => Environment.GetFolderPath(Environment.SpecialFolder.MyDocuments),
        "Pictures" => Environment.GetFolderPath(Environment.SpecialFolder.MyPictures),
        "Music" => Environment.GetFolderPath(Environment.SpecialFolder.MyMusic),
        "Videos" => Environment.GetFolderPath(Environment.SpecialFolder.MyVideos),
        "Downloads" => ShellApi.GetKnownFolder(ShellApi.FOLDERID_Downloads),
        _ => Path.IsPathRooted(name) ? name : null,
    };

    public void Rebuild()
    {
        if (Interlocked.Exchange(ref _building, 1) == 1) return;
        try
        {
            var (roots, depth, max, enabled) = _settings();
            if (!enabled) { _entries = Array.Empty<Entry>(); return; }
            var sw = System.Diagnostics.Stopwatch.StartNew();
            var list = new List<Entry>(4096);
            bool truncated = false;
            foreach (var r in roots.Select(ResolveRoot).Where(r => r != null && Directory.Exists(r)).Distinct(StringComparer.OrdinalIgnoreCase))
            {
                if (!Walk(r!, 0, depth, max, list)) { truncated = true; break; }
            }
            _entries = list.ToArray();
            Truncated = truncated;
            BuiltAt = DateTime.Now;
            Log.Info($"File index: {list.Count} entries in {sw.ElapsedMilliseconds} ms{(truncated ? " (limit reached)" : "")}");
        }
        catch (Exception ex)
        {
            Log.Error("File index build failed", ex);
        }
        finally
        {
            Interlocked.Exchange(ref _building, 0);
        }
    }

    /// <summary>Depth-first walk. Returns false once the entry limit is hit.</summary>
    private static bool Walk(string dir, int level, int maxDepth, int max, List<Entry> list)
    {
        DirectoryInfo di;
        IEnumerable<FileSystemInfo> children;
        try
        {
            di = new DirectoryInfo(dir);
            children = di.EnumerateFileSystemInfos("*", new EnumerationOptions { IgnoreInaccessible = true, AttributesToSkip = FileAttributes.Hidden | FileAttributes.System, RecurseSubdirectories = false });
            var subdirs = new List<string>();
            foreach (var c in children)
            {
                if (list.Count >= max) return false;
                bool isDir = (c.Attributes & FileAttributes.Directory) != 0;
                if (isDir && (ExcludedDirs.Contains(c.Name) || c.Name.StartsWith('.') || (c.Attributes & FileAttributes.ReparsePoint) != 0)) continue;
                var full = c.FullName;
                list.Add(new Entry(full, full.Length - c.Name.Length, isDir));
                if (isDir && level + 1 < maxDepth) subdirs.Add(full);
            }
            foreach (var s in subdirs)
            {
                if (!Walk(s, level + 1, maxDepth, max, list)) return false;
            }
        }
        catch
        {
            // Unreadable folder: skip it.
        }
        return true;
    }

    public List<FileHit> Query(string query, int limit)
    {
        var hits = new List<FileHit>();
        if (string.IsNullOrWhiteSpace(query) || query.Length < 2) return hits;
        var q = query.Trim();
        var entries = _entries;
        foreach (var e in entries)
        {
            var name = e.Path.AsSpan(e.NameStart);
            int idx = name.IndexOf(q, StringComparison.OrdinalIgnoreCase);
            if (idx < 0) continue;
            int score = idx == 0 ? 300 : 150;
            if (name.Length == q.Length) score += 200;
            else if (idx == 0 && name.Length > q.Length && name[q.Length] == '.') score += 150; // "report" -> "report.docx"
            score -= Math.Min(100, name.Length);
            hits.Add(new FileHit(e.Path, e.IsDir, score));
        }
        return hits.OrderByDescending(h => h.Score).ThenBy(h => h.Path.Length).Take(limit).ToList();
    }

    public void Dispose() => _timer.Dispose();
}
