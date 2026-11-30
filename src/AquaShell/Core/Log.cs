using System.IO;
using System.Text;

namespace AquaShell.Core;

/// <summary>
/// Daily rolling log at %LOCALAPPDATA%\AquaShell\logs, kept for 7 days (PRD 4.5).
/// Thread-safe, never throws.
/// </summary>
public static class Log
{
    private static readonly object Gate = new();
    private const int RetentionDays = 7;
    private static bool _cleaned;

    public static void Info(string message) => Write("INFO", message);
    public static void Warn(string message) => Write("WARN", message);
    public static void Error(string message, Exception? ex = null) =>
        Write("ERROR", ex == null ? message : $"{message}: {ex.GetType().Name}: {ex.Message}\n{ex.StackTrace}");

    private static void Write(string level, string message)
    {
        try
        {
            var now = DateTime.Now;
            var file = Path.Combine(Paths.LogDir, $"aquashell-{now:yyyyMMdd}.log");
            var line = $"{now:HH:mm:ss.fff} [{level}] [{Environment.CurrentManagedThreadId}] {message}{Environment.NewLine}";
            lock (Gate)
            {
                File.AppendAllText(file, line, Encoding.UTF8);
                if (!_cleaned) { _cleaned = true; Cleanup(now); }
            }
#if DEBUG
            System.Diagnostics.Debug.Write(line);
#endif
        }
        catch
        {
            // Logging must never take the shell down.
        }
    }

    private static void Cleanup(DateTime now)
    {
        foreach (var f in Directory.EnumerateFiles(Paths.LogDir, "aquashell-*.log"))
        {
            if (File.GetLastWriteTime(f) < now.AddDays(-RetentionDays))
            {
                try { File.Delete(f); } catch { /* ignore */ }
            }
        }
    }
}
