using System.Diagnostics;
using System.IO;
using AquaShell.Core;
using AquaShell.Native;

namespace AquaShell.Shell;

/// <summary>
/// Developer smoke test (<c>AquaShell.exe --selftest</c>): opens each shell surface for a moment,
/// saves a screenshot of each to the log folder, records idle CPU / memory, then quits and restores
/// the desktop. Uses no synthetic input.
/// </summary>
public static class SelfTest
{
    public static async void Run(ShellHost host)
    {
        int exitCode = 0;
        try
        {
            var dir = Directory.CreateDirectory(Path.Combine(Paths.LogDir, "selftest")).FullName;
            await Task.Delay(9000); // let the app scan and icons settle
            Shot(dir, "01-desktop");
            LogMemory("before tour");

            var only = Environment.GetEnvironmentVariable("AQUASHELL_SELFTEST_ONLY") ?? "";
            if (only is "launchpad" or "launchpad-paging") goto Launchpad;
            if (only == "none") goto Idle;
            host.ToggleSpotlight();
            await Task.Delay(400);
            host.SelfTestSpotlightQuery("jsb");
            await Task.Delay(900);
            Shot(dir, "02-spotlight-pinyin");
            host.SelfTestSpotlightQuery("12*8+3");
            await Task.Delay(700);
            Shot(dir, "03-spotlight-calc");
            host.ToggleSpotlight();

        Launchpad:
            host.ToggleLaunchpad();
            await Task.Delay(1500);
            if (only == "launchpad-paging")
            {
                await host.SelfTestLaunchpadPaging();
                Log.Info("SELFTEST Launchpad page loading, navigation and search passed");
                return;
            }
            Shot(dir, "04-launchpad");
            host.ToggleLaunchpad();
            await Task.Delay(500);
            if (only == "launchpad") goto Idle;

            host.SelfTestControlCenter();
            await Task.Delay(1200);
            Shot(dir, "05-control-center");
            host.SelfTestDismissPopups();
            await Task.Delay(600);

            host.SelfTestDockMenu();
            await Task.Delay(700);
            Shot(dir, "06-dock-menu");
            if (!host.SelfTestDockMenuVisible) throw new InvalidOperationException("Dock context menu was not visible.");
            host.SelfTestDismissPopups();
            await Task.Delay(600);

            host.SelfTestLogoMenu();
            await Task.Delay(600);
            Shot(dir, "07-logo-menu");
            host.SelfTestDismissPopups();
            await Task.Delay(600);

            host.OpenSettings("dock");
            await Task.Delay(1000);
            Shot(dir, "08-settings");
            if (!host.SelfTestDockSettingsVisible) throw new InvalidOperationException("Settings navigation or Dock page was missing.");
            host.SelfTestCloseSettings();
            Log.Info("SELFTEST Dock context menu and settings navigation passed");

            // Idle measurement (PRD 4.7): one quiet stretch after a full GC.
        Idle:
            await Task.Delay(21000); // Launchpad release timer
            GC.Collect();
            GC.WaitForPendingFinalizers();
            GC.Collect();
            using var p = Process.GetCurrentProcess();
            var cpu0 = p.TotalProcessorTime;
            var elapsed = Stopwatch.StartNew();
            int refresh0 = host.Tracker.RefreshCount, rebuild0 = host.DockRebuildCount;
            await Task.Delay(TimeSpan.FromMinutes(1));
            p.Refresh();
            double cpuPct = (p.TotalProcessorTime - cpu0).TotalMilliseconds / elapsed.Elapsed.TotalMilliseconds / Environment.ProcessorCount * 100;
            Log.Info($"SELFTEST idle: cpu={cpuPct:0.000}% of machine over {elapsed.Elapsed.TotalSeconds:0} s, workingSet={p.WorkingSet64 / 1048576} MB, private={p.PrivateMemorySize64 / 1048576} MB, managedHeap={GC.GetTotalMemory(false) / 1048576} MB, windowScans={host.Tracker.RefreshCount - refresh0}, dockRebuilds={host.DockRebuildCount - rebuild0}");
            Log.Info($"SELFTEST screenshots in {dir}");
        }
        catch (Exception ex)
        {
            exitCode = 1;
            Log.Error("SELFTEST failed", ex);
        }
        finally
        {
            host.Quit(exitCode);
        }
    }

    [System.Runtime.InteropServices.DllImport("gdi32.dll")] private static extern IntPtr CreateCompatibleDC(IntPtr hdc);
    [System.Runtime.InteropServices.DllImport("gdi32.dll")] private static extern IntPtr CreateCompatibleBitmap(IntPtr hdc, int w, int h);
    [System.Runtime.InteropServices.DllImport("gdi32.dll")] private static extern IntPtr SelectObject(IntPtr hdc, IntPtr obj);
    [System.Runtime.InteropServices.DllImport("gdi32.dll")] private static extern bool BitBlt(IntPtr dst, int x, int y, int w, int h, IntPtr src, int sx, int sy, uint rop);
    [System.Runtime.InteropServices.DllImport("gdi32.dll")] private static extern bool DeleteDC(IntPtr hdc);

    private static void LogMemory(string when)
    {
        GC.Collect();
        GC.WaitForPendingFinalizers();
        var p = System.Diagnostics.Process.GetCurrentProcess();
        Log.Info($"SELFTEST memory {when}: workingSet={p.WorkingSet64 / 1048576} MB, private={p.PrivateMemorySize64 / 1048576} MB, managedHeap={GC.GetTotalMemory(false) / 1048576} MB, gcCommitted={GC.GetGCMemoryInfo().TotalCommittedBytes / 1048576} MB, loh={GC.GetGCMemoryInfo().GenerationInfo[3].SizeAfterBytes / 1048576} MB");
    }

    private static void Shot(string dir, string name)
    {
        try
        {
            var m = Monitors.Primary().Bounds;
            var screen = ShellApi.GetDC(IntPtr.Zero);
            var mem = CreateCompatibleDC(screen);
            var bmp = CreateCompatibleBitmap(screen, m.Width, m.Height);
            var old = SelectObject(mem, bmp);
            BitBlt(mem, 0, 0, m.Width, m.Height, screen, m.Left, m.Top, 0x00CC0020 | 0x40000000 /* SRCCOPY | CAPTUREBLT */);
            SelectObject(mem, old);
            DeleteDC(mem);
            ShellApi.ReleaseDC(IntPtr.Zero, screen);
            var src = Apps.IconService.HBitmapToSource(bmp);
            ShellApi.DeleteObject(bmp);
            if (src == null) return;
            var enc = new System.Windows.Media.Imaging.PngBitmapEncoder();
            enc.Frames.Add(System.Windows.Media.Imaging.BitmapFrame.Create(src));
            using var fs = File.Create(Path.Combine(dir, name + ".png"));
            enc.Save(fs);
        }
        catch (Exception ex) { Log.Warn($"SELFTEST screenshot {name} failed: {ex.Message}"); }
    }
}
