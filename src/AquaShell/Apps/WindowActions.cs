using AquaShell.Core;
using AquaShell.Native;

namespace AquaShell.Apps;

/// <summary>Activate / minimize / close other apps' windows without injection (PRD A4, B3, 11.1).</summary>
public static class WindowActions
{
    /// <summary>
    /// Restore if minimized and bring to the foreground. Called from a user click or hotkey, so the
    /// foreground lock normally lets us through; otherwise we attach input to the current foreground
    /// thread once and always detach again.
    /// </summary>
    public static bool Activate(IntPtr hwnd)
    {
        if (!User32.IsWindow(hwnd)) return false;
        if (User32.IsIconic(hwnd)) User32.ShowWindowAsync(hwnd, User32.SW_RESTORE);

        if (User32.SetForegroundWindow(hwnd)) return true;

        var fg = User32.GetForegroundWindow();
        uint fgThread = User32.GetWindowThreadProcessId(fg, out _);
        uint me = User32.GetCurrentThreadId();
        bool attached = fgThread != 0 && fgThread != me && User32.AttachThreadInput(me, fgThread, true);
        try
        {
            User32.BringWindowToTop(hwnd);
            bool ok = User32.SetForegroundWindow(hwnd);
            if (!ok) Log.Warn($"SetForegroundWindow refused for {hwnd} (window may be on another virtual desktop)");
            return ok;
        }
        finally
        {
            if (attached) User32.AttachThreadInput(me, fgThread, false);
        }
    }

    public static void Minimize(IntPtr hwnd) => User32.PostMessageW(hwnd, User32.WM_SYSCOMMAND, new IntPtr(User32.SC_MINIMIZE), IntPtr.Zero);

    /// <summary>Polite close (WM_CLOSE). Never TerminateProcess (PRD A7).</summary>
    public static void Close(IntPtr hwnd) => User32.PostMessageW(hwnd, User32.WM_CLOSE, IntPtr.Zero, IntPtr.Zero);

    public static bool IsForeground(IntPtr hwnd) => User32.GetForegroundWindow() == hwnd;
}
