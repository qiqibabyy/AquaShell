# AquaShell

AquaShell 为 Windows 11 提供 macOS 风格的桌面交互，包括 Dock、菜单栏、启动台、Spotlight、控制中心和设置。工程采用 C#、WPF 和 .NET 8，日常使用普通用户权限。

## 开始使用

1. 在 Windows 11 x64 上，打开 `dist\AquaShell\AquaShell.exe`。也可解压独立版 ZIP 后运行。独立版自带 .NET 运行时。
2. 首次启动按向导选择是否登录 Windows 时运行。之后可在 AquaShell 菜单的「设置 → 常规」里修改。
3. `Alt+Space` 打开 Spotlight，`Ctrl+Alt+L` 打开启动台，`Esc` 关闭相应浮层。快捷键若被占用，应用会提示 Spotlight 采用的备用组合。
4. Dock 右键可固定或移除应用、切换窗口、打开 Dock 设置。Spotlight 支持应用名称、拼音、文件名和算式，例如 `jsb` 与 `12*8+3`。

发布目录提供约 64 MiB 的独立版 ZIP 和约 6.4 MiB 的轻量版 ZIP。轻量版需要安装 Windows x64 的 .NET 8 Desktop Runtime。[微软下载页](https://dotnet.microsoft.com/en-us/download/dotnet/8.0)

## 退出、移除与恢复

在左上角 AquaShell 菜单选择「退出 AquaShell」。默认会恢复系统任务栏和最大化窗口工作区。移除应用前，在「设置 → 常规」关闭登录启动、保持「退出时恢复任务栏」开启，然后退出并删除解压目录。

如果 AquaShell 异常关闭且任务栏仍处于自动隐藏，先运行同目录的 `AquaShell-Recover.bat`。也可以在 PowerShell 中运行 `Start-Process .\AquaShell.exe -ArgumentList '--recover' -Wait`。如果工作区仍异常，恢复脚本支持 `explorer` 参数，执行时会重启 Windows 资源管理器。

| 数据 | 位置 |
| --- | --- |
| 配置 | `%APPDATA%\AquaShell\config.json` |
| 日志 | `%LOCALAPPDATA%\AquaShell\logs\` |
| 图标缓存 | `%LOCALAPPDATA%\AquaShell\icon-cache\` |

## 构建与测试

用 .NET 8 SDK 在仓库根目录运行以下 PowerShell 命令。

```powershell
dotnet test .\AquaShell.sln -c Release

$project = '.\src\AquaShell\AquaShell.csproj'
dotnet publish $project -c Release -r win-x64 --self-contained true `
  -p:PublishSingleFile=true -p:IncludeNativeLibrariesForSelfExtract=true `
  -p:EnableCompressionInSingleFile=true -p:DebugType=None -o .\dist\AquaShell

dotnet publish $project -c Release -r win-x64 --self-contained false `
  -p:PublishSingleFile=true -p:DebugType=None -o .\dist\AquaShell-Framework
```

在已退出 AquaShell 的交互式 Windows 桌面上，可以运行下列命令执行界面自测。测试依次打开各窗口，采集 60 秒空闲数据，退出时恢复任务栏。日志与截图存放在临时测试目录。

```powershell
$env:AQUASHELL_DATA_DIR = Join-Path $env:TEMP ('AquaShell-check-' + [guid]::NewGuid().ToString('N'))
try {
    $run = Start-Process .\dist\AquaShell\AquaShell.exe -ArgumentList '--autostart','--selftest' -Wait -PassThru
    Get-Content "$env:AQUASHELL_DATA_DIR\local\logs\aquashell-*.log" -Tail 20
    "自测退出码 $($run.ExitCode)"
} finally {
    Remove-Item Env:AQUASHELL_DATA_DIR
}
```

单元测试覆盖配置恢复、快捷键、Dock 固定顺序、计算器、拼音及文件索引。验收项见 [PRD.md](PRD.md)。

## 本机验证范围

2026-11-30 在 Windows 11 x64 上复测了发布版。Dock 右键可打开菜单，设置的六项导航可见。第二次启动会打开已有实例的设置，并保留运行中的任务栏和工作区设置。正常退出和模拟异常结束后的恢复命令均可还原任务栏及工作区。

发布形式为 ZIP 便携包，MSI / NSIS 安装器仍待制作。ARM64、异 DPI 双屏及 8 小时稳定性仍待验收。短时空闲 CPU 达到 PRD 目标，打开各界面后测得的工作集仍高于 200 MB。

## 许可

源码采用 [MIT 许可](LICENSE)，第三方声明见 `licenses/`。AquaShell 与 Apple Inc. 无从属或合作关系。macOS、Mac 和 Apple 是 Apple Inc. 的商标。Logo 及内置图标为项目资源，界面使用 Windows 提供的字体。
