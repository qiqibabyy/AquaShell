<#
.SYNOPSIS
    Build and package AquaShell native core into a portable Windows x64 ZIP archive.
.DESCRIPTION
    Builds AquaShell into an isolated temporary prefix so an already-running
    zig-out\bin\AquaShell.exe is never disrupted, verifies package size (< 10 MB),
    and writes both the portable ZIP and a SHA-256 checksum file to dist/.
#>
[CmdletBinding()]
param(
    [ValidateSet('Debug', 'ReleaseSafe', 'ReleaseFast', 'ReleaseSmall')]
    [string]$Optimize = 'ReleaseSafe',
    [string]$Version = '',
    [string]$OutDir = 'dist',
    [string]$ZigPath = '',
    [switch]$SkipTests
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
Set-Location $repoRoot

function Resolve-ZigExe([string]$explicitPath) {
    if ($explicitPath) {
        if (-not (Test-Path $explicitPath)) {
            throw "Specified -ZigPath not found: $explicitPath"
        }
        return (Resolve-Path $explicitPath).Path
    }
    $cmd = Get-Command zig.exe -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }

    $fallback = Join-Path $env:LOCALAPPDATA 'AquaShellDev\toolchain\zig-x86_64-windows-0.15.2\zig.exe'
    if (Test-Path $fallback) { return $fallback }

    throw 'zig.exe not found in PATH or default local toolchain. Pass -ZigPath explicitly.'
}

function Resolve-AppVersion([string]$explicitVersion) {
    if ($explicitVersion) { return $explicitVersion }
    $buildZig = Get-Content (Join-Path $repoRoot 'build.zig') -Raw
    if ($buildZig -match 'default_app_version\s*=\s*std\.SemanticVersion\{\s*\.major\s*=\s*(\d+),\s*\.minor\s*=\s*(\d+),\s*\.patch\s*=\s*(\d+)\s*\}') {
        return "$($Matches[1]).$($Matches[2]).$($Matches[3])"
    }
    return '0.1.0'
}

$zig = Resolve-ZigExe $ZigPath
$ver = Resolve-AppVersion $Version
Write-Host "[Package] Zig: $zig"
Write-Host "[Package] Version: $ver | Optimize: $Optimize"

if (-not $SkipTests) {
    Write-Host '[Package] Running unit tests...'
    & $zig build test "-Dversion=$ver" --summary all
    if ($LASTEXITCODE -ne 0) {
        throw "Unit tests failed with exit code $LASTEXITCODE"
    }
}

$stagePrefix = Join-Path $repoRoot ("zig-out-pkg-$PID")
$stageRoot = Join-Path $stagePrefix 'portable'
try {
    Write-Host "[Package] Building AquaShell ($Optimize)..."
    & $zig build "-Doptimize=$Optimize" "-Dversion=$ver" --prefix $stagePrefix --summary all
    if ($LASTEXITCODE -ne 0) {
        throw "Build failed with exit code $LASTEXITCODE"
    }

    $binDir = Join-Path $stagePrefix 'bin'
    $exePath = Join-Path $binDir 'AquaShell.exe'
    if (-not (Test-Path $exePath)) {
        throw "Expected executable not found: $exePath"
    }

    New-Item -ItemType Directory -Path $stageRoot -Force | Out-Null
    Copy-Item -Path (Join-Path $binDir 'AquaShell.exe') -Destination $stageRoot
    Copy-Item -Path (Join-Path $binDir 'AquaShell-Recover.bat') -Destination $stageRoot
    Copy-Item -Path (Join-Path $binDir 'assets') -Destination (Join-Path $stageRoot 'assets') -Recurse
    Copy-Item -Path (Join-Path $repoRoot 'LICENSE') -Destination $stageRoot
    Copy-Item -Path (Join-Path $repoRoot 'README.md') -Destination $stageRoot
    if (Test-Path (Join-Path $repoRoot 'licenses')) {
        Copy-Item -Path (Join-Path $repoRoot 'licenses') -Destination (Join-Path $stageRoot 'licenses') -Recurse
    }

    $outPath = if ([System.IO.Path]::IsPathRooted($OutDir)) { $OutDir } else { Join-Path $repoRoot $OutDir }
    New-Item -ItemType Directory -Path $outPath -Force | Out-Null

    $zipName = "AquaShell-v$ver-win64-portable.zip"
    $zipPath = Join-Path $outPath $zipName
    if (Test-Path $zipPath) { Remove-Item -LiteralPath $zipPath -Force }

    Compress-Archive -Path (Join-Path $stageRoot '*') -DestinationPath $zipPath -CompressionLevel Optimal

    $zipInfo = Get-Item -LiteralPath $zipPath
    $exeInfo = Get-Item -LiteralPath $exePath
    $zipMB = [math]::Round($zipInfo.Length / 1MB, 2)
    $exeKB = [math]::Round($exeInfo.Length / 1KB, 1)

    $hash = (Get-FileHash -LiteralPath $zipPath -Algorithm SHA256).Hash.ToLowerInvariant()
    $shaPath = "$zipPath.sha256"
    "$hash  $zipName" | Set-Content -LiteralPath $shaPath -Encoding Ascii

    Write-Host "[Package] Built executable: $exeKB KB"
    Write-Host "[Package] Portable archive: $zipPath ($zipMB MB)"
    Write-Host "[Package] SHA-256: $hash"

    if ($zipInfo.Length -ge 10MB) {
        throw "Portable archive exceeded PRD 10 MB limit ($zipMB MB)."
    }

    # Build one-click AquaShell-Setup.exe embedding the portable ZIP payload
    $setupPrefix = Join-Path $stagePrefix 'setup'
    $zipRel = ($zipPath.Substring($repoRoot.Length + 1)).Replace('\', '/')
    Write-Host "[Package] Building one-click installer AquaShell-Setup-v$ver-win64.exe..."
    & $zig build setup "-Doptimize=$Optimize" "-Dversion=$ver" "-Dsetup-payload=$zipRel" --prefix $setupPrefix --summary all
    if ($LASTEXITCODE -ne 0) {
        throw "Setup installer build failed with exit code $LASTEXITCODE"
    }
    $builtSetup = Join-Path $setupPrefix 'bin\AquaShell-Setup.exe'
    if (-not (Test-Path $builtSetup)) {
        throw "Expected installer not found: $builtSetup"
    }
    $setupName = "AquaShell-Setup-v$ver-win64.exe"
    $setupOut = Join-Path $outPath $setupName
    Copy-Item -LiteralPath $builtSetup -Destination $setupOut -Force
    $setupInfo = Get-Item -LiteralPath $setupOut
    $setupMB = [math]::Round($setupInfo.Length / 1MB, 2)
    $setupHash = (Get-FileHash -LiteralPath $setupOut -Algorithm SHA256).Hash.ToLowerInvariant()
    "$setupHash  $setupName" | Set-Content -LiteralPath "$setupOut.sha256" -Encoding Ascii
    Write-Host "[Package] One-click installer: $setupOut ($setupMB MB)"
    Write-Host "[Package] Setup SHA-256: $setupHash"
} finally {
    if (Test-Path $stagePrefix) {
        Remove-Item -LiteralPath $stagePrefix -Recurse -Force -ErrorAction SilentlyContinue
    }
}
