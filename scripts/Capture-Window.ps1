param([Parameter(Mandatory)][IntPtr] $Hwnd, [Parameter(Mandatory)][string] $Out, [double] $Scale = 0.6)
Add-Type -AssemblyName System.Drawing
Add-Type @"
using System; using System.Runtime.InteropServices;
public class AsCap { [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr hdc, uint f);
[DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
[DllImport("user32.dll")] public static extern bool SetProcessDpiAwarenessContext(IntPtr v);
public struct RECT { public int L,T,R,B; } }
"@
[void][AsCap]::SetProcessDpiAwarenessContext([IntPtr]-4)
$r = New-Object AsCap+RECT
[void][AsCap]::GetWindowRect($Hwnd, [ref]$r)
$w = $r.R - $r.L; $h = $r.B - $r.T
$bmp = New-Object Drawing.Bitmap $w, $h
$g = [Drawing.Graphics]::FromImage($bmp); $dc = $g.GetHdc()
[void][AsCap]::PrintWindow($Hwnd, $dc, 2)
$g.ReleaseHdc($dc); $g.Dispose()
$sm = New-Object Drawing.Bitmap ([int]($w * $Scale)), ([int]($h * $Scale))
$g2 = [Drawing.Graphics]::FromImage($sm); $g2.InterpolationMode = 'HighQualityBicubic'
$g2.DrawImage($bmp, 0, 0, $sm.Width, $sm.Height); $g2.Dispose()
$sm.Save($Out, [Drawing.Imaging.ImageFormat]::Png); $sm.Dispose(); $bmp.Dispose()
"$Out ($w x $h)"
