using System.Collections.Concurrent;
using System.ComponentModel;
using System.IO;
using System.Security.Cryptography;
using System.Text;
using System.Windows;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using System.Windows.Threading;
using AquaShell.Core;
using AquaShell.Native;

namespace AquaShell.Apps;

/// <summary>A bindable icon whose image arrives asynchronously.</summary>
public sealed class IconRef : INotifyPropertyChanged
{
    private ImageSource? _image;
    public ImageSource? Image
    {
        get => _image;
        internal set { _image = value; PropertyChanged?.Invoke(this, new PropertyChangedEventArgs(nameof(Image))); }
    }
    public event PropertyChangedEventHandler? PropertyChanged;
}

/// <summary>
/// Extracts high-resolution icons with IShellItemImageFactory (PRD A11) on one background STA
/// thread and caches them as PNG under %LOCALAPPDATA%\AquaShell\icon-cache. Every HBITMAP is
/// released right after conversion (PRD 11.5). Disk cache is capped at 512 files.
/// </summary>
public sealed class IconService : IDisposable
{
    private const int MaxDiskFiles = 512;
    private static readonly TimeSpan DiskTtl = TimeSpan.FromDays(7);

    private readonly Dispatcher _ui;
    private readonly ConcurrentDictionary<string, IconRef> _refs = new();
    private readonly BlockingCollection<(string Source, int Size, IconRef Ref)> _queue = new();
    private readonly Thread _worker;

    public IconService(Dispatcher ui)
    {
        _ui = ui;
        _worker = new Thread(Work) { IsBackground = true, Name = "IconWorker", Priority = ThreadPriority.BelowNormal };
        _worker.SetApartmentState(ApartmentState.STA);
        _worker.Start();
        ThreadPool.QueueUserWorkItem(_ => PruneDisk());
    }

    /// <summary>Get (or start loading) the icon for a shell parsing name / file path at a pixel size.</summary>
    public IconRef Get(string source, int size)
    {
        var key = size + "|" + source.ToLowerInvariant();
        return _refs.GetOrAdd(key, _ =>
        {
            var r = new IconRef();
            _queue.Add((source, size, r));
            return r;
        });
    }

    /// <summary>Synchronous variant for an already-loaded icon; null if not ready yet.</summary>
    public ImageSource? Peek(string source, int size) =>
        _refs.TryGetValue(size + "|" + source.ToLowerInvariant(), out var r) ? r.Image : null;

    private static string DiskPath(string source, int size)
    {
        var hash = Convert.ToHexString(SHA1.HashData(Encoding.UTF8.GetBytes(source.ToLowerInvariant() + "|" + size)));
        return Path.Combine(Paths.IconCacheDir, hash[..24] + ".png");
    }

    private void Work()
    {
        foreach (var (source, size, iconRef) in _queue.GetConsumingEnumerable())
        {
            try
            {
                var img = LoadFromDisk(source, size) ?? Extract(source, size);
                if (img != null) _ui.BeginInvoke(() => iconRef.Image = img);
            }
            catch (Exception ex)
            {
                Log.Warn($"Icon failed for {source}: {ex.Message}");
            }
        }
    }

    private static BitmapSource? LoadFromDisk(string source, int size)
    {
        var path = DiskPath(source, size);
        if (!File.Exists(path) || DateTime.Now - File.GetLastWriteTime(path) > DiskTtl) return null;
        try
        {
            var bmp = new BitmapImage();
            bmp.BeginInit();
            bmp.CacheOption = BitmapCacheOption.OnLoad;
            bmp.UriSource = new Uri(path);
            bmp.EndInit();
            bmp.Freeze();
            return bmp;
        }
        catch { return null; }
    }

    private static BitmapSource? Extract(string source, int size)
    {
        object? obj = null;
        IntPtr hbmp = IntPtr.Zero;
        try
        {
            ShellApi.SHCreateItemFromParsingName(source, IntPtr.Zero, typeof(IShellItemImageFactory).GUID, out obj);
            var factory = (IShellItemImageFactory)obj;
            if (factory.GetImage(new SIZE(size, size), SIIGBF.BiggerSizeOk | SIIGBF.IconOnly, out hbmp) != 0 || hbmp == IntPtr.Zero)
                return null;
            var bmp = HBitmapToSource(hbmp);
            if (bmp == null) return null;
            Save(bmp, DiskPath(source, size));
            return bmp;
        }
        catch
        {
            return null;
        }
        finally
        {
            if (hbmp != IntPtr.Zero) ShellApi.DeleteObject(hbmp);
            Native.ComHelper.Release(obj);
        }
    }

    /// <summary>Copies a 32bpp HBITMAP into a frozen BitmapSource, keeping alpha.</summary>
    internal static BitmapSource? HBitmapToSource(IntPtr hbmp)
    {
        if (ShellApi.GetObjectW(hbmp, System.Runtime.InteropServices.Marshal.SizeOf<BITMAP>(), out var bm) == 0) return null;
        int w = bm.bmWidth, h = Math.Abs(bm.bmHeight);
        if (w <= 0 || h <= 0) return null;
        var bi = new BITMAPINFOHEADER
        {
            biSize = System.Runtime.InteropServices.Marshal.SizeOf<BITMAPINFOHEADER>(),
            biWidth = w,
            biHeight = -h, // top-down
            biPlanes = 1,
            biBitCount = 32,
        };
        var bits = new byte[w * h * 4];
        var hdc = ShellApi.GetDC(IntPtr.Zero);
        try
        {
            if (ShellApi.GetDIBits(hdc, hbmp, 0, (uint)h, bits, ref bi, 0) == 0) return null;
        }
        finally { ShellApi.ReleaseDC(IntPtr.Zero, hdc); }

        bool anyAlpha = false, straight = false;
        for (int i = 0; i < bits.Length; i += 4)
        {
            byte a = bits[i + 3];
            if (a != 0) anyAlpha = true;
            if (bits[i] > a || bits[i + 1] > a || bits[i + 2] > a) straight = true;
        }
        if (!anyAlpha)
        {
            // Legacy icon without an alpha channel: treat as opaque.
            for (int i = 3; i < bits.Length; i += 4) bits[i] = 255;
        }
        var format = !anyAlpha || straight ? PixelFormats.Bgra32 : PixelFormats.Pbgra32;
        var src = BitmapSource.Create(w, h, 96, 96, format, null, bits, w * 4);
        src.Freeze();
        return src;
    }

    private static void Save(BitmapSource bmp, string path)
    {
        try
        {
            var enc = new PngBitmapEncoder();
            enc.Frames.Add(BitmapFrame.Create(bmp));
            using var fs = File.Create(path);
            enc.Save(fs);
        }
        catch { /* cache is optional */ }
    }

    private static void PruneDisk()
    {
        try
        {
            var files = new DirectoryInfo(Paths.IconCacheDir).GetFiles("*.png").OrderByDescending(f => f.LastWriteTime).ToList();
            foreach (var f in files.Skip(MaxDiskFiles)) f.Delete();
        }
        catch { /* ignore */ }
    }

    /// <summary>Drop cached icons of one size (e.g. Launchpad's after it is released); they reload from disk on demand.</summary>
    public void Release(int size)
    {
        var prefix = size + "|";
        foreach (var key in _refs.Keys.Where(k => k.StartsWith(prefix, StringComparison.Ordinal)).ToList()) _refs.TryRemove(key, out _);
    }

    public void Dispose() => _queue.CompleteAdding();
}
