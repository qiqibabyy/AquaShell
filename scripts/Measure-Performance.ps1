param(
    [string] $ExePath,
    [int] $IdleSeconds = 60,
    [int] $SoakMinutes = 0,
    [int] $SoakIntervalSeconds = 60,
    [switch] $SkipPanelCheck,
    [switch] $KeepRunning
)

$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent $PSScriptRoot
if (!$ExePath) {
    $ExePath = Join-Path $root 'zig-out\bin\AquaShell.exe'
}
if (!(Test-Path -LiteralPath $ExePath -PathType Leaf)) {
    throw "AquaShell.exe not found at $ExePath. Run zig build first."
}

Add-Type -TypeDefinition @"
using System;
using System.Runtime.InteropServices;
public static class GuiRes {
    [DllImport("user32.dll")] public static extern uint GetGuiResources(IntPtr hProcess, uint uiFlags);
    public const uint GR_GDIOBJECTS = 0;
    public const uint GR_USEROBJECTS = 1;
}
"@

function Get-ProcSnapshot([int] $PidVal) {
    $p = Get-Process -Id $PidVal -ErrorAction Stop
    $p.Refresh()
    $gdi = [GuiRes]::GetGuiResources($p.Handle, [GuiRes]::GR_GDIOBJECTS)
    $usr = [GuiRes]::GetGuiResources($p.Handle, [GuiRes]::GR_USEROBJECTS)
    [pscustomobject]@{
        Timestamp = (Get-Date).ToString('yyyy-MM-dd HH:mm:ss')
        Pid       = $p.Id
        WS_MB     = [math]::Round($p.WorkingSet64 / 1MB, 2)
        Priv_MB   = [math]::Round($p.PrivateMemorySize64 / 1MB, 2)
        Handles   = $p.HandleCount
        GDI       = $gdi
        USER      = $usr
        CPU_s     = [math]::Round($p.TotalProcessorTime.TotalSeconds, 3)
    }
}

Write-Host "=== AquaShell Milestone 9 Performance & Soak Verification ==="
Write-Host "Binary: $ExePath ($([math]::Round((Get-Item $ExePath).Length / 1KB, 1)) KB)"

# 1. Cleanly stop any existing instance first
& $ExePath --quit | Out-Null
Start-Sleep -Milliseconds 600

# 2. Measure warm startup time to "AquaShell native core ready"
$logFile = Join-Path $env:LOCALAPPDATA ("AquaShell\logs\aquashell-{0}.log" -f (Get-Date -Format 'yyyyMMdd'))
$prevLines = if (Test-Path $logFile) { (Get-Content $logFile -ErrorAction SilentlyContinue | Measure-Object).Count } else { 0 }

$sw = [System.Diagnostics.Stopwatch]::StartNew()
$proc = Start-Process -FilePath $ExePath -PassThru

$readyLine = $null
$readyWallMs = -1
for ($i = 0; $i -lt 100; $i++) {
    Start-Sleep -Milliseconds 50
    if (Test-Path $logFile) {
        $lines = Get-Content $logFile -ErrorAction SilentlyContinue
        if ($lines.Count -gt $prevLines) {
            $newLines = $lines[$prevLines..($lines.Count - 1)]
            $hit = $newLines | Where-Object { $_ -match 'AquaShell native core ready' } | Select-Object -Last 1
            if ($hit) {
                $readyWallMs = $sw.ElapsedMilliseconds
                $readyLine = $hit
                break
            }
        }
    }
}
$sw.Stop()

Write-Host ("Startup (wall to log ready): {0} ms" -f $readyWallMs)
if ($readyLine) { Write-Host ("Log: {0}" -f $readyLine) }

# Let boot timers (150ms net, 2.5s catalog, 3s file index, 6.5s boot trim) settle
Start-Sleep -Seconds 8
$snapStart = Get-ProcSnapshot $proc.Id
Write-Host ("Post-boot baseline: WS={0} MB, Priv={1} MB, Handles={2}, GDI={3}, USER={4}" -f `
    $snapStart.WS_MB, $snapStart.Priv_MB, $snapStart.Handles, $snapStart.GDI, $snapStart.USER)

# 3. Optional on-demand panel open/close memory-return check (PRD Section 11)
if (!$SkipPanelCheck) {
    $panels = @(
        @('--panel-launchpad', '960', '540', '0'),
        @('--panel-spotlight', '960', '540', '0'),
        @('--panel-control-center', '1400', '42'),
        @('--panel-calendar', '1800', '42'),
        @('--panel-settings', 'general')
    )
    foreach ($args in $panels) {
        $pp = Start-Process -FilePath $ExePath -ArgumentList $args -PassThru
        Start-Sleep -Milliseconds 450
        if (!$pp.HasExited) {
            Stop-Process -Id $pp.Id -Force -ErrorAction SilentlyContinue
        }
    }
    Start-Sleep -Seconds 2
    $snapAfterPanels = Get-ProcSnapshot $proc.Id
    Write-Host ("After 5 panels open/close: Core WS={0} MB, Priv={1} MB, Handles={2}, GDI={3}, USER={4}" -f `
        $snapAfterPanels.WS_MB, $snapAfterPanels.Priv_MB, $snapAfterPanels.Handles, $snapAfterPanels.GDI, $snapAfterPanels.USER)
}

# 4. Measure idle CPU% over IdleSeconds (PRD R-AC1 / Section 11: < 1%)
$logicalCpus = [Environment]::ProcessorCount
$t0 = Get-Date
$cpu0 = (Get-Process -Id $proc.Id).TotalProcessorTime.TotalSeconds
Start-Sleep -Seconds $IdleSeconds
$t1 = Get-Date
$cpu1 = (Get-Process -Id $proc.Id).TotalProcessorTime.TotalSeconds
$wallSec = ($t1 - $t0).TotalSeconds
$deltaCpu = $cpu1 - $cpu0
$avgCpuPct = [math]::Round((($deltaCpu / $wallSec) / $logicalCpus) * 100.0, 3)
$singleCorePct = [math]::Round(($deltaCpu / $wallSec) * 100.0, 3)
$snapIdle = Get-ProcSnapshot $proc.Id

Write-Host ("Idle {0}s: TotalCPU={1:N3}s, AvgCPU={2}% (single-core {3}%), WS={4} MB, Priv={5} MB, Handles={6}, GDI={7}, USER={8}" -f `
    $IdleSeconds, $deltaCpu, $avgCpuPct, $singleCorePct, $snapIdle.WS_MB, $snapIdle.Priv_MB, $snapIdle.Handles, $snapIdle.GDI, $snapIdle.USER)

# 5. Optional Soak Test (pass -SoakMinutes 480 for the full 8-hour soak test per PRD Section 11)
if ($SoakMinutes -gt 0) {
    $logDir = Join-Path $env:LOCALAPPDATA 'AquaShell\logs'
    New-Item -ItemType Directory -Path $logDir -Force | Out-Null
    $csvPath = Join-Path $logDir ("soak-report-{0}.csv" -f (Get-Date -Format 'yyyyMMdd-HHmmss'))
    Write-Host ("Starting soak test for {0} minutes (sampling every {1}s) -> {2}" -f $SoakMinutes, $SoakIntervalSeconds, $csvPath)

    $samples = New-Object System.Collections.Generic.List[object]
    $endTime = (Get-Date).AddMinutes($SoakMinutes)
    while ((Get-Date) -lt $endTime) {
        $s = Get-ProcSnapshot $proc.Id
        $samples.Add($s)
        $samples | Export-Csv -LiteralPath $csvPath -NoTypeInformation -Encoding UTF8
        Start-Sleep -Seconds $SoakIntervalSeconds
    }
    $first = $samples[0]
    $last = $samples[$samples.Count - 1]
    Write-Host ("Soak complete ({0} samples): WS {1}->{2} MB, Priv {3}->{4} MB, Handles {5}->{6}, GDI {7}->{8}, USER {9}->{10}" -f `
        $samples.Count, $first.WS_MB, $last.WS_MB, $first.Priv_MB, $last.Priv_MB, `
        $first.Handles, $last.Handles, $first.GDI, $last.GDI, $first.USER, $last.USER)
}

if (!$KeepRunning) {
    & $ExePath --quit | Out-Null
}
