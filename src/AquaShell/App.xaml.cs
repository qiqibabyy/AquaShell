using System.Windows;
using System.Windows.Threading;
using AquaShell.Core;
using AquaShell.Shell;

namespace AquaShell;

public partial class App : Application
{
    private const string MutexName = @"Local\AquaShell.SingleInstance";
    private const string ActivateEventName = @"Local\AquaShell.Activate";
    private const string QuitEventName = @"Local\AquaShell.Quit";

    private Mutex? _mutex;
    private bool _ownsMutex;
    private bool _managesDesktop;
    private EventWaitHandle? _activateEvent;
    private EventWaitHandle? _quitEvent;
    private ShellHost? _host;
    private static int _emergencyDone;

    protected override void OnStartup(StartupEventArgs e)
    {
        base.OnStartup(e);
        var args = e.Args.Select(a => a.ToLowerInvariant()).ToArray();

        if (args.Length == 2 && args[0] == "--export-native-dock-icons")
        {
            try
            {
                NativeDockAssets.Export(e.Args[1]);
                Shutdown(0);
            }
            catch (Exception ex)
            {
                Log.Error("Native Dock icon export failed", ex);
                Shutdown(1);
            }
            return;
        }

        // Recovery mode (used by AquaShell-Recover.bat, PRD E-AC2): restore and exit, no UI.
        if (args.Contains("--recover"))
        {
            Recovery.Run(restartExplorer: args.Contains("--restart-explorer"));
            Shutdown(0);
            return;
        }

        // Single instance (PRD 4.5): a second launch asks the first one to open Settings,
        // or, with --quit, to exit cleanly (used by scripts and the uninstaller).
        _mutex = new Mutex(true, MutexName, out bool first);
        _ownsMutex = first;
        if (!first)
        {
            try { EventWaitHandle.OpenExisting(args.Contains("--quit") ? QuitEventName : ActivateEventName).Set(); } catch { /* first instance still starting */ }
            Shutdown(0);
            return;
        }
        if (args.Contains("--quit")) { Shutdown(0); return; }
        bool launchpadOnly = args.Contains("--native-launchpad");
        bool settingsOnly = args.Contains("--native-settings");
        bool controlOnly = args.Contains("--native-control-center");
        bool calendarOnly = args.Contains("--native-calendar");
        _managesDesktop = !launchpadOnly && !settingsOnly && !controlOnly && !calendarOnly;
        _activateEvent = new EventWaitHandle(false, EventResetMode.AutoReset, ActivateEventName);
        _quitEvent = new EventWaitHandle(false, EventResetMode.AutoReset, QuitEventName);
        var waitThread = new Thread(() =>
        {
            var handles = new WaitHandle[] { _activateEvent, _quitEvent };
            while (true)
            {
                int which = WaitHandle.WaitAny(handles);
                if (which == 0) Dispatcher.BeginInvoke(() => _host?.OnSecondInstance());
                else { Dispatcher.BeginInvoke(() => _host?.Quit()); break; }
            }
        }) { IsBackground = true, Name = "SingleInstance" };
        waitThread.Start();

        DispatcherUnhandledException += OnDispatcherException;
        AppDomain.CurrentDomain.UnhandledException += (_, ex) =>
        {
            Log.Error("Fatal unhandled exception", ex.ExceptionObject as Exception);
            if (_managesDesktop) EmergencyRestore();
        };
        TaskScheduler.UnobservedTaskException += (_, ex) =>
        {
            Log.Error("Unobserved task exception", ex.Exception);
            ex.SetObserved();
        };
        SessionEnding += (_, _) =>
        {
            // Logoff / shutdown (WM_QUERYENDSESSION): put the desktop back first (PRD 2.3).
            Log.Info("Session ending");
            if (_managesDesktop) EmergencyRestore();
        };

        if (Environment.GetEnvironmentVariable("AQUASHELL_SOFTWARE_RENDER") == "1")
            System.Windows.Media.RenderOptions.ProcessRenderMode = System.Windows.Interop.RenderMode.SoftwareOnly;

        Log.Info($"AquaShell {typeof(App).Assembly.GetName().Version} starting, args: {string.Join(' ', e.Args)}");
        try
        {
            _host = new ShellHost(this, isAutostart: args.Contains("--autostart"), panelOnly: !_managesDesktop);
            if (launchpadOnly) _host.StartStandaloneLaunchpad();
            else if (settingsOnly) _host.StartStandaloneSettings();
            else if (controlOnly || calendarOnly) _host.StartStandaloneStatusPanel(calendarOnly);
            else
            {
                _host.Start();
                if (args.Contains("--selftest")) SelfTest.Run(_host);
            }
        }
        catch (Exception ex)
        {
            Log.Error("Startup failed", ex);
            if (_managesDesktop) EmergencyRestore();
            MessageBox.Show($"AquaShell 启动失败：{ex.Message}\n\n日志位于 {Paths.LogDir}", "AquaShell", MessageBoxButton.OK, MessageBoxImage.Error);
            Shutdown(1);
        }
    }

    private void OnDispatcherException(object sender, DispatcherUnhandledExceptionEventArgs e)
    {
        // Degrade instead of dying (PRD 4.7): log and keep running.
        Log.Error("UI exception (continuing)", e.Exception);
        e.Handled = true;
    }

    /// <summary>Undo every desktop change. Safe to call from any thread, runs once.</summary>
    public static void EmergencyRestore()
    {
        if (Interlocked.Exchange(ref _emergencyDone, 1) == 1) return;
        try { AppBar.RemoveAll(); } catch { /* best effort */ }
        try { TaskbarController.Restore(); } catch { /* best effort */ }
    }

    protected override void OnExit(ExitEventArgs e)
    {
        if (_host != null)
        {
            try { _host.Dispose(); }
            catch (Exception ex) { Log.Error("Shutdown cleanup failed", ex); }
            if (_managesDesktop) EmergencyRestore();
            Log.Info("AquaShell exited");
        }
        _activateEvent?.Dispose();
        _quitEvent?.Dispose();
        if (_ownsMutex) _mutex?.ReleaseMutex();
        _mutex?.Dispose();
        base.OnExit(e);
    }
}
