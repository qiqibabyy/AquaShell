using System.Text.Json.Serialization;

namespace AquaShell.Core;

/// <summary>Shape of config.json (PRD section 7). Unknown fields are ignored on read.</summary>
public sealed class AppConfig
{
    public const int CurrentSchemaVersion = 1;

    public int SchemaVersion { get; set; } = CurrentSchemaVersion;
    public GeneralConfig General { get; set; } = new();
    public DockConfig Dock { get; set; } = new();
    public MenuBarConfig MenuBar { get; set; } = new();
    public LaunchpadConfig Launchpad { get; set; } = new();
    public SpotlightConfig Spotlight { get; set; } = new();
    public RecentConfig Recent { get; set; } = new();

    /// <summary>Clamps every value into the range the PRD allows so a hand-edited file cannot break the UI.</summary>
    public void Normalize()
    {
        General ??= new();
        Dock ??= new();
        MenuBar ??= new();
        Launchpad ??= new();
        Spotlight ??= new();
        Recent ??= new();
        Dock.Pinned ??= new();
        Dock.Pinned.RemoveAll(p => p == null || string.IsNullOrWhiteSpace(p.Id));
        Recent.AppIds ??= new();
        Spotlight.Paths ??= new();
        MenuBar.Items ??= new();

        if (General.Theme is not ("system" or "light" or "dark")) General.Theme = "system";
        if (Dock.IconSize is not (36 or 48 or 64)) Dock.IconSize = 48;
        Dock.MagnificationMaxScale = Math.Clamp(Dock.MagnificationMaxScale, 1.4, 2.2);
        Dock.MagnificationRange = Math.Clamp(Dock.MagnificationRange, 1, 3);
        if (Dock.Monitor is not ("primary" or "cursor")) Dock.Monitor = "primary";
        MenuBar.Height = Math.Clamp(MenuBar.Height, 24, 32);
        if (string.IsNullOrWhiteSpace(MenuBar.ClockFormat)) MenuBar.ClockFormat = "ddd M月d日 HH:mm";
        Launchpad.Columns = Math.Clamp(Launchpad.Columns, 4, 10);
        Launchpad.Rows = Math.Clamp(Launchpad.Rows, 2, 8);
        if (Launchpad.ClickToOpen is not ("single" or "double")) Launchpad.ClickToOpen = "single";
        if (string.IsNullOrWhiteSpace(Launchpad.Hotkey)) Launchpad.Hotkey = "Ctrl+Alt+L";
        if (string.IsNullOrWhiteSpace(Spotlight.Hotkey)) Spotlight.Hotkey = "Alt+Space";
        Spotlight.SearchDepth = Math.Clamp(Spotlight.SearchDepth, 1, 8);
        Spotlight.MaxIndexEntries = Math.Clamp(Spotlight.MaxIndexEntries, 1000, 500000);
        if (Recent.AppIds.Count > 20) Recent.AppIds = Recent.AppIds.Take(20).ToList();
        SchemaVersion = CurrentSchemaVersion;
    }

    public static AppConfig CreateDefault()
    {
        var c = new AppConfig();
        c.Dock.Pinned = DefaultPins();
        c.MenuBar.Items = new() { "focus", "volume", "network", "battery", "clock" };
        c.Spotlight.Paths = new() { "Desktop", "Documents", "Downloads", "Pictures" };
        return c;
    }

    public static List<PinnedApp> DefaultPins() => new()
    {
        new() { Id = "app.launchpad", Name = "启动台", Kind = "internal", Target = "launchpad", IconCacheKey = "internal.launchpad" },
        new() { Id = "app.explorer", Name = "文件资源管理器", Kind = "shell", Target = "explorer.exe", AppUserModelId = "Microsoft.Windows.Explorer", IconCacheKey = "explorer.exe" },
        new() { Id = "app.settings", Name = "AquaShell 设置", Kind = "internal", Target = "settings", IconCacheKey = "internal.settings" },
    };
}

public sealed class GeneralConfig
{
    public string Language { get; set; } = "zh-CN";
    public string Theme { get; set; } = "system";
    public bool StartOnBoot { get; set; }
    public bool HideSystemTaskbar { get; set; } = true;
    public bool RestoreTaskbarOnExit { get; set; } = true;
    public bool DisableAnimations { get; set; }
    public bool FirstRunCompleted { get; set; }
}

public sealed class DockConfig
{
    public int IconSize { get; set; } = 48;
    public bool MagnificationEnabled { get; set; } = true;
    public double MagnificationMaxScale { get; set; } = 1.8;
    public int MagnificationRange { get; set; } = 2;
    public bool AutoHide { get; set; }
    public string Position { get; set; } = "bottom";
    public string Monitor { get; set; } = "primary";
    public bool ShowRunningIndicator { get; set; } = true;
    public bool ShowRecycleBin { get; set; } = true;
    public bool ShowUnpinnedRunningApps { get; set; } = true;
    public bool ClickMinimizesIfFrontmost { get; set; }
    public List<PinnedApp> Pinned { get; set; } = new();
}

public sealed class PinnedApp
{
    public string Id { get; set; } = "";
    public string Name { get; set; } = "";
    /// <summary>exe | lnk | uwp | shell | internal</summary>
    public string Kind { get; set; } = "exe";
    public string Target { get; set; } = "";
    public string Args { get; set; } = "";
    public string WorkingDirectory { get; set; } = "";
    public string AppUserModelId { get; set; } = "";
    public string IconCacheKey { get; set; } = "";
    public bool ShowInLaunchpad { get; set; } = true;

    /// <summary>Set at runtime when the target no longer exists (shown in red in settings).</summary>
    [JsonIgnore] public bool IsBroken { get; set; }

    public PinnedApp Clone() => (PinnedApp)MemberwiseClone();
}

public sealed class MenuBarConfig
{
    public bool Enabled { get; set; } = true;
    public int Height { get; set; } = 28;
    public string Monitor { get; set; } = "primary";
    public string ClockFormat { get; set; } = "ddd M月d日 HH:mm";
    public bool ShowSeconds { get; set; }
    public List<string> Items { get; set; } = new() { "focus", "volume", "network", "battery", "clock" };
}

public sealed class LaunchpadConfig
{
    public int Columns { get; set; } = 7;
    public int Rows { get; set; } = 5;
    public string OpenWith { get; set; } = "hotkey-or-dock";
    public string Hotkey { get; set; } = "Ctrl+Alt+L";
    public string ClickToOpen { get; set; } = "single";
    public bool ShowAllShortcuts { get; set; }
}

public sealed class SpotlightConfig
{
    public string Hotkey { get; set; } = "Alt+Space";
    public bool SearchFiles { get; set; } = true;
    public int SearchDepth { get; set; } = 4;
    public int MaxIndexEntries { get; set; } = 80000;
    public List<string> Paths { get; set; } = new() { "Desktop", "Documents", "Downloads", "Pictures" };
    public bool EnableCalculator { get; set; } = true;
    public bool DisableInFullscreen { get; set; }
}

public sealed class RecentConfig
{
    public List<string> AppIds { get; set; } = new();
}
