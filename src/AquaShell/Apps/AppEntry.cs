using AquaShell.Search;

namespace AquaShell.Apps;

/// <summary>An installed application, as listed in the Start menu / shell:AppsFolder.</summary>
public sealed class AppEntry
{
    public required string Id { get; init; }
    public required string Name { get; init; }

    /// <summary>exe | lnk | uwp — matches PinnedApp.Kind.</summary>
    public required string Kind { get; init; }

    /// <summary>What ShellExecute is called with: "shell:AppsFolder\AUMID", a .lnk path or an .exe path.</summary>
    public required string LaunchTarget { get; init; }

    /// <summary>Resolved executable (from the shortcut or AppsFolder path); null for packaged apps.</summary>
    public string? ExePath { get; init; }

    public string? Aumid { get; init; }

    /// <summary>Original .lnk, used for "在资源管理器中显示".</summary>
    public string? ShortcutPath { get; init; }

    public string Args { get; init; } = "";
    public string WorkingDirectory { get; init; } = "";

    /// <summary>Shell parsing name used to extract the icon.</summary>
    public required string IconSource { get; init; }

    public PinyinKey Keys { get; init; } = PinyinKey.Empty;

    public override string ToString() => $"{Name} [{Kind}] {LaunchTarget}";
}
