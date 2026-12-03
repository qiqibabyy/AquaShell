# AquaShell

AquaShell 为 Windows 11 提供接近 macOS 的桌面交互，包括底部 Dock、顶部菜单栏、Launchpad、Spotlight、控制中心、原生便签（Notes / 桌面贴纸）与设置。日常运行仅需普通用户权限（`asInvoker`），支持每显示器 DPI（`PerMonitorV2`）与全屏游戏自动避让。

> **架构主线说明**：工程主线已切换至 **Zig + C17 / Win32 + Direct2D / DirectWrite / DirectComposition / WIC 原生壳层**（见 [PRD-native.md](PRD-native.md)），编译产物为无 `.NET` 与无 `GDI+` 常驻依赖的单可执行文件 `zig-out\bin\AquaShell.exe`（约 1.25 MB）。原有的 C# / WPF 实现（`src\AquaShell\`）仅保留作为历史功能参考；全部面板（控制中心、月历、启动台、Spotlight、设置、便签与关于页）均为原生实现，运行时不再调用 `panels\AquaShell.exe`。

## 核心能力一览

- **底部 Dock**：图标放大与自动隐藏、拖拽排序/拖入固定、独立文件与链接分区、系统跳转列表（Jump Lists）、角标与红点提醒、点击前台最小化与平滑缩放/漏斗/淡入淡出窗口过渡动画。
- **顶部菜单栏与控制中心**：支持停靠/浮动与多种材质外观（含圆角 HostBackdrop 模糊）、系统托盘收纳与折叠溢出面板、托盘红点联动、控制中心快捷开关（Wi-Fi 网络列表、蓝牙、勿扰、电池菜单、输入法与自定义排列）。
- **Launchpad、Spotlight 与原生便签**：Launchpad 支持桌面快捷方式/文件夹互移与拼音搜索；Spotlight 支持应用、文件索引、便签内容检索与内置计算器；内置 Mac Notes / Stickies 风格原生便签。
- **空格预览**：在资源管理器或桌面选中本地项目，按空格预览图片、文本、PDF、文件夹或 ZIP 及同类压缩包。单击目录条目可打开。方向键跟随选择，PageUp 和 PageDown 翻页，空格或 Esc 关闭，Enter 打开。可在「设置 → 通用 → 快捷键 → 空格预览」关闭。
- **稳定性与安全恢复**：外部超轻量看门狗 `--watchdog`、崩溃自动还原系统任务栏并输出精简 MiniDump（`%LOCALAPPDATA%\AquaShell\logs\crash-*.dmp`）。

## 壳层互斥策略（重要）

**同一时刻只允许一个 AquaShell 壳层管理 Windows 任务栏与桌面工作区：**

- **原生主线**（`zig-out\bin\AquaShell.exe`）使用互斥体 `Local\AquaShell`（退出事件 `Local\AquaShell.Native.Quit`，二次激活事件 `Local\AquaShell.Native.Activate`）。
- **不可与旧版 WPF 壳层（`dist\AquaShell\AquaShell.exe`）或旧预览版（`dist\AquaShell-NativePreview\AquaShell-NativePreview.exe`）同时运行。** 原生主线启动时会主动检测 `Local\AquaShell.SingleInstance`、`Local\AquaShell.Quit` 与 `Local\AquaShell.NativePreview`；若发现其他壳层正在运行，将提示并拒绝重复接管桌面。
- 已运行原生主线时再次启动 `AquaShell.exe`，会唤醒已有实例打开设置面板并立即退出新进程。

## 原生主线构建与运行（Zig 0.15+）

前置条件：Windows 10/11 x64 与 **Zig 0.15.2+**（无需安装 `.NET SDK` 或额外 VC++ 运行库即可编译运行原生核心）。

```powershell
# 构建原生主线（默认 ReleaseSafe，自动复制 assets/ 与 AquaShell-Recover.bat 到 zig-out/bin/）
zig build

# 切换优化级别（例如 ReleaseFast）
zig build -Doptimize=ReleaseFast

# 启动原生核心
zig build run

# 运行无 UI 单元测试（102 项，按领域拆分于 tests/）
zig build test --summary all

# 运行 D2D/DComp 渲染、DPI 命中、全屏避让、配置恢复、WIC 图标缓存、24 项 Dock 布局与 1000 次泄漏压测
zig build selftest

# 一键打包便携 ZIP 与 SHA-256 校验（输出到 dist/，不干扰运行中的 zig-out/bin/AquaShell.exe）
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\Package-Portable.ps1
```

常用命令行参数（针对 `zig-out\bin\AquaShell.exe`）：

- `--quit`：通知运行中的原生实例恢复系统任务栏并干净退出。
- `--recover`（可选搭配 `--restart-explorer`）：无 UI 紧急恢复系统任务栏原始状态并广播刷新桌面工作区。
- `--watchdog <pid>`：超轻量崩溃看门狗子进程（约 1.2 MB 专用工作集），在主进程被强制杀死或异常退出时自动还原系统任务栏。
- `--selftest`：在隔离模式下校验窗口样式、D2D/DComp 渲染、100%/150% DPI 命中、对比度、全屏避让、配置原子写/损坏备份/脱敏及 1,000 次窗口创建销毁无泄漏压测。
- `--selftest-quick-look`：验证预览窗口的异步读取、文本布局、双页 PDF 和关闭清理。
- `--autostart`：登录自启静默模式。

## 全屏避让、多显示器、虚拟桌面与性能验证

- **按显示器独立全屏避让**：菜单栏与 Dock 按各自所在显示器独立判定全屏（支持 D3D 独占全屏、无边框全屏游戏、`F11` 浏览器与演示全屏），前台切换或收到 `ABN_FULLSCREENAPP` 时**先取消 `HWND_TOPMOST` 再隐藏并释放 AppBar**，退出全屏 300 ms 稳定后自动恢复。
- **多显示器与混合 DPI（`PerMonitorV2`）**：菜单栏与 Dock 均支持配置在主屏或跟随鼠标所在屏（含负坐标布局与热拔出自动回退主屏），并在各自屏独立响应 `WM_DPICHANGED` 与 `WM_DISPLAYCHANGE`。
- **虚拟桌面尽力切换**：Dock 保留其他虚拟桌面窗口并按 Windows 11/10 版本匹配 `IVirtualDesktopManagerInternal` 尝试切换桌面，右键菜单清晰标注「其他桌面」，不支持的系统版本自动降级不崩溃。
- **性能与 8 小时稳定性压测**：

```powershell
# 启动耗时、空载内存、5 面板回落与 60s 空载 CPU 测试
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\Measure-Performance.ps1 -IdleSeconds 60 -KeepRunning

# 8 小时连续运行稳定性（CSV 写入 %LOCALAPPDATA%\AquaShell\logs\）
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\Measure-Performance.ps1 -SoakMinutes 480 -KeepRunning
```

## 退出、移除与恢复

在左上角 AquaShell 菜单或 Dock 右键菜单选择「退出 AquaShell」，或运行：

```powershell
Start-Process .\zig-out\bin\AquaShell.exe -ArgumentList '--quit' -Wait
```

如果进程被强制结束且系统任务栏仍处于自动隐藏，运行同目录的 `AquaShell-Recover.bat`（或加 `explorer` 参数顺带重启资源管理器），也可执行：

```powershell
Start-Process .\zig-out\bin\AquaShell.exe -ArgumentList '--recover' -Wait
```

| 数据 | 位置 |
| --- | --- |
| 配置 | `%APPDATA%\AquaShell\config.json`（原子写入、损坏自动备份为 `config.corrupt.<timestamp>.json`、外部修改热重载） |
| 日志与崩溃转储 | `%LOCALAPPDATA%\AquaShell\logs\aquashell-YYYYMMDD.log`（按日滚动、保留 7 天、自动脱敏用户目录）及 `crash-*.dmp`（最多保留 5 份） |
| 图标缓存 | `%LOCALAPPDATA%\AquaShell\icon-cache\` |
| 任务栏恢复日志 | `%LOCALAPPDATA%\AquaShell\taskbar-state.json`（已与参考实现统一，兼容迁移旧版 `native-taskbar.state`） |

## 历史参考构建（WPF 参考实现与旧预览脚本）

- `src\AquaShell\`（.NET 8 / WPF）仅作行为对照参考：`dotnet test .\AquaShell.sln -c Release`。
- 过渡期预览脚本 `scripts\Build-NativePreview.ps1` 仍保留可用（`-NativeOnly` 仅重编预览 EXE），但主线开发请统一使用根目录 `zig build`。

## 许可

源码采用 [MIT 许可](LICENSE)，第三方声明见 `licenses/`。AquaShell 是独立开源项目，与 Apple Inc. 没有任何从属或合作关系。macOS、Mac 和 Apple 是 Apple Inc. 的商标。本应用不包含 Apple 的专有字体、图标或系统组件。
