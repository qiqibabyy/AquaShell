using System.Windows;
using System.Windows.Media;
using System.Windows.Media.Imaging;

namespace AquaShell.UI.Dock;

/// <summary>Self-drawn icons for AquaShell's own Dock items (no Apple artwork, PRD 5.1).</summary>
public static class InternalIcons
{
    private static ImageSource? _launchpad, _settings, _trashEmpty, _trashFull, _logo;

    private static RectangleGeometry Squircle => new(new Rect(4, 4, 248, 248), 58, 58);

    private static DrawingImage Freeze(DrawingGroup g)
    {
        var img = new DrawingImage(g);
        img.Freeze();
        return img;
    }

    public static ImageSource Launchpad => _launchpad ??= BuildLaunchpad();
    public static ImageSource Settings => _settings ??= BuildSettings();
    public static ImageSource Trash(bool full) => full ? _trashFull ??= BuildTrash(true) : _trashEmpty ??= BuildTrash(false);

    public static ImageSource Logo => _logo ??= LoadLogo();

    private static ImageSource LoadLogo()
    {
        var b = new BitmapImage(new Uri("pack://application:,,,/AquaShell;component/Assets/AquaShell.png"));
        b.Freeze();
        return b;
    }

    private static DrawingImage BuildLaunchpad()
    {
        var g = new DrawingGroup();
        var bg = new LinearGradientBrush(Color.FromRgb(0x8E, 0x9A, 0xAF), Color.FromRgb(0x4A, 0x55, 0x68), 90);
        g.Children.Add(new GeometryDrawing(bg, null, Squircle));
        var colors = new[]
        {
            Color.FromRgb(0xFF, 0x5F, 0x57), Color.FromRgb(0xFF, 0xBD, 0x2E), Color.FromRgb(0x28, 0xC8, 0x40),
            Color.FromRgb(0x34, 0xC7, 0xFF), Color.FromRgb(0x5E, 0x5C, 0xE6), Color.FromRgb(0xFF, 0x37, 0x8F),
            Color.FromRgb(0xFF, 0x9F, 0x0A), Color.FromRgb(0x30, 0xD1, 0x58), Color.FromRgb(0x0A, 0x84, 0xFF),
        };
        for (int r = 0; r < 3; r++)
        for (int c = 0; c < 3; c++)
        {
            var rect = new RectangleGeometry(new Rect(52 + c * 56, 52 + r * 56, 40, 40), 11, 11);
            g.Children.Add(new GeometryDrawing(new SolidColorBrush(colors[r * 3 + c]), null, rect));
        }
        return Freeze(g);
    }

    private static DrawingImage BuildSettings()
    {
        var g = new DrawingGroup();
        var bg = new LinearGradientBrush(Color.FromRgb(0xC9, 0xCD, 0xD3), Color.FromRgb(0x7D, 0x83, 0x8C), 90);
        g.Children.Add(new GeometryDrawing(bg, null, Squircle));
        // Gear: 10 teeth around a ring.
        var gear = new GeometryGroup { FillRule = FillRule.Nonzero };
        for (int i = 0; i < 10; i++)
        {
            var tooth = new RectangleGeometry(new Rect(116, 34, 24, 44), 6, 6) { Transform = new RotateTransform(i * 36, 128, 128) };
            gear.Children.Add(tooth);
        }
        gear.Children.Add(new EllipseGeometry(new Point(128, 128), 72, 72));
        var ring = new CombinedGeometry(GeometryCombineMode.Exclude, gear, new EllipseGeometry(new Point(128, 128), 34, 34));
        g.Children.Add(new GeometryDrawing(new SolidColorBrush(Color.FromRgb(0x3A, 0x3F, 0x47)), null, ring));
        g.Children.Add(new GeometryDrawing(new SolidColorBrush(Color.FromRgb(0xE4, 0xE7, 0xEB)), null, new EllipseGeometry(new Point(128, 128), 18, 18)));
        return Freeze(g);
    }

    private static DrawingImage BuildTrash(bool full)
    {
        var g = new DrawingGroup();
        g.Children.Add(new GeometryDrawing(Brushes.Transparent, null, new RectangleGeometry(new Rect(0, 0, 256, 256))));
        var body = Geometry.Parse("M 60,70 L 196,70 L 182,232 Q 180,244 168,244 L 88,244 Q 76,244 74,232 Z");
        var glass = new LinearGradientBrush(Color.FromArgb(0xE6, 0xF2, 0xF4, 0xF7), Color.FromArgb(0xE6, 0xB8, 0xBE, 0xC8), 90);
        g.Children.Add(new GeometryDrawing(glass, new Pen(new SolidColorBrush(Color.FromArgb(0x80, 0x60, 0x66, 0x70)), 3), body));
        var ribs = new Pen(new SolidColorBrush(Color.FromArgb(0x70, 0x60, 0x66, 0x70)), 4);
        for (int i = 0; i < 5; i++)
        {
            double x = 92 + i * 18;
            g.Children.Add(new GeometryDrawing(null, ribs, new LineGeometry(new Point(x, 92), new Point(x - (x - 128) * 0.08, 226))));
        }
        if (full)
        {
            var paper = new SolidColorBrush(Color.FromRgb(0xFA, 0xFA, 0xFA));
            var pen = new Pen(new SolidColorBrush(Color.FromArgb(0x90, 0x70, 0x70, 0x70)), 2);
            g.Children.Add(new GeometryDrawing(paper, pen, Geometry.Parse("M 78,72 L 120,30 L 150,64 L 130,72 Z")));
            g.Children.Add(new GeometryDrawing(paper, pen, Geometry.Parse("M 120,72 L 170,40 L 188,72 Z")));
        }
        g.Children.Add(new GeometryDrawing(new SolidColorBrush(Color.FromRgb(0x9A, 0xA1, 0xAB)), null, new RectangleGeometry(new Rect(52, 62, 152, 14), 7, 7)));
        return Freeze(g);
    }
}
