# AquaShell 原生主线 — 产品需求文档（PRD-native）

> 版本 1.0 · 2026-11-30  
> 本文是 **AquaShell 原生（Zig + C / Win32）主线** 的唯一功能基准，供作者交给 Codex / Kiro / Qoder 按里程碑实现。  
> **不要修改** 同目录的 `PRD.md`。那份文档描述的是已完成的 C# / WPF 参考实现，以及最初的 Tauri 方案，仅作功能对照，不再作为主线实现依据。

---

## 0. 决策与阅读对象

### 0.1 已做出的产品决策（不可擅自推翻）

1. **主线是纯原生壳层。** 当前原型在 `src/AquaShell.NativePreview/`，发布预览在 `dist/AquaShell-NativePreview/`。本机实测常驻工作集约 **34 MB**，远低于 WPF 版（打开各界面后仍高于 200 MB）。主线目标是在这个量级上把功能补到与 macOS 日常使用尽量一致，并追求更好的性能。
2. **C# / WPF 的 `src/AquaShell/` 降为功能参考实现。** 行为、文案、配置字段、验收标准以 WPF 版已经做对的部分为准；视觉和性能以原生为准。禁止把 WPF 运行时重新做成常驻依赖。过渡期允许按需拉起 WPF 面板（启动台 / 设置 / 控制中心 / 日历），但每个模块被原生替换后必须拆掉对应依赖。
3. **工作量不是约束。** 不要为了赶工砍动画质量、命中精度、多屏或中文输入。一次仍然只做一个里程碑，但每个里程碑要做到可验收，而不是“能编译就过”。
4. **Quick Look（空格预览）首版已获准启动。** 使用 Windows 系统接口和原生面板，范围见第 6.1 节。
5. **Phase 2**（窗口红绿灯、精灵最小化、Mission Control、触控板手势、劫持其他应用菜单）默认不做；若开工必须先过风险验收。

### 0.2 给编码 agent 的硬规则

- 先读本文，再读参考实现（需要行为细节时打开 `src/AquaShell/` 对应模块），最后改原生代码。
- 与本文冲突时，以本文可测试的验收标准为准，并回写本文修订记录。
- 禁止：默认要求管理员、关闭 UAC、注入 `explorer.exe` 或其他进程、打包 Apple 字体/商标/官方图标、引入 .NET / Electron / WebView2 作为常驻运行时、把主线改回 WPF。
- 禁止静默吞掉热键注册失败、AppBar 失败或任务栏恢复失败。
- 不要一次做完全部模块。完成一个里程碑后停下来，对照该节验收标准说明做了什么。

### 0.3 与 `PRD.md` 的关系

| 文档 | 角色 |
| --- | --- |
| `PRD-native.md`（本文） | 原生主线的功能、架构、移植对照、里程碑 |
| `PRD.md` | 历史文档 + WPF 参考实现规格；模块编号（A–F）在对照表中沿用，便于对照 |
| `src/AquaShell/` | 功能参考（Dock 点击循环、配置归一化、拼音、计算器、任务栏恢复等） |
| `src/AquaShell.NativePreview/` | 主线起点，不是最终架构 |

---

## 1. 背景与目标

### 1.1 背景

AquaShell 要在 Windows 11 上提供接近 macOS 的桌面交互：底部 Dock、顶部菜单栏、Launchpad、Spotlight、控制中心与设置。作者的第一试验机是华硕天选 5 Pro（Windows 11 x64，常见 150% DPI，常开代理与游戏）。

WPF 参考实现已经把 Phase 1 功能基本跑通，但空闲/工作内存达不到轻量壳层目标。原生预览用 Zig/C + GDI/GDI+ 画出了常驻菜单栏和 Dock，并复用 WPF 进程按需打开面板，证明了「常驻很轻、面板按需」这条路。主线要在此基础上换成可长期演进的渲染框架，并把参考实现里的功能全部迁过来。

### 1.2 目标（Goals）

- 日常使用时，观感与交互尽可能接近 macOS Dock / 菜单栏 / Launchpad / Spotlight，而不是做一个皮肤版 Windows 任务栏。
- 常驻核心保持极低资源占用：空闲时 CPU 接近 0，工作集显著低于 50 MB。
- 120 Hz 与 60 Hz 显示器上，Dock 放大跟手、无撕裂、不靠 16 ms 软件定时器硬涂整窗。
- 正确处理中文：界面默认简体中文，Spotlight / Launchpad 支持拼音与输入法（TSF/IMM），路径与窗口标题使用 UTF-16。
- 退出、崩溃、关机后必须恢复系统任务栏与工作区。
- 最终交付为无额外运行时的原生程序（不依赖用户安装 .NET / VC++ 冗余运行库；按 MSVC 静态链接 CRT）。

### 1.3 非目标（Non-goals）

- 不做完整的 Windows 资源管理器或桌面替换（不画桌面图标、不接管壁纸引擎）。
- Phase 1 不劫持其他应用的原生菜单栏，不给任意窗口加红绿灯按钮，不做精灵最小化、Mission Control、触控板手势。
- 不做完整 Windows Search 替代（不索引邮件、不跑自然语言问答、不做全盘内容搜索）。
- 不默认隐藏或关闭 Windows 安全功能。
- 不把 Apple 的 SF 字体、官方图标或商标纳入仓库。

### 1.4 成功标准（产品级）

- 在天选 5 Pro、150% DPI 下，菜单栏和 Dock 清晰、位置正确，最大化窗口不被遮挡。
- 全屏游戏时条栏消失且不保持 `HWND_TOPMOST`；退出后条栏与工作区恢复。
- 中文拼音能搜到常用应用；`Alt+Space`（或回退后的组合）能稳定唤出 Spotlight，并正确使用输入法。
- 正常退出、异常退出后的 `--recover`、关机/注销，都能还原任务栏。
- 常驻核心空闲工作集 < 50 MB，安装包 < 10 MB，8 小时浸泡内存不线性上涨。
- 不再需要 `panels/AquaShell.exe` 才能完成 Phase 1 主路径（启动台、设置、控制中心、搜索全部原生）。

---

## 2. 技术选型

### 2.1 推荐栈

| 层 | 选择 | 说明 |
| --- | --- | --- |
| 语言 | **Zig 0.15+** 负责构建、编排与部分安全包装；**C17** 负责 Win32 / COM 实现 | 当前预览已用 `zig cc` 编译 C。主线改为 `zig build`，可继续以 `.c` 为主体，不必为了“更 Zig”而重写已验证的 C |
| 窗口与消息 | Win32（`CreateWindowExW`、消息循环、`SetWinEventHook`、`RegisterHotKey`、`SHAppBarMessage`） | 全部使用 *W 宽字符 API |
| 渲染 | **Direct2D** + **DirectWrite** + **DirectComposition**（Win10/11 均有） | 保留模式图层树、独立变换、GPU 合成。禁止把 GDI+ 整窗位图 + `SetTimer(16ms)` 当作最终方案 |
| 材质 | DWM `acrylic` / Windows 11 `Mica` / `tabbed`；失败则半透明实色 | 菜单栏优先 Mica 或 Acrylic，Dock 与弹出层优先 Acrylic |
| 图标与图片 | **WIC**（`IWICImagingFactory`）解码 PNG / 缩放 / 预乘 alpha；图标提取走 `IShellItemImageFactory` | 淘汰 `ExtractIconEx` 作为主路径（仅作回退） |
| 输入法 | 文本框使用 **TSF**（优先）并兼容 IMM | Spotlight / Launchpad / 设置中的搜索框必须能输入中文 |
| 状态持久化 | `%APPDATA%\AquaShell\config.json` + `%LOCALAPPDATA%\AquaShell\` 下的日志、图标缓存、任务栏恢复日志 | 与参考实现共用同一配置形状，便于用户平滑切换 |
| 自动启动 | 当前用户 `HKCU\...\Run` 或启动文件夹 `.lnk` | 默认关闭 |
| 打包 | `zig build` 产出单个 exe（资源嵌入或旁路 `assets/`），再打 **NSIS** 或便携 ZIP | 无 .NET 运行时；体积硬上限 10 MB |
| 测试 | 原生自测 + 从参考实现移植的纯逻辑测试（拼音、计算器、配置） | 可用 Zig test 或一个不链 UI 的 C 测试可执行文件 |

**明确不选：**

- Electron / Tauri / WebView2：常驻内存与输入延迟不符合主线目标。
- 常驻 WPF / WinUI：只允许作为过渡期按需面板，里程碑完成后删除。
- 过时的 GDI 菜单栏实心填充 + `SetLayeredWindowAttributes` 作为最终视觉方案。
- 默认管理员清单（`requireAdministrator`）。

### 2.2 运行权限模型

- 日常以普通用户运行（`asInvoker`）。
- 隐藏任务栏、注册 AppBar、全局热键、读电池/网络，一般不需要管理员。
- `SHAppBarMessage` 或任务栏自动隐藏失败时必须降级：不预留空间，提示用户在 Windows 设置中手动自动隐藏任务栏。
- **禁止**默认要求管理员、禁止关闭 UAC、禁止注入其他进程。

### 2.3 系统任务栏策略

启动后顺序：

1. 尝试将 Windows 任务栏设为自动隐藏；先把用户原状态写入本地恢复日志，退出时还原。
2. 用 `SHAppBarMessage(ABM_NEW / ABM_QUERYPOS / ABM_SETPOS)` 为顶部菜单栏预留工作区；若 Dock 关闭自动隐藏，再为底部预留。Dock 开启自动隐藏时**不要**把 Dock 高度算进工作区。
3. 检测到 ExplorerPatcher、StartAllBack、**Seelen UI、MyDockFinder** 等第三方任务栏时，不要改系统任务栏，改为提示手动隐藏。
4. 退出、崩溃、更新、`WM_ENDSESSION` / `WM_QUERYENDSESSION` 必须恢复任务栏与工作区。除进程内清理外，提供 `--recover`，并由看门狗在异常退出后自动调用。

当前原生代码把状态写在 `%LOCALAPPDATA%\AquaShell\native-taskbar.state`，WPF 参考写在 `taskbar-state.json`。主线应统一为一份恢复日志，避免两个实现互相覆盖或漏恢复。

---

## 3. 总体架构

### 3.1 进程模型

常驻核心只保留菜单栏、Dock、窗口跟踪、热键、AppBar 与配置。Launchpad、Spotlight、设置、控制中心、日历均为**按需进程**（用完退出），通过 IPC 向核心请求启动应用、改配置、读状态。

过渡期（仅限面板尚未原生落地的里程碑）：核心可以 `ShellExecute` 参考实现的 `panels/AquaShell.exe --native-launchpad` 等参数。这是权宜之计，必须在对应里程碑结束时删除。

```mermaid
flowchart TB
  subgraph CoreProc["AquaShell.exe 常驻核心"]
    WM[Win32 消息循环]
    Hook[WinEvent / 热键 / AppBar]
    Cfg[配置与日志]
    Track[窗口与应用模型]
    Render[D2D / DWrite / DComp 渲染]
    DockUI[Dock]
    MenuUI[菜单栏]
    WM --> Hook
    Hook --> Track
    Track --> DockUI
    Track --> MenuUI
    Cfg --> DockUI
    Cfg --> MenuUI
    DockUI --> Render
    MenuUI --> Render
  end

  WD[看门狗进程或作业对象]
  LP[Launchpad.exe 按需]
  SP[Spotlight.exe 按需]
  ST[Settings.exe 按需]
  CC[ControlCenter / Calendar 按需]
  Rec[--recover 无 UI]

  WD -->|心跳失败则杀核心并恢复桌面| Rec
  CoreProc -->|命名管道 / WM_COPYDATA JSON| LP
  CoreProc --> SP
  CoreProc --> ST
  CoreProc --> CC
  Rec -.->|写回任务栏与工作区| Desktop[Windows 外壳]
  CoreProc -.-> Desktop
```

**IPC 最低要求：**

- 核心暴露：列出应用、启动/激活/关闭窗口、读写配置、当前状态（音量/网络/电池/主题）、退出。
- 面板崩溃不得拖垮核心；核心退出时必须通知并关闭所有面板。
- 协议用 UTF-8 JSON，字段稳定；不要依赖 CLR 或第三方 RPC 库。
- 单实例：核心互斥体建议沿用或迁移到 `Local\AquaShell`（发布后统一名字）。当前预览使用 `Local\AquaShell.NativePreview`，且若检测到 WPF 的 `Local\AquaShell.Quit` 会拒绝启动。主线需要明确互斥策略：同一时刻只允许一个壳层管理桌面。

**崩溃看门狗：**

- 核心启动时拉起一个极小的看门狗（可同目录 `AquaShell.Watchdog.exe`，或核心创建的受保护子进程）。
- 周期性心跳（例如 2 s）。核心异常消失且未正常写入“干净退出”标记时，看门狗运行与 `--recover` 相同的恢复逻辑后退出。
- `--recover` 本身必须是无 UI、可单独运行的路径，供用户或脚本调用。

### 3.2 逻辑模块

```text
┌─────────────────────────────────────────────────────────┐
│  UI：Dock / 菜单栏 / 弹出菜单 / 控制中心 / Launchpad /    │
│      Spotlight / 设置 / 日历（均走同一渲染框架）           │
├─────────────────────────────────────────────────────────┤
│  壳层编排：多屏、DPI、全屏抑制、热键、AppBar、任务栏      │
├─────────────────────────────────────────────────────────┤
│  应用模型：扫描、图标、窗口跟踪、启动、虚拟桌面           │
├─────────────────────────────────────────────────────────┤
│  搜索：拼音、文件索引、计算器、命令                       │
├─────────────────────────────────────────────────────────┤
│  系统状态：音量、网络、电池、亮度、无线电、电源操作       │
├─────────────────────────────────────────────────────────┤
│  配置 / 日志 / 恢复 / IPC / 看门狗                       │
└─────────────────────────────────────────────────────────┘
```

### 3.3 窗口模型

| 窗口 | 类型 | 说明 |
| --- | --- | --- |
| 菜单栏 | 每台要显示的显示器一条，贴顶，高 28 CSS px × 缩放 | `WS_EX_TOOLWINDOW \| NOACTIVATE`，AppBar 顶部边 |
| Dock | 一条，默认主屏底边居中，可跟随光标所在屏 | 同左；自动隐藏时不注册底部 AppBar |
| Launchpad | 按需，覆盖当前屏 | 可激活，关闭后退出进程并还焦 |
| Spotlight / 控制中心 / 菜单 / 日历 / 设置 | 按需弹出或普通窗口 | 设置是普通应用窗，出现在 Dock；其余不进 Alt-Tab |

所有壳层窗口不得出现在任务栏与 Alt-Tab。禁止在全屏游戏期间保持 `HWND_TOPMOST`。

---

## 4. 渲染与动画框架

这是主线相对当前预览的最大架构升级，必须先于“把所有功能堆回去”完成。当前预览的问题：

- Dock：GDI+ 画到内存位图，再 `UpdateLayeredWindow`；动画用 `SetTimer(..., 16)`，约 60 Hz 且与垂直同步无关（`dock_view.c` 的 `dock_view_tick`）。
- 菜单栏：GDI `BitBlt` + `SetLayeredWindowAttributes` 调透明度，没有 Acrylic/Mica，也没有模糊（`main.c` 的 `draw_menu` / `position_bars`）。
- 图层不是保留模式：每次 Tick 清空重绘全部图标与托盘。

### 4.1 设计原则

- **保留模式图层树**：托盘、图标、指示点、标签、弹出层是独立 visual，放大只改该节点的变换与相邻节点位移，不要每帧重烤整张位图（除非回退路径）。
- **合成时钟驱动动画**：优先 `DCompositionWaitForCompositorClock`（或等价的 DComp/DWM 帧等待）；不可用时再 `DwmFlush` / `DwmGetCompositionTimingInfo`。禁止把 `SetTimer(16)` 当作主路径。
- **按显示器刷新率运行**：60 Hz 与 120 Hz 都要跟 vsync；没有指针运动或动画时停止等待循环，空闲 CPU 接近 0。
- **命中测试与绘制分离**：命中矩形随放大后的布局更新，必须与可见像素一致（含 150% DPI）。
- **每显示器 DPI V2**：清单与 `SetProcessDpiAwarenessContext(PER_MONITOR_AWARE_V2)`；物理像素排窗口，逻辑像素排布局，禁止双重缩放。
- **动画曲线**：出现/消失与自动隐藏使用 `cubic-bezier(0.22, 1, 0.36, 1)`；Dock 放大用短时间常数的弹簧或指数跟随（跟手，离开后 80–120 ms 回位）。尊重系统“动画效果”与设置中的“减少动画”，此时时长归 0。

### 4.2 建议 API 形状（实现可改名，职责不能少）

```c
// 伪代码，帮助 agent 拆文件，不是要求逐字照抄
typedef struct AsVisual AsVisual;   // 一个可变换、可命中的图层
typedef struct AsWindow AsWindow;   // 对应一个 HWND + DComp 目标

AsWindow *as_window_create(const AsWindowDesc *desc);
void      as_window_set_acrylic(AsWindow *w, AsColor tint);
void      as_window_set_topmost(AsWindow *w, bool topmost);
void      as_window_place_physical(AsWindow *w, RECT r);

AsVisual *as_visual_image(AsBitmap *bmp);
AsVisual *as_visual_text(const wchar_t *text, AsTextStyle style);
AsVisual *as_visual_round_rect(...);
void      as_visual_set_transform(AsVisual *v, float x, float y, float scale);
void      as_visual_set_opacity(AsVisual *v, float a);

void as_anim_spring(AsVisual *v, /* 目标 scale/x/y */ ...);
void as_anim_bezier(AsVisual *v, /* 时长 + 贝塞尔 */ ...);

int  as_hit_test(AsWindow *w, POINT client); // 返回 visual id
void as_frame_wait(void);                    // compositor clock
```

### 4.3 验收标准（框架本身）

| ID | 标准 |
| --- | --- |
| R-AC1 | 空闲且指针不在壳层上时，核心进程 1 分钟平均 CPU < 1%，通常接近 0（任务管理器或 ETW）。 |
| R-AC2 | 在 120 Hz 显示器上沿 Dock 快速滑过，放大曲线连续，捕获帧间隔中位数接近 8.3 ms，无整窗闪烁。 |
| R-AC3 | 关闭系统动画或设置“减少动画”后，放大与滑入时长为 0，功能仍可用。 |
| R-AC4 | 主屏 150%、副屏 100% 时，两台显示器上的像素都清晰，命中区域与视觉一致。 |
| R-AC5 | Acrylic/Mica 在 Windows 11 成功启用；失败时有实色回退且文字对比度足够。 |
| R-AC6 | 框架不泄漏 ID2D1/IDWrite/IDComposition/WIC 对象；故意反复创建销毁窗口 1000 次后，工作集回到稳定区间。 |

---

## 5. 功能需求（按模块）

模块编号沿用参考实现，便于对照。行为若参考实现已经做对，原生必须达到同等验收；视觉按第 4 节与第 8 节。

### 5.1 模块 A — Dock 栏（必须）

屏幕底部中央的一排应用图标。同一应用的多个窗口合并为一个图标。

**必须具备：**

- **A1 固定应用**：可固定，持久化到 `config.json`（id、显示名、启动路径、工作目录、参数、图标缓存键、顺序、是否在 Launchpad 显示）。默认在存在时预置：启动台、资源管理器、默认浏览器或 Edge、记事本、AquaShell 设置。不要预置付费游戏。
- **A2 运行中应用**：未固定的运行应用出现在固定区右侧，中间有细分隔线；窗口全部关闭后未固定图标 150 ms 淡出移除。
- **A3 运行指示点**：固定且正在运行时图标下方 4 px 圆点；多窗口仍只显示一个点。
- **A4 点击**：未运行时启动并弹跳（最多 8 s 或直到主窗口出现），新窗口出现时播放进入动画。点击已最小化的窗口时恢复，点击前台窗口时最小化（默认启用，可在 Dock 设置关闭）。窗口动画可选平滑缩放、漏斗收拢、淡入淡出或关闭。多窗口应用在 400 ms 内快速连点仍可切换。动画遵循系统动画偏好和「减少动画」设置，其他虚拟桌面仍尽力切换。
- **A5 悬停放大**：余弦衰减，默认最大 1.8×、影响左右各 2 个，参数可调（1.4–2.2，范围 1–3）。托盘对称变宽，指针下的点保持在指针下。关闭放大后仅 1.08× 高亮。
- **A6 启动弹跳**：垂直弹跳，幅度约 40% 图标高，周期约 500 ms，失败则停止并短抖动。
- **A7 右键菜单**：自绘圆角毛玻璃菜单，不要用系统灰色菜单作为最终 UI。项包括：窗口标题列表、打开/显示、退出（`WM_CLOSE`，禁止 `TerminateProcess`；对 explorer 只关窗口或改文案为“关闭所有窗口”）、固定/移除、在资源管理器中显示、Dock 设置。
- **A8 拖拽**：固定图标可排序；垂直拖出约 80 px 松手即取消固定（半透明 + “移除”标签）；支持把 `.lnk` / `.exe` 拖入固定。Phase 1 不做文档堆栈。
- **A9 自动隐藏**：默认始终显示；开启后离开约 300–500 ms 滑出，指针到屏幕下沿立即滑入；启动弹跳时先滑入；全屏时强制隐藏。
- **A10 回收站**：空/满图标，点击打开，右键清空需确认。
- **A11 图标**：WIC + `IShellItemImageFactory`，至少 256×256（若有），缓存 PNG；支持 UWP。

**验收：**

| ID | 标准 |
| --- | --- |
| A-AC1 | 首次启动后 Dock 在主屏底部居中，圆角毛玻璃托盘，100% DPI 下默认图标 48 px。 |
| A-AC2 | 固定 8 个应用后重启进程，顺序与图标保持不变。 |
| A-AC3 | 启动未运行的固定应用，图标弹跳，主窗口出现后停止并出现运行点。 |
| A-AC4 | 关闭该应用所有窗口后，运行点消失；未固定则图标移除。 |
| A-AC5 | 快速滑过放大连续，120/60 Hz 目视流畅。 |
| A-AC6 | 拖拽第 3 个图标到第 1 个位置，松手后顺序立即更新并写入配置。 |
| A-AC7 | 右键“退出”能关闭记事本；对 explorer 不提供会杀掉外壳的“退出”。 |
| A-AC8 | 自动隐藏：指针离开后在约 500 ms 内滑出，移到下沿后迅速滑入。 |
| A-AC9 | 150% DPI 下图标清晰，命中与视觉一致。 |
| A-AC10 | Dock 不出现在 Alt-Tab。 |

当前预览差距见第 10 节：放大和指示点已有雏形，但固定列表写死、运行应用上限 8、无弹跳/拖拽/自绘菜单/自动隐藏/虚拟桌面切换。

### 5.2 模块 B — 顶部菜单栏（必须）

**必须具备：**

- **B1** 高度 28 CSS px（可配 24–32）。预留工作区。设置中可选择只在主显示器或鼠标所在显示器显示（默认主屏）。推荐最终每台显示器一条、内容镜像；若第一期只做一条，必须在设置里写清，并实现“主屏 / 跟随鼠标”二选一。
- **B2 Logo 菜单**（自制几何标，禁止 Apple 商标）：关于 AquaShell、系统设置、AquaShell 设置、启动台、搜索、睡眠、重启、关机（后三项必须先确认）、锁定屏幕、退出 AquaShell（恢复任务栏）。
- **B3 当前应用名**：友好名（FileDescription / 快捷方式名优先）；自身获焦显示 “AquaShell”；桌面显示“桌面”。点击弹出：隐藏、最小化、关闭当前窗口；多窗口可退出该应用（explorer 除外）。
- **B4 右侧状态**：专注、音量（滚轮步进 2%）、网络（SSID / 以太网 / 未连接）、电池（有电池才显示，充电不用只靠颜色区分）、时钟（本地时区，默认 `周几 月日 时:分`，每分钟对齐刷新；可显示秒）。顺序可配置。
- **B5 控制中心**：Wi-Fi / 蓝牙开关（失败则打开系统设置并标明）、专注、深色模式（先改自身主题）、亮度（无设备则隐藏）、音量+静音，底栏打开显示器/声音/电源设置。
- **B6 主题**：跟随系统或强制浅/深，与 Dock 共用变量。

**验收：** B-AC1 最大化窗口不被挡住；B-AC2 应用名 200 ms 内更新；B-AC3 时钟跨日正确；B-AC4 / B-AC5 电池与网络 3 s 内更新；B-AC6 退出后任务栏恢复；B-AC7 不进 Alt-Tab，菜单关闭后不弄乱前台；B-AC8 混合 DPI 清晰。

当前预览：有 Logo、应用名（仅 exe 基名）、音量/网络/电池/时钟/专注图标，菜单是系统 `TrackPopupMenu`，项目不完整；控制中心和日历仍调 WPF 面板；只在主屏；无 Acrylic。

### 5.3 模块 C — Launchpad（必须）

全屏覆盖当前显示器。数据来自开始菜单快捷方式与 `shell:AppsFolder`，去重（路径或 AUMID），过滤卸载/帮助（设置可“显示全部”）。默认 7×5 网格，自适应减行，分页（左右热区、方向键、滚轮、滑动）。顶部搜索支持拼音首字母，搜索时取消分页。单击或双击可配置。Esc、点空白、再次点 Dock 图标关闭，并尽力还焦。扫描在后台进行，开始菜单变更或每 5 分钟刷新。Phase 1 不做拖拽建组。

**验收：** C-AC1 常用应用（设置、Microsoft Store 等）必须出现；C-AC2 翻页与圆点一致；C-AC3 搜 “edge” 或拼音能命中；C-AC4 Esc / 空白关闭并还焦；C-AC5 与 Spotlight 互斥但可预期；C-AC6 卸载后最多 5 分钟图标消失。

当前预览：点击启动台会拉起 WPF ` --native-launchpad`，核心内没有网格。

### 5.4 模块 D — Spotlight（必须）

默认热键 `Alt+Space`，冲突则尝试 `Ctrl+Space`、`Alt+Q`，并提示到设置中修改；失败不得静默。窗口在鼠标所在屏距顶约 22%、宽 680 CSS px。分类与排序：计算器 → 应用（前缀 > 拼音 > 子串，加最近 20 次启动加权）→ 命令 → 用户文件夹文件名。文件索引有深度与数量上限，跳过 `node_modules` / `.git` 等，后台重建。计算器必须是受控解析，禁止 `eval` 或创建进程。中文输入必须走 TSF/IMM。`Ctrl+Enter` 可在资源管理器中显示文件。

**验收：** 热键冲突有提示且可改；弹出 < 200 ms；`jsb` 能命中中文应用；`12*8+3` 出结果并可复制；Esc / 再按热键 / 失焦关闭；退出时注销热键。

当前预览：核心完全没有 Spotlight 与全局热键。

### 5.5 模块 E — 设置、配置与生命周期（必须）

设置是普通窗口，Dock 上可见，含：常规、Dock、菜单栏、启动台、搜索、关于。关于页必须包含与 Apple 无关系声明。配置原子写入（临时文件 + 替换）；损坏则备份 `.bak` 并回退默认值。最近使用列表不要每次启动都整文件重写，应防抖或单独存放。单实例：第二次启动打开已有实例的设置。支持登录启动、`--autostart`、`--quit`、`--recover`。提供“修复任务栏 / 重启资源管理器 / 恢复桌面并退出”。

**验收：** 损坏配置可恢复；退出还原任务栏；单实例行为正确；看门狗或 `--recover` 能处理异常退出。

### 5.6 模块 F — 多显示器、DPI、全屏、虚拟桌面（必须处理）

- 每显示器 DPI V2；主 150% / 副 100% 都正确。
- 拔掉 Dock 所在屏时，条栏回到主屏，不得消失在不可见区域。
- 全屏（游戏、F11、演示）：条栏隐藏，去掉 TOPMOST 与 AppBar；退出全屏 300 ms 后再显示。进入检测必须在前台变化时立即执行，不能只靠 1 s 轮询。
- Dock 显示所有虚拟桌面上的运行应用。激活其他桌面上的窗口时，尽力切换桌面（可用未文档化但可降级的 COM）；失败只记日志，不得崩溃，菜单中可标明“其他桌面”。
- **不要**再把 `DWMWA_CLOAKED` 的窗口一律当成不存在——其他虚拟桌面上的窗口通常是 cloaked，仍应计为正在运行。

**验收：** F-AC1 混合 DPI；F-AC2 全屏游戏使用整屏且无顶栏残留；F-AC3 拔副屏后 Dock 仍可见。

---

## 6. Phase 2 与可选能力

### 6.1 Quick Look（空格预览）

- 资源管理器或桌面图标列表获得焦点时，单选本地文件按空格打开预览。方向键跟随同一个文件视图的选择，空格或 Esc 关闭，Enter 打开所选文件。
- 使用低级键盘钩子识别裸空格，通过公开的 Shell 接口读取活动视图。地址栏、搜索、重命名、输入法及其他应用的键盘操作照常，保留 Spotlight 组合键。
- 支持常见图片、纯文本、原生 PDF 分页和文件夹的首层内容。目录列表可滚动，显示子文件夹和文件大小，空目录明确提示。其他格式显示基础信息。解码按需工作，PDF 使用无窗口渲染进程和系统解码器。关闭窗口释放视图和内容。音视频、压缩包与 Office 格式另行增加。
- 「设置 → 通用 → 快捷键 → 空格预览」提供开关。验证需覆盖普通与混合 DPI、Explorer 标签页、桌面图标、空选、多选、快速换文件和输入框。

### 6.2 Phase 2（默认不做）

- 窗口红绿灯按钮、精灵最小化、Mission Control、触控板手势、完整应用菜单栏劫持。
- 这些涉及注入或其他进程窗口，容易不稳定并被杀毒软件拦截。若开工，必须：普通用户权限、可一键关闭并恢复、不注入系统关键进程、先写风险说明再写代码。

---

## 7. 配置文件

路径：`%APPDATA%\AquaShell\config.json`。形状与参考实现保持兼容（`schemaVersion`、`general`、`dock`、`menuBar`、`launchpad`、`spotlight`、`recent`），包括 `hideSystemTaskbar`、`restoreTaskbarOnExit`、放大参数、热键、搜索路径等。未知字段读取时忽略，写入时不要无故丢弃尚未理解的字段（便于从 WPF 版平滑迁移）。

数值必须在加载时钳制到合法范围（图标 36/48/64，放大 1.4–2.2 等）。写入使用临时文件 + 原子替换。最近项更新要防抖（例如 1 s 合并一次）。

日志：`%LOCALAPPDATA%\AquaShell\logs\`，按日滚动，保留 7 天。图标缓存：`%LOCALAPPDATA%\AquaShell\icon-cache\`，上限约 512 个文件。任务栏恢复日志与参考实现统一，避免 `native-taskbar.state` 与 `taskbar-state.json` 两套并存。

---

## 8. 视觉与交互规范

### 8.1 版权与品牌

- 自制 Logo（几何标），禁止 Apple 商标图形。
- 界面字体使用 Windows 字体（例如 Segoe UI / 微软雅黑 UI）；图标字体可用本机 Segoe Fluent Icons，不要把 Apple 字体打进包。
- 关于页必须包含：AquaShell 是独立开源项目，与 Apple Inc. 无从属或合作关系。macOS、Mac 和 Apple 是 Apple Inc. 的商标。本应用不包含 Apple 的专有字体、图标或系统组件。

### 8.2 尺寸（100% DPI 的 CSS/逻辑像素）

| 元素 | 值 |
| --- | --- |
| 菜单栏高度 | 28（24–32） |
| Dock 图标 | 默认 48（36/48/64） |
| Dock 托盘圆角 | 20 |
| Dock 底边空隙 | 4 |
| Launchpad 图标 | 72 |
| Spotlight 宽 | 680 |
| 运行指示点 | 直径 4 |

颜色与材质、动画时长表与参考文档第 5.3 / 5.4 节一致：深色托盘约 `rgba(30,30,30,0.72–0.78)`，浅色约 `rgba(245,245,247,0.78)`，强调色 `#0a84ff`。材质优先级：DWM Acrylic/Mica → 半透明实色（对比度 ≥ 4.5:1）。

### 8.3 无障碍（Phase 1 最小）

- 可点击元素有 hover / focus。
- Spotlight 与设置可用键盘完整操作；Launchpad 在搜索结果和网格中支持方向键。
- 充电状态不只用颜色表达。
- 时钟与按钮最终应有 UIA 名称（可在后半段里程碑补，但不能用空窗口糊弄屏幕阅读器）。

---

## 9. 建议仓库结构

把原生预览升为主工程，参考实现保留但不再是启动入口。agent 若调整目录，必须同步 README 与构建脚本。

```text
macOS/                          # 或未来更名为 AquaShell/
  PRD.md                        # 只读历史 / WPF 规格，不要当主线改
  PRD-native.md                 # 本文（主线基准）
  README.md
  LICENSE
  build.zig                     # 主构建
  src/
    core/                       # 配置、日志、恢复、IPC、看门狗协议
    native/                     # Win32 / COM 封装
    render/                     # D2D / DWrite / DComp / WIC / 动画 / 命中
    apps/                       # 扫描、图标、窗口跟踪、启动
    search/                     # 拼音、索引、计算器
    shell/                      # AppBar、任务栏、热键、全屏、多屏
    status/                     # 音量、网络、电池、亮度
    ui/                         # Dock、菜单栏、弹出层
    panels/                     # Launchpad / Spotlight / Settings / ControlCenter
    AquaShell.NativePreview/    # 仅在迁移完成前暂存旧预览；迁移后删除或移入 archive/
  tools/                        # 资产导出（最终用原生工具，不再依赖 WPF 渲染 PNG）
  tests/
  scripts/                      # recover、打包 NSIS
  assets/                       # 自制 Logo、托盘默认图、回收站（PNG）
  ref/AquaShell/                # 可选：把现有 src/AquaShell 标为参考，不参与主构建
```

构建产物：`zig build` 得到 `AquaShell.exe`（及可选 `AquaShell.Watchdog.exe`）。开发阶段允许 `assets/` 旁路加载；发布可将资源嵌入。

---

## 10. 从 WPF 参考实现到原生主线的移植对照

状态含义：

- **已有**：当前 `src/AquaShell.NativePreview` 已具备可用雏形（质量可能未达验收）。
- **部分**：有入口或简化实现，行为和规格仍差一截。
- **缺失**：核心里没有，或只靠按需拉起 WPF 面板。
- **参考已完成**：WPF 版已实现，可作为行为样板。

| 能力 | WPF 参考（`src/AquaShell`） | 当前原生预览 | 原生主线应对 | 状态 |
| --- | --- | --- | --- | --- |
| 渲染框架 | WPF + Acrylic | GDI 菜单栏 + GDI+ 分层 Dock，`SetTimer(16)` | D2D/DWrite/DComp，合成时钟，保留图层 | 部分（需重做） |
| 单实例 / `--quit` | `Local\AquaShell.*` | `Local\AquaShell.NativePreview`；检测到 WPF 在跑则拒绝启动 | 统一互斥名；同时只允许一个壳层 | 部分 |
| `--recover` / 任务栏日志 | `taskbar-state.json` | `native-taskbar.state` 二进制 | 合并为一份日志；退出、崩溃、关机都走同一恢复 | 部分 |
| 看门狗 | 进程内紧急恢复 | 无独立看门狗 | 心跳 + 自动 `--recover` | 缺失 |
| 配置读写与钳制 | `ConfigService` 原子写、损坏回退 | 只在前 4 KB 里搜 `hideSystemTaskbar` | 完整 JSON，与参考字段兼容 | 部分 |
| 配置防抖 | 每次 `RecordRecent` 整文件写 | 无配置写入 | 防抖 / 分离 recent | 缺失 |
| AppBar 预留 | 完整 NEW/SETPOS/REMOVE，有循环保护 | `desktop.c` 顶/底两条，有 SETPOS 去重 | 补 `ABM_ACTIVATE` / `WINDOWPOSCHANGED` / `ABN_FULLSCREENAPP`；销毁时从登记表移除 | 部分 |
| 第三方任务栏 | ExplorerPatcher、StartAllBack | 同样两项 | 增加 Seelen UI、MyDockFinder 等进程/窗口类检测 | 部分 |
| 默认固定项 | 扫描后补浏览器与记事本 | **写死** 启动台/资源管理器/Edge/记事本/设置 | 按参考规则动态解析并持久化 | 部分 |
| 运行中应用合并 | 按 AUMID/exe 无限项 | **最多 8 个**（`main.c` 第 43 行 `max_running`）；Dock 视图最多 16 项（`dock_view.c` 第 12 行） | 去掉上限（或提到足够大并允许滚动） | 部分 |
| 窗口跟踪 | `SetWinEventHook` + 去抖 EnumWindows | 每 2 s 全量 `EnumWindows` | 事件驱动 + 去抖，禁止作为唯一手段的 2 s 轮询 | 部分 |
| Cloaked / 虚拟桌面 | cloaked 且在其他桌面仍算运行 | **cloaked 直接丢弃**（`main.c` 约 89–91 行） | 按参考逻辑修复 | 缺失（当前是错误行为） |
| 虚拟桌面切换 | 激活失败只打日志 | 未做 | 尽力切换，失败可在菜单标明 | 缺失 |
| 多窗口点击循环 | 400 ms 内循环 | 只激活扫到的第一个 HWND | 移植参考行为 | 缺失 |
| 弹跳 / 失败抖动 | 有 | 无 | 用框架动画实现 | 缺失 |
| 拖拽排序 / 拖出移除 / 拖入 lnk | 有 | 无 | 移植 | 缺失 |
| 自绘右键菜单 | 有 | 系统 `TrackPopupMenu` | 自绘毛玻璃菜单 | 部分 |
| Dock 自动隐藏 | 有 | 无 | 移植 | 缺失 |
| 回收站 | 完整 | 图标空/满 + 打开目标 | 补右键清空确认 | 部分 |
| 高分辨率图标 | `IShellItemImageFactory` + PNG 缓存 | 读 WPF 缓存或 `ExtractIconEx` / 资源 PNG | WIC 主路径，自己维护缓存 | 部分 |
| 菜单栏跟随主题 | Acrylic + 深浅色 | 半透明实色、跟随系统浅/深 | Acrylic/Mica + 完整主题 | 部分 |
| 菜单栏多屏 | 仅主屏，设置已说明 | 仅主屏，无选项 | 至少“主屏 / 跟随鼠标” | 缺失 |
| 友好应用名 | FileDescription / 目录 | exe 基名 | 移植友好名 | 部分 |
| Logo 完整菜单 | 关于/睡眠/关机确认等 | 系统设置、AquaShell 设置、启动台、退出 | 补齐并自绘 | 部分 |
| 音量滚轮 / 以太网 | 有 | 仅图标；网络只走 WLAN，有线可能显示未连接 | 补以太网与滚轮 | 部分 |
| 控制中心 / 日历 | 原生 WPF 面板 | 按需启动 WPF | 改成原生按需进程 | 缺失（暂借 WPF） |
| Launchpad | 完整 | 只拉 WPF 面板 | 原生实现 | 缺失（暂借 WPF） |
| Spotlight + 热键 | 完整，含拼音/文件/计算器 | 无 | 原生 + TSF | 缺失 |
| 拼音表 | 嵌入 `pinyin.bin` | 无 | 移植数据与匹配算法（不必依赖 .NET） | 缺失 |
| 计算器 | 受控递归下降，无 eval | 无 | 移植算法到 C | 缺失 |
| 文件索引 | 后台、限深、10 分钟重建 | 无 | 移植；文件名也可考虑拼音 | 缺失 |
| 设置窗口 | 六页 | 拉 WPF | 原生设置 | 缺失（暂借 WPF） |
| 登录启动 | HKCU Run | 无 | 移植 | 缺失 |
| 全屏隐藏 + 取消 TOPMOST | 有，但 1 s 轮询偏慢 | **未做，窗口始终 TOPMOST** | 前台变化立即检测，先取消 TOPMOST 再隐藏 | 缺失（严重） |
| 混合 DPI / 副屏跟随 | 部分（Dock 跟随最快 5 s） | 仅主屏；有 `WM_DPICHANGED` 但无多屏策略 | 框架级多屏；跟随延迟 ≤ 300 ms | 部分 |
| 中文 IME | WPF 文本框自带 | 无输入框 | TSF/IMM 用于搜索框 | 缺失 |
| 资源/Logo | WPF 导出 PNG | `assets/*.png`，构建时靠 WPF `--export-native-dock-icons` | 改为原生导出或嵌入向量栅格化，去掉构建期 .NET 依赖 | 部分 |
| 安装器 | 仅 ZIP | 仅文件夹 + 59 KB exe + panels | NSIS / 便携 ZIP，无 panels，< 10 MB | 缺失 |

### 10.1 审查中仍然成立、必须写入主线的问题

以下问题在 WPF 审查里提出，原生预览同样存在或仍然适用，落地时不要忘掉：

1. **全屏 TOPMOST**：进入全屏必须先取消 `HWND_TOPMOST` 再隐藏，不能只靠 1 秒轮询，否则会盖住游戏。
2. **虚拟桌面切换**：激活其他桌面窗口要尽力切换。
3. **菜单栏多屏**：至少提供主屏 / 跟随鼠标。
4. **AppBar 清理**：窗口销毁时从登记表移除，避免对已毁 HWND 发 `SHAppBarMessage`。
5. **第三方任务栏检测**要覆盖更常见的替换壳。
6. **配置写入防抖**，尤其是“最近使用”。
7. **不要把 cloaked 窗口直接扔掉。**

---

## 11. 性能、资源与稳定性目标

| 指标 | 目标 |
| --- | --- |
| 常驻核心空闲工作集 | **< 50 MB**（争取 < 35 MB，与当前预览同量级） |
| 打开 Launchpad / Spotlight 时的额外占用 | 面板进程退出后必须归还；核心不得因此常驻增长 100 MB |
| 空闲 CPU（1 分钟平均，无动画） | 接近 0，上限 < 1% |
| 启动到 Dock 可见 | SSD 热启动 < 1 s |
| Spotlight 弹出 | < 200 ms |
| 前台切换到菜单栏应用名 | < 200 ms |
| Dock 悬停 | 跟随时钟；120 Hz 下无肉眼掉帧 |
| 安装包（压缩） | **< 10 MB**，无 .NET |
| 8 小时浸泡 | 工作集无线性上涨；句柄、GDI、USER、COM 引用稳定 |
| 图标磁盘缓存 | ≤ 512 个 PNG，并有上限 |

稳定性：钩子失败、图标失败、路径失效都要降级而不是退出。所有 Win32 / HRESULT 必须检查。COM 对象、DC、图标、WIC/D2D 资源成对释放。

---

## 12. 构建、打包与测试

### 12.1 构建

- 开发机：Windows 11 x64、**Zig 0.15.x**、**Windows 10/11 SDK** 与 **MSVC** 工具链（Zig 通过 `zig build` 调用）。不要再以“先装 .NET 8 才能编译主程序”为前提。
- `zig build` 默认 `ReleaseFast` 或 `ReleaseSafe` 可切换；`zig build test` 跑无 UI 测试；`zig build run` 启动核心。
- 过渡期若仍需导出旧 PNG，可保留 `scripts/Build-NativePreview.ps1`，但不得作为主构建。
- 清单：`asInvoker`、PerMonitorV2、长路径感知、Win10/11 `supportedOS`。
- CRT 静态链接，避免用户再装 VC++ 运行库。目标 Win10 1809+ / Win11。ARM64 作为后续打包目标，代码避免写死 x64 内联汇编。

### 12.2 打包

- 便携 ZIP：解压即用，旁路 `assets`（若未嵌入）。
- NSIS 安装器：开始菜单快捷方式、可选开机启动、卸载时恢复任务栏并删除安装目录；不强制删除用户配置。
- 体积 < 10 MB。签名可选，不做强制。

### 12.3 测试

开发者每个里程碑结束跑相关项，发版本前全跑：

- 生命周期：首次启动、二次实例、退出恢复、`--recover`、杀进程后看门狗、关机。
- Dock / 菜单栏 / Launchpad / Spotlight：第 5 节验收表。
- 环境矩阵：100% 与 150% DPI、主副屏不同 DPI、单屏/双屏、拔插副屏、全屏游戏或 F11 浏览器、中文输入法开着时的 `Alt+Space`。
- 性能：空闲 CPU/工作集、120 Hz 放大、8 小时浸泡。
- 自测开关：保留 `--selftest`（无动画机器上可降级断言），不要只测“图标能不能放大一次”。

---

## 13. 里程碑（按可交给 agent 的小步骤）

一次只做一节。完成后对照验收标准写说明，再进入下一个。Quick Look 的首版采用第 6.1 节的独立范围。

### Milestone 0 — 主线工程骨架（0.5–1 天）

- 增加 `build.zig`，能编译出一个无 .NET 依赖的 `AquaShell.exe`。
- 清单：普通用户、PerMonitorV2。
- 单实例、`--quit`、`--recover`（先迁移现有 `desktop.c` 的恢复逻辑）。
- 空壳窗口：菜单栏贴主屏顶，Dock 贴底，先允许沿用现有绘制，但目录按第 9 节分开。
- 互斥策略写进 README：与旧 WPF 壳层不能同时管理桌面。
- **不要**在本阶段重写放大算法，不要做 Launchpad。

### Milestone 1 — 渲染与动画框架（2–3 天）

- 落地第 4 节：D2D/DWrite/DComp、合成时钟、保留图层、命中测试、Acrylic/Mica 回退、DPI。
- 用框架重画菜单栏背景与 Dock 托盘+图标（可仍用现有写死图标验证）。
- 通过 R-AC1–R-AC6 中能在单机验证的项。
- 删除 Dock 主路径上的 `SetTimer(16)` 整窗重绘（回退路径可保留但默认关闭）。

### Milestone 2 — 配置、日志、退出还原、看门狗（1 天）

- 完整 `config.json` 兼容参考形状；原子写；损坏回退。
- 统一任务栏恢复日志；第三方任务栏检测扩展。
- AppBar 注册/解除成对，销毁时从表中移除。
- 看门狗 + `--recover`；`WM_ENDSESSION`。
- 配置防抖。

### Milestone 3 — 应用模型、图标、窗口跟踪（1–2 天）

- 移植扫描、去重、过滤、WIC 图标缓存。
- 事件驱动窗口跟踪；去掉 8 个运行应用上限。
- 修复 cloaked / 虚拟桌面误删。
- 默认固定项按“存在则固定”解析并写入配置。

### Milestone 4 — Dock 行为对齐参考实现（2 天）

- 点击/循环/弹跳/抖动、自绘菜单、拖拽排序与移除、拖入 lnk/exe、自动隐藏、回收站清空。
- 通过 A-AC1–A-AC10。

### Milestone 5 — 菜单栏与控制中心原生（2 天）

- 完整 Logo/应用菜单、友好名、滚轮调音量、以太网、日历、原生控制中心进程。
- 菜单栏“主屏 / 跟随鼠标”。
- 通过 B-AC1–B-AC8。本阶段后控制中心/日历不再调用 WPF。

### Milestone 6 — Launchpad 原生（1–2 天）

- 按需进程、分页、拼音搜索、键盘、还焦。
- 通过 C-AC1–C-AC6。删除 `--native-launchpad` 依赖。

### Milestone 7 — Spotlight 原生（1–2 天）

- 热键与回退提示、TSF 输入、拼音、文件索引、移植计算器、命令。
- 通过 D 节验收。删除对 WPF 搜索的任何依赖。

### Milestone 8 — 设置与关于页原生（1 天）

- 六页设置、关于页声明、修复任务栏按钮、自动启动。
- 删除 `panels/AquaShell.exe`。构建不再需要 .NET。

### Milestone 9 — 全屏 / 多屏 / 虚拟桌面 / 性能（1–2 天）

- 立即检测全屏、取消 TOPMOST、混合 DPI、拔插显示器、尽力切换虚拟桌面。
- 对照第 11 节量内存、CPU、120 Hz、启动时间。
- 8 小时浸泡至少做一次并记录。

### Milestone 10 — 打包与文档（0.5–1 天）

- NSIS + 便携 ZIP，< 10 MB；README 改为原生主线；回收旧预览目录。
- 环境矩阵清单打钩。

Phase 2 与 Quick Look 不列入上述里程碑。

### 给编码 agent 的第一条可粘贴提示词

把下面整段原样发给 Codex / Kiro / Qoder（把路径改成仓库根目录）。先只做 Milestone 0。

```text
请阅读仓库里的 PRD-native.md（原生主线唯一基准）。不要修改 PRD.md。
C# / WPF 的 src/AquaShell 只是功能参考，不要把它改回常驻主程序。

现在只实现 Milestone 0，不要重写 Dock 放大，不要做 Launchpad / Spotlight / 设置，不要引入 .NET，不要下载 Apple 字体或商标资源，不要做 Phase 2 或 Quick Look。

任务：
1. 用 Zig 0.15 添加 build.zig，编译出无额外运行时的 AquaShell.exe（可暂时继续编译现有 src/AquaShell.NativePreview 下的 C 文件）。
2. 应用清单：asInvoker、PerMonitorV2、长路径。
3. 保留并理清单实例、--quit、--recover、--selftest。在 README 写明：不可与旧 WPF AquaShell 同时管理桌面。
4. 能运行出菜单栏（贴主屏顶）和 Dock（贴主屏底）。窗口参数写清：WS_EX_TOOLWINDOW、NOACTIVATE、先允许 alwaysOnTop（后续里程碑再处理全屏）。
5. 说明如何构建与运行，以及下一步应按 PRD-native.md 的 Milestone 1 做什么。

完成后对照 Milestone 0 逐条说明你做了什么、有何窗口参数选择。
```

后续每完成一个里程碑，对新会话说：「请阅读 PRD-native.md，当前已完成到 Milestone N，现在只实现 Milestone N+1，对照该节验收标准，不要提前做后面的模块。」

---

## 14. 已知陷阱与实现约束

1. **全屏 vs TOPMOST。** 预览窗口创建即为 `WS_EX_TOPMOST`（`main.c` 的 `create_bar`）。全屏时必须取消 topmost 并去掉 AppBar，否则会盖住游戏或在底边冒出一条。
2. **Cloaked 不是“没有窗口”。** 其他虚拟桌面、部分 UWP 会被 DWM cloak。直接 `continue` 会让 Dock 少图标，也会让“运行点”不准。
3. **AppBar 反馈循环。** 两个条栏互相 `ABM_SETPOS` 可能打乒乓；矩形未变时不要再发。销毁 HWND 前必须 `ABM_REMOVE`。
4. **与 WPF 版抢桌面。** 两套恢复日志、两套互斥体。主线必须先恢复再接管，并拒绝双开。
5. **第三方任务栏。** 改自动隐藏可能和 Seelen / MyDockFinder / StartAllBack 冲突。检测失败就降级。
6. **`Alt+Space` 与中文输入法、PowerToys。** 必须可改键；注册失败要提示。搜索框必须走 TSF，不要只用 `WM_CHAR`。
7. **DPI。** 物理像素排窗口，逻辑像素排布局。DComp 视觉的像素对齐错误会导致模糊。
8. **动画线程。** 不要在 WinEvent 回调里做 IO 或等合成时钟。回调只投递到自己的消息循环。
9. **图标句柄。** `ExtractIconEx`、HICON、HBITMAP、WIC 位图全部成对释放。预览里 `DestroyIcon` 已有范例，扩展时不要漏。
10. **`CoInitialize` 频率。** 预览在每次刷新音量时 `CoInitializeEx`（`menu_status.c`）。主线应在线程启动时初始化一次，避免 2 s 一轮的额外开销。
11. **以太网 vs WLAN。** 只查 WLAN 会把有线网络显示成未连接。以系统接口为准，不要用“能否访问互联网”代替。
12. **防病毒误报。** 改任务栏、全局热键、自启动可能被报。保持开源、不注入、不从网上下载可执行内存。
13. **中文路径。** 全部 UTF-16 Win32 API，不要在 ANSI 和 UTF-8 之间猜。
14. **构建去 .NET 化。** 只要 Logo 导出还依赖 `AquaShell.exe --export-native-dock-icons`，发布就离不开 .NET。Milestone 8 前必须切断。
15. **版权。** 不准把 Apple 设计资源打进仓库。
16. **不要在本程序保存用户密码或系统密钥。** 本项目不需要账号。

---

## 15. 开源许可与关于页文案

产品许可建议 MIT。关于页使用：

> AquaShell 是一个独立的开源项目，用于在 Windows 上提供接近 macOS 的桌面交互。它与 Apple Inc. 没有任何从属或合作关系。macOS、Mac 和 Apple 是 Apple Inc. 的商标。本应用不包含 Apple 的专有字体、图标或系统组件。

---

## 16. 给作者的实施建议

1. 把本文放进仓库根目录，和 `build.zig` 在一起，agent 才能对照验收标准改代码。
2. 一次只喂一个 Milestone。做完自己按清单点一遍，再进入下一步。
3. 先在天选 5 Pro 上测 150% DPI、全屏游戏和中文输入法。
4. 需要确认“WPF 里到底怎么点的”时，去看 `src/AquaShell`，不要凭印象重写行为。
5. 常驻依赖和功能范围按第 0.1 节执行。Quick Look 首版的验收以第 6.1 节为准。
6. 旧预览可以先原样编进 Milestone 0，但从 Milestone 1 起渲染必须以框架为准，避免在 GDI+ 上继续堆功能。

本文是原生主线 Phase 1 的唯一功能基准。与代码冲突时，以可测试的验收标准为准，并回写修订记录。

---

## 修订记录

| 版本 | 日期 | 说明 |
| --- | --- | --- |
| 1.0 | 2026-11-30 | 初稿：将 Zig/C 原生预览升为主线；WPF 降为功能参考；规定 D2D/DComp 渲染框架、进程模型、移植对照表与可分步里程碑。Quick Look 标明稍后可选。 |
| 1.1 | 2026-11-30 | 完成 Milestone 0 主线工程骨架（`build.zig`、清单、模块化目录、互斥与恢复），并按实机游戏需求提前落地主屏全屏自动避让（立即取消 `HWND_TOPMOST`、释放 AppBar 并隐藏条栏，退出全屏 300 ms 后恢复）。 |
| 1.2 | 2026-11-30 | 完成 Milestone 1 渲染与动画框架（Direct2D + DirectWrite + DirectComposition + WIC 保留图层树、`DCompositionWaitForCompositorClock` 帧同步动画、节能 GPU 优先、Acrylic 与 >= 4.5:1 回退、全面移除 GDI+ 与 Dock `SetTimer(16)`，通过 1,000 次 DComp 窗口/表面创建销毁泄漏压测）。 |
| 1.3 | 2026-11-30 | 完成 Milestone 2 配置、日志、退出还原统一与崩溃看门狗（完整 `config.json` 兼容结构、原子写与损坏备份回退、750 ms 防抖与外部变更热加载、按日滚动脱敏日志、统一 `taskbar-state.json` 与扩展第三方任务栏检测、`HKCU Run` 自启同步、`--watchdog <pid>` 崩溃自动恢复与 `WM_ENDSESSION` 处理）。 |
| 1.4 | 2026-11-30 | 完成 Milestone 3 应用模型、图标缓存与事件驱动窗口跟踪（`shell:AppsFolder` + 双开始菜单扫描去重与垃圾快捷方式过滤、WIC + `IShellItemImageFactory` 256 px 图标提取与 512 文件上限 PNG 磁盘缓存、`SetWinEventHook` + 80 ms 去抖事件驱动窗口跟踪、移除 8/16 运行应用上限、`IVirtualDesktopManager` 修复虚拟桌面 Cloaked 窗口误丢弃、首次运行动态解析默认浏览器与记事本固定项并持久化、PE `FileDescription` 友好应用名）。 |
| 1.5 | 2026-11-30 | 完成 Milestone 4 Dock 行为对齐参考实现（点击/单窗前台防误最小化与 400 ms 多窗循环、异步 STA 启动与 40%/500 ms 弹跳/8 s 上限/失败水平抖动、关闭放大 1.08× 高亮、未固定应用退出 150 ms 淡出、自绘圆角毛玻璃 D2D/DComp 右键菜单与窗口列表/退出保护 explorer、固定项拖拽实时排序与垂直拖出 80 px “移除”取消固定、OLE `IDropTarget` 拖入 `.lnk`/`.exe` 固定、自动隐藏 300 ms 滑出与底边 3 px 热区滑入、回收站自绘清空确认弹窗与异步清空刷新）。 |
| 1.6 | 2026-11-30 | 完成 Milestone 5 菜单栏与控制中心原生（完整 Logo 菜单含快捷键提示与睡眠/重启/关机确认、完整前台应用菜单含隐藏/最小化/关闭/礼貌退出及桌面兜底、主屏/跟随鼠标屏幕选择、右侧状态项按配置显示与排序、滚轮在音量图标上 ±2% 调音与缓存 `IAudioEndpointVolume`、以太网/Wi-Fi/VPN 过滤识别与 3 s 刷新、按需独立原生控制中心进程 `--panel-control-center` 含 Wi-Fi/蓝牙/专注/深色模式磁贴与 WMI 亮度/Core Audio 音量滑块、按需独立原生月历进程 `--panel-calendar`；控制中心与日历不再调用 WPF）。 |
| 1.7 | 2026-11-30 | 完成 Milestone 6 Launchpad 原生（按需独立原生进程 `--panel-launchpad`，鼠标所在屏全屏暗色 Acrylic、7×5 可配置自适应网格与 72 px 图标、合成时钟淡入缩放/240 ms 翻页/关闭动画及关闭动画零耗时回退；左右热区、方向键/PageUp/PageDown、滚轮与横向滚轮、水平滑动 > 80 px 及底部分页圆点翻页；顶部 IMM/TSF 中文输入法搜索框与嵌入式 `pinyin.bin` 拼音首字母/全拼/最近 20 次加权/浅蓝高亮匹配；单击/双击配置启动、Esc/空白处/Dock 再次点击关闭并恢复前台焦点；与 Spotlight/控制中心/日历互斥；后台 STA 目录扫描、异步图标加载、双开始菜单变更监听与 5 分钟定时刷新；主线移除 `--native-launchpad` 依赖）。 |
| 1.8 | 2026-11-30 | 按实机体验重构 Milestone 6 Launchpad：改为**独立悬浮圆角面板**（默认 `740×496` CSS px、`5×3` 网格、顶部栏可拖拽移动，四周露出桌面且点桌面不自动失焦关闭，方便直接将桌面/资源管理器里的 `.exe`/`.lnk`/`.url`/`.bat`/`.cmd` 拖入面板）+ **用户自选添加模式**（持久化到 `%APPDATA%\AquaShell\launchpad.json`，支持顶部/网格「+ 添加应用」多选文件选择器、悬停右上角 `×` 快速移除、右键菜单打开/前移/后移/移除，右上角 `×` / `Esc` / 再点 Dock 图标 / 启动应用时关闭）；移除全屏 DWM Acrylic 与全量开始菜单扫描，冷启动弹窗降至 ~71 ms，零卡顿。 |
| 1.9 | 2026-11-30 | 完成 Milestone 7 Spotlight 原生与全局热键（`src/shell/hotkeys.c` 注册 `Alt+Space` 并按 `Ctrl+Space` → `Alt+Q` 自动回退、冲突时弹出自绘提示并引导打开设置、退出时完整注销热键，支持全屏抑制与配置热重载；原生 TSF `ITextStoreACP` + `ITfContextOwnerCompositionSink` 与 IMM32 回退中文输入；受控递归下降计算器 `src/search/calculator.c` 支持全角符号/幂/百分号/阶乘/数学函数与回车复制结果；后台文件索引 `src/search/file_index.c` 限深/限量/排除 `node_modules`/`.git` 等并写盘 `%LOCALAPPDATA%\AquaShell\file-index.cache` 保持核心轻内存，支持文件名子串与中文拼音首字母匹配；统一排序引擎 `src/search/spotlight_search.c` 涵盖计算→应用（拼音+最近20次）→9项系统命令→文件；按需独立原生进程 `--panel-spotlight` 宽 680 CSS px 居中距顶 22%、支持 `Ctrl+Enter` 资源管理器定位、`Esc`/再按热键/失焦关闭、实测冷启动 ~117 ms；主线彻底移除 `--native-spotlight` WPF 依赖）。 |
| 2.0 | 2026-11-30 | 完成 Milestone 8 设置与关于页原生：按需独立原生进程 `--panel-settings [page]`（普通窗口，Dock/Alt-Tab 可见，单实例：再次打开只切页并前置），基于共享 Direct2D/DirectWrite HWND Canvas 的六页设置（常规、Dock、菜单栏、启动台、搜索、关于），关于页逐字包含第 15 节 Apple 无关系声明；设置改动原子写入 `config.json` 并通知 Core 即时热加载；登录启动同步 `HKCU Run`；「修复任务栏 / 修复并重启资源管理器 / 恢复 Windows 默认桌面并退出」由 Core 执行（Core 未运行时本地恢复）；快捷键录制时 Core 临时释放全局热键并实测占用；Core 写出 `runtime-status.txt`（实际生效快捷键、应用数、索引数、损坏备份）供设置页显示；Dock 固定项上移/下移/移除/添加/恢复默认，搜索范围增删与重建索引。移除 `panels\AquaShell.exe` 过渡面板回退，原生构建与运行不再需要 .NET。 |
| 2.1 | 2026-11-30 | 完成 Milestone 9 全屏、多显示器、虚拟桌面与性能达标：新增 `src/shell/monitors.{h,c}` 统一主屏/跟随鼠标屏解析（含 `GetDpiForMonitor` 目标屏预取 DPI、负坐标多屏与热拔出回退主屏），拆分为独立的 `g_menu_dpi`/`g_dock_dpi` 与 `g_menubar_monitor`/`g_dock_monitor`，补齐 `dock.monitor` 配置生效、双条栏独立 `WM_DPICHANGED`/`WM_DISPLAYCHANGE` 处理与按屏全屏独立避让（`g_menu_fullscreen`/`g_dock_fullscreen` + 各自 300 ms 恢复定时器，前台切换与 `ABN_FULLSCREENAPP` 即时同步执行并先取消 `HWND_TOPMOST` 再隐藏）；新增 `src/shell/virtual_desktop.{h,cpp}` 实现按 Windows 版本校验 IID 的 `IVirtualDesktopManagerInternal` 尽力切换虚拟桌面（已在 Win11 26200 实机验证 24H2 IID 成功），失败安全降级且不崩溃，并在 Dock 右键菜单为其他桌面窗口标注「其他桌面」；启动路径优先读取应用目录缓存并延迟异步刷新使热启动降至 ~0.83 s（< 1 s）；移除全局 `EVENT_OBJECT_LOCATIONCHANGE` / `EVENT_OBJECT_CREATE` IPC 风暴并缓存 WLAN 句柄、`IAudioEndpointVolume` 与启动/空闲工作集修剪（`d2d_device->ClearResources` + `dxgi3->Trim` + `SetProcessWorkingSetSize`），天选 5 Pro（2560×1440 @ 165 Hz）实测：体积 597.5 KB（< 2 MB）、空载工作集 16.95–30.66 MB（< 35 MB / < 50 MB）、60 s 空载 CPU 0.017%（< 1%）、5 面板开关内存回落且 GDI/USER/Handles 零增长、合成时钟 165.1 Hz（6.06 ms/帧）；新增 `scripts/Measure-Performance.ps1` 支持 8 小时连续运行（`-SoakMinutes 480`）CSV 监控。 |
