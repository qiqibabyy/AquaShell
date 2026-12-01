using System.IO;
using AquaShell.Core;
using AquaShell.SystemStatus;
using AquaShell.UI;
using AquaShell.UI.Settings;
using Microsoft.Win32;

namespace AquaShell.Shell;

public sealed partial class ShellHost
{
    private static readonly string[] SpotlightFallbacks = { "Ctrl+Space", "Alt+Q" };
    private SettingsWindow? _settings;
    private bool _warnedHotkey;

    private void RegisterHotkeys()
    {
        var cfg = Config.Current;
        ActiveSpotlightHotkey = _hotkeys!.RegisterWithFallback("spotlight", cfg.Spotlight.Hotkey, SpotlightFallbacks, OnSpotlightHotkey);
        _hotkeys.Register("launchpad", cfg.Launchpad.Hotkey, () => ToggleLaunchpad());

        // PRD D1: a failed or replaced hotkey must be reported, never silently missing.
        if (!_warnedHotkey && ActiveSpotlightHotkey != cfg.Spotlight.Hotkey)
        {
            _warnedHotkey = true;
            var msg = ActiveSpotlightHotkey == null
                ? $"{cfg.Spotlight.Hotkey} 以及备用组合键都被其他程序占用，搜索暂时没有快捷键。"
                : $"{cfg.Spotlight.Hotkey} 已被其他程序（例如输入法或 PowerToys）占用，暂时改用 {ActiveSpotlightHotkey}。";
            _ui.BeginInvoke(() => ConfirmDialog.Ask("搜索快捷键", msg + "可以在设置中修改。", "打开设置", () => OpenSettings("search"), glyph: "\uE765"),
                System.Windows.Threading.DispatcherPriority.ApplicationIdle);
        }
    }

    private void OnSpotlightHotkey()
    {
        if (Config.Current.Spotlight.DisableInFullscreen && _fullscreen?.IsFullscreen == true) return;
        ToggleSpotlight();
    }

    /// <summary>Change a hotkey from Settings. Keeps the old one if the new combo cannot be registered.</summary>
    public bool RebindHotkey(string name, string combo)
    {
        if (_hotkeys == null) return false;
        var cfg = Config.Current;
        string old = name == "spotlight" ? ActiveSpotlightHotkey ?? cfg.Spotlight.Hotkey : cfg.Launchpad.Hotkey;
        Action action = name == "spotlight" ? OnSpotlightHotkey : () => ToggleLaunchpad();
        if (_hotkeys.Register(name, combo, action))
        {
            if (name == "spotlight") { ActiveSpotlightHotkey = combo; Config.Update(c => c.Spotlight.Hotkey = combo); }
            else Config.Update(c => c.Launchpad.Hotkey = combo);
            return true;
        }
        _hotkeys.Register(name, old, action);
        return false;
    }

    /// <summary>Re-apply the whole config after Settings changed something.</summary>
    public void ApplyConfig()
    {
        var cfg = Config.Current;
        ThemeManager.AnimationsEnabled = !cfg.General.DisableAnimations;
        ThemeManager.Apply(cfg.General.Theme);
        if (IsPanelOnly) return;

        bool hidingNow = _taskbar.IsActive || TaskbarController.HasPendingRestore;
        if (cfg.General.HideSystemTaskbar != hidingNow)
        {
            if (cfg.General.HideSystemTaskbar) ApplyTaskbarSetting();
            else { TaskbarController.Restore(); TaskbarProblem = null; }
        }

        if (_menuBar != null)
        {
            _menuBar.ApplyConfig(cfg.MenuBar);
            if (cfg.MenuBar.Enabled && _fullscreen?.IsFullscreen != true)
            {
                if (!_menuBar.IsVisible) _menuBar.Show();
            }
            else if (!cfg.MenuBar.Enabled)
            {
                _menuBar.ReleaseAppBarReservation();
                _menuBar.Hide();
            }
        }
        _dock?.ApplyConfig(cfg.Dock);
        PlaceWindows();
        RebuildDock();
    }

    public void RebuildFileIndex() => ThreadPool.QueueUserWorkItem(_ => Files.Rebuild());

    public void OnSecondInstance()
    {
        if (!IsPanelOnly || _settings != null) OpenSettings("general");
        else if (_launchpad?.IsOpen == true) WindowEffects.ForceActivate(_launchpad);
    }

    public void OpenSettings(string page = "general")
    {
        if (_settings == null)
        {
            _settings = new SettingsWindow(this);
            _settings.IsVisibleChanged += (_, _) => RebuildDock();
            _settings.Closed += (_, _) => { _settings = null; RebuildDock(); };
        }
        _settings.ShowPage(page);
    }

    private void ShowFirstRun()
    {
        var cfg = Config.Current;
        var w = new FirstRunWindow(ActiveSpotlightHotkey ?? cfg.Spotlight.Hotkey, cfg.Launchpad.Hotkey,
            autostart =>
            {
                Autostart.Set(autostart);
                Config.Update(c => { c.General.FirstRunCompleted = true; c.General.StartOnBoot = autostart; });
            },
            RestoreDesktopAndExit);
        w.Closed += (_, _) => { if (!Config.Current.General.FirstRunCompleted) Config.Update(c => c.General.FirstRunCompleted = true); };
        w.Show();
    }

    /// <summary>"修复任务栏": show the taskbar, rebuild our work-area reservations (PRD E-AC2).</summary>
    public void RepairTaskbar(bool restartExplorer)
    {
        Log.Info("Repair taskbar requested");
        _menuBar?.ReleaseAppBarReservation();
        _dock?.ReleaseAppBarReservation();
        Recovery.Run(restartExplorer);
        _ui.BeginInvoke(async () =>
        {
            await Task.Delay(restartExplorer ? 2500 : 300);
            if (Config.Current.General.HideSystemTaskbar) ApplyTaskbarSetting();
            PlaceWindows();
        });
    }

    /// <summary>Quit and leave Windows exactly as it was (PRD B-AC6, first-run "一键恢复").</summary>
    public void RestoreDesktopAndExit()
    {
        Config.Update(c => c.General.FirstRunCompleted = true);
        _forceRestoreOnExit = true;
        Quit();
    }

    private bool _forceRestoreOnExit;

    public void Quit() => Quit(0);

    internal void Quit(int exitCode)
    {
        Log.Info("Quit requested");
        _app.Shutdown(exitCode);
    }

    public void Dispose()
    {
        if (_disposed) return;
        _disposed = true;
        SystemEvents.DisplaySettingsChanged -= OnDisplayChanged;
        SystemEvents.PowerModeChanged -= OnPowerModeChanged;
        SystemEvents.TimeChanged -= OnTimeChanged;
        _slowTimer.Stop();
        _hotkeys?.Dispose();          // PRD D-AC6
        Tracker.Dispose();
        _fullscreen?.Dispose();
        Status.Dispose();
        Catalog.Dispose();
        Files.Dispose();
        Icons.Dispose();
        try { _menuBar?.Close(); } catch { /* ignore */ }
        try { _dock?.Close(); } catch { /* ignore */ }
        if (IsPanelOnly) return;
        AppBar.RemoveAll();

        if (Config.Current.General.RestoreTaskbarOnExit || _forceRestoreOnExit)
        {
            TaskbarController.Restore();
        }
        else
        {
            // User chose to keep the taskbar auto-hidden after exit: forget the saved state.
            try { File.Delete(Paths.TaskbarStateFile); } catch { /* ignore */ }
        }
    }
}
