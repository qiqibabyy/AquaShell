param(
    [string] $ZigPath,
    [string] $DotnetPath,
    [switch] $NativeOnly
)

$ErrorActionPreference = 'Stop'

if (!$ZigPath) {
    $command = Get-Command zig.exe -ErrorAction SilentlyContinue
    $ZigPath = if ($command) {
        $command.Source
    } else {
        Join-Path $env:LOCALAPPDATA 'AquaShellDev/toolchain/zig-x86_64-windows-0.15.2/zig.exe'
    }
}
if (!(Test-Path -LiteralPath $ZigPath -PathType Leaf)) {
    throw 'Pass the path to Zig with -ZigPath, or add zig.exe to PATH.'
}

$root = Split-Path -Parent $PSScriptRoot
$source = Join-Path $root 'src/AquaShell.NativePreview/main.c'
$dockView = Join-Path $root 'src/AquaShell.NativePreview/dock_view.c'
$desktop = Join-Path $root 'src/AquaShell.NativePreview/desktop.c'
$statusView = Join-Path $root 'src/AquaShell.NativePreview/menu_status.c'
$output = Join-Path $root 'dist/AquaShell-NativePreview'
$exe = Join-Path $output 'AquaShell-NativePreview.exe'
New-Item -ItemType Directory -Path $output -Force | Out-Null

$buildOptions = @('cc', '-target', 'x86_64-windows-gnu', '-std=c17', '-Wall', '-Wextra', '-Werror',
    '-Os', '-s', '-municode', '-Wl,--subsystem,windows', '-o', $exe, $source, $dockView, $desktop, $statusView,
    '-luser32', '-lgdi32', '-lshell32', '-ladvapi32', '-lgdiplus', '-lbcrypt', '-ldwmapi', '-lole32', '-luuid', '-lwlanapi')
& $ZigPath @buildOptions
if ($LASTEXITCODE -ne 0) { throw "Native preview build failed (exit $LASTEXITCODE)." }

if (!$NativeOnly) {
    if (!$DotnetPath) {
        $userSdk = Join-Path $env:USERPROFILE '.dotnet/dotnet.exe'
        $DotnetPath = if (Test-Path -LiteralPath $userSdk -PathType Leaf) {
            $userSdk
        } else {
            (Get-Command dotnet.exe -ErrorAction Stop).Source
        }
    }
    $project = Join-Path $root 'src/AquaShell/AquaShell.csproj'
    $panels = Join-Path $output 'panels'
    & $DotnetPath publish $project -c Release -r win-x64 --self-contained true -p:PublishSingleFile=true -p:IncludeNativeLibrariesForSelfExtract=true -p:EnableCompressionInSingleFile=true -p:DebugType=None -o $panels --nologo
    if ($LASTEXITCODE -ne 0) { throw "Launchpad build failed (exit $LASTEXITCODE)." }
    $assets = Join-Path $output 'assets'
    $exportArgs = @('--export-native-dock-icons', ('"{0}"' -f $assets))
    $render = Start-Process -FilePath (Join-Path $panels 'AquaShell.exe') -ArgumentList $exportArgs -WindowStyle Hidden -Wait -PassThru
    if ($render.ExitCode -ne 0) { throw "Dock icon export failed (exit $($render.ExitCode))." }
}

Get-Item -LiteralPath $exe
