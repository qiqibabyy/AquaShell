using System.Windows.Media;
using AquaShell.Apps;
using AquaShell.Core;

namespace AquaShell.UI.Dock;

public enum DockItemKind { App, Separator, Trash }

/// <summary>One slot in the Dock: a pinned app, a running unpinned app, a separator or the bin.</summary>
public sealed class DockItem
{
    public required string Key { get; init; }
    public DockItemKind Kind { get; init; } = DockItemKind.App;
    public string Name { get; set; } = "";
    public PinnedApp? Pin { get; set; }
    public AppEntry? Entry { get; set; }

    /// <summary>Running windows, most recently used first.</summary>
    public List<WindowInfo> Windows { get; set; } = new();

    /// <summary>For AquaShell's own Settings window, which the tracker deliberately skips.</summary>
    public bool InternalRunning { get; set; }

    public IconRef? Icon { get; set; }
    public ImageSource? StaticIcon { get; set; }

    /// <summary>Exe path of an unpinned running app, used to pin it.</summary>
    public string? ExePath { get; set; }
    public string? Aumid { get; set; }

    public bool IsPinned => Pin != null;
    public bool IsRunning => Windows.Count > 0 || InternalRunning;
    public bool IsBroken => Pin?.IsBroken == true;
}
