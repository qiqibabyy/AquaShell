using System.IO;
using System.Runtime.InteropServices;
using AquaShell.Core;
using AquaShell.Native;

namespace AquaShell.Apps;

/// <summary>
/// Starts apps and files through ShellExecuteEx (PRD A4 / D5): exe, .lnk, Store apps via
/// shell:AppsFolder\AUMID, and shell targets such as ms-settings:. Never runs user text as a command line.
/// </summary>
public static class Launcher
{
    /// <summary>Runs ShellExecuteEx on a short-lived STA thread so the UI never blocks.</summary>
    public static Task<bool> ShellOpenAsync(string file, string? args = null, string? workingDir = null, string? verb = null)
    {
        var tcs = new TaskCompletionSource<bool>();
        var t = new Thread(() =>
        {
            try { tcs.SetResult(ShellOpen(file, args, workingDir, verb)); }
            catch (Exception ex) { Log.Error($"Launch failed: {file}", ex); tcs.SetResult(false); }
        }) { IsBackground = true, Name = "Launch" };
        t.SetApartmentState(ApartmentState.STA);
        t.Start();
        return tcs.Task;
    }

    private static bool ShellOpen(string file, string? args, string? workingDir, string? verb)
    {
        var info = new SHELLEXECUTEINFO
        {
            cbSize = Marshal.SizeOf<SHELLEXECUTEINFO>(),
            fMask = ShellApi.SEE_MASK_FLAG_NO_UI | ShellApi.SEE_MASK_NOASYNC,
            lpVerb = verb,
            lpFile = file,
            lpParameters = string.IsNullOrWhiteSpace(args) ? null : args,
            lpDirectory = string.IsNullOrWhiteSpace(workingDir) || !Directory.Exists(workingDir) ? null : workingDir,
            nShow = User32.SW_SHOWNORMAL,
        };
        bool ok = ShellApi.ShellExecuteExW(ref info);
        if (!ok) Log.Warn($"ShellExecuteEx failed ({Marshal.GetLastWin32Error()}) for {file}");
        else Log.Info($"Launched {file}");
        return ok;
    }

    public static Task<bool> LaunchAsync(PinnedApp pin)
    {
        switch (pin.Kind)
        {
            case "uwp":
                var aumid = string.IsNullOrEmpty(pin.AppUserModelId) ? pin.Target : pin.AppUserModelId;
                return ShellOpenAsync(@"shell:AppsFolder\" + aumid);
            case "lnk":
            case "exe":
            case "shell":
            default:
                if (pin.Target.StartsWith(@"shell:AppsFolder\", StringComparison.OrdinalIgnoreCase))
                    return ShellOpenAsync(pin.Target);
                return ShellOpenAsync(pin.Target, pin.Args, pin.WorkingDirectory);
        }
    }

    public static Task<bool> LaunchAsync(AppEntry app) =>
        app.LaunchTarget.EndsWith(".lnk", StringComparison.OrdinalIgnoreCase) || app.LaunchTarget.StartsWith("shell:", StringComparison.OrdinalIgnoreCase)
            ? ShellOpenAsync(app.LaunchTarget)
            : ShellOpenAsync(app.LaunchTarget, app.Args, app.WorkingDirectory);

    /// <summary>Opens Explorer with the file selected ("在资源管理器中显示").</summary>
    public static void RevealInExplorer(string? path)
    {
        if (string.IsNullOrWhiteSpace(path)) return;
        if (File.Exists(path) || Directory.Exists(path))
            _ = ShellOpenAsync("explorer.exe", $"/select,\"{path}\"");
        else
            Log.Warn($"Reveal: path not found {path}");
    }

    /// <summary>Whether a pinned target still exists; used to mark broken pins (PRD 7).</summary>
    public static bool TargetExists(PinnedApp pin)
    {
        if (pin.Kind is "internal" or "uwp" or "shell") return true;
        var t = Environment.ExpandEnvironmentVariables(pin.Target);
        if (t.StartsWith("shell:", StringComparison.OrdinalIgnoreCase)) return true;
        if (!Path.IsPathRooted(t)) return true; // resolved through PATH / App Paths by the shell
        return File.Exists(t);
    }
}
