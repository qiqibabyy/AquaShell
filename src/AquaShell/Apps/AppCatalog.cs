using System.IO;
using System.Windows.Threading;
using AquaShell.Core;

namespace AquaShell.Apps;

/// <summary>
/// The installed-app list shared by Launchpad, Spotlight and the Dock. Scans in the background
/// on start, every 5 minutes, and shortly after Start Menu folders change (PRD C7).
/// </summary>
public sealed class AppCatalog : IDisposable
{
    private readonly Dispatcher _ui;
    private readonly Func<bool> _showAll;
    private readonly List<FileSystemWatcher> _watchers = new();
    private readonly DispatcherTimer _periodic;
    private readonly DispatcherTimer _debounce;
    private int _scanning;
    private Dictionary<string, AppEntry> _byAumid = new(StringComparer.OrdinalIgnoreCase);
    private Dictionary<string, AppEntry> _byExe = new(StringComparer.OrdinalIgnoreCase);
    private Dictionary<string, AppEntry> _byId = new(StringComparer.OrdinalIgnoreCase);

    public IReadOnlyList<AppEntry> Apps { get; private set; } = Array.Empty<AppEntry>();
    public bool IsLoaded { get; private set; }

    /// <summary>Raised on the UI thread after each completed scan.</summary>
    public event Action? Changed;

    public AppCatalog(Dispatcher ui, Func<bool> showAll)
    {
        _ui = ui;
        _showAll = showAll;
        _periodic = new DispatcherTimer(DispatcherPriority.Background) { Interval = TimeSpan.FromMinutes(5) };
        _periodic.Tick += (_, _) => Refresh();
        _debounce = new DispatcherTimer { Interval = TimeSpan.FromSeconds(2) };
        _debounce.Tick += (_, _) => { _debounce.Stop(); Refresh(); };
    }

    public void Start()
    {
        Refresh();
        _periodic.Start();
        foreach (var dir in AppScanner.StartMenuFolders())
        {
            if (!Directory.Exists(dir)) continue;
            try
            {
                var w = new FileSystemWatcher(dir) { IncludeSubdirectories = true, NotifyFilter = NotifyFilters.FileName | NotifyFilters.DirectoryName };
                FileSystemEventHandler onChange = (_, _) => _ui.BeginInvoke(() => { _debounce.Stop(); _debounce.Start(); });
                w.Created += onChange;
                w.Deleted += onChange;
                w.Renamed += (_, _) => onChange(null!, null!);
                w.EnableRaisingEvents = true;
                _watchers.Add(w);
            }
            catch (Exception ex) { Log.Warn($"Cannot watch {dir}: {ex.Message}"); }
        }
    }

    /// <summary>Start a background rescan unless one is already running.</summary>
    public void Refresh()
    {
        if (Interlocked.Exchange(ref _scanning, 1) == 1) return;
        bool showAll = _showAll();
        var thread = new Thread(() =>
        {
            try
            {
                var sw = System.Diagnostics.Stopwatch.StartNew();
                var apps = AppScanner.Scan(showAll);
                Log.Info($"App scan: {apps.Count} apps in {sw.ElapsedMilliseconds} ms");
                _ui.BeginInvoke(() => Publish(apps));
            }
            catch (Exception ex)
            {
                Log.Error("App scan failed", ex);
            }
            finally
            {
                Interlocked.Exchange(ref _scanning, 0);
            }
        }) { IsBackground = true, Name = "AppScan", Priority = ThreadPriority.BelowNormal };
        thread.SetApartmentState(ApartmentState.STA);
        thread.Start();
    }

    private void Publish(List<AppEntry> apps)
    {
        var byAumid = new Dictionary<string, AppEntry>(StringComparer.OrdinalIgnoreCase);
        var byExe = new Dictionary<string, AppEntry>(StringComparer.OrdinalIgnoreCase);
        var byId = new Dictionary<string, AppEntry>(StringComparer.OrdinalIgnoreCase);
        foreach (var a in apps)
        {
            byId.TryAdd(a.Id, a);
            if (a.Aumid != null) byAumid.TryAdd(a.Aumid, a);
            if (a.ExePath != null) byExe.TryAdd(a.ExePath, a);
        }
        _byAumid = byAumid;
        _byExe = byExe;
        _byId = byId;
        Apps = apps;
        IsLoaded = true;
        Changed?.Invoke();
    }

    public AppEntry? FindById(string id) => _byId.GetValueOrDefault(id);
    public AppEntry? FindByAumid(string? aumid) => aumid == null ? null : _byAumid.GetValueOrDefault(aumid);
    public AppEntry? FindByExe(string? exe) => exe == null ? null : _byExe.GetValueOrDefault(exe);

    public AppEntry? FindByName(params string[] names) =>
        Apps.FirstOrDefault(a => names.Any(n => string.Equals(a.Name, n, StringComparison.OrdinalIgnoreCase)));

    public void Dispose()
    {
        _periodic.Stop();
        _debounce.Stop();
        foreach (var w in _watchers) w.Dispose();
        _watchers.Clear();
    }
}
