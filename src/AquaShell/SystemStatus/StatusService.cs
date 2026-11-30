using System.Net.NetworkInformation;
using System.Windows.Threading;
using AquaShell.Core;

namespace AquaShell.SystemStatus;

/// <summary>
/// Volume, network and battery for the menu bar (PRD B4). Polling is light (every 2 s, a few
/// Win32 / COM calls) and network changes are also pushed by NetworkChange, so updates land
/// within the 3 s required by B-AC4 / B-AC5. Changed fires only when something differs.
/// </summary>
public sealed class StatusService : IDisposable
{
    private readonly Dispatcher _ui;
    private readonly DispatcherTimer _timer;
    private int _netBusy;
    private int _tick;

    public AudioController Audio { get; } = new();
    public (float Volume, bool Muted)? Volume { get; private set; }
    public NetworkState Network { get; private set; } = new(NetworkKind.None, "…", null);
    public BatteryState Battery { get; private set; } = SystemStatus.Battery.Read();

    public event Action? Changed;

    public StatusService(Dispatcher ui)
    {
        _ui = ui;
        _timer = new DispatcherTimer(DispatcherPriority.Background) { Interval = TimeSpan.FromSeconds(2) };
        _timer.Tick += (_, _) => Poll();
        NetworkChange.NetworkAddressChanged += OnNetworkChanged;
        NetworkChange.NetworkAvailabilityChanged += OnNetworkChanged;
    }

    public void Start()
    {
        Poll();
        RefreshNetwork();
        _timer.Start();
    }

    private void OnNetworkChanged(object? sender, EventArgs e) => RefreshNetwork();

    public void Poll()
    {
        bool changed = false;
        var v = Audio.Read();
        if (!Nullable.Equals(v, Volume)) { Volume = v; changed = true; }
        var b = SystemStatus.Battery.Read();
        if (b with { Remaining = null } != Battery with { Remaining = null }) { Battery = b; changed = true; }
        else Battery = b;
        if (++_tick % 5 == 0) RefreshNetwork(); // changes are pushed by NetworkChange; this is a safety net
        if (changed) Changed?.Invoke();
    }

    public void RefreshNetwork()
    {
        if (Interlocked.Exchange(ref _netBusy, 1) == 1) return;
        ThreadPool.QueueUserWorkItem(_ =>
        {
            try
            {
                var n = NetworkStatus.Read();
                _ui.BeginInvoke(() =>
                {
                    if (n != Network)
                    {
                        Network = n;
                        Changed?.Invoke();
                    }
                });
            }
            catch (Exception ex) { Log.Warn($"Network status failed: {ex.Message}"); }
            finally { Interlocked.Exchange(ref _netBusy, 0); }
        });
    }

    public void Dispose()
    {
        _timer.Stop();
        NetworkChange.NetworkAddressChanged -= OnNetworkChanged;
        NetworkChange.NetworkAvailabilityChanged -= OnNetworkChanged;
    }
}
