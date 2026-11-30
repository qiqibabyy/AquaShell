using AquaShell.Native;
using AquaShell.UI;
using AquaShell.UI.Launchpad;
using AquaShell.UI.Spotlight;

namespace AquaShell.Shell;

/// <summary>Launchpad, Spotlight, Control Center and calendar windows; created lazily and reused.</summary>
public sealed partial class ShellHost
{
    private LaunchpadWindow? _launchpad;
    private SpotlightWindow? _spotlight;
    private ControlCenterWindow? _controlCenter;
    private CalendarPopup? _calendar;
    private DateTime _controlCenterClosedAt;
    private readonly System.Windows.Threading.DispatcherTimer _launchpadRelease = new() { Interval = TimeSpan.FromSeconds(20) };

    /// <summary>
    /// A hidden full-screen Launchpad keeps its render surfaces and ~200 tiles alive (≈100 MB).
    /// Release it 20 s after closing so idle memory stays low (PRD 4.7); reopening rebuilds it.
    /// </summary>
    private void ReleaseLaunchpad(object? sender, EventArgs e)
    {
        _launchpadRelease.Stop();
        if (_launchpad == null || _launchpad.IsVisible) return;
        _launchpad.Close();
        _launchpad = null;
        Icons.Release(128);
        GC.Collect(2, GCCollectionMode.Optimized, blocking: false);
        Core.Log.Info("Launchpad released");
    }

    public void ToggleLaunchpad()
    {
        _spotlight?.Dismiss();
        if (_launchpad == null)
        {
            _launchpad = new LaunchpadWindow(Catalog, Icons, () => Config.Current.Launchpad, () => Config.Current.Recent.AppIds, LaunchEntry);
            _launchpad.Hidden += () => { _launchpadRelease.Stop(); _launchpadRelease.Start(); };
            _launchpadRelease.Tick -= ReleaseLaunchpad;
            _launchpadRelease.Tick += ReleaseLaunchpad;
        }
        _launchpadRelease.Stop();
        _launchpad.Toggle();
    }

    /// <summary>Opening Spotlight closes Launchpad first so the two never stack (PRD C-AC5).</summary>
    public void ToggleSpotlight()
    {
        if (_launchpad?.IsOpen == true) _launchpad.Close(restoreFocus: false);
        if (_spotlight == null)
        {
            _spotlight = new SpotlightWindow(Search, Icons);
        }
        _spotlight.Toggle();
    }

    private void ToggleControlCenter(POINT anchor)
    {
        if (_controlCenter == null)
        {
            _controlCenter = new ControlCenterWindow(Status.Audio, OpenUri, ToggleTheme);
            _controlCenter.Dismissed += () => { _controlCenterClosedAt = DateTime.UtcNow; Status.Poll(); };
        }
        // A click on the menu-bar button that just closed the popover should not reopen it.
        if (_controlCenter.IsVisible) { _controlCenter.Dismiss(); return; }
        if (DateTime.UtcNow - _controlCenterClosedAt < TimeSpan.FromMilliseconds(250)) return;
        _controlCenter.ShowAt(new POINT(anchor.X, anchor.Y + 4), alignRight: true);
    }

    private void ShowCalendar(POINT anchor)
    {
        _calendar ??= new CalendarPopup(() => OpenUri("ms-settings:dateandtime"));
        if (_calendar.IsVisible) { _calendar.Dismiss(); return; }
        _calendar.ShowAt(new POINT(anchor.X, anchor.Y + 4), alignRight: true);
    }

    /// <summary>Control Center dark-mode tile: flips AquaShell's own theme (PRD B5).</summary>
    private void ToggleTheme()
    {
        Config.Update(c => c.General.Theme = ThemeManager.IsDark ? "light" : "dark");
        ThemeManager.Apply(Config.Current.General.Theme);
    }
}
