using AquaShell.Native;
using AquaShell.UI;
using AquaShell.UI.Dock;

namespace AquaShell.Shell;

/// <summary>Hooks used only by <see cref="SelfTest"/>.</summary>
public sealed partial class ShellHost
{
    internal void SelfTestSpotlightQuery(string q) => _spotlight?.SetQuery(q);

    internal Task SelfTestLaunchpadPaging() => _launchpad?.VerifyPagingForSelfTest()
        ?? throw new InvalidOperationException("Launchpad was not open for the paging test.");

    internal void SelfTestControlCenter()
    {
        var m = Monitors.Primary();
        ToggleControlCenter(new POINT(m.Bounds.Right - (int)(150 * m.Scale), m.Bounds.Top + (int)(Config.Current.MenuBar.Height * m.Scale)));
    }

    internal void SelfTestDockMenu()
    {
        var item = _currentItems.FirstOrDefault(i => i.Pin?.Target == "settings")
            ?? _currentItems.FirstOrDefault(i => i.Kind != DockItemKind.Separator);
        var view = item == null ? null : _dock?.FindView(item.Key);
        if (item == null || view == null) throw new InvalidOperationException("No Dock item for context menu test.");
        _dock!.Reveal();
        OnDockMenu(item, DockWindow.ContextMenuAnchor(view));
    }

    internal bool SelfTestDockMenuVisible => PopupMenu.LastShown is { Title: "AquaShell Dock 菜单", IsVisible: true, Opacity: > 0 };

    internal bool SelfTestDockSettingsVisible => _settings?.DockPageVisible == true;

    internal void SelfTestLogoMenu()
    {
        var m = Monitors.Primary();
        ShowLogoMenu(new POINT(m.Bounds.Left + (int)(8 * m.Scale), m.Bounds.Top + (int)(Config.Current.MenuBar.Height * m.Scale)));
    }

    internal void SelfTestDismissPopups()
    {
        _controlCenter?.Dismiss();
        PopupMenu.LastShown?.Dismiss();
    }

    internal void SelfTestCloseSettings() => _settings?.Close();
}
