namespace AquaShell.Search;

/// <summary>Pre-computed search keys for one display name.</summary>
public sealed record PinyinKey(string Lower, string Full, string Initials)
{
    public static readonly PinyinKey Empty = new("", "", "");
}

/// <summary>Result of matching a query against a name: higher score is better, plus the characters to highlight.</summary>
public readonly record struct MatchResult(int Score, int HighlightStart, int HighlightLength)
{
    public static readonly MatchResult None = new(0, -1, 0);
    public bool IsMatch => Score > 0;
}

/// <summary>
/// Name matching with pinyin support (PRD C4 / D3): exact prefix &gt; pinyin prefix &gt; substring.
/// "记事本" is found by "记事", "jsb", "jishiben" and "jishi"; "Visual Studio Code" by "vsc".
/// </summary>
public static class PinyinMatcher
{
    public static PinyinKey BuildKey(string name)
    {
        var lower = name.ToLowerInvariant();
        string full, initials;
        try
        {
            var sbFull = new System.Text.StringBuilder();
            foreach (var ch in name) sbFull.Append(PinyinTable.Get(ch) ?? char.ToLowerInvariant(ch).ToString());
            full = Compact(sbFull.ToString());
            initials = BuildInitials(name);
        }
        catch
        {
            full = Compact(lower);
            initials = "";
        }
        return new PinyinKey(lower, full, initials);
    }

    /// <summary>One letter per CJK character plus the first letter of each Latin word.</summary>
    private static string BuildInitials(string name)
    {
        var sb = new System.Text.StringBuilder();
        bool inWord = false;
        foreach (var ch in name)
        {
            if (PinyinTable.IsCjk(ch))
            {
                var py = PinyinTable.Get(ch);
                if (!string.IsNullOrEmpty(py)) sb.Append(py[0]);
                inWord = false;
            }
            else if (char.IsLetterOrDigit(ch))
            {
                if (!inWord) sb.Append(char.ToLowerInvariant(ch));
                inWord = true;
            }
            else
            {
                inWord = false;
            }
        }
        return sb.ToString();
    }

    private static string Compact(string s) => new(s.Where(c => !char.IsWhiteSpace(c) && c != '-' && c != '_').ToArray());

    public static string NormalizeQuery(string q) => q.Trim().ToLowerInvariant();

    public static MatchResult Match(string name, PinyinKey key, string query)
    {
        if (string.IsNullOrEmpty(query)) return MatchResult.None;
        var compactQuery = Compact(query);

        if (key.Lower == query) return new(1000, 0, name.Length);
        if (key.Lower.StartsWith(query, StringComparison.Ordinal)) return new(900, 0, query.Length);

        // Word-start match ("code" in "visual studio code").
        int idx = key.Lower.IndexOf(query, StringComparison.Ordinal);
        bool wordStart = idx > 0 && !char.IsLetterOrDigit(key.Lower[idx - 1]);
        if (wordStart) return new(800, idx, query.Length);

        if (compactQuery.Length > 0)
        {
            if (key.Initials.StartsWith(compactQuery, StringComparison.Ordinal))
                return new(700, HighlightForInitials(name, key, 0, compactQuery.Length), HighlightLengthForInitials(name, key, compactQuery.Length));
            if (key.Full.StartsWith(compactQuery, StringComparison.Ordinal))
                return new(650, -1, 0);
        }

        if (idx >= 0) return new(500, idx, query.Length);

        if (compactQuery.Length >= 2)
        {
            int ii = key.Initials.IndexOf(compactQuery, StringComparison.Ordinal);
            if (ii >= 0) return new(400, HighlightForInitials(name, key, ii, compactQuery.Length), HighlightLengthForInitials(name, key, compactQuery.Length));
            if (key.Full.Contains(compactQuery, StringComparison.Ordinal)) return new(300, -1, 0);
        }
        return MatchResult.None;
    }

    // Highlight maps initials back to characters only when the name is purely CJK (one initial per char).
    private static int HighlightForInitials(string name, PinyinKey key, int start, int len) =>
        name.Length == key.Initials.Length && name.All(c => c >= 0x4E00 && c <= 0x9FFF) ? start : -1;

    private static int HighlightLengthForInitials(string name, PinyinKey key, int len) =>
        name.Length == key.Initials.Length && name.All(c => c >= 0x4E00 && c <= 0x9FFF) ? len : 0;
}
