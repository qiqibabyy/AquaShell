using System.IO;
using System.Text.Json;
using AquaShell.Core;
using AquaShell.Native;
using Microsoft.Win32;

namespace AquaShell.Shell;

/// <summary>
/// Puts the Windows taskbar into auto-hide while AquaShell runs and restores the user's
/// original setting on exit (PRD 2.3). The original state is persisted to disk before any
/// change, so a crash or a killed process can still be undone on next start or via --recover.
/// </summary>
public sealed class TaskbarController
{
    private sealed record SavedState(bool OriginalAutoHide, int OriginalState, DateTime SavedAt);

    public bool IsActive { get; private set; }
    public string? LastProblem { get; private set; }

    private static IntPtr TrayWindow => User32.FindWindowW("Shell_TrayWnd", null);

    /// <summary>True when a third-party taskbar replacement is detected; we then leave the taskbar alone (PRD 11.7).</summary>
    public static bool ThirdPartyTaskbarDetected(out string name)
    {
        name = "";
        try
        {
            using var ep = Registry.CurrentUser.OpenSubKey(@"Software\ExplorerPatcher");
            if (ep != null) { name = "ExplorerPatcher"; return true; }
            if (System.Diagnostics.Process.GetProcessesByName("StartAllBackCfg").Length > 0 ||
                Directory.Exists(Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ProgramFiles), "StartAllBack")))
            {
                name = "StartAllBack";
                return true;
            }
        }
        catch { /* treat as not detected */ }
        return false;
    }

    public static int GetState()
    {
        var abd = new APPBARDATA { cbSize = System.Runtime.InteropServices.Marshal.SizeOf<APPBARDATA>(), hWnd = TrayWindow };
        return (int)ShellApi.SHAppBarMessage(ShellApi.ABM_GETSTATE, ref abd).ToUInt32();
    }

    private static bool SetState(int state)
    {
        var tray = TrayWindow;
        if (tray == IntPtr.Zero) return false;
        var abd = new APPBARDATA
        {
            cbSize = System.Runtime.InteropServices.Marshal.SizeOf<APPBARDATA>(),
            hWnd = tray,
            lParam = new IntPtr(state),
        };
        ShellApi.SHAppBarMessage(ShellApi.ABM_SETSTATE, ref abd);
        return GetState() == state || (GetState() & ShellApi.ABS_AUTOHIDE) == (state & ShellApi.ABS_AUTOHIDE);
    }

    /// <summary>Switch the system taskbar to auto-hide. Returns false and records why if it was not possible.</summary>
    public bool EnableAutoHide()
    {
        LastProblem = null;
        if (TrayWindow == IntPtr.Zero)
        {
            LastProblem = "未找到系统任务栏（Shell_TrayWnd）。";
            Log.Warn(LastProblem);
            return false;
        }
        if (ThirdPartyTaskbarDetected(out var other))
        {
            LastProblem = $"检测到 {other}，为避免冲突不修改任务栏。请在 Windows 设置中手动开启“自动隐藏任务栏”。";
            Log.Warn(LastProblem);
            return false;
        }

        int current = GetState();
        var saved = ReadSaved();
        if (saved == null)
        {
            // First change in this session: remember what the user had.
            saved = new SavedState((current & ShellApi.ABS_AUTOHIDE) != 0, current, DateTime.Now);
            WriteSaved(saved);
        }
        else
        {
            Log.Info($"Found taskbar state from an earlier run (autoHide={saved.OriginalAutoHide}); keeping it as the original.");
        }

        if ((current & ShellApi.ABS_AUTOHIDE) == 0 && !SetState(current | ShellApi.ABS_AUTOHIDE))
        {
            LastProblem = "无法把任务栏设为自动隐藏。AquaShell 将叠加显示在任务栏上方，你可以在 Windows 设置 > 个性化 > 任务栏 中手动开启自动隐藏。";
            Log.Warn(LastProblem);
            return false;
        }

        IsActive = true;
        Log.Info("System taskbar set to auto-hide.");
        return true;
    }

    /// <summary>Put the taskbar back to the state saved before AquaShell changed it. Safe to call many times.</summary>
    public static bool Restore()
    {
        var saved = ReadSaved();
        if (saved == null) return true;
        bool ok = SetState(saved.OriginalAutoHide
            ? saved.OriginalState | ShellApi.ABS_AUTOHIDE
            : saved.OriginalState & ~ShellApi.ABS_AUTOHIDE);
        if (ok)
        {
            try { File.Delete(Paths.TaskbarStateFile); } catch { /* ignore */ }
            Log.Info($"System taskbar restored (autoHide={saved.OriginalAutoHide}).");
        }
        else
        {
            Log.Warn("Taskbar restore failed; state file kept for the next attempt.");
        }
        return ok;
    }

    /// <summary>Unconditionally turn auto-hide off (used by "修复任务栏" when no saved state exists).</summary>
    public static void ForceShow()
    {
        int s = GetState();
        SetState(s & ~ShellApi.ABS_AUTOHIDE);
        try { File.Delete(Paths.TaskbarStateFile); } catch { /* ignore */ }
    }

    public static bool HasPendingRestore => File.Exists(Paths.TaskbarStateFile);

    private static SavedState? ReadSaved()
    {
        try
        {
            return File.Exists(Paths.TaskbarStateFile)
                ? JsonSerializer.Deserialize<SavedState>(File.ReadAllText(Paths.TaskbarStateFile))
                : null;
        }
        catch { return null; }
    }

    private static void WriteSaved(SavedState s)
    {
        try { File.WriteAllText(Paths.TaskbarStateFile, JsonSerializer.Serialize(s)); }
        catch (Exception ex) { Log.Error("Could not persist taskbar state", ex); }
    }
}
