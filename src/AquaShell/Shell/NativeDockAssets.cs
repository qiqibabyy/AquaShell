using System.IO;
using System.Windows;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using AquaShell.UI.Dock;

namespace AquaShell.Shell;

internal static class NativeDockAssets
{
    internal static void Export(string directory)
    {
        Directory.CreateDirectory(directory);
        Write(directory, "launchpad.png", InternalIcons.Launchpad);
        Write(directory, "settings.png", InternalIcons.Settings);
        Write(directory, "trash-empty.png", InternalIcons.Trash(false));
        Write(directory, "trash-full.png", InternalIcons.Trash(true));
        WriteMenuArt(directory, false);
        WriteMenuArt(directory, true);
    }

    private static void WriteMenuArt(string directory, bool dark)
    {
        var ink = new SolidColorBrush(dark ? Color.FromRgb(238, 238, 240) : Color.FromRgb(30, 30, 32));
        var fill = new SolidColorBrush(dark ? Color.FromRgb(44, 44, 46) : Color.FromRgb(237, 237, 239));
        var pen = new Pen(fill, 1.1) { StartLineCap = PenLineCap.Round, EndLineCap = PenLineCap.Round };
        var logo = new DrawingGroup();
        logo.Children.Add(new GeometryDrawing(Brushes.Transparent, null, new RectangleGeometry(new Rect(0, 0, 16, 16))));
        logo.Children.Add(new GeometryDrawing(ink, null, (Geometry)Application.Current.FindResource("LogoGeometry")));
        logo.Children.Add(new GeometryDrawing(null, pen, (Geometry)Application.Current.FindResource("LogoWaveGeometry")));

        var controls = new DrawingGroup();
        controls.Children.Add(new GeometryDrawing(Brushes.Transparent, null, new RectangleGeometry(new Rect(0, 0, 16, 18))));
        controls.Children.Add(new GeometryDrawing(null, new Pen(ink, 1.4), (Geometry)Application.Current.FindResource("ToggleGeometry")));
        controls.Children.Add(new GeometryDrawing(ink, null, new EllipseGeometry(new Point(12, 5), 2.5, 2.5)));
        controls.Children.Add(new GeometryDrawing(ink, null, new EllipseGeometry(new Point(4, 13), 2.5, 2.5)));
        string variant = dark ? "dark" : "light";
        Write(directory, $"menu-logo-{variant}.png", new DrawingImage(logo));
        Write(directory, $"menu-controls-{variant}.png", new DrawingImage(controls));
    }

    private static void Write(string directory, string name, ImageSource image)
    {
        const int size = 256;
        var visual = new DrawingVisual();
        using (var drawing = visual.RenderOpen())
            drawing.DrawImage(image, new Rect(0, 0, size, size));

        var bitmap = new RenderTargetBitmap(size, size, 96, 96, PixelFormats.Pbgra32);
        bitmap.Render(visual);
        var png = new PngBitmapEncoder();
        png.Frames.Add(BitmapFrame.Create(bitmap));
        using var file = File.Create(Path.Combine(directory, name));
        png.Save(file);
    }
}
