# macOS 风格 Windows 11 桌面壳层 — 产品需求文档（PRD）

| 项目 | 内容 |
| --- | --- |
| 产品名称（暂定） | AquaShell |
| 版本 | 1.0（本文覆盖 Phase 1 MVP + Phase 2 可选规划） |
| 平台 | Windows 11（22H2 及以上，x64 / arm64） |
| 作者对象 | 软件工程大三学生，熟悉 Java、前端、C；用 Codex / Kiro / Qoder 等 coding agent 实现 |
| 文档用途 | 可直接丢给编码 agent 的实现规格。每个模块都有验收标准、关键 API、目录建议和踩坑说明 |
| 日期 | 2026-11-29 |

---

## 1. 背景与目标

### 1.1 背景

Windows 11 的任务栏、开始菜单和搜索体验与 macOS 差异很大。市场上已有 MyDockFinder、Nexus Dock、Seelen UI、TranslucentTB 等成品，但作者希望从零实现一套**尽量接近 macOS 观感与交互**的桌面壳层，作为学习与作品集项目，并完全掌控功能与代码。

本产品**不是**操作系统替换，也**不能**做到像素级 100% 复刻（Windows 的窗口管理、字体渲染、合成器动画无法被完全接管）。目标是：**日常使用时在观感和核心交互上达到约九成像**，且稳定、可维护、不注入其他进程。

### 1.2 目标（Goals）

1. 用一条常驻底栏（Dock）替代日常对 Windows 任务栏的依赖：固定应用、启动、切换、显示运行状态。
2. 用一条顶部菜单栏提供当前应用名、系统状态（时间、网络、音量、电池）和控制中心。
3. 提供全屏启动台（Launchpad）和快速搜索（Spotlight），减少对开始菜单和 Win 搜索的依赖。
4. 视觉上接近 macOS Sonoma / Sequoia 的毛玻璃、圆角、图标放大、弹跳启动等标志性交互。
5. 技术栈对前端同学友好（React 或 Vue + TypeScript），系统能力走 Rust / Win32，便于 agent 生成和作者审读。
6. 默认占用低：空闲时不明显占用 CPU，内存可控，全屏游戏时自动让出屏幕。

### 1.3 非目标（Non-goals）

以下内容**不在 Phase 1 范围**，也不作为成功标准：

- 完整复刻 macOS（字体、窗口阴影、Traffic Light 按钮注入、调度中心、触控板手势等见 Phase 2）。
- 替换 Windows Explorer / 桌面图标系统 / 文件管理器。
- 实现完整的「聚焦 + 系统设置 + 通知中心 + 聚焦搜索自然语言」生态。
- 分发或内置任何 Apple 版权资源（官方 SF 字体、官方图标、官方壁纸、官方声音、苹果 Logo 位图等）。必须使用开源或自行绘制的近似资源。
- 支持 Windows 10、多用户会话远程桌面的完整适配（可做基础兼容，但不保证）。
- 修改或关闭 Windows Defender / 杀毒；不以管理员权限作为日常运行前提（预留任务栏空间等少数操作若需提升，必须明确说明并提供降级方案）。
- 做启动器商店、主题市场、账号系统。

### 1.4 成功标准（产品级）

Phase 1 交付后，在一台典型 Windows 11 笔记本（1080p 或 1600p、125%/150% DPI、单屏）上应满足：

- 启动后隐藏或自动隐藏系统任务栏，Dock + 菜单栏占据对应屏幕边缘且不遮挡最大化窗口的工作区（通过 AppBar 预留空间）。
- 能固定、启动、切换至少 20 个常用应用；悬停放大、启动弹跳、运行指示点、右键菜单、拖拽排序均可用。
- `Alt+Space` 唤出搜索，能在 200ms 内弹出窗口，能搜到已安装应用、用户目录文件，并计算简单算术。
- 空闲 1 分钟（无动画、无搜索）CPU 占用均值 < 1%，工作集内存 < 200 MB（目标 < 150 MB）。
- 进入全屏游戏 / 全屏视频时，Dock 与菜单栏自动隐藏且不抢焦点。

---

## 2. 技术选型

### 2.1 推荐栈

| 层 | 选择 | 说明 |
| --- | --- | --- |
| 应用框架 | **Tauri 2** | 用系统 WebView2 渲染前端，体积小、内存低于 Electron |
| UI | **React 18+ 或 Vue 3** + **TypeScript** + Vite | 二选一即可，文档示例以 React 为准；作者更熟哪一个就用哪一个，不要混用 |
| 样式 | CSS Modules 或 Tailwind；自定义 CSS 变量做主题 | 毛玻璃优先用 Windows Acrylic / Mica（通过 Tauri 窗口效果），CSS `backdrop-filter` 作为回退 |
| 后端 | **Rust**（Tauri command / event） | 调用 Win32、维护窗口钩子、热键、配置、图标缓存 |
| Win32 绑定 | [`windows`](https://crates.io/crates/windows) crate（不要用过时的 `winapi` 作为主路径） | 按功能开启 features，避免编译膨胀 |
| 状态持久化 | 用户目录下的 JSON 配置 + 图标缓存目录 | 见第 7 节 |
| 自动启动 | 当前用户 `HKCU\Software\Microsoft\Windows\CurrentVersion\Run` 或启动文件夹 `.lnk` | 默认关闭，设置里可开 |
| 打包 | Tauri bundler → `.msi` / `.exe`（NSIS） | 不强制签名；开发阶段用 `tauri dev` |

**明确不选 Electron 的原因：**

- 自带 Chromium，安装包 150MB+，空闲内存常 200–400MB，不符合「轻量壳层」目标。
- 和系统任务栏、AppBar、WinEventHook 这类长时间后台能力叠加后更容易成为常驻负担。
- Tauri 2 已稳定，WebView2 在 Windows 11 预装，Rust 调用 Win32 比 Node 插件更干净。

若 agent 或环境无法使用 Rust / Tauri，允许降级为 **C# / WinUI 3 或 WPF**（同样能调 Win32）。不要在未经说明的情况下改回 Electron。

### 2.2 运行权限模型

- 日常以**普通用户**运行。
- 隐藏系统任务栏、注册 AppBar、安装全局热键、读电池/网络，一般不需要管理员。
- 若某台机器上 `SHAppBarMessage` 或任务栏自动隐藏失败，必须降级：不预留空间，改为「重叠任务栏 + 提示用户手动在 Windows 设置里自动隐藏任务栏」。
- **禁止**默认要求管理员、禁止关闭 UAC、禁止注入 `explorer.exe` 或其他进程（Phase 1 硬性约束）。

### 2.3 系统任务栏策略

启动 AquaShell 后按以下顺序处理：

1. 尝试将 Windows 任务栏设为**自动隐藏**（读取并写回用户任务栏设置；退出 AquaShell 时恢复原设置）。
2. 同时用 `SHAppBarMessage(ABM_NEW / ABM_SETPOS / ABM_QUERYPOS)` 为顶部菜单栏（以及可选的底部 Dock，若用户关闭 Dock 自动隐藏）预留工作区，使最大化窗口不钻到栏下面。
3. Dock 若开启自动隐藏，**不要**把 Dock 高度算进工作区，避免出现一条空白底边。
4. 退出、崩溃或更新前必须恢复任务栏可见性与工作区。用 `std::panic` hook + 隐藏的 watchdog 或 `WM_ENDSESSION` / `WM_QUERYENDSESSION` 处理关机。

---

## 3. 总体架构

### 3.1 逻辑架构

```mermaid
flowchart TB
  subgraph ui [前端 WebView2]
    DockUI[Dock 窗口]
    MenuUI[菜单栏窗口]
    LaunchUI[Launchpad 全屏层]
    SpotUI[Spotlight 浮层]
    CtrlUI[控制中心弹出层]
    SettingsUI[设置窗口]
  end

  subgraph tauri [Tauri IPC]
    Cmds[Commands]
    Evts[Events]
  end

  subgraph rust [Rust 后端]
    AppMgr[应用与固定列表]
    WinTrack[窗口跟踪 WinEventHook]
    IconCache[图标提取与缓存]
    Hotkeys[全局热键]
    SysStatus[电量 / 网络 / 音量 / 时钟]
    AppBar[工作区预留]
    Taskbar[系统任务栏显隐]
    Cfg[配置读写]
    SearchIdx[Spotlight 索引]
  end

  subgraph os [Windows 11]
    Win32[User32 / Shell32 / Dwmapi]
    WMI[WMI / WinRT 电量与网络]
    FS[开始菜单快捷方式与用户文件]
    TB[explorer 任务栏]
  end

  DockUI --> Cmds
  MenuUI --> Cmds
  LaunchUI --> Cmds
  SpotUI --> Cmds
  CtrlUI --> Cmds
  SettingsUI --> Cmds
  Cmds --> AppMgr
  Cmds --> IconCache
  Cmds --> Cfg
  Cmds --> SearchIdx
  Cmds --> SysStatus
  WinTrack --> Evts
  SysStatus --> Evts
  Hotkeys --> Evts
  Evts --> DockUI
  Evts --> MenuUI
  Evts --> SpotUI
  Evts --> LaunchUI
  AppMgr --> Win32
  WinTrack --> Win32
  IconCache --> Win32
  Hotkeys --> Win32
  AppBar --> Win32
  Taskbar --> TB
  SysStatus --> WMI
  SearchIdx --> FS
```

### 3.2 窗口模型

AquaShell 由**多个无边框、置顶策略不同的 Tauri 窗口**组成，不要做成单窗口应用。

| 窗口 ID | 角色 | 尺寸 | 层级 / 焦点 |
| --- | --- | --- | --- |
| `menubar` | 顶部菜单栏 | 宽 = 所在显示器工作区宽，高 = 24–28 CSS px（按 DPI 缩放后约为 28–40 物理像素） | 工具窗口，不抢焦点（`WS_EX_NOACTIVATE` + `WS_EX_TOOLWINDOW`），始终在普通窗口之上，全屏游戏之下 |
| `dock` | 底部 Dock | 高度随图标放大变化，宽度随图标数量变化，水平居中 | 同上；自动隐藏时滑出屏幕 |
| `launchpad` | 启动台 | 覆盖当前显示器（含菜单栏区域） | 可激活，Esc / 点击空白关闭 |
| `spotlight` | 搜索 | 约 680×单行，结果展开后最高约 420 | 可激活，失焦关闭 |
| `control-center` | 控制中心 | 约 320×宽，高度按内容 | 可激活，失焦关闭，从菜单栏右上锚点弹出 |
| `settings` | 设置 | 普通窗口 800×560 | 普通应用窗口，出现在 Dock 运行列表中 |
| `context-menu` | Dock / 菜单栏右键 | 按内容自适应 | 可激活，点外部关闭 |

所有壳层窗口：

- 透明背景 + 圆角（Launchpad 除外，它是全屏暗色毛玻璃）。
- 不出现在系统任务栏、Alt-Tab、Win-Tab 中（`WS_EX_TOOLWINDOW` 或 Tauri `skipTaskbar`）。
- 不进入 AquaShell 自己的「运行中应用」列表。
- 支持每显示器 DPI 感知（`Per-Monitor DPI V2`）。

### 3.3 前端与后端职责划分

**前端只负责：** 布局、动画（放大、弹跳、滑入滑出）、渲染图标与文字、接收事件更新 UI、把用户操作发成 command。

**Rust 后端负责：** 枚举窗口与进程、启动/激活/关闭应用、提取图标、注册热键、读写配置、系统状态轮询或订阅、AppBar、任务栏、文件搜索索引、路径与安全校验。

禁止在前端用脆弱的 PowerShell 拼接来启动进程或改系统设置。所有系统副作用走 typeds command。

---

## 4. 功能需求（按模块）

每个模块给出：说明、功能点、验收标准、关键 Win32 / 系统 API。验收标准必须可手动测试。

---

### 4.1 模块 A — Dock 栏（Phase 1，必须）

#### 4.1.1 描述

屏幕底部中央的一排应用图标。行为应对齐 macOS Dock 的日常用法，而不是 Windows 任务栏的「每个窗口一个按钮」。

#### 4.1.2 功能点

**A1. 固定应用（Pinned）**

- 用户可把应用固定到 Dock。数据源优先：开始菜单 `.lnk`、已安装程序、用户指定的 `.exe`。
- 固定列表持久化到配置文件，记录：应用 id、显示名、启动路径、工作目录、参数、图标缓存键、顺序、是否「在 Launchpad 显示」。
- 默认预置一组（若存在则固定，不存在则跳过）：文件资源管理器、Microsoft Edge 或默认浏览器、设置（打开 AquaShell 设置）、记事本。不要预置任何付费或特定厂商游戏。

**A2. 运行中应用**

- 未固定但正在运行的应用，出现在固定区右侧（中间用很小的分隔线隔开，类似 macOS）。
- 同一应用的多个窗口**合并为一个图标**（不像 Windows 那样拆成多个）。
- 应用全部窗口关闭后，未固定图标从 Dock 移除（带 150ms 淡出）。

**A3. 运行指示点**

- 固定且正在运行的应用，图标正下方显示一个圆点（直径 4px，浅色，圆角）。
- 未运行则不显示圆点。
- 多个窗口不显示多个点（Phase 1 不做「多个点表示多个窗口」，以免误导；可在设置里预留开关，默认关）。

**A4. 点击行为**

- 未运行：启动应用，播放弹跳动画，直到主窗口出现或超时 8 秒。
- 已运行且只有一个窗口：激活该窗口（恢复最小化、提到前台、切换到窗口所在虚拟桌面若可实现；虚拟桌面切换 Phase 1 尽力而为）。
- 已运行且有多个窗口：第一次点击激活最近使用的窗口；连续第二次点击（300–400ms 内）在这些窗口间循环。也可在右键菜单列出窗口标题并跳转。
- 点击 Dock 上已经是前台的唯一窗口：Phase 1 **不**做「最小化该窗口」（避免和用户预期冲突），此行为可在设置中作为可选项，默认关。

**A5. 悬停放大（Magnification）**

- 鼠标在 Dock 图标上移动时，被悬停图标放大，左右邻居按距离衰减放大，形成曲线，类似 macOS。
- 默认最大缩放 1.8×，影响范围左右各 2 个图标。两个参数可在设置中调整（最大 1.4–2.2，范围 1–3）。
- 使用平滑曲线，推荐：`scale(i) = 1 + (maxScale-1) * cos_falloff(distance)`，其中 `distance` 是光标与图标中心的距离（以图标槽位宽为单位），超出范围则为 1。
- 放大时 Dock 整体宽度变宽，并向两侧对称扩展，避免图标互相重叠。图标之间的间距同步略增。
- 离开 Dock 后 80–120ms 内回到正常大小（`cubic-bezier(0.22, 1, 0.36, 1)`）。
- 关闭「放大效果」设置后，仅保留轻微 hover 高亮（1.08× 或背景圆片）。

**A6. 启动弹跳（Bounce）**

- 启动后图标沿垂直方向弹跳 1–2 次（或直到窗口出现，最多 8 秒）。
- 动画：位移幅度约 40% 图标高，周期约 500ms，缓动接近 `ease-in-out`。正在弹跳的图标仍可被点击（取消启动是 Phase 2，不做）。
- 若启动失败（进程立刻退出或找不到路径），停止弹跳并用系统通知或 Dock 图标短暂抖动提示。

**A7. 右键菜单**

至少包含：

- 若有多个窗口：列出各窗口标题，点击激活。
- 「打开」（未运行时）/「显示」（已运行时）。
- 「退出」：温和关闭该应用所有窗口（发 `WM_CLOSE`，不要 `TerminateProcess`，除非之后做「强制退出」且二次确认）。
- 「从 Dock 中移除」或「保留在 Dock 中」（切换固定）。
- 「在资源管理器中显示」。
- 分隔线后：「Dock 设置…」打开设置到 Dock 页。

菜单样式：圆角 10px、毛玻璃、12–13px 字体、分隔线、hover 高亮行。不要用系统原生灰色菜单作为最终 UI（开发期可用原生菜单做原型）。

**A8. 拖拽排序**

- 按住固定图标拖动可改顺序，松手后写入配置。
- 拖到 Dock 两端之外（垂直方向离开 Dock 约 80px）松手 = 「从 Dock 移除固定」（未运行则图标消失，运行中则退到右侧运行区）。需有视觉提示（图标半透明 + 「移除」标签）。
- 不支持在 Phase 1 把桌面文件拖进 Dock 成为「文档堆栈」（非目标）。但支持把 `.lnk` / `.exe` 从资源管理器拖到 Dock 以固定。

**A9. 自动隐藏**

- 设置项：始终显示 / 自动隐藏。默认「始终显示」（笔记本可用自动隐藏）。
- 自动隐藏：空闲且鼠标不在底部热区时，Dock 向下滑出，仅留 1–2px 热区（或底部 8px  Invisible hit area）。
- 鼠标到达屏幕下边缘，或有启动弹跳 / 需要注意的提示时，滑入。
- 滑入滑出时长 180–220ms，`cubic-bezier(0.22, 1, 0.36, 1)`。
- 全屏应用（见 4.7）时强制隐藏，即使设置为始终显示。

**A10. 垃圾桶 / 分隔件（可选，Phase 1 建议做最小版）**

- 右侧可有一个「回收站」图标：显示空/满状态，点击打开回收站，右键可「清空回收站」（需确认）。
- 若工作量不够，可推迟到 1.1，但要在配置里预留位置。

**A11. 图标来源**

- 用 `SHGetFileInfo` / `ExtractIconEx` / `IShellItemImageFactory` 提取高分辨率图标（至少 256×256 若可用），缓存为 PNG 到本地。
- UWP / Microsoft Store 应用要用 Appx 清单或 `IShellItemImageFactory`，不要假设只有 `.exe`。
- 文件资源管理器、设置等特殊目标要有单独的启动方式（`explorer.exe`、`ms-settings:`）。

#### 4.1.3 验收标准

| ID | 标准 |
| --- | --- |
| A-AC1 | 首次启动后 Dock 出现在主显示器底部居中，圆角毛玻璃托盘，默认图标尺寸 48px（100% DPI 下）。 |
| A-AC2 | 固定 8 个应用后重启进程，顺序与图标保持不变。 |
| A-AC3 | 启动未运行的固定应用，图标弹跳，应用主窗口出现后弹跳停止且出现运行点。 |
| A-AC4 | 关闭该应用所有窗口后，运行点消失；若未固定，图标从 Dock 移除。 |
| A-AC5 | 鼠标沿 Dock 快速滑过，放大曲线连续、无抖动撕裂，帧率目视平滑（≥60Hz 显示器上无明显掉帧）。 |
| A-AC6 | 拖拽第 3 个图标到第 1 个位置，松手后顺序立即更新且写入配置。 |
| A-AC7 | 右键「退出」能关闭记事本一类普通应用；对系统关键进程（explorer）不提供「退出」或需特别确认且默认不杀 explorer。 |
| A-AC8 | 打开自动隐藏后，鼠标离开 500ms 内 Dock 滑出；鼠标移到屏幕下沿 50ms 内开始滑入。 |
| A-AC9 | 150% DPI 下图标与托盘清晰，不模糊拉伸；命中区域与视觉一致。 |
| A-AC10 | Dock 自身不出现在 Alt-Tab 列表中。 |

#### 4.1.4 关键 API

- 窗口枚举与前台：`EnumWindows`、`GetWindowText`、`GetWindowThreadProcessId`、`IsWindowVisible`、`GetWindowLong(GWL_EXSTYLE)`、`GetAncestor(GA_ROOT)`、`SetForegroundWindow`（注意前台锁，需 `AllowSetForegroundWindow` / 附加线程输入的合法用法）、`ShowWindow(SW_RESTORE)`、`GetGUIThreadInfo`。
- 事件钩子：`SetWinEventHook`（`EVENT_SYSTEM_FOREGROUND`、`EVENT_OBJECT_CREATE/DESTROY/SHOW/HIDE`、`EVENT_SYSTEM_MINIMIZESTART/END`），回调里不要做重活，抛到工作队列。
- 启动：`ShellExecuteExW`、`IApplicationActivationManager`（UWP）、解析 `.lnk`（`IShellLink`）。
- 图标：`SHGetFileInfoW`、`ExtractIconExW`、`IShellItemImageFactory::GetImage`、`DestroyIcon`。
- 工作区 / AppBar：`SHAppBarMessage`、`SystemParametersInfo(SPI_GETWORKAREA)`、`GetMonitorInfo`。
- 回收站（若做）：`SHQueryRecycleBinW`、`SHEmptyRecycleBinW`。

---

### 4.2 模块 B — 顶部菜单栏（Phase 1，必须）

#### 4.2.1 描述

屏幕顶部一条细菜单栏，左侧为 Logo 菜单 + 当前前台应用名，右侧为状态图标和控制中心。风格接近 macOS 菜单栏，但**不要**在 Phase 1 去劫持其他应用的原生菜单（那属于高度侵入，放到 Phase 2 评估后默认不做）。

#### 4.2.2 功能点

**B1. 外观与占位**

- 高度：100% DPI 下 28px（可在 24–32 间配置）。毛玻璃或半透明深浅色随系统主题。
- 预留工作区，最大化窗口的标题栏从菜单栏下方开始，不被遮挡。
- 跨显示器：默认只在**主显示器**或「鼠标所在显示器」显示一条（设置二选一，默认主显示器）。其他显示器 Phase 1 可以不显示菜单栏，但要在文档和设置里写清。推荐实现：每个显示器一条，内容镜像，时钟按本机时区（不做城市时钟）。

**B2. 左侧 Logo 菜单（「苹果菜单」的替代）**

- 最左是 **AquaShell 自己的 Logo**（自制几何标，禁止使用 Apple 商标图形）。
- 点击弹出菜单，建议项：
  - 关于 AquaShell
  - 分隔线
  - 系统设置…（打开 Windows 设置主页 `ms-settings:`）
  - AquaShell 设置…
  - 分隔线
  - 睡眠（`SetSuspendState`，注意引入 `PowrProf`）
  - 重启 / 关机（调用系统对话框 `shutdown.exe /i` 或 `ExitWindowsEx`，**必须**先弹出确认，避免误触）
  - 分隔线
  - 退出 AquaShell（恢复任务栏与工作区）

**B3. 当前应用名**

- Logo 右侧显示前台应用的友好名称（优先窗口进程的 FileDescription / 快捷方式名，其次窗口标题的应用部分）。
- 自身壳层窗口获焦时，显示「AquaShell」。
- 桌面 / 无前台时显示「文件资源管理器」或「桌面」（二选一，默认「桌面」）。
- 点击应用名：Phase 1 弹出精简菜单——隐藏、最小化、关闭当前窗口（发 `WM_SYSCOMMAND` / `WM_CLOSE`）。不要承诺显示该应用的完整原生菜单栏。

**B4. 右侧状态区（从左到右可配置显示与顺序）**

默认显示：

1. **焦点 / 勿扰（可选）**：Phase 1 可只做图标占位，点击打开 Windows 专注辅助。
2. **音量**：根据系统音量与静音显示图标；点击打开控制中心或小型滑块。滚轮在图标上调节音量（步进 2%）。
3. **网络（Wi-Fi / 以太网）**：显示已连接 SSID 或「以太网」或「未连接」。点击打开控制中心网络页或 `ms-settings:network`。
4. **电池**（有电池才显示）：百分比 + 充电/放电图标；悬停提示剩余时间（若系统提供）。
5. **时钟**：默认 `周几 月日 时:分`（例如 `周日 11月29日 23:52`），点击弹出系统日历（Phase 1 可做简易月历，或打开 `ms-settings:dateandtime`）。时钟每分钟对齐更新，不要每秒全量重渲染整条菜单栏；若显示秒，仅刷新时钟文字。

**B5. 控制中心弹出层**

从右上角弹出，包含：

- Wi-Fi 开关（切换无线电。若 WinRT 调用失败，则降级为打开系统快速设置 / 设置页，并在 UI 标明）。
- 蓝牙开关（同上，失败则降级）。
- 勿扰 / 专注模式（尽力而为）。
- 夜间模式 / 深色模式切换（改应用自己的主题；系统深浅色切换作为可选，需谨慎写注册表或 `ITheme` 相关 API，失败则忽略）。
- 亮度滑块（笔记本电脑；使用 `WmiMonitorBrightness` 或 WinRT Display）。无亮度设备则隐藏。
- 音量滑块 + 静音。
- 底部：「显示器」/「声音」/「电源」快捷入口，打开对应 `ms-settings:` URI。

控制中心不是完整的 Windows Quick Settings 替代，做到常用开关即可。

**B6. 主题**

- 跟随系统浅色 / 深色，或强制浅/深。
- 浅色：浅灰半透明底、深色文字；深色：深色半透明底、浅色文字。
- 与 Dock 共用主题变量。

#### 4.2.3 验收标准

| ID | 标准 |
| --- | --- |
| B-AC1 | 启动后菜单栏贴齐主屏顶部，最大化「记事本」窗口时内容不被菜单栏遮挡。 |
| B-AC2 | 切换到 Edge / 资源管理器 / 桌面，左侧应用名在 200ms 内更新且正确。 |
| B-AC3 | 时钟显示本机时区，跨过整点/换日时正确更新，不出现错误星期。 |
| B-AC4 | 拔插充电时电池图标在 3 秒内更新；台式机无电池时不显示电池。 |
| B-AC5 | 断网 / 连上 Wi-Fi 后网络图标在 3 秒内更新。 |
| B-AC6 | 点击 Logo → 退出 AquaShell，任务栏恢复到启动前状态，工作区恢复。 |
| B-AC7 | 菜单栏不进入 Alt-Tab，点击 Logo 菜单时不把前台应用的标题栏状态弄乱（允许短暂获焦，关闭菜单后按设计返回或不抢焦点）。 |
| B-AC8 | 150% 与 100% DPI、以及主副屏 DPI 不一致时，菜单栏高度与文字清晰、不残缺。 |

#### 4.2.4 关键 API

- 前台应用：同 A 的 `SetWinEventHook(EVENT_SYSTEM_FOREGROUND)`，加 `GetForegroundWindow`。
- AppBar：`SHAppBarMessage(ABM_NEW, ABM_QUERYPOS, ABM_SETPOS, ABM_REMOVE)`，`APPBARDATA` 使用顶部边。
- 音量：WinRT `Windows.Media.Audio` 或 Core Audio `IAudioEndpointVolume`（`ActivateAudioInterface` / `IMMDeviceEnumerator`）。
- 网络：WinRT `NetworkInformation` / `WlanQueryInterface`；SSID 用 WLAN API。
- 电池：WinRT `Battery.AggregateBattery` 或 `GetSystemPowerStatus`；WMI `Win32_Battery` 作为回退。
- 亮度：`WmiMonitorBrightnessMethods` 或 WinRT `DisplayEnhancementOverride` / `BrightnessOverride`。
- 电源：`SetSuspendState`、`ExitWindowsEx`（需正确权限与确认框）。
- 主题：`ShouldAppsUseDarkMode` 或 `UISettings.ColorValuesChanged`。

---

### 4.3 模块 C — Launchpad 启动台（Phase 1，必须）

#### 4.3.1 描述

全屏（当前显示器）应用网格，类似 macOS Launchpad。数据来自 Windows 开始菜单快捷方式，而不是自己维护一套平行的应用商店。

#### 4.3.2 功能点

**C1. 唤出与关闭**

- 唤出方式：Dock 上的 Launchpad 图标（默认固定在最左或分隔前）；菜单栏 Logo 中的「启动台」；可配置热键（默认 `Ctrl+Alt+L`，避免和系统冲突）。
- 关闭：`Esc`、再次点击 Launchpad 图标、点击空白背景、开始拖出一个应用并启动后。
- 打开/关闭动画：背景 180ms 淡入到半透明暗色毛玻璃；图标从中心略微放大淡入（stagger 不超过 80ms，避免 100 个图标排队很久）。

**C2. 数据源**

扫描并合并：

- `%ProgramData%\Microsoft\Windows\Start Menu\Programs\**\*.lnk`
- `%AppData%\Microsoft\Windows\Start Menu\Programs\**\*.lnk`
- 已注册的 UWP / Store 应用（`Get-StartApps` 对应的 Win32/COM 枚举，如 `IStartMenuAppItems` 或 shell 文件夹 `shell:AppsFolder`）

去重规则：相同目标路径或相同 AppUserModelID 只保留一项。过滤：卸载程序、帮助文档、明显的 `Uninstall` / `Help` / `Release Notes` 快捷方式（可用文件名黑名单 + 启发式，并允许用户在设置中「显示全部」）。

**C3. 网格与分页**

- 每页网格默认 7 列 × 5 行（35 个）。在较小高度上自适应减少行数，保证图标+名称不裁切。
- 超出则分页。底部圆点指示页码。
- 分页手势：触控板/鼠标水平滑动、点击左右热区、`←` `→`、鼠标水平滚轮。
- 页切换动画 240ms，`cubic-bezier(0.22, 1, 0.36, 1)`，带轻微视差即可，不要过度。

**C4. 搜索**

- 顶部常驻搜索框（或按下任意可打印字符时聚焦搜索框，行为接近 Launchpad）。
- 按显示名过滤，支持拼音首字母（强烈建议 Phase 1 就做：中文用户刚需。可用现成 Rust / JS 拼音库，如 `pinyin-pro` 或 Rust `pinyin`）。匹配高亮。
- 搜索时取消分页，改为单页过滤结果。清空后回到原页。

**C5. 打开应用**

- 单击（默认）或双击（可配置，默认单击）启动并关闭 Launchpad。
- 启动后走与 Dock 相同的后端启动逻辑。

**C6. 文件夹分组**

- Phase 1 **不做**拖拽建组（Mac 那种文件夹）。可保留「开始菜单原有文件夹展开为分组标题」的只读分组，作为可选增强；做不完可扁平化展示。

**C7. 刷新**

- 启动时扫描；其后每 5 分钟或开始菜单目录变更（`ReadDirectoryChangesW`）时增量刷新。
- 扫描必须在后台线程，不能卡住 UI。

#### 4.3.3 验收标准

| ID | 标准 |
| --- | --- |
| C-AC1 | 在已安装不少于 20 个开始菜单应用的机器上，Launchpad 能列出其中绝大部分常用项（漏检率目视可接受，系统应用如设置、Microsoft Store 必须出现）。 |
| C-AC2 | 应用数超过一页时，左右翻页工作正常，圆点与当前页一致。 |
| C-AC3 | 搜索「edge」或浏览器中文名能定位到默认浏览器；搜索中文应用的拼音首字母能命中。 |
| C-AC4 | `Esc` 与点击空白都能关闭，并回到之前的前台窗口（尽力而为）。 |
| C-AC5 | 打开 Launchpad 期间，Spotlight 热键仍可用（或互斥但可预期：打开搜索时先关 Launchpad）。二者不要叠成无法关闭的状态。 |
| C-AC6 | 卸载一个应用后，最多 5 分钟或下次刷新后图标消失，不留下残缺项。 |

#### 4.3.4 关键 API

- 快捷方式：遍历文件系统 + `IShellLink` / `IPersistFile`。
- 应用文件夹：`SHGetKnownFolderPath`（`FOLDERID_Programs`、`FOLDERID_CommonPrograms`）、`shell:AppsFolder` 枚举（`IShellFolder` / `IEnumIDList`）。
- 目录监视：`ReadDirectoryChangesW` 或 `notify` crate。
- 启动：与 Dock 共用。

---

### 4.4 模块 D — Spotlight 搜索（Phase 1，必须）

#### 4.4.1 描述

按下 `Alt+Space` 在屏幕中央偏上弹出搜索框，可搜应用、用户文件，并计算简单表达式。不要做成完整 Windows Search 替代（不索引邮件、不跑自然语言问答）。

#### 4.4.2 功能点

**D1. 热键**

- 默认 `Alt+Space`。安装后检测冲突（例如部分输入法或 PowerToys）。若注册失败，自动尝试 `Ctrl+Space`、`Alt+Q`，并在首次启动提示用户到设置里修改。
- 使用 `RegisterHotKey`。与输入法冲突时，设置页必须能改键并持久化。
- 再次按热键或 `Esc` 或失焦：关闭。

**D2. 窗口行为**

- 弹出动画：120–160ms 淡入 + 6–8px 下移。
- 始终显示在当前鼠标所在显示器中央偏上（距顶约 22% 高度）。
- 打开时抢焦点并把输入法落到搜索框；关闭后不强制改回前台（避免闪烁），除非能稳定恢复。

**D3. 搜索类别与排序**

输入防抖 80–120ms。结果分区，优先级：

1. **计算**：若整段输入可解析为算术表达式（`1+2*3`、`sqrt(2)`、`2^10`、百分数、括号），置顶一行「= 结果」，回车复制结果到剪贴板并关闭。
2. **应用**：与 Launchpad 同一数据源，按前缀 / 子串 / 拼音匹配。
3. **文件**：在用户限定目录中按文件名搜索。默认范围：`文档`、`桌面`、`下载`、`图片`。可在设置中增删路径。Phase 1 不做全盘、不做内容全文检索。
4. **（可选）命令**：如「睡眠」「关机」「打开设置」，匹配到则执行（关机仍要确认）。

排序：精确前缀 > 拼音前缀 > 子串；最近打开的应用加权（记录最近 20 次启动）。

键盘：`↑↓` 选择，`Enter` 打开，`Tab` 不强制循环到隐藏控件。列表最多显示 8–10 条，可滚。

**D4. 文件索引**

- Phase 1 可用「查询时遍历 + 内存缓存」：后台预枚举默认目录的文件名（排除 `node_modules`、`.git`、体积巨大的目录），缓存 5–10 分钟。
- 单次按键查询应在 50ms 内对内存索引出结果；若目录极大（>10 万条目），要限制深度（默认 4 层）并在设置中说明。
- 不要依赖 Windows Search 服务（它常被关掉），但若存在 `Windows.Storage.Search` 可作为加速源。

**D5. 安全**

- 不执行用户输入的任意命令行。
- 打开文件用 `ShellExecuteEx` 的「用默认程序打开」。
- 计算器用受控表达式解析器（不要 `eval` 整段 JS）。

#### 4.4.3 验收标准

| ID | 标准 |
| --- | --- |
| D-AC1 | `Alt+Space`（或已改键）在任意普通应用中都能唤出，200ms 内可见可输入。 |
| D-AC2 | 输入 `notepad` 或「记事本」或 `jishiben` 拼音能选中记事本并回车启动。 |
| D-AC3 | 输入 `12*8+3` 置顶显示 99，回车后剪贴板为 `99`。 |
| D-AC4 | 在「文档」放一个独特文件名，搜索该名称能出现并打开。 |
| D-AC5 | `Esc` 或点空白关闭；关闭后热键仍可再次打开。 |
| D-AC6 | 热键与 AquaShell 退出后注销干净，不再占用系统热键。 |

#### 4.4.4 关键 API

- `RegisterHotKey` / `UnregisterHotKey`，消息循环处理 `WM_HOTKEY`（Tauri 要用专门线程或 hook 进消息泵）。
- 文件枚举：`WalkDir` 类遍历 + 排除规则；或 Windows Search COM（可选）。
- 打开：`ShellExecuteExW`。
- 剪贴板：Tauri clipboard 插件或 `OpenClipboard`。

---

### 4.5 模块 E — 设置、配置与生命周期（Phase 1，必须）

#### 4.5.1 功能点

- 设置窗口（普通窗口）：常规、Dock、菜单栏、Launchpad、搜索、关于。
- 常规：开机启动、主题（跟随系统/浅/深）、语言（先中文，预留英文资源键）、退出时恢复任务栏。
- 关于：版本号、开源许可、第三方字体与库致谢。明确「非 Apple 产品、未与 Apple 关联」。
- 首次启动向导（简短 2–3 步）：说明将自动隐藏任务栏、请求必要权限、选择是否开机启动。提供「一键恢复 Windows 默认桌面」按钮（退出并还原）。
- 日志：`%LOCALAPPDATA%\AquaShell\logs\`，按日切割，默认保留 7 天。级别 info。不要记录用户完整文件路径以外的敏感内容（不必上传）。
- 单实例：第二次启动时激活已有实例的设置或前台壳层，不复制菜单栏/Dock。

#### 4.5.2 验收标准

| ID | 标准 |
| --- | --- |
| E-AC1 | 关闭「开机启动」后，重启 Windows 不再自动运行；再打开后下次开机运行。 |
| E-AC2 | 异常退出（任务管理器结束进程）后，再次手动启动能自修复 AppBar；若任务栏被留下隐藏，启动时或设置中的「修复任务栏」能恢复。建议再加一个独立的 `AquaShell-Recover.bat` 或注册表恢复说明。 |
| E-AC3 | 配置文件损坏时使用默认配置启动，并把坏文件备份为 `.bak`，不要崩溃循环。 |

---

### 4.6 模块 F — 多显示器、DPI、全屏与游戏（Phase 1，必须处理）

这些不是独立「功能卖点」，但是不做就会显得产品不可用。

**F1. DPI**

- 进程清单启用 `Per-Monitor DPI Aware V2`。
- 所有窗口尺寸、热区、图标缓存按显示器缩放。图标至少缓存 128 和 256 两档。
- 窗口被拖到另一 DPI 的显示器时（设置窗），立即重新缩放。

**F2. 多显示器**

- Dock：设置「仅主屏」或「跟随鼠标所在屏」（默认仅主屏）。不要在所有屏同时显示多个可交互 Dock（Phase 1 易出双焦点 bug）。
- 菜单栏：默认仅主屏；可选每屏一条。
- 应用最大化工作区按该屏的 AppBar 计算。
- 插拔显示器时重新布局，避免 Dock 留在虚拟坐标黑洞里。

**F3. 全屏与游戏**

- 检测前台窗口是否全屏（窗口矩形覆盖整屏且无边框，或 `SHQueryUserNotificationState` 返回 `QUNS_RUNNING_D3D_FULLSCREEN` / `QUNS_BUSY` / `QUNS_PRESENTATION_MODE`）。
- 满足时：隐藏 Dock 与菜单栏，**暂时撤销 AppBar 占位**（否则游戏可能出现黑边或鼠标停靠异常），不要抢焦点、不要置顶盖住游戏。
- 退出全屏 300ms 后再显示（防游戏启动闪烁）。
- 全屏期间 `Alt+Space` 默认仍可用（可设置「全屏禁用热键」）。

**F4. 虚拟桌面**

- Phase 1：Dock 显示所有虚拟桌面上的运行应用（不按桌面过滤）。切换窗口时若窗口在其他桌面，尽力调用虚拟桌面 API（`IVirtualDesktopManager`）切过去。做不到就只激活失败并在日志记录，不得崩溃。

#### 4.6.1 验收标准

| ID | 标准 |
| --- | --- |
| F-AC1 | 主屏 150%、副屏 100% 时，菜单栏与 Dock 在各自屏上清晰且位置正确（按设置）。 |
| F-AC2 | 全屏进入《任何全屏游戏或 F11 浏览器》时，条栏消失且游戏使用整屏；退出后条栏与工作区恢复。 |
| F-AC3 | 拔掉副屏后 Dock 不会消失在不可见区域。 |

---

### 4.7 性能、资源与稳定性目标

| 指标 | 目标 |
| --- | --- |
| 空闲 CPU（1 分钟平均，无动画） | < 1%（4 核以上机器上接近 0.3%） |
| 空闲工作集内存 | < 200 MB，争取 < 150 MB |
| 安装包体积（不含 WebView2 运行时） | < 15 MB 压缩包为宜，硬上限 30 MB |
| Dock 悬停动画 | 在 120Hz / 60Hz 下目视流畅，避免整窗每帧截图 |
| 前台切换到菜单栏更新 | < 200 ms |
| Spotlight 弹出 | < 200 ms |
| 启动到 Dock 可见 | < 2 s（热启动，SSD） |
| WinEventHook 回调 | 不在回调里做 IO / 提取图标；不漏消息导致卡顿 |

稳定性：

- 钩子失败、图标提取失败、某个应用路径失效，都要降级而不是退出进程。
- Rust 侧对 Win32 返回值全面检查，前端对 command 错误有 toast 或静默降级。
- 长时间运行（8 小时）内存不得持续线性上涨（图标缓存设上限，例如 512 个 PNG / 200MB 磁盘缓存）。

---

## 5. 视觉与交互规范

### 5.1 版权与品牌（必须遵守）

- **禁止**分发、内置或引导用户安装 Apple 的 San Francisco 字体、官方 macOS 壁纸、官方图标、启动声音、苹果 Logo。
- Logo 与产品名不得包含 `Mac`、`Apple`、`Macintosh` 作为商标式使用。内部可以写「macOS 风格」，关于页必须声明非关联。
- 字体：优先使用系统已有字体栈：`"Segoe UI Variable", "Segoe UI", "PingFang SC", "Microsoft YaHei UI", sans-serif`。可**可选**捆绑开源字体 **Inter**（SIL OFL）作为西文界面字体，中文继续走雅黑 / 微软雅黑 UI / 宋体回退。不要捆绑盗版 SF。
- 图标风格：使用自己绘制的线性 / 面性图标，或开源集（Lucide、Phosphor、Fluent 改色），不要直接抠 macOS 系统截图。
- Dock 应用图标使用应用本身的 Windows 图标，这是正常行为。

### 5.2 尺寸（以 100% DPI CSS 像素为基准）

| 元素 | 值 |
| --- | --- |
| 菜单栏高度 | 28 |
| 菜单栏左右内边距 | 12 |
| 菜单栏字号 | 13 |
| 菜单栏图标 | 14–16 |
| Dock 图标默认 | 48 |
| Dock 图标最大（放大后） | 48 × 1.8 = 86.4 |
| Dock 图标间距（常态） | 8 |
| Dock 托盘内边距 | 垂直 8，水平 12 |
| Dock 托盘圆角 | 20 |
| Dock 运行点 | 直径 4，距图标 4 |
| Launchpad 图标 | 72，名称 12，行距 16 |
| Spotlight 宽度 | 680，圆角 16，输入字号 20 |
| 控制中心宽度 | 320，圆角 16，内边距 14 |
| 弹出菜单圆角 | 10，项高度 28 |

所有尺寸乘以显示器缩放。允许在设置中把 Dock 图标改为 36 / 48 / 64。

### 5.3 颜色与材质

CSS 变量示例（深色）：

```css
:root[data-theme="dark"] {
  --bg-bar: rgba(30, 30, 30, 0.72);
  --bg-popover: rgba(40, 40, 40, 0.78);
  --border: rgba(255, 255, 255, 0.10);
  --text: rgba(255, 255, 255, 0.92);
  --text-secondary: rgba(255, 255, 255, 0.62);
  --separator: rgba(255, 255, 255, 0.12);
  --highlight: rgba(255, 255, 255, 0.12);
  --accent: #0a84ff;
  --shadow: 0 8px 32px rgba(0, 0, 0, 0.35);
}
```

浅色把背景改为 `rgba(245, 245, 247, 0.78)`，文字近黑。

材质优先级：

1. Tauri 2 窗口特效：`acrylic` 或 Windows 11 `mica` / `tabbed`（菜单栏用 mica 或 acrylic，Dock 用 acrylic）。
2. 不支持时 CSS `backdrop-filter: blur(24px) saturate(1.4)`。
3. 再不行用半透明实色，保证文字对比度 ≥ 4.5:1。

阴影克制，不要「发光描边」廉价效果。

### 5.4 动画

| 动画 | 时长 | 曲线 |
| --- | --- | --- |
| Dock 放大跟随 | 变换用 80–120ms；指针移动本身是连续插值 | `cubic-bezier(0.22, 1, 0.36, 1)` |
| Dock 弹跳 | 周期 ~500ms，最多 8s | 近似重力的 ease-in-out |
| Dock / 菜单栏自动隐藏 | 200ms | 同上 |
| Spotlight 出现 | 140ms | 同上 |
| Launchpad 出现 | 180ms | 同上 |
| 翻页 | 240ms | 同上 |
| 弹出菜单 | 80–100ms | ease-out |

原则：用户指针造成的放大要**跟手**，不要滞后明显；出现/消失可以稍有弹性，但不要弹两次。尊重系统「显示动画」关闭设置：若用户关闭动画，所有时长归 0。

减少动画开销：Dock 放大尽量只 transform 图标，不要每帧向 Rust 发 IPC。

### 5.5 无障碍（Phase 1 最小）

- 所有可点击元素有可辨识 hover / focus。
- Spotlight 与设置可用键盘完整操作。
- 菜单栏时钟对屏幕阅读器可读（后期可加 UIA，Phase 1 不强制）。
- 不要仅用颜色表达充电状态。

---

## 6. Phase 2 — 可选、高风险能力（默认不做）

以下功能**不要**在 MVP 实现。文档写清楚是为了防止 agent 擅自「做完整 Mac」。若作者后续要坚持做，必须单独开分支，并先读本节风险。

### 6.1 窗口红绿灯按钮（Traffic Lights）

把其他应用标题栏左边画上红黄绿按钮，或叠加一层按钮。

**为什么难且不稳定：**

- 其他进程的标题栏由 DWM / 应用自己绘制（Win32、WinUI、Electron、游戏各不相同）。
- 常见做法是 **DLL 注入 + 子类化窗口过程**，或在外部用分层窗口「贴」在标题栏上并跟踪位置。注入会被杀毒软件报病毒、会触发反作弊（游戏秒封）、会使目标应用崩溃。
- 高精度贴窗也容易在 DPI 变化、最大化、自定义标题栏（Chrome、VS Code、Office）上错位。

**建议替代：**

- 不要注入。最多：在菜单栏应用名菜单里提供关闭 / 最小化 / 最大化。
- 或仅对自己的窗口（设置、关于）画红绿灯，作为视觉彩蛋。

### 6.2 精灵最小化动画（Genie）

窗口最小化掉进 Dock 图标的扭曲动画。需要窗口缩略图（`DwmRegisterThumbnail`）和自己合成。部分窗口没有缩略图，游戏和受保护窗口会失败。工作量大，收益纯视觉。可研究，但不作为完成标准。

### 6.3 Mission Control（调度中心）

把所有窗口摊开、按虚拟桌面分组。等于自己做一套 Task View。需要大量窗口缩略图、虚拟桌面 API、动画和命中测试。可引导用户按 `Win+Tab` 使用系统任务视图，或做一层更美观的外壳但不要承诺「一模一样」。

### 6.4 触控板手势

三指 / 四指滑动调出调度中心、桌面。Windows 已有精确触摸板手势，抢注册容易冲突。若做，应使用 Windows Precision Touchpad 的公开 API / 热键挂钩，并允许关闭。不要装内核驱动。

### 6.5 完整应用菜单栏劫持

把 Word、Chrome 的菜单挪到顶部菜单栏。在 Windows 上几乎不可通用完成，仅对极少数 Win32 菜单有效。**明确列为不会做。**

### 6.6 Phase 2 若开工的验收前置

- 默认关闭，设置里手动开启，并显示风险警告（反作弊、杀毒、不稳定）。
- 不注入则不开启「红绿灯叠加」。
- 任何注入方案必须开源、可审计、默认关闭，且文档写明「游戏请关闭」。

---

## 7. 配置文件

路径：`%APPDATA%\AquaShell\config.json`（Roaming）。图标缓存：`%LOCALAPPDATA%\AquaShell\icon-cache\`。日志：`%LOCALAPPDATA%\AquaShell\logs\`。

读写要原子：先写 `config.json.tmp`，再 `MoveFileEx` 替换。版本字段 `schemaVersion`，启动时迁移。

```json
{
  "schemaVersion": 1,
  "general": {
    "language": "zh-CN",
    "theme": "system",
    "startOnBoot": false,
    "hideSystemTaskbar": true,
    "restoreTaskbarOnExit": true,
    "disableAnimations": false
  },
  "dock": {
    "iconSize": 48,
    "magnificationEnabled": true,
    "magnificationMaxScale": 1.8,
    "magnificationRange": 2,
    "autoHide": false,
    "position": "bottom",
    "monitor": "primary",
    "showRunningIndicator": true,
    "showRecycleBin": true,
    "showUnpinnedRunningApps": true,
    "clickMinimizesIfFrontmost": false,
    "pinned": [
      {
        "id": "app.explorer",
        "name": "文件资源管理器",
        "kind": "shell",
        "target": "explorer.exe",
        "args": "",
        "workingDirectory": "",
        "appUserModelId": "",
        "iconCacheKey": "explorer.exe"
      },
      {
        "id": "app.launchpad",
        "name": "启动台",
        "kind": "internal",
        "target": "launchpad",
        "args": "",
        "workingDirectory": "",
        "appUserModelId": "",
        "iconCacheKey": "internal.launchpad"
      }
    ]
  },
  "menuBar": {
    "enabled": true,
    "height": 28,
    "monitor": "primary",
    "clockFormat": "ddd M月d日 HH:mm",
    "showSeconds": false,
    "items": ["volume", "network", "battery", "clock"]
  },
  "launchpad": {
    "columns": 7,
    "rows": 5,
    "openWith": "hotkey-or-dock",
    "hotkey": "Ctrl+Alt+L",
    "clickToOpen": "single",
    "showAllShortcuts": false
  },
  "spotlight": {
    "hotkey": "Alt+Space",
    "searchFiles": true,
    "searchDepth": 4,
    "maxIndexEntries": 80000,
    "paths": ["Desktop", "Documents", "Downloads", "Pictures"],
    "enableCalculator": true,
    "disableInFullscreen": false
  },
  "recent": {
    "appIds": []
  }
}
```

`kind` 枚举：`exe` | `lnk` | `uwp` | `shell` | `internal`。未知字段必须忽略（前向兼容）。无效 pinned 项跳过并在设置里标红，不要让整个 Dock 空白。

---

## 8. 仓库结构

Phase 1 使用第 2.1 节的 C# / WPF 降级方案，目标框架为 .NET 8。构建、测试和恢复步骤见 `README.md`。

```text
macOS/
  AquaShell.sln
  README.md
  PRD.md
  LICENSE
  licenses/                   # 第三方许可
  src/AquaShell/
    App.xaml.cs               # 生命周期、单实例与恢复入口
    Apps/                     # 应用索引、运行窗口、启动与图标
    Core/                     # 配置、日志与用户数据路径
    Native/                   # Win32、Shell 与 COM 声明
    Search/                   # 匹配、拼音、计算器与文件索引
    Shell/                    # 窗口编排、AppBar、热键、全屏与任务栏
    SystemStatus/             # 音量、网络、电源与设备
    UI/                       # WPF 窗口、交互和主题
  tests/AquaShell.Tests/
  tools/PinyinTableGen/
  scripts/AquaShell-Recover.bat
  dist/                       # 本机发布产物
```

### 8.1 Tauri 方案参考

```text
aquashell/
  README.md
  PRD.md                 # 可复制本文
  LICENSE                # 建议 MIT 或 Apache-2.0
  package.json
  tsconfig.json
  vite.config.ts
  index.html
  src-tauri/
    Cargo.toml
    tauri.conf.json
    build.rs
    capabilities/        # Tauri 2 权限
    icons/               # 自制应用图标
    src/
      main.rs
      lib.rs
      app.rs             # 生命周期、单实例、退出还原
      config.rs
      logging.rs
      error.rs
      windows_api/
        mod.rs
        taskbar.rs
        appbar.rs
        windows_enum.rs
        win_events.rs
        icons.rs
        launch.rs
        hotkeys.rs
        audio.rs
        network.rs
        power.rs
        recycle_bin.rs
        dpi.rs
        fullscreen.rs
        virtual_desktop.rs
      models/
        app_entry.rs
        window_info.rs
      search/
        mod.rs
        calculator.rs
        indexer.rs
      commands/          # 暴露给前端的 command
        mod.rs
  src/
    main.tsx
    App.tsx
    styles/
      tokens.css
      global.css
    windows/
      dock/
      menubar/
      launchpad/
      spotlight/
      control-center/
      settings/
      context-menu/
    hooks/
    lib/
      ipc.ts
      animation.ts
      pinyin.ts
  public/
    fonts/               # 仅 Inter 等开源字体
    images/              # 自制 logo
```

约定：

- 前端每个窗口一个入口或同一 SPA 按 `windowLabel` 分路由。
- Win32 调用全部收在 `windows_api/`，不要在 `commands` 里散落 `unsafe`。
- 每个 `unsafe` 块写三行注释：不变式、调用者保证、失败策略。
- 公共结构体用 `serde` 在前后端共享形状，字段用 camelCase 到 TS。

---

## 9. 里程碑（按可交给 agent 的小步骤拆分）

每一步都应该能独立编译、手动点一点验证。不要让 agent 一次实现整个产品。

### Milestone 0 — 仓库与空壳（0.5–1 天）

- 用 `create-tauri-app` 建项目（React + TypeScript + 包管理器 pnpm 或 npm）。
- 配置多窗口框架：先做出两个透明、无边框、置顶、skipTaskbar 的窗口（顶 28px 条、底居中一条）。
- 打开 acrylic；DPI 感知；单实例。
- **完成标准：** `tauri dev` 后屏幕顶底各有一条半透明棒，Alt-Tab 看不见它们。

### Milestone 1 — 配置、日志、退出还原（0.5 天）

- 读写第 7 节 JSON；损坏恢复；日志。
- 退出时占位回调先写空实现，把生命周期跑通。

### Milestone 2 — 隐藏任务栏 + AppBar 预留（1 天）

- 实现任务栏自动隐藏与恢复（含异常退出的尽力恢复）。
- 顶部 AppBar 预留，用记事本最大化验收。
- 插拔显示器、分辨率变化时重建。

### Milestone 3 — 图标提取与应用模型（1 天）

- 枚举开始菜单 + AppsFolder；提取高清图标缓存。
- 命令：`list_installed_apps`、`launch_app`、`get_icon`。
- 用临时设置页列表 + 点击启动验证。

### Milestone 4 — 窗口跟踪（1–2 天）

- `SetWinEventHook` + `EnumWindows` 维护「运行中应用」列表（去工具窗口、去不可见窗口、合并进程）。
- 事件推到前端。处理钩子线程与 Tauri 运行时的线程边界。
- 用一个小列表 UI 验证：打开/关闭记事本，列表正确。

### Milestone 5 — Dock UI（2 天）

- 固定列表 + 运行中区 + 指示点 + 启动/激活 + 弹跳 + 悬停放大 + 拖拽排序 + 右键菜单 + 自动隐藏。
- 对照 4.1.3 全部验收。

### Milestone 6 — 菜单栏与控制中心（2 天）

- Logo 菜单、应用名、时钟、音量、网络、电池、控制中心。
- 对照 4.2.3。

### Milestone 7 — Launchpad（1–2 天）

- 全屏层、网格分页、搜索（含拼音）、扫描刷新。
- 对照 4.3.3。

### Milestone 8 — Spotlight（1–2 天）

- 热键、计算器、应用、文件索引、最近项。
- 对照 4.4.3。

### Milestone 9 — 全屏 / 多屏 / 性能打磨（1–2 天）

- 第 4.6、4.7 节。开机启动。首次向导。「修复任务栏」工具。
- 用任务管理器看空闲 CPU / 内存；用全屏游戏或 F11 验收。

### Milestone 10 — 打包与文档（0.5 天）

- 图标、关于页免责声明、README 安装与卸载（卸载必须恢复任务栏）、已知问题。
- 打出 msi / nsis。

Phase 2 不列入上述里程碑。

### 给编码 agent 的第一条可粘贴提示词

把下面整段原样发给 Codex / Kiro / Qoder（把路径改成你的项目目录）。先只做 Milestone 0，不要让它一次做完全部。

```text
你在 Windows 11 上从零创建项目 AquaShell。这是一个用 Tauri 2 + React + TypeScript + Rust 做的 macOS 风格桌面壳层。完整需求在仓库的 PRD.md，请先读完再写代码。

现在只实现 Milestone 0，不要做 Dock 逻辑、不要做菜单功能、不要写注入、不要下载任何 Apple 字体或苹果商标资源。

具体任务：
1. 用官方 create-tauri-app 方式初始化（React + TS + vite）。进程启用 Per-Monitor DPI V2。
2. 配置两个无边框透明窗口：
   - menubar：贴主显示器顶部，高度按 28 CSS px 乘缩放，宽等于该屏宽度，skipTaskbar，始终置顶但不要 TOPMOST 到压过全屏游戏（先用普通 alwaysOnTop，后续里程碑再改）。
   - dock：底部水平居中，高度约 64，宽度约 400 的占位圆角矩形。
3. 两个窗口都不要出现在 Alt-Tab。背景使用 Acrylic 或半透明深色（rgba(30,30,30,0.72)），圆角符合 PRD 第 5 节。
4. 单实例启动。窗口不能用默认系统标题栏。
5. README 里用中文写如何 tauri dev。不要提交构建产物。

完成后说明：如何运行、你做了哪些窗口参数选择、下一步应按 PRD 的 Milestone 1 做什么。
```

后续每完成一个里程碑，对新会话说：「请阅读 PRD.md，当前已完成到 Milestone N，现在只实现 Milestone N+1，对照该节验收标准，不要提前做后面的模块。」

---

## 10. 测试清单

开发者手动回归（每个 Milestone 结束跑相关项；发版本前全跑）：

### 10.1 安装与生命周期

- [ ] `tauri dev` 与正式包装包均可启动，且不能双开。
- [ ] 首次向导可跳过；「退出 AquaShell」恢复任务栏。
- [ ] 任务管理器结束进程后，再启动或运行恢复脚本，任务栏可见。
- [ ] 关机 / 重启过程中不会留下永久隐藏的任务栏（抽测一次）。
- [ ] 开机启动开/关均符合设置。

### 10.2 Dock

- [ ] 固定、取消固定、拖拽排序、重启后保持。
- [ ] 从资源管理器拖入 `.exe` / `.lnk` 可固定。
- [ ] 启动弹跳、运行点、多窗口切换、右键退出。
- [ ] 放大动画平滑；关闭放大后无残余变形。
- [ ] 自动隐藏与「始终显示」切换正确。
- [ ] 失效路径的固定项有损坏标识，点击给出明确错误，不崩。

### 10.3 菜单栏与控制中心

- [ ] 最大化窗口不被遮挡。
- [ ] 前台应用名正确（经典 Win32、UWP、Electron 各测一个）。
- [ ] 时钟、电池插拔、静音、断网。
- [ ] 控制中心滑块可改音量；无亮度设备时隐藏亮度。
- [ ] 退出 / 关机菜单有确认。

### 10.4 Launchpad 与 Spotlight

- [ ] 常见应用可见；搜索中文、英文、拼音。
- [ ] 分页、Esc、空白关闭。
- [ ] `Alt+Space` 计算器、打开应用、打开文档目录中的文件。
- [ ] 注销热键成功。

### 10.5 环境矩阵

- [ ] 100%、125%、150%、200% 缩放。
- [ ] 单屏、双屏不同 DPI、拔插副屏。
- [ ] 浅色 / 深色系统主题。
- [ ] 笔记本（有电池、亮度、Wi-Fi）与台式机（无电池）。
- [ ] 全屏游戏或 F11 浏览器进退。
- [ ] 中文 IME 输入时 Spotlight 能输入汉字（热键不与输入法死锁）。

### 10.6 性能

- [ ] 空闲 1 分钟 CPU / 内存达到第 4.7 节目标。
- [ ] 打开 30 个窗口后 Dock 仍跟手，钩子无显著延迟。
- [ ] 连续打开 Spotlight 50 次无泄漏到明显涨内存。

---

## 11. 已知陷阱与实现约束

1. **`SetForegroundWindow` 经常失败。** Windows 有前台锁。需要在热键或用户点击的输入上下文中激活；必要时 `AttachThreadInput` 要成对恢复，避免系统鼠标异常。不要用不停 `SetWindowPos(HWND_TOPMOST)` 抢焦点。
2. **`SetWinEventHook` 必须落在有消息循环的线程，且进程内 out-of-context 要处理跨线程。** 回调里只入队。忘记卸载钩子会造成泄漏或关机挂起。
3. **过滤窗口很难一次做对。** 必须排除：不可见、`WS_EX_TOOLWINDOW`、零面积、AquaShell 自己、UWP 框架宿主的中间窗口、带 `ITaskbarList` 隐藏标记的窗口。以「用户在系统任务栏里能看到的应用」为对标（在隐藏系统任务栏前先对照）。
4. **UWP / Appx / 快捷方式启动方式不同。** 不要只 `CreateProcess` 一个 exe。商店应用常常没有稳定 exe 路径，要用 AUMID。
5. **图标句柄泄漏。** 每次 `ExtractIcon` / `SHGetFileInfo` 拿到的 `HICON` 必须 `DestroyIcon`。位图同理。缓存以文件为单位，不要每帧提取。
6. **AppBar 与多屏是老坑。** 错误的 `ABM_SETPOS` 会把工作区搞乱，直到重启 explorer。实现 `ABM_REMOVE` 的全路径（正常退出、panic、更新）。开发时可写一个桌面快捷方式「修复工作区」：显示任务栏 + 重启 `explorer.exe`（仅作为恢复工具，并警告会闪一下桌面）。
7. **改任务栏设置要可逆。** 不要假定每台机器任务栏都在底部。有人用第三方任务栏（StartAllBack、ExplorerPatcher），冲突时检测到就不要强改，改为提示。
8. **DPI 与 WebView 缩放。** 可能出现「窗口按物理像素排，Web 内容又缩一次」的双倍缩放。要在 Tauri / WebView 设置上验证 150% 只有一重缩放。
9. **全屏游戏 vs TOPMOST。** 壳层窗口如果 `HWND_TOPMOST`，会盖住某些游戏或导致鼠标停在底边时任务栏式滑出。全屏时不仅要 hide，还要去掉 topmost / AppBar。
10. **全局热键与输入法。** `Alt+Space` 在部分中文输入法或 IDE 中有冲突。必须可改键。注册失败要提示，不要静默没有搜索。
11. **WebView2 未安装。** Windows 11 通常有，但精简系统可能没有。安装程序要检测并提示安装运行时。
12. **防病毒误报。** 即使不注入，改任务栏、注册全局热键、自启动也可能被报。保持开源、签名（若有）、避免从网上下载可执行内存加载。不要做进程注入，可大幅降低误报。
13. **中文路径与编码。** 全部用 UTF-16 Win32 API（`*W`），Rust 侧 `OsString` / `windows::core::PCWSTR`，不要在 ANSI API 和 UTF-8 之间猜。
14. **时间与时区。** 时钟用本地时区；不要写死 UTC。夏令时与用户改时区时要更新（对本项目默认中国时区也要正确显示「本地」）。
15. **不要在前端保存用户密码或系统密钥。** 本项目不需要账号。
16. **代理软件（如 FlClash、系统代理）与网络图标。** 「能上网」和「Wi-Fi 已连接」不是一回事；状态以系统接口为准。
17. **动画性能。** 不要用 `setInterval` 16ms 重绘整个 Dock DOM 树。用 CSS transform + 指针坐标的 rAF 计算 scale。
18. **版权。** 再强调一次：不准把 Apple 的设计资源打包进仓库。

---

## 12. 开源许可与关于页文案（建议）

产品许可由作者自定（建议 MIT）。关于页使用类似文案：

> AquaShell 是一个独立的开源项目，用于在 Windows 上提供接近 macOS 的桌面交互。它与 Apple Inc. 没有任何从属或合作关系。macOS、Mac 和 Apple 是 Apple Inc. 的商标。本应用不包含 Apple 的专有字体、图标或系统组件。

---

## 13. 给作者的实施建议

你已经会前端和 C，Rust 语法可以边写边学；Win32 的概念（窗口句柄、消息循环、宽字符 API）和你在 C 里见到的一致，只是换了语言绑定。建议：

1. 把本文和 `create-tauri-app` 放到同一个仓库，agent 才能对照验收标准改代码。
2. 一次只喂一个 Milestone。完成后自己按清单点一遍，再进入下一步。
3. 先在你自己的天选 5 Pro（Windows 11、常见 150% DPI、常开代理和游戏）上作为第一试验机，尽早测全屏游戏和 DPI。
4. 遇到 agent 想加注入、想下载 SF 字体、想改成 Electron、想一次性写完 Phase 2，直接驳回并指向本文 1.3、2.1、第 6 节。
5. 若 Tauri 环境安装困难，可以改用 WinUI 3 / WPF + C#，但要先改第 8 节目录并保持功能验收不变。

本文是 Phase 1 的唯一功能基准。与代码冲突时，以可测试的验收标准为准，并回写本文修订记录。

---

## 修订记录

| 版本 | 日期 | 说明 |
| --- | --- | --- |
| 1.0 | 2026-11-29 | 初稿：Phase 1 MVP 全模块规格 + Phase 2 风险说明，供作者自行搭建 |
| 1.0.1 | 2026-11-30 | 记录 C# / WPF 与 .NET 8 工程布局，以及 Windows x64 独立版和运行时依赖版 ZIP。复测 Dock 菜单、设置页、单实例和任务栏恢复。安装器、环境矩阵和空闲内存目标仍在验收范围内。 |
