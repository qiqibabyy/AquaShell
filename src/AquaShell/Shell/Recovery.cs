using System.Diagnostics;
using AquaShell.Core;

namespace AquaShell.Shell;

/// <summary>
/// "修复任务栏" / AquaShell-Recover.bat (PRD E-AC2, 11.6): bring the taskbar back and, optionally,
/// restart explorer.exe so the shell recomputes the work area of any orphaned AppBar.
/// </summary>
public static class Recovery
{
    public static void Run(bool restartExplorer)
    {
        Log.Info($"Recovery requested (restartExplorer={restartExplorer})");
        if (TaskbarController.HasPendingRestore) TaskbarController.Restore();
        else TaskbarController.ForceShow();
        if (restartExplorer) RestartExplorer();
    }

    public static void RestartExplorer()
    {
        try
        {
            foreach (var p in Process.GetProcessesByName("explorer"))
            {
                try { p.Kill(); p.WaitForExit(5000); } catch { /* ignore */ }
            }
            Thread.Sleep(800);
            if (Process.GetProcessesByName("explorer").Length == 0)
                Process.Start(new ProcessStartInfo("explorer.exe") { UseShellExecute = true });
            Log.Info("explorer.exe restarted");
        }
        catch (Exception ex)
        {
            Log.Error("Restarting explorer failed", ex);
        }
    }
}
