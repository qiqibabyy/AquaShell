using System.IO;

namespace AquaShell.Core;

/// <summary>File locations from PRD section 7.</summary>
public static class Paths
{
    /// <summary>Test hook: when set, every path lives under this folder instead of the user profile.</summary>
    public static string? OverrideRoot { get; set; } = Environment.GetEnvironmentVariable("AQUASHELL_DATA_DIR") is { Length: > 0 } d ? d : null;

    public static string RoamingDir => Ensure(OverrideRoot != null
        ? Path.Combine(OverrideRoot, "roaming")
        : Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData), "AquaShell"));

    public static string LocalDir => Ensure(OverrideRoot != null
        ? Path.Combine(OverrideRoot, "local")
        : Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "AquaShell"));

    public static string ConfigFile => Path.Combine(RoamingDir, "config.json");
    public static string IconCacheDir => Ensure(Path.Combine(LocalDir, "icon-cache"));
    public static string LogDir => Ensure(Path.Combine(LocalDir, "logs"));
    public static string TaskbarStateFile => Path.Combine(LocalDir, "taskbar-state.json");

    public static string ExePath => Environment.ProcessPath ?? Path.Combine(AppContext.BaseDirectory, "AquaShell.exe");

    private static string Ensure(string dir)
    {
        Directory.CreateDirectory(dir);
        return dir;
    }
}
