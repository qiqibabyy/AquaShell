using System.Windows.Input;
using System.Windows.Interop;
using AquaShell.Core;
using AquaShell.Native;

namespace AquaShell.Shell;

/// <summary>
/// Global hotkeys via RegisterHotKey on a message-only window owned by the UI thread (PRD D1).
/// Every registration is undone in <see cref="Dispose"/> (PRD D-AC6).
/// </summary>
public sealed class HotkeyManager : IDisposable
{
    private readonly HwndSource _source;
    private readonly Dictionary<int, Action> _actions = new();
    private readonly Dictionary<string, int> _ids = new();
    private int _nextId = 0xA000;

    public HotkeyManager()
    {
        var p = new HwndSourceParameters("AquaShell.Hotkeys") { ParentWindow = User32.HWND_MESSAGE, Width = 0, Height = 0, WindowStyle = 0 };
        _source = new HwndSource(p);
        _source.AddHook(WndProc);
    }

    /// <summary>Parse "Ctrl+Alt+L" style text. Returns false for anything we cannot register.</summary>
    public static bool TryParse(string text, out uint modifiers, out uint vk)
    {
        modifiers = 0;
        vk = 0;
        if (string.IsNullOrWhiteSpace(text)) return false;
        foreach (var raw in text.Split('+', StringSplitOptions.RemoveEmptyEntries | StringSplitOptions.TrimEntries))
        {
            switch (raw.ToLowerInvariant())
            {
                case "ctrl": case "control": modifiers |= User32.MOD_CONTROL; break;
                case "alt": modifiers |= User32.MOD_ALT; break;
                case "shift": modifiers |= User32.MOD_SHIFT; break;
                case "win": case "windows": modifiers |= User32.MOD_WIN; break;
                default:
                    var keyName = raw.Length == 1 && char.IsDigit(raw[0]) ? "D" + raw : raw;
                    if (!Enum.TryParse<Key>(keyName, true, out var key)) return false;
                    vk = (uint)KeyInterop.VirtualKeyFromKey(key);
                    break;
            }
        }
        return vk != 0 && modifiers != 0;
    }

    /// <summary>Register a hotkey under a logical name, replacing any previous binding for that name.</summary>
    public bool Register(string name, string combo, Action action)
    {
        Unregister(name);
        if (!TryParse(combo, out var mods, out var vk))
        {
            Log.Warn($"Hotkey '{combo}' for {name} is not valid");
            return false;
        }
        int id = _nextId++;
        if (!User32.RegisterHotKey(_source.Handle, id, mods | User32.MOD_NOREPEAT, vk))
        {
            Log.Warn($"RegisterHotKey failed for {name} = {combo} (already used by another program?)");
            return false;
        }
        _ids[name] = id;
        _actions[id] = action;
        Log.Info($"Hotkey {name} = {combo}");
        return true;
    }

    /// <summary>Try the preferred combo, then each fallback in turn (PRD D1). Returns the combo that worked, or null.</summary>
    public string? RegisterWithFallback(string name, string preferred, IEnumerable<string> fallbacks, Action action)
    {
        if (Register(name, preferred, action)) return preferred;
        foreach (var f in fallbacks)
        {
            if (!string.Equals(f, preferred, StringComparison.OrdinalIgnoreCase) && Register(name, f, action)) return f;
        }
        return null;
    }

    public void Unregister(string name)
    {
        if (_ids.Remove(name, out var id))
        {
            User32.UnregisterHotKey(_source.Handle, id);
            _actions.Remove(id);
        }
    }

    private IntPtr WndProc(IntPtr hwnd, int msg, IntPtr wParam, IntPtr lParam, ref bool handled)
    {
        if (msg == User32.WM_HOTKEY && _actions.TryGetValue(wParam.ToInt32(), out var action))
        {
            handled = true;
            try { action(); }
            catch (Exception ex) { Log.Error("Hotkey handler failed", ex); }
        }
        return IntPtr.Zero;
    }

    public void Dispose()
    {
        foreach (var name in _ids.Keys.ToList()) Unregister(name);
        _source.RemoveHook(WndProc);
        _source.Dispose();
    }
}
