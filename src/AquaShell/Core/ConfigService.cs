using System.IO;
using System.Text.Json;
using System.Text.Json.Serialization;

namespace AquaShell.Core;

/// <summary>
/// Loads and saves config.json. Writes are atomic (tmp file + replace, PRD 7);
/// a corrupt file is backed up as .bak and defaults are used (PRD E-AC3).
/// </summary>
public sealed class ConfigService
{
    public static readonly JsonSerializerOptions JsonOptions = new()
    {
        PropertyNamingPolicy = JsonNamingPolicy.CamelCase,
        WriteIndented = true,
        ReadCommentHandling = JsonCommentHandling.Skip,
        AllowTrailingCommas = true,
        PropertyNameCaseInsensitive = true,
        DefaultIgnoreCondition = JsonIgnoreCondition.Never,
        Encoder = System.Text.Encodings.Web.JavaScriptEncoder.UnsafeRelaxedJsonEscaping,
    };

    private readonly string _path;
    private readonly object _gate = new();

    public ConfigService(string? path = null) => _path = path ?? Paths.ConfigFile;

    public AppConfig Current { get; private set; } = AppConfig.CreateDefault();

    /// <summary>True when no config file existed before this launch.</summary>
    public bool WasCreatedFresh { get; private set; }

    /// <summary>Set when the existing file could not be parsed and was backed up.</summary>
    public string? RecoveredBackupPath { get; private set; }

    public event Action<AppConfig>? Changed;

    public AppConfig Load()
    {
        lock (_gate)
        {
            if (!File.Exists(_path))
            {
                WasCreatedFresh = true;
                Current = AppConfig.CreateDefault();
                SaveLocked();
                return Current;
            }

            try
            {
                var json = File.ReadAllText(_path);
                var cfg = JsonSerializer.Deserialize<AppConfig>(json, JsonOptions)
                          ?? throw new JsonException("config.json is empty");
                Migrate(cfg);
                cfg.Normalize();
                Current = cfg;
            }
            catch (Exception ex)
            {
                Log.Error("config.json is unreadable, falling back to defaults", ex);
                RecoveredBackupPath = BackupCorruptFile();
                Current = AppConfig.CreateDefault();
                SaveLocked();
            }
            return Current;
        }
    }

    public void Save()
    {
        lock (_gate) SaveLocked();
        Changed?.Invoke(Current);
    }

    /// <summary>Apply a mutation, save, and notify listeners.</summary>
    public void Update(Action<AppConfig> mutate)
    {
        lock (_gate)
        {
            mutate(Current);
            Current.Normalize();
            SaveLocked();
        }
        Changed?.Invoke(Current);
    }

    private void SaveLocked()
    {
        try
        {
            Directory.CreateDirectory(Path.GetDirectoryName(_path)!);
            var tmp = _path + ".tmp";
            File.WriteAllText(tmp, JsonSerializer.Serialize(Current, JsonOptions));
            // File.Move with overwrite maps to MoveFileEx(MOVEFILE_REPLACE_EXISTING).
            File.Move(tmp, _path, overwrite: true);
        }
        catch (Exception ex)
        {
            Log.Error("Failed to save config.json", ex);
        }
    }

    private string? BackupCorruptFile()
    {
        try
        {
            var bak = _path + ".bak";
            if (File.Exists(bak)) bak = $"{_path}.{DateTime.Now:yyyyMMddHHmmss}.bak";
            File.Copy(_path, bak, overwrite: true);
            Log.Warn($"Corrupt config backed up to {bak}");
            return bak;
        }
        catch (Exception ex)
        {
            Log.Error("Could not back up corrupt config", ex);
            return null;
        }
    }

    /// <summary>Schema migrations. Version 1 is the first schema, so this only stamps the version.</summary>
    private static void Migrate(AppConfig cfg)
    {
        if (cfg.SchemaVersion < 1) cfg.SchemaVersion = 1;
    }
}
