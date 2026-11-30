using System.Runtime.InteropServices;
using System.Windows;
using System.Windows.Interop;
using System.Windows.Media;
using AquaShell.Native;

namespace AquaShell.Shell;

/// <summary>Window style and material helpers shared by every shell window.</summary>
public static class WindowEffects
{
    public static bool IsWindows11 => Environment.OSVersion.Version.Build >= 22000;

    public static IntPtr Handle(Window w) => new WindowInteropHelper(w).EnsureHandle();

    /// <summary>
    /// Keep the window out of the taskbar, Alt-Tab and Win-Tab (WS_EX_TOOLWINDOW) and,
    /// optionally, never take focus when clicked (WS_EX_NOACTIVATE). PRD 3.2.
    /// </summary>
    public static void MakeToolWindow(Window w, bool noActivate)
    {
        var hwnd = Handle(w);
        long ex = User32.GetExStyle(hwnd);
        ex |= User32.WS_EX_TOOLWINDOW;
        ex &= ~User32.WS_EX_APPWINDOW;
        if (noActivate) ex |= User32.WS_EX_NOACTIVATE;
        User32.SetWindowLongPtr(hwnd, User32.GWL_EXSTYLE, new IntPtr(ex));
    }

    public static void SetCorners(Window w, int preference)
    {
        if (!IsWindows11) return;
        int v = preference;
        ShellApi.DwmSetWindowAttribute(Handle(w), ShellApi.DWMWA_WINDOW_CORNER_PREFERENCE, ref v, sizeof(int));
    }

    public static void RemoveBorder(Window w)
    {
        if (!IsWindows11) return;
        uint none = ShellApi.DWMWA_COLOR_NONE;
        ShellApi.DwmSetWindowAttribute(Handle(w), ShellApi.DWMWA_BORDER_COLOR, ref none, sizeof(uint));
    }

    public static void SetDarkFrame(Window w, bool dark)
    {
        int v = dark ? 1 : 0;
        ShellApi.DwmSetWindowAttribute(Handle(w), ShellApi.DWMWA_USE_IMMERSIVE_DARK_MODE, ref v, sizeof(int));
    }

    /// <summary>
    /// Acrylic blur behind the window (PRD 5.3 priority 1). Uses the composition accent, which,
    /// unlike DWM system backdrops, keeps blurring while the window is inactive, which matters
    /// for the never-activated menu bar. <paramref name="tint"/> is the colour laid over the blur.
    /// The window must have a transparent WPF background.
    /// Returns false when the OS refused, in which case the caller should paint an opaque fallback.
    /// </summary>
    public static bool EnableAcrylic(Window w, Color tint)
    {
        var hwnd = Handle(w);
        // Let WPF's transparent pixels show the DWM material.
        if (HwndSource.FromHwnd(hwnd) is { CompositionTarget: { } ct }) ct.BackgroundColor = Colors.Transparent;
        var margins = new MARGINS { Left = -1, Right = -1, Top = -1, Bottom = -1 };
        ShellApi.DwmExtendFrameIntoClientArea(hwnd, ref margins);

        var accent = new AccentPolicy
        {
            AccentState = 4, // ACCENT_ENABLE_ACRYLICBLURBEHIND
            AccentFlags = 2,
            // ABGR; alpha must be > 0 or acrylic renders as plain transparent.
            GradientColor = (uint)(Math.Max((byte)1, tint.A) << 24 | tint.B << 16 | tint.G << 8 | tint.R),
        };
        int size = Marshal.SizeOf<AccentPolicy>();
        var ptr = Marshal.AllocHGlobal(size);
        try
        {
            Marshal.StructureToPtr(accent, ptr, false);
            var data = new WindowCompositionAttributeData { Attribute = 19 /* WCA_ACCENT_POLICY */, Data = ptr, SizeOfData = size };
            return User32.SetWindowCompositionAttribute(hwnd, ref data) != 0;
        }
        finally { Marshal.FreeHGlobal(ptr); }
    }

    /// <summary>Place a window using physical pixels so WPF only scales its content once (PRD 11.8).</summary>
    public static void PlacePhysical(Window w, RECT r, bool topmost)
    {
        User32.SetWindowPos(Handle(w), topmost ? User32.HWND_TOPMOST : User32.HWND_NOTOPMOST,
            r.Left, r.Top, r.Width, r.Height, User32.SWP_NOACTIVATE);
    }

    public static void SetTopmost(Window w, bool topmost)
    {
        User32.SetWindowPos(Handle(w), topmost ? User32.HWND_TOPMOST : User32.HWND_NOTOPMOST, 0, 0, 0, 0,
            User32.SWP_NOMOVE | User32.SWP_NOSIZE | User32.SWP_NOACTIVATE);
    }

    /// <summary>Bring one of our own activatable popups to the front with keyboard focus.</summary>
    public static void ForceActivate(Window w)
    {
        var hwnd = Handle(w);
        w.Activate();
        if (User32.GetForegroundWindow() == hwnd) return;
        var fg = User32.GetForegroundWindow();
        uint fgThread = User32.GetWindowThreadProcessId(fg, out _);
        uint me = User32.GetCurrentThreadId();
        bool attached = fgThread != me && User32.AttachThreadInput(me, fgThread, true);
        try
        {
            User32.BringWindowToTop(hwnd);
            User32.SetForegroundWindow(hwnd);
        }
        finally
        {
            if (attached) User32.AttachThreadInput(me, fgThread, false);
        }
        w.Activate();
    }
}
