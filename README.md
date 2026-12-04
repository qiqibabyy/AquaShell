# AquaShell

[![Windows CI](https://github.com/qiqibabyy/AquaShell/actions/workflows/ci.yml/badge.svg)](https://github.com/qiqibabyy/AquaShell/actions/workflows/ci.yml)
[![License: MIT](https://img.shields.io/badge/License-MIT-blue.svg)](LICENSE)

**AquaShell** 是一款为 Windows 10 / 11 打造的轻量、原生 macOS 风格桌面壳层，集成 **Dock 程序坞、顶部菜单栏、控制中心、Launchpad 启动台、Spotlight 聚焦搜索、Quick Look 空格预览、原生便签（Notes / 桌面贴纸）与系统设置**。

全套组件采用 **Zig + C17 / C++17 + Win32 / Direct2D / DirectWrite / DirectComposition / WIC** 原生编写，无 `.NET`、Electron 或第三方运行库依赖；编译后单可执行文件约 **1.5 MB**，日常仅需普通用户权限（`asInvoker`）即可运行，支持每显示器混合 DPI（`PerMonitorV2`）与全屏游戏自动避让。

---

## 核心特性

- **Dock 程序坞**
  - 支持 **底部 / 左侧 / 右侧** 自由停靠，自动避让桌面图标并支持桌面图标靠右排列；
  - 图标平滑放大、自动隐藏、拖拽排序、拖放文件固定到独立文件/链接分区；
  - 支持拖放文件至 Dock 回收站与固定文件夹、macOS 风格文件夹叠放预览与自定义图标配色；
  - 支持应用跳转列表（Jump Lists）、未读角标/红点提醒、点击前台最小化及 GPU 窗口过渡动画（缩放 / 漏斗 / 淡入淡出）。
- **顶部菜单栏、托盘与控制中心**
  - 支持停靠与浮动两种形态及多种材质外观（纯色 / 半透明 / 模糊 / Acrylic / Liquid Glass，支持圆角 HostBackdrop 模糊）；
  - 系统托盘收纳、图标拖拽排序、折叠溢出面板、托盘红点联动与右键快捷任务管理器入口；
  - 原生控制中心（Wi-Fi 网络列表、蓝牙、勿扰模式、电池菜单、输入法与模块自定义排列）及月历面板。
- **Quick Look（macOS 同款空格预览）**
  - 在桌面或资源管理器中选中文件按 **空格键** 即可打开悬浮预览，方向键无缝切换选中项，不抢占资源管理器焦点；
  - **图片与动图**：静图（含 EXIF 方向）、GIF 动图播放、透明棋盘格、缩放（25%–800%）、拖拽平移、90° 旋转与复制图片；
  - **原生音视频**：基于 Windows Media Foundation 实时播放常见音频（`.mp3`/`.wav`/`.flac`/`.m4a` 等）与视频（`.mp4`/`.mkv`/`.mov`/`.webm` 等），带播控条、进度拖动、静音与实时音频律动柱；
  - **Word / Office 与 PDF**：原生解码 `.doc`/`.docx`/`.rtf`/`.wps`/`.xlsx`/`.pptx`，自动接入系统 Office 原排版（`IPreviewHandler`，内存只读流加载不锁原文件，支持顶栏一键切换「原排版 / 纯文本」）；PDF 采用独立无窗口进程高清分页渲染；
  - **代码、Markdown 与表格**：多语言词法高亮 + 行号沟槽、Markdown 排版/源码视图切换、CSV/TSV/Excel 原生表格网格；
  - **文件夹、ZIP、字体与信息卡**：文件夹双击钻取浏览、ZIP 包内小体积文本/图片直接内存预览（不落盘）、`.ttf`/`.otf`/`.ttc` 内存字体多字号样张、以及带高清缩略图的双栏信息卡片。
- **Launchpad 启动台、Spotlight 与原生便签**
  - **Launchpad**：支持中文拼音首字母/全拼搜索，以及桌面快捷方式与文件夹互移；
  - **Spotlight**：极速检索本地应用、文件索引、便签内容并内置实时计算器；
  - **原生便签**：Mac Notes 与 Stickies 桌面贴纸双形态，支持多文件夹、置顶、纸色切换与自动持久化。
- **全屏避让、多屏与安全恢复**
  - 按显示器独立判定全屏（独占全屏游戏、无边框全屏、`F11` 浏览器/演示），自动取消置顶并释放 AppBar，退出全屏 300 ms 稳定后自动恢复；
  - 随行超轻量外部看门狗 `--watchdog`（约 1.2 MB 内存），进程异常结束时自动还原 Windows 任务栏，并输出精简 MiniDump 便于排查。

---

## 快速上手

### 方式一：直接下载便携版（推荐）

1. 前往本仓库 **Releases** 页面下载 `AquaShell-v*-win64-portable.zip` 并解压到任意目录；
2. 双击运行 `AquaShell.exe` 即可启用（无需安装，不写入系统目录）；
3. 若需退出，点击左上角 AquaShell 菜单或 Dock 右键菜单选择 **「退出 AquaShell」**。

### 方式二：从源码构建

前置条件：Windows 10 / 11 (x64) + **Zig 0.15.2+**（无需安装 `.NET SDK` 或 Visual Studio）。

```powershell
# 构建原生可执行文件（默认 ReleaseSafe，自动复制 assets/ 与 AquaShell-Recover.bat 到 zig-out/bin/）
zig build

# 使用 ReleaseFast 优化构建
zig build -Doptimize=ReleaseFast

# 启动运行
zig build run

# 运行全部无头单元测试（117 项）
zig build test --summary all

# 运行端到端渲染、DPI、全屏避让、Quick Look 面板与 1000 次无泄漏压测
zig build selftest

# 一键打包便携版 Release ZIP 与 SHA-256 校验（输出到 dist/）
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\Package-Portable.ps1
```

---

## 常用快捷键（Quick Look 预览期）

| 按键 | 功能 |
| --- | --- |
| `Space` / `Esc` | 打开 / 关闭预览 |
| `↑` `↓` `←` `→` | 在桌面或资源管理器中切换相邻文件并实时更新预览 |
| `Enter` | 用系统默认应用打开当前文件并关闭预览 |
| `PageUp` / `PageDown` / `Home` / `End` | PDF 翻页、文本/代码/目录翻页 |
| `+` / `-` / `0` 或 `Ctrl + 滚轮` | 图片 / PDF 放大、缩小、适配与 100% 切换 |
| `R` | 图片顺时针旋转 90° |
| `P` | 音视频 / 动图播放与暂停切换 |
| `F` / 双击标题栏 | 切换全屏聚焦模式 |
| `Backspace` | 目录钻取或压缩包内文件预览时返回上一级 |

> 空格预览开关及其他全局快捷键均可在 **「设置 → 通用 → 快捷键」** 中自由调整。

---

## 命令行参数与紧急恢复

```powershell
# 优雅退出运行中的实例并还原 Windows 任务栏
Start-Process .\zig-out\bin\AquaShell.exe -ArgumentList '--quit' -Wait

# 若进程被强杀导致任务栏未恢复，可执行紧急恢复（可选附加 --restart-explorer）
Start-Process .\zig-out\bin\AquaShell.exe -ArgumentList '--recover' -Wait
```

也可直接双击压缩包同目录下的 `AquaShell-Recover.bat` 一键还原系统任务栏。

其他参数：
- `--selftest`：运行完整自检套件；
- `--selftest-quick-look`：单独运行 Quick Look 面板自检；
- `--selftest-notes`：单独运行原生便签自检；
- `--autostart`：开机自启静默模式。

---

## 项目目录结构

```text
.
├── assets/                 # 应用图标、菜单图标与拼音词表 (pinyin.bin)
├── build.zig               # Zig 0.15 构建脚本与单元测试入口
├── licenses/               # 第三方开源许可声明
├── scripts/
│   ├── AquaShell-Recover.bat     # 紧急恢复 Windows 任务栏批处理
│   ├── Measure-Performance.ps1   # 性能与长时稳定性压测脚本
│   └── Package-Portable.ps1      # 便携版 Release 打包与 SHA-256 生成脚本
├── src/
│   ├── apps/               # 应用目录、图标缓存、Jump Lists、窗口跟踪与拖放动作
│   ├── core/               # 配置读写、日志脱敏、崩溃转储、恢复与看门狗
│   ├── native/             # 入口点、清单与资源定义
│   ├── panels/             # 控制中心、月历、Launchpad、Spotlight、便签、Quick Look 与设置
│   ├── render/             # Direct2D / DirectWrite / DirectComposition / GPU 过渡渲染引擎
│   ├── search/             # 拼音匹配、文件索引与计算器
│   ├── shell/              # AppBar、桌面图标管理、托盘宿主、全屏检测、热键与多屏/虚拟桌面
│   ├── status/             # 菜单栏状态、Wi-Fi、蓝牙与输入法控制
│   └── ui/                 # Dock 视图、菜单栏视图、弹出菜单与玻璃材质解析
├── tests/                  # 覆盖核心模块、Dock、搜索、托盘、外观、设置、便签与 Quick Look 的单元测试
└── tools/PinyinTableGen/   # 用于重建 assets/pinyin.bin 的离线工具
```

---

## 本地数据存储位置

| 数据 | 路径 |
| --- | --- |
| 用户配置 | `%APPDATA%\AquaShell\config.json`（原子写入、损坏自动备份、外部修改热重载） |
| 运行日志与崩溃转储 | `%LOCALAPPDATA%\AquaShell\logs\`（按日滚动、自动脱敏用户路径） |
| 图标缓存 | `%LOCALAPPDATA%\AquaShell\icon-cache\` |
| 任务栏状态快照 | `%LOCALAPPDATA%\AquaShell\taskbar-state.json` |

---

## 许可与声明

本项目源码采用 [MIT License](LICENSE) 开源，第三方组件声明见 [licenses/](licenses/)。

AquaShell 为独立开源项目，与 Apple Inc. 没有任何从属或合作关系。macOS、Mac 与 Apple 均为 Apple Inc. 的注册商标；本项目不包含任何 Apple 专有字体、图标或系统文件。
