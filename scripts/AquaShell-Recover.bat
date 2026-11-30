@echo off
chcp 65001 >nul
rem AquaShell recovery: brings the Windows taskbar back after a crash or a killed process.
rem Usage: AquaShell-Recover.bat            restore the taskbar setting
rem        AquaShell-Recover.bat explorer   also restart explorer.exe to fix the work area

set "EXE=%~dp0AquaShell.exe"
taskkill /im AquaShell.exe /f >nul 2>&1

if exist "%EXE%" (
  if /i "%~1"=="explorer" (
    "%EXE%" --recover --restart-explorer
  ) else (
    "%EXE%" --recover
  )
  echo 任务栏已恢复。
  goto :eof
)

rem Fallback without AquaShell.exe: turn taskbar auto-hide off via StuckRects3, then restart explorer.
powershell -NoProfile -ExecutionPolicy Bypass -Command ^
  "$p='HKCU:\Software\Microsoft\Windows\CurrentVersion\Explorer\StuckRects3';" ^
  "$v=(Get-ItemProperty -Path $p).Settings; $v[8]=($v[8] -band 0xFE); Set-ItemProperty -Path $p -Name Settings -Value $v;" ^
  "Stop-Process -Name explorer -Force"
echo 已关闭任务栏自动隐藏并重启资源管理器。
