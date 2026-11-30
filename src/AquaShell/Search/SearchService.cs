using System.IO;
using AquaShell.Apps;

namespace AquaShell.Search;

public enum ResultKind { Calculator, App, Command, File }

public sealed class SearchResult
{
    public required ResultKind Kind { get; init; }
    public required string Title { get; init; }
    public string Subtitle { get; init; } = "";
    /// <summary>Shell parsing name / path for the icon, or null to use <see cref="Glyph"/>.</summary>
    public string? IconSource { get; init; }
    public string Glyph { get; init; } = "\uE721";
    public int HighlightStart { get; init; } = -1;
    public int HighlightLength { get; init; }
    public int Score { get; init; }
    public required Action Execute { get; init; }
    public AppEntry? App { get; init; }
}

public sealed record SearchCommand(string Title, string[] Aliases, string Glyph, Action Execute)
{
    public PinyinKey[] Keys { get; } = new[] { PinyinMatcher.BuildKey(Title) }.Concat(Aliases.Select(PinyinMatcher.BuildKey)).ToArray();
}

/// <summary>
/// Spotlight ranking (PRD D3): calculator first, then apps (prefix &gt; pinyin &gt; substring,
/// boosted by the last 20 launches), commands, then files from the user's folders.
/// </summary>
public sealed class SearchService
{
    private readonly AppCatalog _catalog;
    private readonly FileIndex _files;
    private readonly Func<IReadOnlyList<string>> _recentIds;
    private readonly Func<bool> _calcEnabled;
    private readonly Action<AppEntry> _launchApp;
    private readonly Action<string> _openFile;

    public List<SearchCommand> Commands { get; } = new();

    public SearchService(AppCatalog catalog, FileIndex files, Func<IReadOnlyList<string>> recentIds, Func<bool> calcEnabled,
        Action<AppEntry> launchApp, Action<string> openFile)
    {
        _catalog = catalog;
        _files = files;
        _recentIds = recentIds;
        _calcEnabled = calcEnabled;
        _launchApp = launchApp;
        _openFile = openFile;
    }

    /// <summary>App matches only (shared by Launchpad and Spotlight).</summary>
    public static List<(AppEntry App, MatchResult Match)> MatchApps(IEnumerable<AppEntry> apps, string query, IReadOnlyList<string> recent)
    {
        var q = PinyinMatcher.NormalizeQuery(query);
        var list = new List<(AppEntry, MatchResult)>();
        if (q.Length == 0) return list;
        foreach (var a in apps)
        {
            var m = PinyinMatcher.Match(a.Name, a.Keys, q);
            if (!m.IsMatch) continue;
            int rank = IndexOf(recent, a.Id);
            int bonus = rank >= 0 ? 120 - rank * 5 : 0;
            list.Add((a, m with { Score = m.Score + bonus }));
        }
        return list.OrderByDescending(x => x.Item2.Score).ThenBy(x => x.Item1.Name.Length).ToList();
    }

    private static int IndexOf(IReadOnlyList<string> list, string id)
    {
        for (int i = 0; i < list.Count; i++) if (list[i] == id) return i;
        return -1;
    }

    public List<SearchResult> Search(string query, int maxApps = 6, int maxFiles = 5)
    {
        var results = new List<SearchResult>();
        var trimmed = query.Trim();
        if (trimmed.Length == 0) return results;

        if (_calcEnabled() && Calculator.TryEvaluate(trimmed, out var value))
        {
            var text = Calculator.Format(value);
            results.Add(new SearchResult
            {
                Kind = ResultKind.Calculator,
                Title = "= " + text,
                Subtitle = trimmed + "  ·  按回车复制结果",
                Glyph = "\uE8EF",
                Score = 10000,
                Execute = () => System.Windows.Clipboard.SetText(text),
            });
        }

        foreach (var (app, m) in MatchApps(_catalog.Apps, trimmed, _recentIds()).Take(maxApps))
        {
            results.Add(new SearchResult
            {
                Kind = ResultKind.App,
                Title = app.Name,
                Subtitle = "应用",
                IconSource = app.IconSource,
                HighlightStart = m.HighlightStart,
                HighlightLength = m.HighlightLength,
                Score = m.Score,
                App = app,
                Execute = () => _launchApp(app),
            });
        }

        var q = PinyinMatcher.NormalizeQuery(trimmed);
        foreach (var c in Commands)
        {
            int best = 0;
            foreach (var k in c.Keys)
            {
                var m = PinyinMatcher.Match(k.Lower, k, q);
                if (m.Score > best) best = m.Score;
            }
            if (best >= 500)
            {
                results.Add(new SearchResult { Kind = ResultKind.Command, Title = c.Title, Subtitle = "命令", Glyph = c.Glyph, Score = best, Execute = c.Execute });
            }
        }

        foreach (var f in _files.Query(trimmed, maxFiles))
        {
            var name = Path.GetFileName(f.Path);
            int idx = name.IndexOf(trimmed, StringComparison.OrdinalIgnoreCase);
            results.Add(new SearchResult
            {
                Kind = ResultKind.File,
                Title = name,
                Subtitle = Path.GetDirectoryName(f.Path) ?? "",
                IconSource = f.Path,
                HighlightStart = idx,
                HighlightLength = idx >= 0 ? trimmed.Length : 0,
                Score = f.Score,
                Execute = () => _openFile(f.Path),
            });
        }
        return results;
    }
}
