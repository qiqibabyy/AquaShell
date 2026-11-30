using System.IO;
using System.Runtime.InteropServices.ComTypes;
using System.Text;
using AquaShell.Native;

namespace AquaShell.Apps;

public sealed record ShortcutInfo(string LnkPath, string Target, string Args, string WorkingDirectory, string? Aumid);

/// <summary>Resolves .lnk files through IShellLink / IPersistFile (PRD 4.3.4). Must run on an STA thread.</summary>
public static class ShortcutReader
{
    public static ShortcutInfo? Read(string lnkPath)
    {
        object? link = null;
        try
        {
            link = new ShellLinkCoClass();
            ((IPersistFile)link).Load(lnkPath, 0 /* STGM_READ */);
            var sl = (IShellLinkW)link;
            var sb = new StringBuilder(1024);
            sl.GetPath(sb, sb.Capacity, IntPtr.Zero, 0);
            var target = sb.ToString();
            sb.Clear();
            sl.GetArguments(sb, sb.Capacity);
            var args = sb.ToString();
            sb.Clear();
            sl.GetWorkingDirectory(sb, sb.Capacity);
            var wd = sb.ToString();

            string? aumid = null;
            if (link is IPropertyStore ps) aumid = ComHelper.ReadString(ps, PropertyKeys.AppUserModelId);
            return new ShortcutInfo(lnkPath, Environment.ExpandEnvironmentVariables(target), args, wd, string.IsNullOrWhiteSpace(aumid) ? null : aumid);
        }
        catch
        {
            return null;
        }
        finally
        {
            ComHelper.Release(link);
        }
    }

    /// <summary>Display name for an exe dropped on the Dock: FileDescription, else the file name.</summary>
    public static string FriendlyExeName(string exePath)
    {
        try
        {
            var vi = System.Diagnostics.FileVersionInfo.GetVersionInfo(exePath);
            if (!string.IsNullOrWhiteSpace(vi.FileDescription)) return vi.FileDescription.Trim();
        }
        catch { /* fall through */ }
        return Path.GetFileNameWithoutExtension(exePath);
    }
}
