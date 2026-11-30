using System.Windows;
using System.Windows.Media;
using System.Windows.Media.Animation;
using AquaShell.Native;
using AquaShell.SystemStatus;
using Microsoft.Win32;

namespace AquaShell.UI;

/// <summary>Light / dark switching shared by every shell window (PRD B6) plus animation timing (PRD 5.4).</summary>
public static class ThemeManager
{
    private static readonly Uri DarkUri = new("pack://application:,,,/AquaShell;component/UI/Themes/Dark.xaml");
    private static readonly Uri LightUri = new("pack://application:,,,/AquaShell;component/UI/Themes/Light.xaml");
    private static ResourceDictionary? _current;
    private static string _setting = "system";

    public static bool IsDark { get; private set; }
    public static event Action? Changed;

    /// <summary>When false every animation duration becomes zero.</summary>
    public static bool AnimationsEnabled { get; set; } = true;

    /// <summary>Standard macOS-like ease from PRD 5.4.</summary>
    public static readonly IEasingFunction Ease = new BezierEase(0.22, 1, 0.36, 1);

    public static void Initialize(string setting)
    {
        SystemEvents.UserPreferenceChanged += (_, e) =>
        {
            if (e.Category is UserPreferenceCategory.General or UserPreferenceCategory.Color or UserPreferenceCategory.VisualStyle)
                Application.Current?.Dispatcher.BeginInvoke(() => Apply(_setting));
        };
        Apply(setting);
    }

    public static void Apply(string setting)
    {
        _setting = setting;
        bool dark = setting switch
        {
            "dark" => true,
            "light" => false,
            _ => SystemTheme.AppsUseDarkMode(),
        };
        var dict = new ResourceDictionary { Source = dark ? DarkUri : LightUri };
        var merged = Application.Current.Resources.MergedDictionaries;
        if (_current != null) merged.Remove(_current);
        merged.Add(dict);
        _current = dict;
        IsDark = dark;
        Changed?.Invoke();
    }

    public static Color Tint(string key) =>
        Application.Current.TryFindResource(key) is Color c ? c : Color.FromArgb(0xB8, 0x1E, 0x1E, 0x1E);

    public static Duration Ms(double ms) =>
        new(TimeSpan.FromMilliseconds(AnimationsEnabled && User32.ClientAreaAnimationEnabled() ? ms : 0));
}

/// <summary>cubic-bezier(x1, y1, x2, y2) as a WPF easing function.</summary>
public sealed class BezierEase : IEasingFunction
{
    private readonly double _x1, _y1, _x2, _y2;
    public BezierEase(double x1, double y1, double x2, double y2) { _x1 = x1; _y1 = y1; _x2 = x2; _y2 = y2; }

    public double Ease(double t)
    {
        if (t <= 0) return 0;
        if (t >= 1) return 1;
        // Solve x(u) = t with Newton iterations, then return y(u).
        double u = t;
        for (int i = 0; i < 8; i++)
        {
            double x = Bez(u, _x1, _x2) - t;
            double dx = DBez(u, _x1, _x2);
            if (Math.Abs(x) < 1e-5 || Math.Abs(dx) < 1e-6) break;
            u -= x / dx;
        }
        return Bez(Math.Clamp(u, 0, 1), _y1, _y2);
    }

    private static double Bez(double u, double p1, double p2) => 3 * (1 - u) * (1 - u) * u * p1 + 3 * (1 - u) * u * u * p2 + u * u * u;
    private static double DBez(double u, double p1, double p2) => 3 * (1 - u) * (1 - u) * p1 + 6 * (1 - u) * u * (p2 - p1) + 3 * u * u * (1 - p2);
}
