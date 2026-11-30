using System.IO;
using AquaShell.Apps;
using AquaShell.Core;
using AquaShell.Search;
using AquaShell.Shell;
using AquaShell.UI.Dock;

namespace AquaShell.Tests;

public sealed class ConfigServiceTests : IDisposable
{
    private readonly string _dir = Path.Combine(Path.GetTempPath(), "aquashell-tests-" + Guid.NewGuid().ToString("N"));

    public ConfigServiceTests()
    {
        Directory.CreateDirectory(_dir);
        Paths.OverrideRoot = _dir;
    }

    private string File_ => Path.Combine(_dir, "config.json");

    [Fact]
    public void FreshStartWritesDefaults()
    {
        var svc = new ConfigService(File_);
        var cfg = svc.Load();
        Assert.True(svc.WasCreatedFresh);
        Assert.True(File.Exists(File_));
        Assert.Equal("Alt+Space", cfg.Spotlight.Hotkey);
        Assert.Equal(48, cfg.Dock.IconSize);
        Assert.Contains(cfg.Dock.Pinned, p => p.Id == "app.launchpad");
        Assert.Contains("clock", cfg.MenuBar.Items);
    }

    [Fact]
    public void CorruptFileIsBackedUpAndDefaultsUsed() // E-AC3
    {
        File.WriteAllText(File_, "{ this is not json");
        var svc = new ConfigService(File_);
        var cfg = svc.Load();
        Assert.NotNull(svc.RecoveredBackupPath);
        Assert.True(File.Exists(svc.RecoveredBackupPath));
        Assert.Equal("{ this is not json", File.ReadAllText(svc.RecoveredBackupPath!));
        Assert.Equal(1, cfg.SchemaVersion);
        // The rewritten config is valid again.
        Assert.False(new ConfigService(File_).Load() is null);
    }

    [Fact]
    public void UnknownFieldsAreIgnoredAndValuesClamped()
    {
        File.WriteAllText(File_, """
        { "schemaVersion": 1, "futureThing": { "x": 1 },
          "dock": { "iconSize": 50, "magnificationMaxScale": 9, "magnificationRange": 0, "pinned": [ { "id": "a", "name": "A", "kind": "exe", "target": "C:\\a.exe", "extra": true } ] },
          "menuBar": { "height": 100 } }
        """);
        var cfg = new ConfigService(File_).Load();
        Assert.Equal(48, cfg.Dock.IconSize);
        Assert.Equal(2.2, cfg.Dock.MagnificationMaxScale);
        Assert.Equal(1, cfg.Dock.MagnificationRange);
        Assert.Equal(32, cfg.MenuBar.Height);
        Assert.Single(cfg.Dock.Pinned);
        Assert.Contains("battery", cfg.MenuBar.Items); // default kept when the key is absent
    }

    [Fact]
    public void PinOrderSurvivesSaveAndReload() // A-AC2 / A-AC6
    {
        var svc = new ConfigService(File_);
        svc.Load();
        svc.Update(c =>
        {
            c.Dock.Pinned = Enumerable.Range(1, 8).Select(i => new PinnedApp { Id = "p" + i, Name = "App " + i, Kind = "exe", Target = $"C:\\{i}.exe" }).ToList();
            var third = c.Dock.Pinned[2];
            c.Dock.Pinned.RemoveAt(2);
            c.Dock.Pinned.Insert(0, third);
        });
        var reloaded = new ConfigService(File_).Load();
        Assert.Equal(new[] { "p3", "p1", "p2", "p4", "p5", "p6", "p7", "p8" }, reloaded.Dock.Pinned.Select(p => p.Id));
        Assert.False(File.Exists(File_ + ".tmp"));
    }

    public void Dispose()
    {
        Paths.OverrideRoot = null;
        try { Directory.Delete(_dir, true); } catch { }
    }
}

public class ShellLogicTests
{
    [Theory]
    [InlineData("Alt+Space", true)]
    [InlineData("Ctrl+Alt+L", true)]
    [InlineData("Ctrl+Space", true)]
    [InlineData("Alt+Q", true)]
    [InlineData("Win+Shift+3", true)]
    [InlineData("Space", false)]
    [InlineData("Ctrl+", false)]
    [InlineData("Ctrl+NotAKey", false)]
    public void ParsesHotkeys(string text, bool ok) => Assert.Equal(ok, HotkeyManager.TryParse(text, out _, out _));

    [Fact]
    public void MagnificationCurve() // A5
    {
        Assert.Equal(1.8, DockWindow.MagnifyScale(0, 1.8, 2), 6);
        Assert.Equal(1.0, DockWindow.MagnifyScale(3, 1.8, 2), 6);
        Assert.Equal(1.0, DockWindow.MagnifyScale(10, 1.8, 2), 6);
        double prev = double.MaxValue;
        for (double d = 0; d <= 3; d += 0.1)
        {
            double s = DockWindow.MagnifyScale(d, 1.8, 2);
            Assert.True(s <= prev + 1e-9, "monotonic");
            Assert.InRange(s, 1.0, 1.8);
            prev = s;
        }
        Assert.True(DockWindow.MagnifyScale(1, 1.8, 2) > 1.4); // direct neighbours clearly grow
    }

    [Theory]
    [InlineData("Uninstall Foo", null, true)]
    [InlineData("卸载 某软件", null, true)]
    [InlineData("Foo Help", null, true)]
    [InlineData("Release Notes", null, true)]
    [InlineData("Manual", @"C:\x\manual.pdf", true)]
    [InlineData("Docs", @"C:\x\guide.chm", true)]
    [InlineData("Website", "https://example.com", true)]
    [InlineData("Notepad", @"C:\Windows\System32\notepad.exe", false)]
    [InlineData("记事本", null, false)]
    public void FiltersJunkShortcuts(string name, string? target, bool junk) => Assert.Equal(junk, AppScanner.IsJunk(name, target));

    [Fact]
    public void ResolvesKnownFolderPrefix()
    {
        var p = AppScanner.ResolveKnownFolderPath(@"{1AC14E77-02E7-4E5D-B744-2EB1AE5198B7}\notepad.exe");
        Assert.Equal(Path.Combine(Environment.SystemDirectory, "notepad.exe"), p, ignoreCase: true);
    }
}

public sealed class FileIndexTests : IDisposable
{
    private readonly string _root = Path.Combine(Path.GetTempPath(), "aquashell-idx-" + Guid.NewGuid().ToString("N"));

    [Fact]
    public void FindsFilesAndSkipsExcludedFolders() // D-AC4
    {
        Directory.CreateDirectory(Path.Combine(_root, "a", "b"));
        Directory.CreateDirectory(Path.Combine(_root, "node_modules"));
        File.WriteAllText(Path.Combine(_root, "a", "b", "zq7-unique-report.docx"), "x");
        File.WriteAllText(Path.Combine(_root, "node_modules", "zq7-unique-hidden.js"), "x");
        using var idx = new FileIndex(() => (new[] { _root }, 4, 1000, true));
        idx.Rebuild();
        var hits = idx.Query("zq7-unique", 10);
        Assert.Single(hits);
        Assert.EndsWith("zq7-unique-report.docx", hits[0].Path);
    }

    [Fact]
    public void RespectsDepthAndLimit()
    {
        var deep = Path.Combine(_root, "1", "2", "3", "4", "5");
        Directory.CreateDirectory(deep);
        File.WriteAllText(Path.Combine(deep, "deepfile-qq.txt"), "x");
        using var idx = new FileIndex(() => (new[] { _root }, 3, 1000, true));
        idx.Rebuild();
        Assert.Empty(idx.Query("deepfile-qq", 5));
    }

    public void Dispose()
    {
        try { Directory.Delete(_root, true); } catch { }
    }
}
